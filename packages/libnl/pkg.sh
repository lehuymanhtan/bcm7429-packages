PKGNAME="libnl"
PKGVER="3.11.0"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="Netlink protocol library suite (libnl3)"
DEPENDS="bcm7429-core"
SOURCE_URL="https://github.com/thom311/libnl/releases/download/libnl3_11_0/libnl-${PKGVER}.tar.gz"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --sysconfdir=/etc \
        --disable-static \
        --disable-cli
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
