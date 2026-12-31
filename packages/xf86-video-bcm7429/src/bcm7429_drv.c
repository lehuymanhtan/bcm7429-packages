/*
 * xf86-video-bcm7429 - X.Org EXA 2D Hardware-Accelerated DDX Driver
 * for Broadcom BCM7429B0 (BVN GFD_0 /dev/fb0 + M2MC 0x10460000 2D Blitter)
 *
 * SPDX-License-Identifier: MIT
 *
 * Features:
 *   - Direct /dev/fb0 cached VRAM (MIPS32 CCA=3) with zero ShadowFB overhead
 *     and zero dependency on libfbdevhw.so
 *   - Runtime LoaderSymbol() binding to libexa.so (MIPS32 RTLD_NOW safe)
 *   - Offscreen EXA pixmap pool in reserved fb_mem (~23.6 MB on 32 MB carveout)
 *   - 128-byte aligned pixmap offsets & pitches (matches BMIPS5000 L2 cache lines)
 *   - Batched M2MC 2D hardware acceleration (up to 64 chained DMA packets / IRQ):
 *       * Solid fills (all 16 X11 ALU ROPs including GXxor wireframe drags)
 *       * Overlap-safe CopyArea / window moves / scrolling (all 4 directions)
 *       * XRender Composite: PictOpSrc, PictOpOver (premul & solid), PictOpAdd,
 *         and Solid + A8 mask antialiased glyph rendering
 *   - Hardware XVideo (Xv) textured video acceleration via BCM7429_FB_YUV_BLIT:
 *       * NV12, I420, YV12, YUY2, UYVY with M2MC polyphase scaling & BT.601/BT.709 CSC
 *       * Dedicated 4.5 MB 128-byte aligned YUV staging buffer at top of VRAM
 *   - Exact L2 cache coherency via BCM7429_FB_CACHE_SYNC on UTS/DFS/Prepare/FinishAccess
 *   - Clean fallback to unaccelerated fb if running on a kernel without M2MC ioctls
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <xorg-server.h>
#include <xf86.h>
#include <xf86_OSproc.h>
#include <mipointer.h>
#include <micmap.h>
#include <colormapst.h>
#include <xf86cmap.h>
#include <fb.h>
#include <exa.h>
#include <picturestr.h>
#include <mipict.h>
#include <xf86xv.h>
#include <xf86Crtc.h>
#include <xf86Modes.h>
#include <xf86RandR12.h>
#include <X11/extensions/Xv.h>
#include <fourcc.h>
#include <damage.h>
#include <X11/Xfuncproto.h>
#ifdef DRI3
#include <dri3.h>
#include <drm/drm_fourcc.h>
#endif
#ifdef PRESENT
#include <present.h>
#endif

#include "bcm7429_fb_uapi.h"

#define BCM7429_DRV_NAME	"bcm7429"
#define BCM7429_DRIVER_NAME	"BCM7429"
#define BCM7429_VERSION_MAJOR	0
#define BCM7429_VERSION_MINOR	4
#define BCM7429_VERSION_PATCH	0
#define BCM7429_VERSION_CURRENT	((BCM7429_VERSION_MAJOR << 20) | \
				 (BCM7429_VERSION_MINOR << 10) | \
				 BCM7429_VERSION_PATCH)

#define BCM7429_MAX_FB_WIDTH	1920U
#define BCM7429_MAX_FB_HEIGHT	1080U

#define BCM7429_BATCH_CAP	64U

#define BCM7429_XV_NUM_PORTS	4
#define BCM7429_XV_MAX_WIDTH	1920
#define BCM7429_XV_MAX_HEIGHT	1088
#define BCM7429_XV_BUF_SIZE	(4U * 1024U * 1024U + 512U * 1024U) /* 4.5 MB */

#ifndef FOURCC_NV12
#define FOURCC_NV12 0x3231564e
#define XVIMAGE_NV12 \
   { \
	FOURCC_NV12, \
	XvYUV, \
	LSBFirst, \
	{'N','V','1','2', \
	  0x00,0x00,0x00,0x10,0x80,0x00,0x00,0xAA,0x00,0x38,0x9B,0x71}, \
	12, \
	XvPlanar, \
	2, \
	0, 0, 0, 0, \
	8, 8, 8, \
	1, 2, 2, \
	1, 2, 2, \
	{'Y','U','V', \
	  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, \
	XvTopToBottom \
   }
#endif

enum {
	OPTION_FBDEV = 0,
	OPTION_ACCEL,
	OPTION_COMPOSITE,
	OPTION_DRI3,
};

static const OptionInfoRec bcm7429_options[] = {
	{ OPTION_FBDEV,     "fbdev",     OPTV_STRING,  {0}, FALSE },
	{ OPTION_ACCEL,     "Accel",     OPTV_BOOLEAN, {0}, FALSE },
	{ OPTION_COMPOSITE, "Composite", OPTV_BOOLEAN, {0}, FALSE },
	{ OPTION_DRI3,      "DRI3",      OPTV_BOOLEAN, {0}, FALSE },
	{ -1,               NULL,        OPTV_NONE,    {0}, FALSE }
};

/* X11 4-bit ALU (GXclear..GXset) -> 8-bit M2MC ROP3 (S=0xCC, D=0xAA) */
static const uint8_t bcm7429_alu_to_rop3[16] = {
	0x00, /* GXclear        */
	0x88, /* GXand          */
	0x44, /* GXandReverse   */
	0xcc, /* GXcopy         */
	0x22, /* GXandInverted  */
	0xaa, /* GXnoop         */
	0x66, /* GXxor          */
	0xee, /* GXor           */
	0x11, /* GXnor          */
	0x99, /* GXequiv        */
	0x55, /* GXinvert       */
	0xdd, /* GXorReverse    */
	0x33, /* GXcopyInverted */
	0xbb, /* GXorInverted   */
	0x77, /* GXnand         */
	0xff, /* GXset          */
};

/* Runtime-resolved libexa.so entrypoints (avoids RTLD_NOW load failure) */
typedef ExaDriverPtr (*pfn_exaDriverAlloc)(void);
typedef Bool (*pfn_exaDriverInit)(ScreenPtr pScreen, ExaDriverPtr pScreenInfo);
typedef void (*pfn_exaDriverFini)(ScreenPtr pScreen);
typedef unsigned long (*pfn_exaGetPixmapOffset)(PixmapPtr pPix);
typedef unsigned long (*pfn_exaGetPixmapPitch)(PixmapPtr pPix);
typedef Bool (*pfn_exaDrawableIsOffscreen)(DrawablePtr pDrawable);
typedef void (*pfn_exaMoveInPixmap)(PixmapPtr pPixmap);

typedef struct {
	int bt709; /* -1 = auto, 0 = BT.601, 1 = BT.709 */
} BCM7429XvPortRec, *BCM7429XvPortPtr;

#ifdef DRI3
typedef struct _BCM7429Dri3PixRec {
	Bool is_dri3;
	int fd;
	void *map;
	size_t map_size;
	uint32_t stride;
	struct _BCM7429Dri3PixRec *next;
} BCM7429Dri3PixRec, *BCM7429Dri3PixPtr;
#endif

typedef struct {
	const char *fb_path;
	int fb_fd;
	struct fb_fix_screeninfo fix;
	struct fb_var_screeninfo var;
	uint8_t *fbmem;
	size_t fbmem_len;
	int line_length;
	uint32_t vram_size;
	struct bcm7429_fb_caps caps;

	Bool use_exa;
	Bool use_composite;
	Bool use_dri3;
	Bool dri3_enabled;
	char drm_render_node[32];
#ifdef DRI3
	DevPrivateKeyRec dri3_pix_key;
	BCM7429Dri3PixPtr dri3_pix_list;
	DestroyPixmapProcPtr DestroyPixmap;
	SourceValidateProcPtr SourceValidate;
#endif
	ExaDriverPtr exa;
	pfn_exaDriverAlloc fn_exaDriverAlloc;
	pfn_exaDriverInit fn_exaDriverInit;
	pfn_exaDriverFini fn_exaDriverFini;
	pfn_exaGetPixmapOffset fn_exaGetPixmapOffset;
	pfn_exaGetPixmapPitch fn_exaGetPixmapPitch;
	pfn_exaDrawableIsOffscreen fn_exaDrawableIsOffscreen;
	pfn_exaMoveInPixmap fn_exaMoveInPixmap;

	OptionInfoPtr options;

	CloseScreenProcPtr CloseScreen;
	CreateScreenResourcesProcPtr CreateScreenResources;
	ScreenBlockHandlerProcPtr BlockHandler;
	Bool screen_resources_created;
	EntityInfoPtr pEnt;

	/* Batched M2MC command queue */
	struct bcm7429_fb_blit_op batch[BCM7429_BATCH_CAP];
	uint32_t batch_count;
	uint32_t batch_max;
	uint32_t sync_marker;

	/* Dirty VRAM byte interval written by M2MC since last CPU invalidation */
	Bool gpu_dirty;
	uint32_t gpu_dirty_lo;
	uint32_t gpu_dirty_hi;

	/* Active PrepareSolid state */
	uint32_t solid_color;
	uint32_t solid_fmt;
	uint8_t  solid_rop;

	/* Active PrepareCopy state */
	PixmapPtr copy_src;
	uint32_t  copy_src_fmt;
	uint32_t  copy_dst_fmt;
	uint8_t   copy_rop;

	/* Active PrepareComposite state */
	PixmapPtr comp_src;
	PixmapPtr comp_mask;
	uint32_t  comp_src_fmt;
	uint32_t  comp_dst_fmt;
	uint32_t  comp_color;
	uint8_t   comp_op_type;   /* BCM7429_OP_* */
	uint8_t   comp_blend;     /* BCM7429_BLEND_* */

	/* Hardware XVideo (Xv) M2MC YUV staging & port state */
	uint32_t xv_buf_off;
	uint32_t xv_buf_size;
	Atom xv_atom_bt709;
	BCM7429XvPortRec xv_ports[BCM7429_XV_NUM_PORTS];
	DevUnion xv_port_privates[BCM7429_XV_NUM_PORTS];
} BCM7429Rec, *BCM7429Ptr;

#define BCM7429PTR(p) ((BCM7429Ptr)((p)->driverPrivate))

/* ==================== Low-level Kernel Helpers ==================== */

static void bcm7429_mark_gpu_dirty(BCM7429Ptr priv, uint32_t off, uint32_t len)
{
	uint32_t hi = off + len;

	if (hi > priv->vram_size)
		hi = priv->vram_size;
	if (!priv->gpu_dirty) {
		priv->gpu_dirty = TRUE;
		priv->gpu_dirty_lo = off;
		priv->gpu_dirty_hi = hi;
	} else {
		if (off < priv->gpu_dirty_lo)
			priv->gpu_dirty_lo = off;
		if (hi > priv->gpu_dirty_hi)
			priv->gpu_dirty_hi = hi;
	}
}

static void bcm7429_flush_batch(BCM7429Ptr priv)
{
	struct bcm7429_fb_blit_batch b;

	if (!priv->batch_count)
		return;

	b.ops_ptr = (uint64_t)(uintptr_t)priv->batch;
	b.count = priv->batch_count;
	b.flags = 0;

	if (ioctl(priv->fb_fd, BCM7429_FB_BLIT_BATCH, &b) < 0) {
		static int err_logged;
		if (err_logged < 5) {
			xf86Msg(X_WARNING,
				"bcm7429: BCM7429_FB_BLIT_BATCH(%u) failed: %s\n",
				priv->batch_count, strerror(errno));
			err_logged++;
		}
	}
	priv->batch_count = 0;
}

static void bcm7429_queue_op(BCM7429Ptr priv, const struct bcm7429_fb_blit_op *op,
			     uint32_t dst_bpp)
{
	uint32_t dirty_lo, dirty_hi;

	if (priv->batch_count >= priv->batch_max)
		bcm7429_flush_batch(priv);

	priv->batch[priv->batch_count++] = *op;

	dirty_lo = op->dst_offset + (uint32_t)op->dst_y * op->dst_pitch;
	dirty_hi = op->dst_offset +
		   (uint32_t)(op->dst_y + op->height - 1U) * op->dst_pitch +
		   (uint32_t)(op->dst_x + op->width) * dst_bpp;
	bcm7429_mark_gpu_dirty(priv, dirty_lo, dirty_hi - dirty_lo);

	if (priv->batch_count >= priv->batch_max)
		bcm7429_flush_batch(priv);
}

static void bcm7429_cache_sync_flat(BCM7429Ptr priv, uint32_t off, uint32_t len,
				    uint32_t flags)
{
	struct bcm7429_fb_cache_sync s;

	if (!len || off >= priv->vram_size)
		return;
	if (len > priv->vram_size - off)
		len = priv->vram_size - off;

	memset(&s, 0, sizeof(s));
	s.offset = off;
	s.pitch = 0;
	s.width = len;
	s.flags = flags;
	(void)ioctl(priv->fb_fd, BCM7429_FB_CACHE_SYNC, &s);
}

static void bcm7429_cache_sync_rect(BCM7429Ptr priv, uint32_t off, uint32_t pitch,
				    uint32_t x, uint32_t y, uint32_t w, uint32_t h,
				    uint32_t bpp, uint32_t flags)
{
	struct bcm7429_fb_cache_sync s;

	if (!w || !h)
		return;

	memset(&s, 0, sizeof(s));
	s.offset = off;
	s.pitch = pitch;
	s.x = x;
	s.y = y;
	s.width = w;
	s.height = h;
	s.bpp = bpp;
	s.flags = flags;
	(void)ioctl(priv->fb_fd, BCM7429_FB_CACHE_SYNC, &s);
}

static Bool bcm7429_pixmap_fmt(PixmapPtr pPix, uint32_t *fmt_out, uint32_t *bpp_out)
{
	switch (pPix->drawable.bitsPerPixel) {
	case 32:
		*bpp_out = 4U;
		*fmt_out = (pPix->drawable.depth == 32) ?
			   BCM7429_PIXFMT_ARGB8888 : BCM7429_PIXFMT_XRGB8888;
		return TRUE;
	case 16:
		if (pPix->drawable.depth == 16) {
			*bpp_out = 2U;
			*fmt_out = BCM7429_PIXFMT_RGB565;
			return TRUE;
		}
		return FALSE;
	case 8:
		if (pPix->drawable.depth == 8) {
			*bpp_out = 1U;
			*fmt_out = BCM7429_PIXFMT_A8;
			return TRUE;
		}
		return FALSE;
	default:
		return FALSE;
	}
}

static Bool bcm7429_pict_fmt(CARD32 pict_fmt, uint32_t *fmt_out, uint32_t *bpp_out)
{
	switch (pict_fmt) {
	case PICT_a8r8g8b8:
		*fmt_out = BCM7429_PIXFMT_ARGB8888;
		*bpp_out = 4U;
		return TRUE;
	case PICT_x8r8g8b8:
		*fmt_out = BCM7429_PIXFMT_XRGB8888;
		*bpp_out = 4U;
		return TRUE;
	case PICT_r5g6b5:
		*fmt_out = BCM7429_PIXFMT_RGB565;
		*bpp_out = 2U;
		return TRUE;
	case PICT_a8:
		*fmt_out = BCM7429_PIXFMT_A8;
		*bpp_out = 1U;
		return TRUE;
	default:
		return FALSE;
	}
}

static uint32_t bcm7429_fmt_bpp(uint32_t fmt)
{
	switch (fmt) {
	case BCM7429_PIXFMT_A8:
		return 1U;
	case BCM7429_PIXFMT_RGB565:
		return 2U;
	default:
		return 4U;
	}
}

/* ==================== EXA Acceleration Hooks ==================== */

static int bcm7429_exa_mark_sync(ScreenPtr pScreen)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);

	return (int)(++priv->sync_marker);
}

static void bcm7429_exa_wait_marker(ScreenPtr pScreen, int marker)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);

	(void)marker;
	bcm7429_flush_batch(priv);
}

static Bool bcm7429_exa_prepare_access(PixmapPtr pPix, int index)
{
	ScreenPtr pScreen = pPix->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	uint32_t off = (uint32_t)priv->fn_exaGetPixmapOffset(pPix);
	uint32_t pitch = (uint32_t)priv->fn_exaGetPixmapPitch(pPix);
	uint32_t size = pitch * (uint32_t)pPix->drawable.height;

	(void)index;

	bcm7429_flush_batch(priv);

	if (priv->gpu_dirty) {
		uint32_t pix_lo = off;
		uint32_t pix_hi = off + size;
		uint32_t ov_lo = (pix_lo > priv->gpu_dirty_lo) ? pix_lo : priv->gpu_dirty_lo;
		uint32_t ov_hi = (pix_hi < priv->gpu_dirty_hi) ? pix_hi : priv->gpu_dirty_hi;

		if (ov_lo < ov_hi)
			bcm7429_cache_sync_flat(priv, ov_lo, ov_hi - ov_lo,
						BCM7429_SYNC_INV);

		if (ov_lo <= priv->gpu_dirty_lo && ov_hi >= priv->gpu_dirty_hi)
			priv->gpu_dirty = FALSE;
	}

	return TRUE;
}

static void bcm7429_exa_finish_access(PixmapPtr pPix, int index)
{
	ScreenPtr pScreen = pPix->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);

	if (index == EXA_PREPARE_DEST || index == EXA_PREPARE_AUX_DEST) {
		uint32_t off = (uint32_t)priv->fn_exaGetPixmapOffset(pPix);
		uint32_t pitch = (uint32_t)priv->fn_exaGetPixmapPitch(pPix);
		uint32_t size = pitch * (uint32_t)pPix->drawable.height;

		bcm7429_cache_sync_flat(priv, off, size, BCM7429_SYNC_WBACK_INV);
	}
}

static Bool bcm7429_exa_upload_to_screen(PixmapPtr pDst, int x, int y,
					 int w, int h, char *src, int src_pitch)
{
	ScreenPtr pScreen = pDst->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	uint32_t off = (uint32_t)priv->fn_exaGetPixmapOffset(pDst);
	uint32_t dst_pitch = (uint32_t)priv->fn_exaGetPixmapPitch(pDst);
	uint32_t bpp = (uint32_t)(pDst->drawable.bitsPerPixel >> 3);
	uint8_t *dst_ptr;
	uint32_t row_bytes;
	int row;

	if (w <= 0 || h <= 0 || !bpp)
		return TRUE;
	if (off + (uint32_t)(y + h) * dst_pitch > priv->vram_size)
		return FALSE;

#ifdef DRI3
	/*
	 * Zero-copy hardware M2MC DMA-BUF -> VRAM blit for DRI3 3D frames.
	 * Avoids CPU memcpy() reads from _CACHE_UNCACHED CMA memory (~18 MB/s
	 * at 100% CPU) by letting M2MC DMA directly from the CMA physical addr.
	 */
	if ((priv->caps.caps & BCM7429_FB_CAP_DMABUF_BLIT) &&
	    priv->dri3_enabled && priv->dri3_pix_list && src_pitch > 0) {
		BCM7429Dri3PixPtr dp;
		uintptr_t src_addr = (uintptr_t)src;

		for (dp = priv->dri3_pix_list; dp != NULL; dp = dp->next) {
			if (!dp->is_dri3 || dp->fd < 0 || !dp->map)
				continue;
			if ((uint32_t)src_pitch != dp->stride)
				continue;
			if (src_addr < (uintptr_t)dp->map ||
			    src_addr >= (uintptr_t)dp->map + dp->map_size)
				continue;

			{
				size_t byte_off = (size_t)(src_addr - (uintptr_t)dp->map);
				uint32_t src_y = (uint32_t)(byte_off / dp->stride);
				uint32_t row_off = (uint32_t)(byte_off % dp->stride);
				uint32_t dst_fmt, dst_bpp;

				if ((row_off % bpp) == 0 &&
				    bcm7429_pixmap_fmt(pDst, &dst_fmt, &dst_bpp) &&
				    dst_bpp == bpp &&
				    (dst_fmt == BCM7429_PIXFMT_XRGB8888 ||
				     dst_fmt == BCM7429_PIXFMT_ARGB8888 ||
				     dst_fmt == BCM7429_PIXFMT_RGB565)) {
					struct bcm7429_fb_dmabuf_blit req;
					uint32_t rect_lo = off + (uint32_t)y * dst_pitch;
					uint32_t rect_len = (uint32_t)h * dst_pitch;

					bcm7429_flush_batch(priv);

					memset(&req, 0, sizeof(req));
					req.dmabuf_fd  = dp->fd;
					req.src_offset = 0;
					req.src_pitch  = dp->stride;
					req.src_fmt    = dst_fmt;
					req.src_x      = (uint16_t)(row_off / bpp);
					req.src_y      = (uint16_t)src_y;
					req.dst_offset = off;
					req.dst_pitch  = dst_pitch;
					req.dst_fmt    = dst_fmt;
					req.dst_x      = (uint16_t)x;
					req.dst_y      = (uint16_t)y;
					req.width      = (uint16_t)w;
					req.height     = (uint16_t)h;

					if (ioctl(priv->fb_fd, BCM7429_FB_DMABUF_BLIT, &req) == 0) {
						bcm7429_mark_gpu_dirty(priv, rect_lo, rect_len);
						return TRUE;
					}
				}
			}
			break;
		}
	}
#endif

	bcm7429_flush_batch(priv);

	if (priv->gpu_dirty) {
		uint32_t rect_lo = off + (uint32_t)y * dst_pitch;
		uint32_t rect_hi = off + (uint32_t)(y + h) * dst_pitch;
		if (rect_lo < priv->gpu_dirty_hi && priv->gpu_dirty_lo < rect_hi)
			bcm7429_cache_sync_rect(priv, off, dst_pitch,
						(uint32_t)x, (uint32_t)y,
						(uint32_t)w, (uint32_t)h,
						bpp, BCM7429_SYNC_INV);
	}

	row_bytes = (uint32_t)w * bpp;
	dst_ptr = priv->fbmem + off + (uint32_t)y * dst_pitch + (uint32_t)x * bpp;
	for (row = 0; row < h; row++) {
		memcpy(dst_ptr, src, row_bytes);
		dst_ptr += dst_pitch;
		src += src_pitch;
	}

	bcm7429_cache_sync_rect(priv, off, dst_pitch,
				(uint32_t)x, (uint32_t)y,
				(uint32_t)w, (uint32_t)h,
				bpp, BCM7429_SYNC_WBACK_INV);
	return TRUE;
}

static Bool bcm7429_exa_download_from_screen(PixmapPtr pSrc, int x, int y,
					     int w, int h, char *dst,
					     int dst_pitch)
{
	ScreenPtr pScreen = pSrc->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	uint32_t off = (uint32_t)priv->fn_exaGetPixmapOffset(pSrc);
	uint32_t src_pitch = (uint32_t)priv->fn_exaGetPixmapPitch(pSrc);
	uint32_t bpp = (uint32_t)(pSrc->drawable.bitsPerPixel >> 3);
	const uint8_t *src_ptr;
	uint32_t row_bytes;
	int row;

	if (w <= 0 || h <= 0 || !bpp)
		return TRUE;
	if (off + (uint32_t)(y + h) * src_pitch > priv->vram_size)
		return FALSE;

	bcm7429_flush_batch(priv);

	if (priv->gpu_dirty) {
		uint32_t rect_lo = off + (uint32_t)y * src_pitch;
		uint32_t rect_hi = off + (uint32_t)(y + h) * src_pitch;
		if (rect_lo < priv->gpu_dirty_hi && priv->gpu_dirty_lo < rect_hi)
			bcm7429_cache_sync_rect(priv, off, src_pitch,
						(uint32_t)x, (uint32_t)y,
						(uint32_t)w, (uint32_t)h,
						bpp, BCM7429_SYNC_INV);
	}

	row_bytes = (uint32_t)w * bpp;
	src_ptr = priv->fbmem + off + (uint32_t)y * src_pitch + (uint32_t)x * bpp;
	for (row = 0; row < h; row++) {
		memcpy(dst, src_ptr, row_bytes);
		src_ptr += src_pitch;
		dst += dst_pitch;
	}
	return TRUE;
}

static Bool bcm7429_exa_prepare_solid(PixmapPtr pPixmap, int alu, Pixel planemask,
				      Pixel fg)
{
	ScreenPtr pScreen = pPixmap->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	uint32_t fmt, bpp;
	uint8_t rop;

	if (!EXA_PM_IS_SOLID(&pPixmap->drawable, planemask))
		return FALSE;
	if (alu < 0 || alu >= 16)
		return FALSE;
	if (!bcm7429_pixmap_fmt(pPixmap, &fmt, &bpp))
		return FALSE;

	rop = bcm7429_alu_to_rop3[alu];
	if (rop == 0x00U) {
		fg = 0;
		rop = 0xccU;
	} else if (rop == 0xffU) {
		fg = 0xffffffffU;
		rop = 0xccU;
	}

	if (fmt == BCM7429_PIXFMT_A8) {
		priv->solid_color = ((uint32_t)(fg & 0xffU)) << 24;
	} else if (fmt == BCM7429_PIXFMT_RGB565) {
		uint32_t r = ((fg >> 11) & 0x1fU);
		uint32_t g = ((fg >> 5) & 0x3fU);
		uint32_t b = (fg & 0x1fU);
		priv->solid_color = 0xff000000U |
				    (((r << 3) | (r >> 2)) << 16) |
				    (((g << 2) | (g >> 4)) << 8) |
				    ((b << 3) | (b >> 2));
	} else if (fmt == BCM7429_PIXFMT_XRGB8888 && rop == 0xccU) {
		priv->solid_color = (uint32_t)fg | 0xff000000U;
	} else {
		priv->solid_color = (uint32_t)fg;
	}

	priv->solid_fmt = fmt;
	priv->solid_rop = rop;
	return TRUE;
}

static void bcm7429_exa_solid(PixmapPtr pPixmap, int x1, int y1, int x2, int y2)
{
	ScreenPtr pScreen = pPixmap->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	struct bcm7429_fb_blit_op op;
	int w = x2 - x1;
	int h = y2 - y1;

	if (w <= 0 || h <= 0)
		return;

	memset(&op, 0, sizeof(op));
	op.op = BCM7429_OP_SOLID_FILL;
	op.dst_offset = (uint32_t)priv->fn_exaGetPixmapOffset(pPixmap);
	op.dst_pitch = (uint32_t)priv->fn_exaGetPixmapPitch(pPixmap);
	op.dst_fmt = priv->solid_fmt;
	op.dst_x = (uint16_t)x1;
	op.dst_y = (uint16_t)y1;
	op.width = (uint16_t)w;
	op.height = (uint16_t)h;
	op.color = priv->solid_color;
	op.rop = priv->solid_rop;

	bcm7429_queue_op(priv, &op, bcm7429_fmt_bpp(priv->solid_fmt));
}

static void bcm7429_exa_done_solid(PixmapPtr pPixmap)
{
	(void)pPixmap;
}

static Bool bcm7429_exa_prepare_copy(PixmapPtr pSrcPixmap, PixmapPtr pDstPixmap,
				     int dx, int dy, int alu, Pixel planemask)
{
	ScreenPtr pScreen = pDstPixmap->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	uint32_t src_fmt, src_bpp, dst_fmt, dst_bpp;
	uint8_t rop;

	(void)dx;
	(void)dy;

	if (!EXA_PM_IS_SOLID(&pDstPixmap->drawable, planemask))
		return FALSE;
	if (alu < 0 || alu >= 16)
		return FALSE;
	if (!bcm7429_pixmap_fmt(pSrcPixmap, &src_fmt, &src_bpp))
		return FALSE;
	if (!bcm7429_pixmap_fmt(pDstPixmap, &dst_fmt, &dst_bpp))
		return FALSE;

	rop = bcm7429_alu_to_rop3[alu];
	if (rop == 0x00U || rop == 0xffU)
		return FALSE;

	priv->copy_src = pSrcPixmap;
	priv->copy_src_fmt = src_fmt;
	priv->copy_dst_fmt = dst_fmt;
	priv->copy_rop = rop;
	return TRUE;
}

static void bcm7429_exa_copy(PixmapPtr pDstPixmap, int srcX, int srcY,
			     int dstX, int dstY, int width, int height)
{
	ScreenPtr pScreen = pDstPixmap->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	struct bcm7429_fb_blit_op op;

	if (width <= 0 || height <= 0)
		return;

	memset(&op, 0, sizeof(op));
	op.op = BCM7429_OP_COPY;
	op.src_offset = (uint32_t)priv->fn_exaGetPixmapOffset(priv->copy_src);
	op.src_pitch = (uint32_t)priv->fn_exaGetPixmapPitch(priv->copy_src);
	op.src_fmt = priv->copy_src_fmt;
	op.src_x = (uint16_t)srcX;
	op.src_y = (uint16_t)srcY;
	op.dst_offset = (uint32_t)priv->fn_exaGetPixmapOffset(pDstPixmap);
	op.dst_pitch = (uint32_t)priv->fn_exaGetPixmapPitch(pDstPixmap);
	op.dst_fmt = priv->copy_dst_fmt;
	op.dst_x = (uint16_t)dstX;
	op.dst_y = (uint16_t)dstY;
	op.width = (uint16_t)width;
	op.height = (uint16_t)height;
	op.rop = priv->copy_rop;

	bcm7429_queue_op(priv, &op, bcm7429_fmt_bpp(priv->copy_dst_fmt));
}

static void bcm7429_exa_done_copy(PixmapPtr pDstPixmap)
{
	(void)pDstPixmap;
}

static Bool bcm7429_is_solid_pict(PicturePtr pPict)
{
	if (!pPict)
		return FALSE;
	if (!pPict->pDrawable)
		return pPict->pSourcePict &&
		       pPict->pSourcePict->type == SourcePictTypeSolidFill;
	return pPict->repeat && pPict->pDrawable->width == 1 &&
	       pPict->pDrawable->height == 1;
}

static Bool bcm7429_extract_solid_color(BCM7429Ptr priv, PicturePtr pPict,
					PixmapPtr pPix, uint32_t *color_out)
{
	if (!pPict->pDrawable) {
		if (!pPict->pSourcePict ||
		    pPict->pSourcePict->type != SourcePictTypeSolidFill)
			return FALSE;
		*color_out = pPict->pSourcePict->solidFill.color;
		return TRUE;
	}

	if (!pPix)
		return FALSE;

	bcm7429_flush_batch(priv);
	{
		uint32_t off = (uint32_t)priv->fn_exaGetPixmapOffset(pPix);
		uint32_t px;

		if (priv->gpu_dirty && off < priv->gpu_dirty_hi &&
		    priv->gpu_dirty_lo < off + 4U)
			bcm7429_cache_sync_flat(priv, off, 4U, BCM7429_SYNC_INV);

		switch (pPict->format) {
		case PICT_a8r8g8b8:
			px = *(const uint32_t *)(priv->fbmem + off);
			*color_out = px;
			return TRUE;
		case PICT_x8r8g8b8:
			px = *(const uint32_t *)(priv->fbmem + off);
			*color_out = px | 0xff000000U;
			return TRUE;
		default:
			return FALSE;
		}
	}
}

static Bool bcm7429_exa_check_composite(int op, PicturePtr pSrcPicture,
					PicturePtr pMaskPicture,
					PicturePtr pDstPicture)
{
	uint32_t src_fmt, src_bpp, dst_fmt, dst_bpp;

	if (op != PictOpSrc && op != PictOpOver && op != PictOpAdd)
		return FALSE;
	if (!pSrcPicture || !pDstPicture)
		return FALSE;
	if (pSrcPicture->transform || pSrcPicture->alphaMap ||
	    pDstPicture->alphaMap)
		return FALSE;
	if (!bcm7429_pict_fmt(pDstPicture->format, &dst_fmt, &dst_bpp))
		return FALSE;

	if (pMaskPicture) {
		if (pMaskPicture->transform || pMaskPicture->alphaMap ||
		    pMaskPicture->componentAlpha || pMaskPicture->repeat)
			return FALSE;
		if (!pMaskPicture->pDrawable || pMaskPicture->format != PICT_a8)
			return FALSE;
		if (op != PictOpOver || !bcm7429_is_solid_pict(pSrcPicture))
			return FALSE;
		if (dst_fmt == BCM7429_PIXFMT_A8)
			return FALSE;
		return TRUE;
	}

	if (bcm7429_is_solid_pict(pSrcPicture)) {
		if (op != PictOpSrc && op != PictOpOver)
			return FALSE;
		return TRUE;
	}

	if (!pSrcPicture->pDrawable || pSrcPicture->repeat)
		return FALSE;
	if (!bcm7429_pict_fmt(pSrcPicture->format, &src_fmt, &src_bpp))
		return FALSE;
	if (src_fmt == BCM7429_PIXFMT_A8 && dst_fmt != BCM7429_PIXFMT_A8)
		return FALSE;

	return TRUE;
}

static Bool bcm7429_exa_prepare_composite(int op, PicturePtr pSrcPicture,
					  PicturePtr pMaskPicture,
					  PicturePtr pDstPicture,
					  PixmapPtr pSrc, PixmapPtr pMask,
					  PixmapPtr pDst)
{
	ScreenPtr pScreen = pDst->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	uint32_t src_fmt = 0, src_bpp = 0, dst_fmt = 0, dst_bpp = 0;

	if (!bcm7429_pict_fmt(pDstPicture->format, &dst_fmt, &dst_bpp))
		return FALSE;

	priv->comp_src = NULL;
	priv->comp_mask = NULL;
	priv->comp_dst_fmt = dst_fmt;
	priv->comp_color = 0;

	if (pMaskPicture) {
		uint32_t color;

		if (!pMask || op != PictOpOver)
			return FALSE;
		if (!bcm7429_extract_solid_color(priv, pSrcPicture, pSrc, &color))
			return FALSE;
		if ((color >> 24) != 0xffU)
			return FALSE;

		priv->comp_mask = pMask;
		priv->comp_src_fmt = BCM7429_PIXFMT_A8;
		priv->comp_color = color;
		priv->comp_op_type = BCM7429_OP_COMPOSITE;
		priv->comp_blend = BCM7429_BLEND_SOLID_MASK_A8;
		return TRUE;
	}

	if (bcm7429_is_solid_pict(pSrcPicture)) {
		uint32_t color;

		if (!bcm7429_extract_solid_color(priv, pSrcPicture, pSrc, &color))
			return FALSE;

		priv->comp_color = color;
		if (op == PictOpSrc || (op == PictOpOver && (color >> 24) == 0xffU)) {
			priv->comp_op_type = BCM7429_OP_SOLID_FILL;
			priv->comp_blend = BCM7429_BLEND_SRC;
		} else if (op == PictOpOver) {
			priv->comp_op_type = BCM7429_OP_COMPOSITE;
			priv->comp_blend = BCM7429_BLEND_SOLID_OVER;
		} else {
			return FALSE;
		}
		return TRUE;
	}

	if (!pSrc || !bcm7429_pict_fmt(pSrcPicture->format, &src_fmt, &src_bpp))
		return FALSE;

	priv->comp_src = pSrc;
	priv->comp_src_fmt = src_fmt;

	if (op == PictOpSrc ||
	    (op == PictOpOver && (src_fmt == BCM7429_PIXFMT_XRGB8888 ||
				  src_fmt == BCM7429_PIXFMT_RGB565))) {
		priv->comp_op_type = BCM7429_OP_COPY;
		priv->comp_blend = BCM7429_BLEND_SRC;
	} else if (op == PictOpOver) {
		priv->comp_op_type = BCM7429_OP_COMPOSITE;
		priv->comp_blend = BCM7429_BLEND_OVER;
	} else if (op == PictOpAdd) {
		priv->comp_op_type = BCM7429_OP_COMPOSITE;
		priv->comp_blend = BCM7429_BLEND_ADD;
	} else {
		return FALSE;
	}
	return TRUE;
}

static void bcm7429_exa_composite(PixmapPtr pDst, int srcX, int srcY,
				  int maskX, int maskY, int dstX, int dstY,
				  int width, int height)
{
	ScreenPtr pScreen = pDst->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	struct bcm7429_fb_blit_op op;

	if (width <= 0 || height <= 0)
		return;

	memset(&op, 0, sizeof(op));
	op.op = priv->comp_op_type;
	op.blend_op = priv->comp_blend;
	op.dst_offset = (uint32_t)priv->fn_exaGetPixmapOffset(pDst);
	op.dst_pitch = (uint32_t)priv->fn_exaGetPixmapPitch(pDst);
	op.dst_fmt = priv->comp_dst_fmt;
	op.dst_x = (uint16_t)dstX;
	op.dst_y = (uint16_t)dstY;
	op.width = (uint16_t)width;
	op.height = (uint16_t)height;
	op.color = priv->comp_color;
	op.rop = 0xccU;

	if (priv->comp_mask) {
		op.src_offset = (uint32_t)priv->fn_exaGetPixmapOffset(priv->comp_mask);
		op.src_pitch = (uint32_t)priv->fn_exaGetPixmapPitch(priv->comp_mask);
		op.src_fmt = BCM7429_PIXFMT_A8;
		op.src_x = (uint16_t)maskX;
		op.src_y = (uint16_t)maskY;
	} else if (priv->comp_src) {
		op.src_offset = (uint32_t)priv->fn_exaGetPixmapOffset(priv->comp_src);
		op.src_pitch = (uint32_t)priv->fn_exaGetPixmapPitch(priv->comp_src);
		op.src_fmt = priv->comp_src_fmt;
		op.src_x = (uint16_t)srcX;
		op.src_y = (uint16_t)srcY;
	}

	bcm7429_queue_op(priv, &op, bcm7429_fmt_bpp(priv->comp_dst_fmt));
}

static void bcm7429_exa_done_composite(PixmapPtr pDst)
{
	(void)pDst;
}

/* ==================== XVideo (Xv) Acceleration ==================== */

static XF86VideoEncodingRec bcm7429_xv_encodings[] = {
	{ 0, "XV_IMAGE", BCM7429_XV_MAX_WIDTH, BCM7429_XV_MAX_HEIGHT, { 1, 1 } },
};

static XF86VideoFormatRec bcm7429_xv_formats[] = {
	{ 24, TrueColor },
	{ 32, TrueColor },
};

static char bcm7429_xv_attr_bt709[] = "XV_ITURBT_709";

static XF86AttributeRec bcm7429_xv_attrs[] = {
	{ XvGettable | XvSettable, -1, 1, bcm7429_xv_attr_bt709 },
};

static XF86ImageRec bcm7429_xv_images[] = {
	XVIMAGE_NV12,
	XVIMAGE_I420,
	XVIMAGE_YV12,
	XVIMAGE_YUY2,
	XVIMAGE_UYVY,
};

static void bcm7429_interleave_uv_row(uint8_t *dst, const uint8_t *u,
				      const uint8_t *v, uint32_t pairs)
{
	uint32_t *dst32 = (uint32_t *)dst;
	uint32_t i = 0;

	if ((((uintptr_t)u | (uintptr_t)v) & 3U) == 0U) {
		const uint32_t *u32 = (const uint32_t *)u;
		const uint32_t *v32 = (const uint32_t *)v;
		uint32_t nwords = pairs >> 2;
		uint32_t w;

		for (w = 0; w < nwords; w++) {
			uint32_t uw = u32[w];
			uint32_t vw = v32[w];

			dst32[0] = (uw & 0x000000ffU) |
				   ((vw & 0x000000ffU) << 8) |
				   ((uw & 0x0000ff00U) << 8) |
				   ((vw & 0x0000ff00U) << 16);
			dst32[1] = ((uw >> 16) & 0x000000ffU) |
				   ((vw >> 8) & 0x0000ff00U) |
				   ((uw >> 8) & 0x00ff0000U) |
				   (vw & 0xff000000U);
			dst32 += 2;
		}
		i = nwords << 2;
	} else {
		for (; i + 4U <= pairs; i += 4U) {
			uint32_t u0 = u[i + 0U], u1 = u[i + 1U];
			uint32_t u2 = u[i + 2U], u3 = u[i + 3U];
			uint32_t v0 = v[i + 0U], v1 = v[i + 1U];
			uint32_t v2 = v[i + 2U], v3 = v[i + 3U];

			dst32[0] = u0 | (v0 << 8) | (u1 << 16) | (v1 << 24);
			dst32[1] = u2 | (v2 << 8) | (u3 << 16) | (v3 << 24);
			dst32 += 2;
		}
	}

	dst = (uint8_t *)dst32;
	for (; i < pairs; i++) {
		*dst++ = u[i];
		*dst++ = v[i];
	}
}

static void bcm7429_xv_stop_video(ScrnInfoPtr pScrn, void *data, Bool cleanup)
{
	(void)pScrn;
	(void)data;
	(void)cleanup;
}

static int bcm7429_xv_set_port_attribute(ScrnInfoPtr pScrn, Atom attribute,
					 INT32 value, void *data)
{
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	BCM7429XvPortPtr port = (BCM7429XvPortPtr)data;

	if (attribute == priv->xv_atom_bt709) {
		if (value < -1 || value > 1)
			return BadValue;
		port->bt709 = (int)value;
		return Success;
	}
	return BadMatch;
}

static int bcm7429_xv_get_port_attribute(ScrnInfoPtr pScrn, Atom attribute,
					 INT32 *value, void *data)
{
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	BCM7429XvPortPtr port = (BCM7429XvPortPtr)data;

	if (attribute == priv->xv_atom_bt709) {
		*value = (INT32)port->bt709;
		return Success;
	}
	return BadMatch;
}

static void bcm7429_xv_query_best_size(ScrnInfoPtr pScrn, Bool motion,
				       short vid_w, short vid_h,
				       short drw_w, short drw_h,
				       unsigned int *p_w, unsigned int *p_h,
				       void *data)
{
	(void)pScrn;
	(void)motion;
	(void)vid_w;
	(void)vid_h;
	(void)data;

	*p_w = (drw_w > 0) ? (unsigned int)drw_w : 0U;
	*p_h = (drw_h > 0) ? (unsigned int)drw_h : 0U;
}

static int bcm7429_xv_query_image_attributes(ScrnInfoPtr pScrn, int id,
					     unsigned short *w,
					     unsigned short *h,
					     int *pitches, int *offsets)
{
	int width, height, p0, p1, off1, off2, size;

	(void)pScrn;

	width = *w;
	height = *h;
	if (width > BCM7429_XV_MAX_WIDTH)
		width = BCM7429_XV_MAX_WIDTH;
	if (height > BCM7429_XV_MAX_HEIGHT)
		height = BCM7429_XV_MAX_HEIGHT;

	switch (id) {
	case FOURCC_NV12:
		width = (width + 1) & ~1;
		height = (height + 1) & ~1;
		p0 = (width + 3) & ~3;
		p1 = p0;
		off1 = p0 * height;
		size = off1 + p1 * (height >> 1);
		if (offsets) {
			offsets[0] = 0;
			offsets[1] = off1;
		}
		if (pitches) {
			pitches[0] = p0;
			pitches[1] = p1;
		}
		break;
	case FOURCC_I420:
	case FOURCC_YV12:
		width = (width + 1) & ~1;
		height = (height + 1) & ~1;
		p0 = (width + 3) & ~3;
		p1 = ((width >> 1) + 3) & ~3;
		off1 = p0 * height;
		off2 = off1 + p1 * (height >> 1);
		size = off2 + p1 * (height >> 1);
		if (offsets) {
			offsets[0] = 0;
			offsets[1] = off1;
			offsets[2] = off2;
		}
		if (pitches) {
			pitches[0] = p0;
			pitches[1] = p1;
			pitches[2] = p1;
		}
		break;
	case FOURCC_YUY2:
	case FOURCC_UYVY:
		width = (width + 1) & ~1;
		p0 = width * 2;
		size = p0 * height;
		if (offsets)
			offsets[0] = 0;
		if (pitches)
			pitches[0] = p0;
		break;
	default:
		return 0;
	}

	*w = (unsigned short)width;
	*h = (unsigned short)height;
	return size;
}

static int bcm7429_xv_put_image(ScrnInfoPtr pScrn,
				short src_x, short src_y,
				short drw_x, short drw_y,
				short src_w, short src_h,
				short drw_w, short drw_h,
				int id, unsigned char *buf,
				short width, short height,
				Bool sync, RegionPtr clipBoxes,
				void *data, DrawablePtr pDraw)
{
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	BCM7429XvPortPtr port = (BCM7429XvPortPtr)data;
	ScreenPtr pScreen;
	PixmapPtr pPix;
	uint32_t dst_off, dst_pitch;
	uint32_t hw_src_fmt, hw_csc;
	uint32_t w_al, h_al, dst_y_pitch, dst_uv_pitch = 0;
	uint32_t uv_off_rel = 0, total_bytes;
	uint8_t *dst_y_ptr;
	Bool is_nv;
	int pix_dx = 0, pix_dy = 0;
	int nbox, i;
	BoxPtr pbox;
	Bool blitted = FALSE;
	int64_t max_src_h;

	(void)sync;

	if (!priv->exa || !priv->xv_buf_size || !buf || !pDraw || !clipBoxes)
		return BadAlloc;

	switch (id) {
	case FOURCC_NV12:
	case FOURCC_I420:
	case FOURCC_YV12:
		is_nv = TRUE;
		hw_src_fmt = BCM7429_PIXFMT_NV12;
		break;
	case FOURCC_YUY2:
		is_nv = FALSE;
		hw_src_fmt = BCM7429_PIXFMT_YUYV;
		break;
	case FOURCC_UYVY:
		is_nv = FALSE;
		hw_src_fmt = BCM7429_PIXFMT_UYVY;
		break;
	default:
		return BadMatch;
	}

	if (width < 2 || height < 2 ||
	    width > BCM7429_XV_MAX_WIDTH || height > BCM7429_XV_MAX_HEIGHT)
		return BadValue;
	if (src_w <= 0 || src_h <= 0 || drw_w <= 0 || drw_h <= 0)
		return Success;
	if (RegionNil(clipBoxes))
		return Success;

	pScreen = pDraw->pScreen;
	if (pDraw->type == DRAWABLE_WINDOW)
		pPix = pScreen->GetWindowPixmap((WindowPtr)pDraw);
	else
		pPix = (PixmapPtr)pDraw;
	if (!pPix)
		return BadAlloc;
	if (pPix->drawable.bitsPerPixel != 32)
		return BadMatch;

	if (priv->fn_exaDrawableIsOffscreen &&
	    !priv->fn_exaDrawableIsOffscreen(&pPix->drawable)) {
		if (priv->fn_exaMoveInPixmap)
			priv->fn_exaMoveInPixmap(pPix);
		if (!priv->fn_exaDrawableIsOffscreen(&pPix->drawable))
			return BadAlloc;
	}

	dst_off = (uint32_t)priv->fn_exaGetPixmapOffset(pPix);
	dst_pitch = (uint32_t)priv->fn_exaGetPixmapPitch(pPix);
	if (dst_pitch < (uint32_t)pPix->drawable.width * 4U ||
	    dst_off >= priv->exa->memorySize ||
	    (uint64_t)dst_off + (uint64_t)pPix->drawable.height * dst_pitch >
	    priv->exa->memorySize)
		return BadAlloc;

#ifdef COMPOSITE
	pix_dx = -pPix->screen_x;
	pix_dy = -pPix->screen_y;
#endif

	/* Flush pending EXA M2MC batch before writing video into destination */
	bcm7429_flush_batch(priv);

	w_al = ((uint32_t)width + 1U) & ~1U;
	h_al = ((uint32_t)height + 1U) & ~1U;
	dst_y_ptr = priv->fbmem + priv->xv_buf_off;

	if (is_nv) {
		uint32_t src_y_pitch = (w_al + 3U) & ~3U;
		uint32_t y_plane_bytes, uv_plane_bytes;
		uint32_t y_rows = (uint32_t)height;
		uint32_t uv_rows = (uint32_t)height >> 1;
		uint32_t row;

		dst_y_pitch = (w_al + 127U) & ~127U;
		dst_uv_pitch = dst_y_pitch;
		y_plane_bytes = dst_y_pitch * h_al;
		uv_off_rel = (y_plane_bytes + 127U) & ~127U;
		uv_plane_bytes = dst_uv_pitch * (h_al >> 1);
		total_bytes = uv_off_rel + uv_plane_bytes;
		if (total_bytes > priv->xv_buf_size)
			return BadAlloc;

		if (id == FOURCC_NV12) {
			const uint8_t *src_y = buf;
			const uint8_t *src_uv = buf + src_y_pitch * h_al;
			uint8_t *dst_uv_ptr = dst_y_ptr + uv_off_rel;

			if (src_y_pitch == dst_y_pitch &&
			    uv_off_rel == y_plane_bytes &&
			    y_rows == h_al) {
				memcpy(dst_y_ptr, src_y, total_bytes);
			} else {
				uint8_t *dy = dst_y_ptr;
				uint8_t *duv = dst_uv_ptr;

				for (row = 0; row < y_rows; row++) {
					memcpy(dy, src_y, w_al);
					dy += dst_y_pitch;
					src_y += src_y_pitch;
				}
				for (row = 0; row < uv_rows; row++) {
					memcpy(duv, src_uv, w_al);
					duv += dst_uv_pitch;
					src_uv += src_y_pitch;
				}
			}
		} else {
			uint32_t src_uv_pitch = ((w_al >> 1) + 3U) & ~3U;
			uint32_t uv_plane_src = src_uv_pitch * (h_al >> 1);
			const uint8_t *src_y = buf;
			const uint8_t *src_p1 = buf + src_y_pitch * h_al;
			const uint8_t *src_p2 = src_p1 + uv_plane_src;
			const uint8_t *src_u = (id == FOURCC_I420) ? src_p1 : src_p2;
			const uint8_t *src_v = (id == FOURCC_I420) ? src_p2 : src_p1;
			uint8_t *dy = dst_y_ptr;
			uint8_t *duv = dst_y_ptr + uv_off_rel;
			uint32_t uv_pairs = w_al >> 1;

			if (src_y_pitch == dst_y_pitch && y_rows == h_al) {
				memcpy(dy, src_y, y_plane_bytes);
			} else {
				for (row = 0; row < y_rows; row++) {
					memcpy(dy, src_y, w_al);
					dy += dst_y_pitch;
					src_y += src_y_pitch;
				}
			}
			for (row = 0; row < uv_rows; row++) {
				bcm7429_interleave_uv_row(duv, src_u, src_v,
							  uv_pairs);
				duv += dst_uv_pitch;
				src_u += src_uv_pitch;
				src_v += src_uv_pitch;
			}
		}
		max_src_h = (int64_t)(height & ~1);
	} else {
		uint32_t src_y_pitch = w_al * 2U;
		uint32_t row_bytes = w_al * 2U;
		uint32_t row;

		dst_y_pitch = (row_bytes + 127U) & ~127U;
		total_bytes = dst_y_pitch * (uint32_t)height;
		if (total_bytes > priv->xv_buf_size)
			return BadAlloc;

		if (src_y_pitch == dst_y_pitch) {
			memcpy(dst_y_ptr, buf, total_bytes);
		} else {
			const uint8_t *sy = buf;
			uint8_t *dy = dst_y_ptr;

			for (row = 0; row < (uint32_t)height; row++) {
				memcpy(dy, sy, row_bytes);
				dy += dst_y_pitch;
				sy += src_y_pitch;
			}
		}
		max_src_h = (int64_t)height;
	}

	/* Writeback staging buffer from CPU L1+L2 to DRAM for M2MC DMA */
	bcm7429_cache_sync_flat(priv, priv->xv_buf_off, total_bytes,
				BCM7429_SYNC_WBACK);

	if (port->bt709 == 1)
		hw_csc = BCM7429_CSC_BT709;
	else if (port->bt709 == 0)
		hw_csc = BCM7429_CSC_BT601;
	else
		hw_csc = BCM7429_CSC_AUTO;

	nbox = RegionNumRects(clipBoxes);
	pbox = RegionRects(clipBoxes);

	for (i = 0; i < nbox; i++) {
		int cx1 = (pbox[i].x1 > drw_x) ? pbox[i].x1 : drw_x;
		int cy1 = (pbox[i].y1 > drw_y) ? pbox[i].y1 : drw_y;
		int cx2 = (pbox[i].x2 < drw_x + drw_w) ? pbox[i].x2 : (drw_x + drw_w);
		int cy2 = (pbox[i].y2 < drw_y + drw_h) ? pbox[i].y2 : (drw_y + drw_h);
		int px1, py1, px2, py2, cw, ch;
		int64_t sub_sx1, sub_sy1, sub_sx2, sub_sy2, sub_sw, sub_sh;
		int64_t max_src_w = (int64_t)(width & ~1);
		struct bcm7429_fb_yuv_blit yuv;

		if (cx2 <= cx1 || cy2 <= cy1)
			continue;

		px1 = cx1 + pix_dx;
		py1 = cy1 + pix_dy;
		px2 = cx2 + pix_dx;
		py2 = cy2 + pix_dy;

		if (px1 < 0) {
			cx1 -= px1;
			px1 = 0;
		}
		if (py1 < 0) {
			cy1 -= py1;
			py1 = 0;
		}
		if (px2 > pPix->drawable.width) {
			cx2 -= (px2 - pPix->drawable.width);
			px2 = pPix->drawable.width;
		}
		if (py2 > pPix->drawable.height) {
			cy2 -= (py2 - pPix->drawable.height);
			py2 = pPix->drawable.height;
		}

		cw = px2 - px1;
		ch = py2 - py1;
		if (cw < 2 || ch < 2)
			continue;

		sub_sx1 = (int64_t)src_x +
			  ((int64_t)(cx1 - drw_x) * (int64_t)src_w) / (int64_t)drw_w;
		sub_sy1 = (int64_t)src_y +
			  ((int64_t)(cy1 - drw_y) * (int64_t)src_h) / (int64_t)drw_h;
		sub_sx2 = (int64_t)src_x +
			  ((int64_t)(cx2 - drw_x) * (int64_t)src_w + (drw_w - 1)) /
			  (int64_t)drw_w;
		sub_sy2 = (int64_t)src_y +
			  ((int64_t)(cy2 - drw_y) * (int64_t)src_h + (drw_h - 1)) /
			  (int64_t)drw_h;

		if (sub_sx1 < 0)
			sub_sx1 = 0;
		if (sub_sy1 < 0)
			sub_sy1 = 0;
		if (sub_sx2 > max_src_w)
			sub_sx2 = max_src_w;
		if (sub_sy2 > max_src_h)
			sub_sy2 = max_src_h;

		sub_sx1 &= ~1LL;
		sub_sw = (sub_sx2 - sub_sx1 + 1) & ~1LL;
		if (sub_sx1 + sub_sw > max_src_w)
			sub_sw = (max_src_w - sub_sx1) & ~1LL;
		if (sub_sw < 2) {
			if (max_src_w < 2)
				continue;
			sub_sx1 = (max_src_w - 2) & ~1LL;
			sub_sw = 2;
		}

		if (is_nv) {
			sub_sy1 &= ~1LL;
			sub_sh = (sub_sy2 - sub_sy1 + 1) & ~1LL;
			if (sub_sy1 + sub_sh > max_src_h)
				sub_sh = (max_src_h - sub_sy1) & ~1LL;
			if (sub_sh < 2) {
				if (max_src_h < 2)
					continue;
				sub_sy1 = (max_src_h - 2) & ~1LL;
				sub_sh = 2;
			}
		} else {
			sub_sh = sub_sy2 - sub_sy1;
			if (sub_sy1 + sub_sh > max_src_h)
				sub_sh = max_src_h - sub_sy1;
			if (sub_sh < 2) {
				if (max_src_h < 2)
					continue;
				sub_sy1 = max_src_h - 2;
				sub_sh = 2;
			}
		}

		memset(&yuv, 0, sizeof(yuv));
		yuv.src_fmt = hw_src_fmt;
		yuv.csc = hw_csc;
		yuv.y_offset = priv->xv_buf_off;
		yuv.y_pitch = dst_y_pitch;
		yuv.uv_offset = is_nv ? (priv->xv_buf_off + uv_off_rel) : 0U;
		yuv.uv_pitch = is_nv ? dst_uv_pitch : 0U;
		yuv.src_x = (uint16_t)sub_sx1;
		yuv.src_y = (uint16_t)sub_sy1;
		yuv.src_w = (uint16_t)sub_sw;
		yuv.src_h = (uint16_t)sub_sh;
		yuv.dst_offset = dst_off;
		yuv.dst_pitch = dst_pitch;
		yuv.dst_fmt = BCM7429_PIXFMT_XRGB8888;
		yuv.dst_x = (uint16_t)px1;
		yuv.dst_y = (uint16_t)py1;
		yuv.dst_w = (uint16_t)cw;
		yuv.dst_h = (uint16_t)ch;
		yuv.flags = 0U;

		if (ioctl(priv->fb_fd, BCM7429_FB_YUV_BLIT, &yuv) < 0) {
			static int xv_err_logged;
			if (xv_err_logged < 5) {
				xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
					   "BCM7429_FB_YUV_BLIT failed (fmt=%u %ux%u -> %u,%u %ux%u): %s\n",
					   yuv.src_fmt, yuv.src_w, yuv.src_h,
					   yuv.dst_x, yuv.dst_y,
					   yuv.dst_w, yuv.dst_h,
					   strerror(errno));
				xv_err_logged++;
			}
		} else {
			uint32_t dirty_lo = dst_off + (uint32_t)py1 * dst_pitch;
			uint32_t dirty_hi = dst_off +
					    (uint32_t)(py1 + ch - 1) * dst_pitch +
					    (uint32_t)(px1 + cw) * 4U;
			bcm7429_mark_gpu_dirty(priv, dirty_lo,
					       dirty_hi - dirty_lo);
			blitted = TRUE;
		}
	}

	if (blitted)
		DamageDamageRegion(pDraw, clipBoxes);

	return Success;
}

static Bool bcm7429_init_xv(ScreenPtr pScreen, ScrnInfoPtr pScrn, BCM7429Ptr priv)
{
	XF86VideoAdaptorPtr adapt;
	int i;

	if (!priv->exa || !priv->xv_buf_size ||
	    !(priv->caps.caps & BCM7429_FB_CAP_YUV_BLIT))
		return FALSE;

	adapt = xf86XVAllocateVideoAdaptorRec(pScrn);
	if (!adapt)
		return FALSE;

	priv->xv_atom_bt709 = MakeAtom(bcm7429_xv_attr_bt709,
				       strlen(bcm7429_xv_attr_bt709), TRUE);

	for (i = 0; i < BCM7429_XV_NUM_PORTS; i++) {
		priv->xv_ports[i].bt709 = -1; /* auto BT.601/BT.709 */
		priv->xv_port_privates[i].ptr = &priv->xv_ports[i];
	}

	adapt->type = XvWindowMask | XvInputMask | XvImageMask;
	adapt->flags = 0;
	adapt->name = "BCM7429 M2MC Video";
	adapt->nEncodings = ARRAY_SIZE(bcm7429_xv_encodings);
	adapt->pEncodings = bcm7429_xv_encodings;
	adapt->nFormats = ARRAY_SIZE(bcm7429_xv_formats);
	adapt->pFormats = bcm7429_xv_formats;
	adapt->nPorts = BCM7429_XV_NUM_PORTS;
	adapt->pPortPrivates = priv->xv_port_privates;
	adapt->nAttributes = ARRAY_SIZE(bcm7429_xv_attrs);
	adapt->pAttributes = bcm7429_xv_attrs;
	adapt->nImages = ARRAY_SIZE(bcm7429_xv_images);
	adapt->pImages = bcm7429_xv_images;

	adapt->PutVideo = NULL;
	adapt->PutStill = NULL;
	adapt->GetVideo = NULL;
	adapt->GetStill = NULL;
	adapt->StopVideo = bcm7429_xv_stop_video;
	adapt->SetPortAttribute = bcm7429_xv_set_port_attribute;
	adapt->GetPortAttribute = bcm7429_xv_get_port_attribute;
	adapt->QueryBestSize = bcm7429_xv_query_best_size;
	adapt->PutImage = bcm7429_xv_put_image;
	adapt->ReputImage = NULL;
	adapt->QueryImageAttributes = bcm7429_xv_query_image_attributes;

	if (!xf86XVScreenInit(pScreen, &adapt, 1)) {
		xf86XVFreeVideoAdaptorRec(adapt);
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "xf86XVScreenInit() failed; XVideo disabled\n");
		return FALSE;
	}

	xf86XVFreeVideoAdaptorRec(adapt);
	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "BCM7429 M2MC XVideo (Xv) enabled (ports=%d, max=%dx%d, staging=%.2f MB @ 0x%x, formats=NV12/I420/YV12/YUY2/UYVY)\n",
		   BCM7429_XV_NUM_PORTS, BCM7429_XV_MAX_WIDTH,
		   BCM7429_XV_MAX_HEIGHT,
		   (double)priv->xv_buf_size / (1024.0 * 1024.0),
		   priv->xv_buf_off);
	return TRUE;
}

/* ==================== RandR 1.2 Live Modesetting ==================== */

static Bool bcm7429_mode_supported(int width, int height)
{
	return (width == 1920 && height == 1080) ||
	       (width == 1280 && height == 720);
}

static DisplayModePtr bcm7429_make_mode(int w, int h, int clock,
					int hs, int he, int ht,
					int vs, int ve, int vt,
					Bool preferred)
{
	DisplayModePtr m = calloc(1, sizeof(DisplayModeRec));

	if (!m)
		return NULL;

	m->Clock = clock;
	m->HDisplay = w;
	m->HSyncStart = hs;
	m->HSyncEnd = he;
	m->HTotal = ht;
	m->VDisplay = h;
	m->VSyncStart = vs;
	m->VSyncEnd = ve;
	m->VTotal = vt;
	m->Flags = V_PHSYNC | V_PVSYNC;
	m->VRefresh = 60.0f;
	m->status = MODE_OK;
	m->type = M_T_DRIVER | (preferred ? M_T_PREFERRED : 0);
	xf86SetModeDefaultName(m);
	return m;
}

static Bool bcm7429_apply_fb_mode(ScrnInfoPtr pScrn, int width, int height)
{
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	ScreenPtr pScreen = xf86ScrnToScreen(pScrn);
	struct fb_var_screeninfo var;
	int bpp_bytes = pScrn->bitsPerPixel >> 3;
	uint32_t new_front_bytes;

	if (!bcm7429_mode_supported(width, height)) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "Unsupported HDMI mode %dx%d (supported: 1920x1080, 1280x720)\n",
			   width, height);
		return FALSE;
	}

	if (priv->exa)
		bcm7429_flush_batch(priv);

	if ((int)priv->var.xres != width || (int)priv->var.yres != height) {
		if (priv->fbmem) {
			uint32_t old_bytes = (uint32_t)priv->line_length * priv->var.yres;
			if (old_bytes > priv->vram_size)
				old_bytes = priv->vram_size;
			memset(priv->fbmem, 0, old_bytes);
			bcm7429_cache_sync_flat(priv, 0, old_bytes,
						BCM7429_SYNC_WBACK_INV);
		}

		var = priv->var;
		var.xres = (uint32_t)width;
		var.yres = (uint32_t)height;
		var.xres_virtual = (uint32_t)width;
		var.xoffset = 0;
		var.yoffset = 0;
		var.bits_per_pixel = 32;
		var.nonstd = 0;
		var.activate = FB_ACTIVATE_NOW;

		if (ioctl(priv->fb_fd, FBIOPUT_VSCREENINFO, &var) < 0) {
			xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
				   "FBIOPUT_VSCREENINFO(%dx%d) failed: %s\n",
				   width, height, strerror(errno));
			return FALSE;
		}

		if (ioctl(priv->fb_fd, FBIOGET_FSCREENINFO, &priv->fix) < 0 ||
		    ioctl(priv->fb_fd, FBIOGET_VSCREENINFO, &priv->var) < 0) {
			xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
				   "FBIOGET_*SCREENINFO after modeset failed: %s\n",
				   strerror(errno));
			return FALSE;
		}

		priv->line_length = (int)priv->fix.line_length;
		if (!priv->line_length)
			priv->line_length = width * bpp_bytes;

		new_front_bytes = (uint32_t)priv->line_length * (uint32_t)height;
		if (priv->fbmem && new_front_bytes <= priv->vram_size) {
			memset(priv->fbmem, 0, new_front_bytes);
			bcm7429_cache_sync_flat(priv, 0, new_front_bytes,
						BCM7429_SYNC_WBACK_INV);
		}
		priv->gpu_dirty = FALSE;

		xf86DrvMsg(pScrn->scrnIndex, X_INFO,
			   "Switched HDMI mode to %ux%u@60Hz (pitch=%d)\n",
			   priv->var.xres, priv->var.yres, priv->line_length);
	}

	pScrn->displayWidth = priv->line_length / bpp_bytes;

	if (priv->screen_resources_created && pScreen && pScreen->GetScreenPixmap) {
		PixmapPtr root = pScreen->GetScreenPixmap(pScreen);
		if (root) {
			pScreen->ModifyPixmapHeader(root, width, height, -1, -1,
						    priv->line_length,
						    priv->fbmem);
		}
	}

	return TRUE;
}

static void bcm7429_crtc_dpms(xf86CrtcPtr crtc, int mode)
{
	(void)crtc;
	(void)mode;
}

static Bool bcm7429_crtc_set_mode_major(xf86CrtcPtr crtc, DisplayModePtr mode,
					Rotation rotation, int x, int y)
{
	ScrnInfoPtr pScrn = crtc->scrn;

	if (rotation != RR_Rotate_0 || x != 0 || y != 0)
		return FALSE;
	if (!bcm7429_apply_fb_mode(pScrn, mode->HDisplay, mode->VDisplay))
		return FALSE;

	crtc->mode = *mode;
	crtc->x = x;
	crtc->y = y;
	crtc->rotation = rotation;
	crtc->enabled = TRUE;
	return TRUE;
}

static void bcm7429_crtc_gamma_set(xf86CrtcPtr crtc, CARD16 *red,
				   CARD16 *green, CARD16 *blue, int size)
{
	(void)crtc;
	(void)red;
	(void)green;
	(void)blue;
	(void)size;
}

static void bcm7429_crtc_destroy(xf86CrtcPtr crtc)
{
	(void)crtc;
}

static const xf86CrtcFuncsRec bcm7429_crtc_funcs = {
	.dpms           = bcm7429_crtc_dpms,
	.set_mode_major = bcm7429_crtc_set_mode_major,
	.gamma_set      = bcm7429_crtc_gamma_set,
	.destroy        = bcm7429_crtc_destroy,
};

static void bcm7429_output_dpms(xf86OutputPtr output, int mode)
{
	(void)output;
	(void)mode;
}

static int bcm7429_output_mode_valid(xf86OutputPtr output, DisplayModePtr mode)
{
	(void)output;
	return bcm7429_mode_supported(mode->HDisplay, mode->VDisplay) ?
	       MODE_OK : MODE_BAD;
}

static xf86OutputStatus bcm7429_output_detect(xf86OutputPtr output)
{
	(void)output;
	return XF86OutputStatusConnected;
}

static DisplayModePtr bcm7429_output_get_modes(xf86OutputPtr output)
{
	ScrnInfoPtr pScrn = output->scrn;
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	Bool cur_720p = (priv->var.xres <= 1280U && priv->var.yres <= 720U);
	DisplayModePtr modes = NULL;
	DisplayModePtr m1080, m720;

	/* Keep physical size unset so DPI stays predictable across 1080p/720p */
	output->mm_width = 0;
	output->mm_height = 0;

	m1080 = bcm7429_make_mode(1920, 1080, 148500,
				  2008, 2052, 2200,
				  1084, 1089, 1125,
				  !cur_720p);
	m720 = bcm7429_make_mode(1280, 720, 74250,
				 1390, 1430, 1650,
				 725, 730, 750,
				 cur_720p);

	if (cur_720p) {
		if (m720)
			modes = xf86ModesAdd(modes, m720);
		if (m1080)
			modes = xf86ModesAdd(modes, m1080);
	} else {
		if (m1080)
			modes = xf86ModesAdd(modes, m1080);
		if (m720)
			modes = xf86ModesAdd(modes, m720);
	}

	return modes;
}

static void bcm7429_output_destroy(xf86OutputPtr output)
{
	(void)output;
}

static const xf86OutputFuncsRec bcm7429_output_funcs = {
	.dpms       = bcm7429_output_dpms,
	.mode_valid = bcm7429_output_mode_valid,
	.detect     = bcm7429_output_detect,
	.get_modes  = bcm7429_output_get_modes,
	.destroy    = bcm7429_output_destroy,
};

static Bool bcm7429_crtc_resize(ScrnInfoPtr pScrn, int width, int height)
{
	if (!bcm7429_mode_supported(width, height))
		return FALSE;

	if (!bcm7429_apply_fb_mode(pScrn, width, height))
		return FALSE;

	pScrn->virtualX = width;
	pScrn->virtualY = height;
	return TRUE;
}

static const xf86CrtcConfigFuncsRec bcm7429_crtc_config_funcs = {
	.resize = bcm7429_crtc_resize,
};

/* ==================== Direct /dev/fb0 Lifecycle ==================== */

static Bool bcm7429_save_screen(ScreenPtr pScreen, int mode)
{
	(void)pScreen;
	(void)mode;
	return TRUE;
}

static void bcm7429_load_palette(ScrnInfoPtr pScrn, int numColors, int *indices,
				 LOCO *colors, VisualPtr pVisual)
{
	(void)pScrn;
	(void)numColors;
	(void)indices;
	(void)colors;
	(void)pVisual;
}

static Bool bcm7429_switch_mode(ScrnInfoPtr pScrn, DisplayModePtr mode)
{
	return xf86SetSingleMode(pScrn, mode, RR_Rotate_0);
}

static void bcm7429_adjust_frame(ScrnInfoPtr pScrn, int x, int y)
{
	(void)pScrn;
	(void)x;
	(void)y;
}

static ModeStatus bcm7429_valid_mode(ScrnInfoPtr pScrn, DisplayModePtr mode,
				     Bool verbose, int flags)
{
	(void)pScrn;
	(void)mode;
	(void)verbose;
	(void)flags;
	return MODE_OK;
}

static void bcm7429_block_handler(ScreenPtr pScreen, void *pTimeout)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);

	bcm7429_flush_batch(priv);

	pScreen->BlockHandler = priv->BlockHandler;
	pScreen->BlockHandler(pScreen, pTimeout);
	priv->BlockHandler = pScreen->BlockHandler;
	pScreen->BlockHandler = bcm7429_block_handler;
}

static Bool bcm7429_init_exa(ScreenPtr pScreen, ScrnInfoPtr pScrn, BCM7429Ptr priv)
{
	ExaDriverPtr exa;
	uint32_t front_size, exa_mem_size;

	if (!xf86LoadSubModule(pScrn, "exa")) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "Failed to load EXA module; falling back to unaccelerated fb\n");
		return FALSE;
	}

	priv->fn_exaDriverAlloc = (pfn_exaDriverAlloc)LoaderSymbol("exaDriverAlloc");
	priv->fn_exaDriverInit = (pfn_exaDriverInit)LoaderSymbol("exaDriverInit");
	priv->fn_exaDriverFini = (pfn_exaDriverFini)LoaderSymbol("exaDriverFini");
	priv->fn_exaGetPixmapOffset = (pfn_exaGetPixmapOffset)LoaderSymbol("exaGetPixmapOffset");
	priv->fn_exaGetPixmapPitch = (pfn_exaGetPixmapPitch)LoaderSymbol("exaGetPixmapPitch");
	priv->fn_exaDrawableIsOffscreen = (pfn_exaDrawableIsOffscreen)LoaderSymbol("exaDrawableIsOffscreen");
	priv->fn_exaMoveInPixmap = (pfn_exaMoveInPixmap)LoaderSymbol("exaMoveInPixmap");

	if (!priv->fn_exaDriverAlloc || !priv->fn_exaDriverInit ||
	    !priv->fn_exaDriverFini || !priv->fn_exaGetPixmapOffset ||
	    !priv->fn_exaGetPixmapPitch) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "Failed to resolve EXA symbols; disabling EXA\n");
		return FALSE;
	}

	exa = priv->fn_exaDriverAlloc();
	if (!exa)
		return FALSE;

	/* Always reserve full 1080p front buffer so live 720p -> 1080p RandR
	 * switches never overlap EXA offscreen pixmaps. */
	{
		uint32_t max_front = BCM7429_MAX_FB_WIDTH * 4U * BCM7429_MAX_FB_HEIGHT;
		uint32_t cur_front = (uint32_t)priv->line_length * (uint32_t)pScrn->virtualY;
		front_size = (cur_front > max_front) ? cur_front : max_front;
		front_size = (front_size + 127U) & ~127U;
	}
	exa_mem_size = priv->vram_size;

	priv->xv_buf_off = 0;
	priv->xv_buf_size = 0;
	if ((priv->caps.caps & BCM7429_FB_CAP_YUV_BLIT) &&
	    priv->vram_size > front_size + BCM7429_XV_BUF_SIZE + (2U * 1024U * 1024U)) {
		uint32_t xv_off = (priv->vram_size - BCM7429_XV_BUF_SIZE) & ~127U;

		if (xv_off > front_size + (2U * 1024U * 1024U)) {
			priv->xv_buf_off = xv_off;
			priv->xv_buf_size = priv->vram_size - xv_off;
			exa_mem_size = xv_off;
		}
	}

	exa->exa_major = EXA_VERSION_MAJOR;
	exa->exa_minor = EXA_VERSION_MINOR;
	exa->memoryBase = priv->fbmem;
	exa->offScreenBase = front_size;
	exa->memorySize = exa_mem_size;
	exa->pixmapOffsetAlign = 128;
	exa->pixmapPitchAlign = 128;
	exa->maxX = 4096;
	exa->maxY = 4096;
	exa->flags = EXA_OFFSCREEN_PIXMAPS |
		     EXA_SUPPORTS_PREPARE_AUX |
		     EXA_SUPPORTS_OFFSCREEN_OVERLAPS;

	exa->MarkSync = bcm7429_exa_mark_sync;
	exa->WaitMarker = bcm7429_exa_wait_marker;
	exa->PrepareAccess = bcm7429_exa_prepare_access;
	exa->FinishAccess = bcm7429_exa_finish_access;
	exa->UploadToScreen = bcm7429_exa_upload_to_screen;
	exa->DownloadFromScreen = bcm7429_exa_download_from_screen;

	exa->PrepareSolid = bcm7429_exa_prepare_solid;
	exa->Solid = bcm7429_exa_solid;
	exa->DoneSolid = bcm7429_exa_done_solid;

	exa->PrepareCopy = bcm7429_exa_prepare_copy;
	exa->Copy = bcm7429_exa_copy;
	exa->DoneCopy = bcm7429_exa_done_copy;

	if (priv->use_composite && (priv->caps.caps & BCM7429_FB_CAP_COMPOSITE)) {
		exa->CheckComposite = bcm7429_exa_check_composite;
		exa->PrepareComposite = bcm7429_exa_prepare_composite;
		exa->Composite = bcm7429_exa_composite;
		exa->DoneComposite = bcm7429_exa_done_composite;
	}

	if (!priv->fn_exaDriverInit(pScreen, exa)) {
		free(exa);
		priv->xv_buf_off = 0;
		priv->xv_buf_size = 0;
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "exaDriverInit() failed\n");
		return FALSE;
	}

	priv->exa = exa;
	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "BCM7429 M2MC EXA 2D acceleration enabled (VRAM=%.2f MB, offscreen=%.2f MB, xv_buf=%.2f MB, batch=%u, composite=%s)\n",
		   (double)priv->vram_size / (1024.0 * 1024.0),
		   (double)(exa_mem_size - front_size) / (1024.0 * 1024.0),
		   (double)priv->xv_buf_size / (1024.0 * 1024.0),
		   priv->batch_max,
		   (exa->Composite != NULL) ? "on" : "off");
	return TRUE;
}

#ifdef DRI3
/* ==================== DRI3 + Present (V3D 3D GPU) ==================== */

typedef Bool (*pfn_dri3_screen_init)(ScreenPtr screen,
				     const dri3_screen_info_rec *info);
typedef Bool (*pfn_mi_sync_shm_screen_init)(ScreenPtr screen);
#ifdef PRESENT
typedef Bool (*pfn_present_screen_init)(ScreenPtr screen,
					present_screen_info_ptr info);
#endif

static inline BCM7429Dri3PixPtr bcm7429_get_dri3_pix(BCM7429Ptr priv,
						     PixmapPtr pPix)
{
	if (!priv->dri3_enabled || !pPix)
		return NULL;
	return (BCM7429Dri3PixPtr)dixGetPrivateAddr(&pPix->devPrivates,
						    &priv->dri3_pix_key);
}

static Bool bcm7429_dri3_destroy_pixmap(PixmapPtr pPix)
{
	ScreenPtr pScreen = pPix->drawable.pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	Bool ret;

	if (pPix->refcnt == 1) {
		BCM7429Dri3PixPtr dp = bcm7429_get_dri3_pix(priv, pPix);

		if (dp && dp->is_dri3) {
			BCM7429Dri3PixPtr *pp = &priv->dri3_pix_list;

			while (*pp) {
				if (*pp == dp) {
					*pp = dp->next;
					break;
				}
				pp = &(*pp)->next;
			}
			dp->next = NULL;

			if (dp->map) {
				/* Clear devPrivate.ptr before EXA/fb destroy so they never free() mmap memory */
				pScreen->ModifyPixmapHeader(pPix, 0, 0, -1, -1, -1, NULL);
				munmap(dp->map, dp->map_size);
				dp->map = NULL;
				dp->map_size = 0;
			}
			if (dp->fd >= 0) {
				close(dp->fd);
				dp->fd = -1;
			}
			dp->is_dri3 = FALSE;
		}
	}

	pScreen->DestroyPixmap = priv->DestroyPixmap;
	ret = pScreen->DestroyPixmap(pPix);
	priv->DestroyPixmap = pScreen->DestroyPixmap;
	pScreen->DestroyPixmap = bcm7429_dri3_destroy_pixmap;
	return ret;
}

static void bcm7429_dri3_source_validate(DrawablePtr pDrawable, int x, int y,
					 int w, int h,
					 unsigned int subWindowMode)
{
	ScreenPtr pScreen = pDrawable->pScreen;
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);

	if (pDrawable->type == DRAWABLE_PIXMAP && priv->dri3_enabled) {
		BCM7429Dri3PixPtr dp = bcm7429_get_dri3_pix(priv,
							    (PixmapPtr)pDrawable);
		if (dp && dp->is_dri3 && dp->fd >= 0) {
			struct pollfd pfd;

			pfd.fd = dp->fd;
			pfd.events = POLLIN;
			pfd.revents = 0;
			(void)poll(&pfd, 1, 500);
		}
	}

	if (priv->SourceValidate) {
		pScreen->SourceValidate = priv->SourceValidate;
		pScreen->SourceValidate(pDrawable, x, y, w, h, subWindowMode);
		priv->SourceValidate = pScreen->SourceValidate;
		pScreen->SourceValidate = bcm7429_dri3_source_validate;
	}
}

static int bcm7429_dri3_open_client(ClientPtr client, ScreenPtr pScreen,
				    RRProviderPtr provider, int *out)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	int fd;

	(void)client;
	(void)provider;

	if (!priv->drm_render_node[0])
		return BadMatch;

	fd = open(priv->drm_render_node, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return BadAlloc;

	*out = fd;
	return Success;
}

static PixmapPtr bcm7429_dri3_pixmap_from_fds(ScreenPtr pScreen,
					      CARD8 num_fds, const int *fds,
					      CARD16 width, CARD16 height,
					      const CARD32 *strides,
					      const CARD32 *offsets,
					      CARD8 depth, CARD8 bpp,
					      CARD64 modifier)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	struct stat st;
	size_t min_size, map_size;
	int dup_fd;
	void *map;
	PixmapPtr pPix;
	BCM7429Dri3PixPtr dp;

	if (num_fds != 1 || !fds || fds[0] < 0)
		return NULL;
	if (!width || !height || (bpp != 32 && bpp != 16))
		return NULL;
	if (offsets && offsets[0] != 0)
		return NULL;
	if (modifier != DRM_FORMAT_MOD_LINEAR &&
	    modifier != DRM_FORMAT_MOD_INVALID)
		return NULL;
	if (!strides || strides[0] < (CARD32)width * (CARD32)(bpp / 8))
		return NULL;

	min_size = (size_t)strides[0] * (size_t)height;
	map_size = min_size;
	if (fstat(fds[0], &st) == 0 && st.st_size > 0 &&
	    (size_t)st.st_size >= min_size)
		map_size = (size_t)st.st_size;

	dup_fd = fcntl(fds[0], F_DUPFD_CLOEXEC, 0);
	if (dup_fd < 0)
		return NULL;

	map = mmap(NULL, map_size, PROT_READ | PROT_WRITE, MAP_SHARED, dup_fd, 0);
	if (map == MAP_FAILED) {
		close(dup_fd);
		return NULL;
	}

	pPix = pScreen->CreatePixmap(pScreen, 0, 0, depth, 0);
	if (!pPix) {
		munmap(map, map_size);
		close(dup_fd);
		return NULL;
	}

	if (!pScreen->ModifyPixmapHeader(pPix, width, height, depth, bpp,
					 (int)strides[0], map)) {
		pScreen->DestroyPixmap(pPix);
		munmap(map, map_size);
		close(dup_fd);
		return NULL;
	}

	dp = bcm7429_get_dri3_pix(priv, pPix);
	if (dp) {
		dp->is_dri3 = TRUE;
		dp->fd = dup_fd;
		dp->map = map;
		dp->map_size = map_size;
		dp->stride = strides[0];
		dp->next = priv->dri3_pix_list;
		priv->dri3_pix_list = dp;
	} else {
		pScreen->ModifyPixmapHeader(pPix, 0, 0, -1, -1, -1, NULL);
		pScreen->DestroyPixmap(pPix);
		munmap(map, map_size);
		close(dup_fd);
		return NULL;
	}

	return pPix;
}

static PixmapPtr bcm7429_dri3_pixmap_from_fd(ScreenPtr pScreen, int fd,
					     CARD16 width, CARD16 height,
					     CARD16 stride, CARD8 depth,
					     CARD8 bpp)
{
	CARD32 s = stride;
	CARD32 off = 0;

	return bcm7429_dri3_pixmap_from_fds(pScreen, 1, &fd, width, height,
					    &s, &off, depth, bpp,
					    DRM_FORMAT_MOD_LINEAR);
}

static int bcm7429_dri3_fds_from_pixmap(ScreenPtr pScreen, PixmapPtr pPix,
					int *fds, uint32_t *strides,
					uint32_t *offsets, uint64_t *modifier)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	BCM7429Dri3PixPtr dp = bcm7429_get_dri3_pix(priv, pPix);
	int dup_fd;

	if (!dp || !dp->is_dri3 || dp->fd < 0)
		return 0;

	dup_fd = fcntl(dp->fd, F_DUPFD_CLOEXEC, 0);
	if (dup_fd < 0)
		return 0;

	fds[0] = dup_fd;
	strides[0] = dp->stride;
	offsets[0] = 0;
	*modifier = DRM_FORMAT_MOD_LINEAR;
	return 1;
}

static int bcm7429_dri3_fd_from_pixmap(ScreenPtr pScreen, PixmapPtr pPix,
				       CARD16 *stride, CARD32 *size)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	BCM7429Dri3PixPtr dp = bcm7429_get_dri3_pix(priv, pPix);
	int dup_fd;

	if (!dp || !dp->is_dri3 || dp->fd < 0)
		return -1;

	dup_fd = fcntl(dp->fd, F_DUPFD_CLOEXEC, 0);
	if (dup_fd < 0)
		return -1;

	*stride = (CARD16)dp->stride;
	*size = (CARD32)dp->map_size;
	return dup_fd;
}

static int bcm7429_dri3_get_formats(ScreenPtr pScreen, CARD32 *num_formats,
				    CARD32 **formats)
{
	CARD32 *fmts;

	(void)pScreen;
	fmts = calloc(3, sizeof(CARD32));
	if (!fmts)
		return FALSE;

	fmts[0] = DRM_FORMAT_XRGB8888;
	fmts[1] = DRM_FORMAT_ARGB8888;
	fmts[2] = DRM_FORMAT_RGB565;
	*num_formats = 3;
	*formats = fmts;
	return TRUE;
}

static int bcm7429_dri3_get_modifiers(ScreenPtr pScreen, uint32_t format,
				      uint32_t *num_modifiers,
				      uint64_t **modifiers)
{
	uint64_t *mods;

	(void)pScreen;
	if (format != DRM_FORMAT_XRGB8888 &&
	    format != DRM_FORMAT_ARGB8888 &&
	    format != DRM_FORMAT_RGB565) {
		*num_modifiers = 0;
		*modifiers = NULL;
		return TRUE;
	}

	mods = calloc(1, sizeof(uint64_t));
	if (!mods)
		return FALSE;

	mods[0] = DRM_FORMAT_MOD_LINEAR;
	*num_modifiers = 1;
	*modifiers = mods;
	return TRUE;
}

static int bcm7429_dri3_get_drawable_modifiers(DrawablePtr draw,
					       uint32_t format,
					       uint32_t *num_modifiers,
					       uint64_t **modifiers)
{
	return bcm7429_dri3_get_modifiers(draw->pScreen, format,
					  num_modifiers, modifiers);
}

static const dri3_screen_info_rec bcm7429_dri3_info = {
	.version = 2,
	.open_client = bcm7429_dri3_open_client,
	.pixmap_from_fd = bcm7429_dri3_pixmap_from_fd,
	.fd_from_pixmap = bcm7429_dri3_fd_from_pixmap,
	.pixmap_from_fds = bcm7429_dri3_pixmap_from_fds,
	.fds_from_pixmap = bcm7429_dri3_fds_from_pixmap,
	.get_formats = bcm7429_dri3_get_formats,
	.get_modifiers = bcm7429_dri3_get_modifiers,
	.get_drawable_modifiers = bcm7429_dri3_get_drawable_modifiers,
};

static Bool bcm7429_init_dri3(ScreenPtr pScreen, ScrnInfoPtr pScrn,
			      BCM7429Ptr priv)
{
	pfn_dri3_screen_init fn_dri3_init;
	pfn_mi_sync_shm_screen_init fn_sync_shm_init;
#ifdef PRESENT
	pfn_present_screen_init fn_present_init;
#endif
	int i;

	priv->drm_render_node[0] = '\0';
	for (i = 128; i < 132; i++) {
		char path[32];

		snprintf(path, sizeof(path), "/dev/dri/renderD%d", i);
		if (access(path, R_OK | W_OK) == 0) {
			strncpy(priv->drm_render_node, path,
				sizeof(priv->drm_render_node) - 1);
			priv->drm_render_node[sizeof(priv->drm_render_node) - 1] = '\0';
			break;
		}
	}

	if (!priv->drm_render_node[0]) {
		xf86DrvMsg(pScrn->scrnIndex, X_INFO,
			   "No /dev/dri/renderD* node found; DRI3 3D acceleration disabled\n");
		return FALSE;
	}

	fn_dri3_init = (pfn_dri3_screen_init)LoaderSymbol("dri3_screen_init");
	if (!fn_dri3_init) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "X server lacks dri3_screen_init; DRI3 disabled\n");
		return FALSE;
	}

	fn_sync_shm_init = (pfn_mi_sync_shm_screen_init)LoaderSymbol("miSyncShmScreenInit");
	if (!fn_sync_shm_init || !fn_sync_shm_init(pScreen)) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "miSyncShmScreenInit unavailable or failed; DRI3 fences may fail\n");
	}

	if (!dixRegisterPrivateKey(&priv->dri3_pix_key, PRIVATE_PIXMAP,
				   sizeof(BCM7429Dri3PixRec))) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "Failed to register DRI3 pixmap private key\n");
		return FALSE;
	}

	if (!fn_dri3_init(pScreen, &bcm7429_dri3_info)) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "dri3_screen_init failed\n");
		return FALSE;
	}

#ifdef PRESENT
	fn_present_init = (pfn_present_screen_init)LoaderSymbol("present_screen_init");
	if (fn_present_init)
		fn_present_init(pScreen, NULL);
#endif

	priv->DestroyPixmap = pScreen->DestroyPixmap;
	pScreen->DestroyPixmap = bcm7429_dri3_destroy_pixmap;

	priv->SourceValidate = pScreen->SourceValidate;
	pScreen->SourceValidate = bcm7429_dri3_source_validate;

	priv->dri3_enabled = TRUE;
	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "BCM7429 DRI3 + Present enabled via %s (%s)\n",
		   priv->drm_render_node,
		   (priv->caps.caps & BCM7429_FB_CAP_DMABUF_BLIT) ?
		   "zero-copy M2MC DMA-BUF -> VRAM" :
		   "linear DMA-BUF -> M2MC EXA");
	return TRUE;
}
#endif /* DRI3 */

static Bool bcm7429_close_screen(ScreenPtr pScreen)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);

	if (priv->exa) {
		bcm7429_flush_batch(priv);
		priv->fn_exaDriverFini(pScreen);
		free(priv->exa);
		priv->exa = NULL;
	}

#ifdef DRI3
	if (priv->dri3_enabled) {
		pScreen->DestroyPixmap = priv->DestroyPixmap;
		pScreen->SourceValidate = priv->SourceValidate;
		priv->dri3_enabled = FALSE;
	}
#endif

	if (priv->fbmem && priv->fbmem != MAP_FAILED) {
		munmap(priv->fbmem, priv->fbmem_len);
		priv->fbmem = NULL;
	}
	priv->screen_resources_created = FALSE;
	pScrn->vtSema = FALSE;

	pScreen->BlockHandler = priv->BlockHandler;
	if (priv->CreateScreenResources)
		pScreen->CreateScreenResources = priv->CreateScreenResources;
	pScreen->CloseScreen = priv->CloseScreen;
	return (*pScreen->CloseScreen)(pScreen);
}

static Bool bcm7429_enter_vt(ScrnInfoPtr pScrn)
{
	BCM7429Ptr priv = BCM7429PTR(pScrn);

	if (!xf86SetDesiredModes(pScrn))
		return FALSE;

	if (priv->exa)
		bcm7429_cache_sync_flat(priv, 0, priv->vram_size,
					BCM7429_SYNC_WBACK_INV);
	return TRUE;
}

static void bcm7429_leave_vt(ScrnInfoPtr pScrn)
{
	BCM7429Ptr priv = BCM7429PTR(pScrn);

	if (priv->exa) {
		bcm7429_flush_batch(priv);
		bcm7429_cache_sync_flat(priv, 0, priv->vram_size,
					BCM7429_SYNC_WBACK_INV);
	}
}

static Bool bcm7429_create_screen_resources(ScreenPtr pScreen)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	Bool ret;

	pScreen->CreateScreenResources = priv->CreateScreenResources;
	ret = (*pScreen->CreateScreenResources)(pScreen);
	pScreen->CreateScreenResources = bcm7429_create_screen_resources;
	if (!ret)
		return FALSE;

	priv->screen_resources_created = TRUE;
	return xf86RandR12CreateScreenResources(pScreen);
}

static Bool bcm7429_screen_init(ScreenPtr pScreen, int argc, char **argv)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	BCM7429Ptr priv = BCM7429PTR(pScrn);
	VisualPtr visual;

	(void)argc;
	(void)argv;

	priv->fbmem_len = priv->fix.smem_len;
	priv->fbmem = mmap(NULL, priv->fbmem_len, PROT_READ | PROT_WRITE,
			   MAP_SHARED, priv->fb_fd, 0);
	if (priv->fbmem == MAP_FAILED) {
		priv->fbmem = NULL;
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "mmap(%s, %zu) failed: %s\n",
			   priv->fb_path, priv->fbmem_len, strerror(errno));
		return FALSE;
	}

	miClearVisualTypes();
	if (!miSetVisualTypes(pScrn->depth, TrueColorMask, pScrn->rgbBits,
			      TrueColor)) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "miSetVisualTypes failed\n");
		return FALSE;
	}
	if (!miSetPixmapDepths()) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "miSetPixmapDepths failed\n");
		return FALSE;
	}

	if (!fbScreenInit(pScreen, priv->fbmem,
			  pScrn->virtualX, pScrn->virtualY,
			  pScrn->xDpi, pScrn->yDpi,
			  priv->line_length / (pScrn->bitsPerPixel >> 3),
			  pScrn->bitsPerPixel)) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "fbScreenInit failed\n");
		return FALSE;
	}

	if (pScrn->bitsPerPixel > 8) {
		visual = pScreen->visuals + pScreen->numVisuals;
		while (--visual >= pScreen->visuals) {
			if ((visual->class | DynamicClass) == DirectColor) {
				visual->offsetRed = pScrn->offset.red;
				visual->offsetGreen = pScrn->offset.green;
				visual->offsetBlue = pScrn->offset.blue;
				visual->redMask = pScrn->mask.red;
				visual->greenMask = pScrn->mask.green;
				visual->blueMask = pScrn->mask.blue;
			}
		}
	}

	if (!fbPictureInit(pScreen, NULL, 0))
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "fbPictureInit failed; Render extension disabled\n");

	xf86SetBlackWhitePixels(pScreen);
	xf86SetBackingStore(pScreen);

	if (priv->use_exa && bcm7429_init_exa(pScreen, pScrn, priv)) {
		if (priv->xv_buf_size > 0)
			bcm7429_init_xv(pScreen, pScrn, priv);
	}

#ifdef DRI3
	if (priv->use_dri3)
		bcm7429_init_dri3(pScreen, pScrn, priv);
#endif

	miDCInitialize(pScreen, xf86GetPointerScreenFuncs());

	if (!xf86CrtcScreenInit(pScreen)) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "xf86CrtcScreenInit failed\n");
		return FALSE;
	}
	xf86RandR12SetRotations(pScreen, RR_Rotate_0);

	pScrn->vtSema = TRUE;
	if (!xf86SetDesiredModes(pScrn)) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "xf86SetDesiredModes failed\n");
		return FALSE;
	}

	if (!miCreateDefColormap(pScreen)) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "miCreateDefColormap failed\n");
		return FALSE;
	}
	if (!xf86HandleColormaps(pScreen, 256, 8, bcm7429_load_palette,
				 NULL, CMAP_PALETTED_TRUECOLOR))
		return FALSE;

	pScreen->SaveScreen = bcm7429_save_screen;
	priv->CreateScreenResources = pScreen->CreateScreenResources;
	pScreen->CreateScreenResources = bcm7429_create_screen_resources;
	priv->CloseScreen = pScreen->CloseScreen;
	pScreen->CloseScreen = bcm7429_close_screen;

	priv->BlockHandler = pScreen->BlockHandler;
	pScreen->BlockHandler = bcm7429_block_handler;

	return TRUE;
}

static Bool bcm7429_pre_init(ScrnInfoPtr pScrn, int flags)
{
	BCM7429Ptr priv;
	xf86CrtcPtr crtc;
	xf86OutputPtr output;
	int default_depth, fbbpp;
	rgb weight = { 8, 8, 8 };
	Gamma gzeros = { 0.0, 0.0, 0.0 };
	const char *fbdev;

	if (flags & PROBE_DETECT)
		return FALSE;
	if (pScrn->numEntities != 1)
		return FALSE;

	if (!pScrn->driverPrivate)
		pScrn->driverPrivate = calloc(1, sizeof(BCM7429Rec));
	if (!pScrn->driverPrivate)
		return FALSE;
	priv = BCM7429PTR(pScrn);
	priv->fb_fd = -1;
	priv->pEnt = xf86GetEntityInfo(pScrn->entityList[0]);
	pScrn->monitor = pScrn->confScreen->monitor;

	fbdev = xf86FindOptionValue(priv->pEnt->device->options, "fbdev");
	if (!fbdev || !fbdev[0])
		fbdev = "/dev/fb0";
	priv->fb_path = fbdev;

	priv->fb_fd = open(fbdev, O_RDWR | O_CLOEXEC);
	if (priv->fb_fd < 0) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "open(%s) failed: %s\n", fbdev, strerror(errno));
		return FALSE;
	}

	if (ioctl(priv->fb_fd, FBIOGET_FSCREENINFO, &priv->fix) < 0 ||
	    ioctl(priv->fb_fd, FBIOGET_VSCREENINFO, &priv->var) < 0) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "FBIOGET_*SCREENINFO on %s failed: %s\n",
			   fbdev, strerror(errno));
		return FALSE;
	}

	fbbpp = (int)priv->var.bits_per_pixel;
	default_depth = (int)(priv->var.red.length + priv->var.green.length +
			      priv->var.blue.length);
	if (default_depth <= 0 || default_depth > 24)
		default_depth = 24;

	if (!xf86SetDepthBpp(pScrn, default_depth, default_depth, fbbpp,
			     Support24bppFb | Support32bppFb))
		return FALSE;
	xf86PrintDepthBpp(pScrn);

	weight.red = priv->var.red.length ? priv->var.red.length : 8;
	weight.green = priv->var.green.length ? priv->var.green.length : 8;
	weight.blue = priv->var.blue.length ? priv->var.blue.length : 8;
	if (!xf86SetWeight(pScrn, weight, (rgb){ 0, 0, 0 }))
		return FALSE;

	pScrn->offset.red = priv->var.red.offset;
	pScrn->offset.green = priv->var.green.offset;
	pScrn->offset.blue = priv->var.blue.offset;
	pScrn->mask.red = ((1U << weight.red) - 1U) << priv->var.red.offset;
	pScrn->mask.green = ((1U << weight.green) - 1U) << priv->var.green.offset;
	pScrn->mask.blue = ((1U << weight.blue) - 1U) << priv->var.blue.offset;

	if (!xf86SetDefaultVisual(pScrn, -1))
		return FALSE;
	if (!xf86SetGamma(pScrn, gzeros))
		return FALSE;

	pScrn->progClock = TRUE;
	pScrn->chipset = BCM7429_DRV_NAME;
	pScrn->videoRam = (int)(priv->fix.smem_len / 1024U);

	xf86CollectOptions(pScrn, NULL);
	priv->options = malloc(sizeof(bcm7429_options));
	if (!priv->options)
		return FALSE;
	memcpy(priv->options, bcm7429_options, sizeof(bcm7429_options));
	xf86ProcessOptions(pScrn->scrnIndex, priv->pEnt->device->options,
			   priv->options);

	priv->use_exa = xf86ReturnOptValBool(priv->options, OPTION_ACCEL, TRUE);
	priv->use_composite = xf86ReturnOptValBool(priv->options,
						   OPTION_COMPOSITE, TRUE);
	priv->use_dri3 = xf86ReturnOptValBool(priv->options, OPTION_DRI3, TRUE);

	priv->line_length = (int)priv->fix.line_length;
	if (!priv->line_length)
		priv->line_length = (int)(priv->var.xres * (priv->var.bits_per_pixel >> 3));

	priv->vram_size = priv->fix.smem_len;
	memset(&priv->caps, 0, sizeof(priv->caps));
	if (ioctl(priv->fb_fd, BCM7429_FB_GET_CAPS, &priv->caps) == 0 &&
	    (priv->caps.caps & BCM7429_FB_CAP_M2MC)) {
		priv->vram_size = priv->caps.vram_size;
		priv->batch_max = priv->caps.max_batch_ops;
		if (!priv->batch_max || priv->batch_max > BCM7429_BATCH_CAP)
			priv->batch_max = BCM7429_BATCH_CAP;
	} else {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "BCM7429 M2MC capability not available on %s; running unaccelerated fb\n",
			   fbdev);
		priv->use_exa = FALSE;
	}

	/* Initialize RandR 1.2 CRTC + HDMI-1 output (1920x1080 & 1280x720) */
	xf86CrtcConfigInit(pScrn, &bcm7429_crtc_config_funcs);
	xf86CrtcSetSizeRange(pScrn, 1280, 720,
			     (int)BCM7429_MAX_FB_WIDTH,
			     (int)BCM7429_MAX_FB_HEIGHT);

	crtc = xf86CrtcCreate(pScrn, &bcm7429_crtc_funcs);
	if (!crtc) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "xf86CrtcCreate failed\n");
		return FALSE;
	}

	output = xf86OutputCreate(pScrn, &bcm7429_output_funcs, "HDMI-1");
	if (!output) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "xf86OutputCreate failed\n");
		return FALSE;
	}
	output->possible_crtcs = 1;
	output->possible_clones = 0;
	output->interlaceAllowed = FALSE;
	output->doubleScanAllowed = FALSE;

	if (!xf86InitialConfiguration(pScrn, TRUE)) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "xf86InitialConfiguration failed\n");
		return FALSE;
	}

	pScrn->displayWidth = priv->line_length / (pScrn->bitsPerPixel >> 3);

	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "BCM7429 fbdev %s (%s): %ux%u @ %ubpp, VRAM=%u KiB (RandR 1.2: 1920x1080, 1280x720)\n",
		   fbdev, priv->fix.id, priv->var.xres, priv->var.yres,
		   priv->var.bits_per_pixel, priv->vram_size / 1024U);
	xf86PrintModes(pScrn);
	xf86SetDpi(pScrn, 0, 0);

	return TRUE;
}

static void bcm7429_free_screen(ScrnInfoPtr pScrn)
{
	BCM7429Ptr priv = BCM7429PTR(pScrn);

	if (priv) {
		if (priv->fb_fd >= 0) {
			close(priv->fb_fd);
			priv->fb_fd = -1;
		}
		free(priv->options);
		free(priv);
		pScrn->driverPrivate = NULL;
	}
}

static void bcm7429_identify(int flags)
{
	(void)flags;
	xf86Msg(X_INFO, "%s: Broadcom BCM7429 M2MC 2D EXA + Xv driver\n",
		BCM7429_DRIVER_NAME);
}

static const OptionInfoRec *bcm7429_available_options(int chipid, int busid)
{
	(void)chipid;
	(void)busid;
	return bcm7429_options;
}

static Bool bcm7429_probe(DriverPtr drv, int flags)
{
	GDevPtr *dev_sections;
	int num_dev_sections, i;
	Bool found = FALSE;

	if (flags & PROBE_DETECT)
		return FALSE;

	num_dev_sections = xf86MatchDevice(BCM7429_DRV_NAME, &dev_sections);
	if (num_dev_sections <= 0)
		return FALSE;

	for (i = 0; i < num_dev_sections; i++) {
		const char *dev = xf86FindOptionValue(dev_sections[i]->options,
						      "fbdev");
		int fd;

		if (!dev || !dev[0])
			dev = "/dev/fb0";
		fd = open(dev, O_RDWR | O_CLOEXEC);
		if (fd >= 0) {
			int entity;
			ScrnInfoPtr pScrn;

			close(fd);
			entity = xf86ClaimFbSlot(drv, 0, dev_sections[i], TRUE);
			pScrn = xf86ConfigFbEntity(NULL, 0, entity,
						   NULL, NULL, NULL, NULL);
			if (pScrn) {
				found = TRUE;
				pScrn->driverVersion = BCM7429_VERSION_CURRENT;
				pScrn->driverName = BCM7429_DRV_NAME;
				pScrn->name = BCM7429_DRIVER_NAME;
				pScrn->Probe = bcm7429_probe;
				pScrn->PreInit = bcm7429_pre_init;
				pScrn->ScreenInit = bcm7429_screen_init;
				pScrn->SwitchMode = bcm7429_switch_mode;
				pScrn->AdjustFrame = bcm7429_adjust_frame;
				pScrn->EnterVT = bcm7429_enter_vt;
				pScrn->LeaveVT = bcm7429_leave_vt;
				pScrn->ValidMode = bcm7429_valid_mode;
				pScrn->FreeScreen = bcm7429_free_screen;
			}
		}
	}

	free(dev_sections);
	return found;
}

_X_EXPORT DriverRec BCM7429 = {
	.driverVersion    = BCM7429_VERSION_CURRENT,
	.driverName       = BCM7429_DRV_NAME,
	.Identify         = bcm7429_identify,
	.Probe            = bcm7429_probe,
	.AvailableOptions = bcm7429_available_options,
};

static pointer bcm7429_setup(pointer module, pointer opts, int *errmaj,
			     int *errmin)
{
	static Bool setup_done = FALSE;

	(void)opts;
	(void)errmin;

	if (!setup_done) {
		setup_done = TRUE;
		xf86AddDriver(&BCM7429, module, 0);
		return (pointer)1;
	}
	if (errmaj)
		*errmaj = LDR_ONCEONLY;
	return NULL;
}

static XF86ModuleVersionInfo bcm7429_vers_rec = {
	BCM7429_DRV_NAME,
	MODULEVENDORSTRING,
	MODINFOSTRING1,
	MODINFOSTRING2,
	XORG_VERSION_CURRENT,
	BCM7429_VERSION_MAJOR,
	BCM7429_VERSION_MINOR,
	BCM7429_VERSION_PATCH,
	ABI_CLASS_VIDEODRV,
	ABI_VIDEODRV_VERSION,
	MOD_CLASS_VIDEODRV,
	{ 0, 0, 0, 0 }
};

_X_EXPORT XF86ModuleData bcm7429ModuleData = {
	&bcm7429_vers_rec,
	bcm7429_setup,
	NULL
};
