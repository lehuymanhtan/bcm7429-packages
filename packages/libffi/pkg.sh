PKGNAME="libffi"
PKGVER="3.4.8"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="Portable Foreign Function Interface library"
DEPENDS="bcm7429-core"
SOURCE_URL="https://github.com/libffi/libffi/releases/download/v${PKGVER}/libffi-${PKGVER}.tar.gz"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --disable-static \
        --disable-docs
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
