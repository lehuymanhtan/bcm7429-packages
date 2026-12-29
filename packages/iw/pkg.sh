PKGNAME="iw"
PKGVER="6.9"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="nl80211 based CLI configuration utility for wireless devices"
DEPENDS="bcm7429-core, libnl"
BUILD_DEPENDS="libnl"
SOURCE_URL="https://www.kernel.org/pub/software/network/iw/iw-${PKGVER}.tar.xz"

build() {
    make -j"$(nproc)" \
        CC=mipsel-linux-gcc \
        PKG_CONFIG="$PKG_CONFIG" \
        CFLAGS="$CFLAGS -I${SYSROOT}/usr/include/libnl3" \
        LDFLAGS="$LDFLAGS" \
        V=1
}

package() {
    install -Dm755 iw "$PKGDIR/usr/sbin/iw"
}
