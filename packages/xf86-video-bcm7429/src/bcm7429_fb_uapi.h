/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
/*
 * UAPI for Broadcom BCM7429 GFD_0 / CMP_0 HDMI framebuffer driver (bcm7429_fb).
 */

#ifndef _BCM7429_FB_UAPI_H
#define _BCM7429_FB_UAPI_H

#include <linux/ioctl.h>
#include <linux/types.h>

/* Pixel formats supported natively by BCM7429 GFD_0 & M2MC */
#define BCM7429_PIXFMT_ARGB8888		0 /* [B,G,R,A] LE 0xAARRGGBB, 32 bpp */
#define BCM7429_PIXFMT_XRGB8888		1 /* [B,G,R,X] LE 0xXXRRGGBB, 32 bpp */
#define BCM7429_PIXFMT_YUYV		2 /* [Y0,Cb,Y1,Cr] (ffmpeg yuyv422), 16 bpp */
#define BCM7429_PIXFMT_UYVY		3 /* [Cb,Y0,Cr,Y1] (ffmpeg uyvy422), 16 bpp */
#define BCM7429_PIXFMT_RGB565		4 /* [R5,G6,B5] LE, 16 bpp (M2MC 2D) */
#define BCM7429_PIXFMT_A8		5 /* 8-bit alpha mask, 8 bpp (M2MC 2D) */
#define BCM7429_PIXFMT_NV12		6 /* 2-plane linear Y8 + interleaved [Cb,Cr] (M2MC) */
#define BCM7429_PIXFMT_NV21		7 /* 2-plane linear Y8 + interleaved [Cr,Cb] (M2MC) */

/* FourCC values accepted in fb_var_screeninfo.nonstd */
#define BCM7429_FOURCC_YUYV		0x56595559U /* 'YUYV' */
#define BCM7429_FOURCC_UYVY		0x59565955U /* 'UYVY' */

/* Color matrix hint for YUYV/UYVY (output is HDMI YCbCr 4:4:4 BT.709) */
#define BCM7429_CSC_AUTO		0 /* BT.601->BT.709 for <720p, identity for >=720p */
#define BCM7429_CSC_BT709		1 /* YCbCr identity passthrough */
#define BCM7429_CSC_BT601		2 /* BT.601 limited -> BT.709 limited */

/* cfg.flags bits */
#define BCM7429_FB_FLAG_SCL_SHARP	(1U << 0) /* Use sharp polyphase FIR scaler coeffs */

struct bcm7429_fb_video_cfg {
	__u32 src_w;		/* Source frame width (must be even for YUYV/UYVY) */
	__u32 src_h;		/* Source frame height */
	__u32 src_pitch;	/* Bytes per row (0 = auto) */
	__u32 dst_x;		/* Destination X offset on HDMI canvas */
	__u32 dst_y;		/* Destination Y offset on HDMI canvas */
	__u32 dst_w;		/* Destination width (0 = canvas_w) */
	__u32 dst_h;		/* Destination height (0 = canvas_h) */
	__u32 pixfmt;		/* BCM7429_PIXFMT_* */
	__u32 csc;		/* BCM7429_CSC_* */
	__u32 num_buffers;	/* Requested buffer count (0 = auto up to 3) */
	__u32 flags;		/* BCM7429_FB_FLAG_* */
	__u32 out_canvas_w;	/* Output: active HDMI canvas width */
	__u32 out_canvas_h;	/* Output: active HDMI canvas height */
	__u32 out_pitch;	/* Output: active bytes per row */
	__u32 out_buf_size;	/* Output: bytes per frame buffer (pitch * src_h) */
	__u32 out_num_buffers;	/* Output: granted frame buffer count */
};

struct bcm7429_fb_flip {
	__u32 buf_index;	/* 0 .. out_num_buffers - 1 (used when offset == 0) */
	__u32 offset;		/* Explicit byte offset into VRAM (if non-zero) */
};

/* Zero-copy MFD_0 -> VNET -> CMP_0 V0 striped NV12 video plane configuration */
struct bcm7429_fb_mfd0_cfg {
	__u32 src_w;		/* Display width in pixels (<= canvas_w) */
	__u32 src_h;		/* Display height in pixels (<= canvas_h) */
	__u32 dst_x;		/* Destination X offset on HDMI canvas */
	__u32 dst_y;		/* Destination Y offset on HDMI canvas */
	__u32 luma_pa;		/* Striped NV12 luma physical address (with crop) */
	__u32 chroma_pa;	/* Striped NV12 chroma physical address (with crop) */
	__u32 luma_stripe_h;	/* Luma stripe height in rows (mult of 16) */
	__u32 chroma_stripe_h;	/* Chroma stripe height in chroma rows (mult of 16) */
	__u32 stripe_width_enum;/* 0=64B, 1=128B (BCM7429 default), 2=256B */
	__u32 flags;		/* Reserved (0) */
	__u32 out_canvas_w;	/* Output: active HDMI canvas width */
	__u32 out_canvas_h;	/* Output: active HDMI canvas height */
};

struct bcm7429_fb_mfd0_flip {
	__u32 luma_pa;		/* New striped NV12 luma physical address */
	__u32 chroma_pa;	/* New striped NV12 chroma physical address */
	__u32 luma_stripe_h;	/* 0 = keep current */
	__u32 chroma_stripe_h;	/* 0 = keep current */
};

/* Flush dirty L1+L2 cache lines for a single VRAM rectangle (0x0 = full VRAM) */
struct bcm7429_fb_flush_rect {
	__u32 x;		/* Left X in pixels */
	__u32 y;		/* Top Y in pixels */
	__u32 width;		/* Width in pixels (0 = full VRAM flush) */
	__u32 height;		/* Height in pixels (0 = full VRAM flush) */
};

/* Explicit L1+L2 cache sync for any frontbuffer or offscreen VRAM surface */
#define BCM7429_SYNC_WBACK		0 /* CPU wrote VRAM -> flush to DRAM (GFD_0/M2MC) */
#define BCM7429_SYNC_INV		1 /* M2MC wrote VRAM -> invalidate CPU L1+L2 */
#define BCM7429_SYNC_WBACK_INV		2 /* Writeback + invalidate */

struct bcm7429_fb_cache_sync {
	__u32 offset;		/* Surface byte offset into VRAM */
	__u32 pitch;		/* Bytes per row (0 = flat range of `width` bytes) */
	__u32 x;		/* Left X in pixels (0 if pitch == 0) */
	__u32 y;		/* Top Y in pixels (0 if pitch == 0) */
	__u32 width;		/* Width in pixels (or byte len if pitch == 0; 0 = full VRAM) */
	__u32 height;		/* Height in pixels (ignored if pitch == 0) */
	__u32 bpp;		/* Bytes per pixel: 1, 2, or 4 (ignored if pitch == 0) */
	__u32 flags;		/* BCM7429_SYNC_* */
};

/* M2MC 2D hardware acceleration operations */
#define BCM7429_OP_SOLID_FILL		1 /* Constant color fill (+ optional ROP3) */
#define BCM7429_OP_COPY			2 /* Linear rect copy (overlap-safe + optional ROP3) */
#define BCM7429_OP_COMPOSITE		3 /* Porter-Duff alpha blend */

#define BCM7429_BLEND_SRC		0 /* Out = Src */
#define BCM7429_BLEND_OVER		1 /* Out = Src + Dst*(1 - SrcA) (premultiplied) */
#define BCM7429_BLEND_OVER_STRAIGHT	2 /* Out = Src*SrcA + Dst*(1 - SrcA) */
#define BCM7429_BLEND_ADD		3 /* Out = Src + Dst */
#define BCM7429_BLEND_SOLID_OVER	4 /* Out = color + Dst*(1 - colorA) (premultiplied) */
#define BCM7429_BLEND_SOLID_MASK_A8	5 /* Out = color*MaskA + Dst*(1 - MaskA) (A8 src) */

struct bcm7429_fb_blit_op {
	__u32 op;		/* BCM7429_OP_* */
	__u32 flags;		/* Reserved (0) */

	/* Source surface (unused for SOLID_FILL/SOLID_OVER; A8 mask for SOLID_MASK_A8) */
	__u32 src_offset;	/* VRAM byte offset */
	__u32 src_pitch;	/* Bytes per row */
	__u32 src_fmt;		/* BCM7429_PIXFMT_* */
	__u16 src_x;
	__u16 src_y;

	/* Destination / output surface */
	__u32 dst_offset;	/* VRAM byte offset */
	__u32 dst_pitch;	/* Bytes per row */
	__u32 dst_fmt;		/* BCM7429_PIXFMT_* */
	__u16 dst_x;
	__u16 dst_y;

	/* Transfer dimensions */
	__u16 width;
	__u16 height;

	/* Fill/mask RGB color (0xAARRGGBB), 8-bit ROP3 (0 -> 0xCC SRCCOPY), blend mode */
	__u32 color;
	__u8  rop;
	__u8  blend_op;		/* BCM7429_BLEND_* (for OP_COMPOSITE) */
	__u16 reserved;
};

struct bcm7429_fb_blit_batch {
	__u64 ops_ptr;		/* Userspace pointer to struct bcm7429_fb_blit_op[count] */
	__u32 count;		/* 1 .. max_batch_ops */
	__u32 flags;		/* Reserved (0) */
};

/* Driver & M2MC capability discovery */
#define BCM7429_FB_CAP_M2MC		(1U << 0)
#define BCM7429_FB_CAP_CACHED_VRAM	(1U << 1)
#define BCM7429_FB_CAP_COMPOSITE	(1U << 2)
#define BCM7429_FB_CAP_SOLID_MASK_A8	(1U << 3)
#define BCM7429_FB_CAP_YUV_BLIT		(1U << 4)
#define BCM7429_FB_CAP_DMABUF_BLIT	(1U << 5)

struct bcm7429_fb_dmabuf_blit {
	__s32 dmabuf_fd;	/* Exported dma-buf fd (contiguous DMA memory) */
	__u32 src_offset;	/* Byte offset within dma-buf (usually 0) */
	__u32 src_pitch;	/* Source bytes per row */
	__u32 src_fmt;		/* BCM7429_PIXFMT_XRGB8888 / ARGB8888 / RGB565 */
	__u16 src_x;		/* Source rect X */
	__u16 src_y;		/* Source rect Y */
	__u32 dst_offset;	/* Destination VRAM byte offset */
	__u32 dst_pitch;	/* Destination bytes per row */
	__u32 dst_fmt;		/* BCM7429_PIXFMT_XRGB8888 / ARGB8888 / RGB565 */
	__u16 dst_x;		/* Destination rect X */
	__u16 dst_y;		/* Destination rect Y */
	__u16 width;		/* Copy width in pixels */
	__u16 height;		/* Copy height in pixels */
	__u32 flags;		/* Reserved (0) */
};

struct bcm7429_fb_yuv_blit {
	__u32 src_fmt;		/* BCM7429_PIXFMT_NV12 / NV21 / YUYV / UYVY */
	__u32 csc;		/* BCM7429_CSC_AUTO / BT709 / BT601 */
	__u32 y_offset;		/* VRAM byte offset of Y plane (or packed YUYV/UYVY) */
	__u32 y_pitch;		/* Bytes per row of Y (or packed) plane */
	__u32 uv_offset;	/* VRAM byte offset of UV plane (NV12/NV21 only) */
	__u32 uv_pitch;		/* Bytes per row of UV plane (NV12/NV21 only) */
	__u16 src_x;		/* Source crop rect X */
	__u16 src_y;		/* Source crop rect Y */
	__u16 src_w;		/* Source crop width (>= 2) */
	__u16 src_h;		/* Source crop height (>= 2) */
	__u32 dst_offset;	/* Destination VRAM byte offset */
	__u32 dst_pitch;	/* Destination bytes per row */
	__u32 dst_fmt;		/* BCM7429_PIXFMT_XRGB8888 or ARGB8888 */
	__u16 dst_x;		/* Destination rect X */
	__u16 dst_y;		/* Destination rect Y */
	__u16 dst_w;		/* Destination rect width (>= 2) */
	__u16 dst_h;		/* Destination rect height (>= 2) */
	__u32 flags;		/* Reserved (0) */
};

struct bcm7429_fb_caps {
	__u32 version;		/* UAPI version (1) */
	__u32 caps;		/* BCM7429_FB_CAP_* */
	__u32 vram_size;	/* Usable VRAM size in bytes (excluding RUL) */
	__u32 front_size;	/* Active frontbuffer size in bytes */
	__u32 max_batch_ops;	/* Maximum ops per BCM7429_FB_BLIT_BATCH */
	__u32 cache_line_size;	/* BMIPS5000 L2 cache line size (128) */
	__u32 reserved[2];
};

#define BCM7429_FB_SET_VIDEO_MODE	_IOWR('B', 0x01, struct bcm7429_fb_video_cfg)
#define BCM7429_FB_RESET_CONSOLE_MODE	_IO('B', 0x02)
#define BCM7429_FB_FLIP_BUFFER		_IOW('B', 0x03, struct bcm7429_fb_flip)
#define BCM7429_FB_GET_VIDEO_MODE	_IOR('B', 0x04, struct bcm7429_fb_video_cfg)
#define BCM7429_FB_SET_MFD0_VIDEO	_IOWR('B', 0x05, struct bcm7429_fb_mfd0_cfg)
#define BCM7429_FB_FLIP_MFD0		_IOW('B', 0x06, struct bcm7429_fb_mfd0_flip)
#define BCM7429_FB_FLUSH_RECT		_IOW('B', 0x07, struct bcm7429_fb_flush_rect)
#define BCM7429_FB_CACHE_SYNC		_IOW('B', 0x08, struct bcm7429_fb_cache_sync)
#define BCM7429_FB_BLIT_BATCH		_IOW('B', 0x09, struct bcm7429_fb_blit_batch)
#define BCM7429_FB_GET_CAPS		_IOR('B', 0x0a, struct bcm7429_fb_caps)
#define BCM7429_FB_YUV_BLIT		_IOW('B', 0x0b, struct bcm7429_fb_yuv_blit)
#define BCM7429_FB_DMABUF_BLIT		_IOW('B', 0x0c, struct bcm7429_fb_dmabuf_blit)

#endif /* _BCM7429_FB_UAPI_H */
