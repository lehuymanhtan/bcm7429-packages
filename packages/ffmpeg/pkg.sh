PKGNAME="ffmpeg"
PKGVER="7.1.1"
PKGREL="2"
PKG_SECTION="media"
PKGDESC="Complete cross-platform multimedia framework (ffmpeg, ffprobe, libav*)"
DEPENDS="bcm7429-core, openssl, zlib, xz, bzip2, alsa-lib"
BUILD_DEPENDS="alsa-lib bzip2"
SOURCE_URL="https://ffmpeg.org/releases/ffmpeg-${PKGVER}.tar.xz"

build() {
    ./configure \
        --prefix=/usr \
        --enable-cross-compile \
        --cross-prefix=mipsel-linux- \
        --arch=mips \
        --cpu=mips32 \
        --target-os=linux \
        --pkg-config="$PKG_CONFIG" \
        --sysroot="$SYSROOT" \
        --extra-cflags="$CFLAGS -I${SYSROOT}/usr/include" \
        --extra-ldflags="$LDFLAGS -L${SYSROOT}/usr/lib" \
        --disable-mips32r2 \
        --disable-mips32r5 \
        --disable-mips32r6 \
        --disable-mipsdsp \
        --disable-mipsdspr2 \
        --disable-msa \
        --disable-loongson2 \
        --disable-loongson3 \
        --disable-mmi \
        --enable-shared \
        --disable-static \
        --disable-debug \
        --disable-doc \
        --disable-htmlpages \
        --disable-manpages \
        --disable-podpages \
        --disable-txtpages \
        --enable-openssl \
        --enable-zlib \
        --enable-bzlib \
        --enable-lzma \
        --enable-alsa \
        --disable-xlib \
        --disable-libxcb \
        --disable-sdl2 \
        --disable-vulkan
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
