PKGNAME="libnftnl"
PKGVER="1.2.9"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="Low-level netlink programming interface to the nf_tables subsystem"
DEPENDS="bcm7429-core, libmnl"
BUILD_DEPENDS="libmnl"
SOURCE_URL="https://www.netfilter.org/projects/libnftnl/files/libnftnl-${PKGVER}.tar.xz"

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
