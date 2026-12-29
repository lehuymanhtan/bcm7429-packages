PKGNAME="bzip2"
PKGVER="1.0.8"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="High-quality block-sorting file compressor and libbz2"
DEPENDS="bcm7429-core"
SOURCE_URL="https://sourceware.org/pub/bzip2/bzip2-${PKGVER}.tar.gz"

build() {
    make -f Makefile-libbz2_so -j"$(nproc)" \
        CC=mipsel-linux-gcc \
        CFLAGS="-fPIC -O2 -D_FILE_OFFSET_BITS=64"
    make -j"$(nproc)" \
        CC=mipsel-linux-gcc \
        AR=mipsel-linux-ar \
        RANLIB=mipsel-linux-ranlib \
        CFLAGS="-O2 -D_FILE_OFFSET_BITS=64" \
        libbz2.a bzip2 bzip2recover
}

package() {
    install -Dm755 bzip2 "$PKGDIR/usr/bin/bzip2"
    install -Dm755 bzip2recover "$PKGDIR/usr/bin/bzip2recover"
    ln -sf bzip2 "$PKGDIR/usr/bin/bunzip2"
    ln -sf bzip2 "$PKGDIR/usr/bin/bzcat"

    install -Dm755 "libbz2.so.${PKGVER}" "$PKGDIR/usr/lib/libbz2.so.${PKGVER}"
    ln -sf "libbz2.so.${PKGVER}" "$PKGDIR/usr/lib/libbz2.so.1.0"
    ln -sf "libbz2.so.${PKGVER}" "$PKGDIR/usr/lib/libbz2.so.1"
    ln -sf "libbz2.so.${PKGVER}" "$PKGDIR/usr/lib/libbz2.so"

    install -Dm644 bzlib.h "$PKGDIR/usr/include/bzlib.h"
    install -d "$PKGDIR/usr/lib/pkgconfig"
    cat > "$PKGDIR/usr/lib/pkgconfig/bzip2.pc" <<EOF
prefix=/usr
exec_prefix=\${prefix}
libdir=\${exec_prefix}/lib
includedir=\${prefix}/include

Name: bzip2
Description: Lossless, block-sorting data compression
Version: ${PKGVER}
Libs: -L\${libdir} -lbz2
Cflags: -I\${includedir}
EOF
}
