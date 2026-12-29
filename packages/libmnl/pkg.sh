PKGNAME="libmnl"
PKGVER="1.0.5"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="Minimalistic user-space library oriented to Netlink developers"
DEPENDS="bcm7429-core"
SOURCE_URL="https://www.netfilter.org/projects/libmnl/files/libmnl-${PKGVER}.tar.bz2"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --disable-static
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
