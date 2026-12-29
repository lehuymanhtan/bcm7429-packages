PKGNAME="expat"
PKGVER="2.8.1"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="Stream-oriented XML parser library in C"
DEPENDS="bcm7429-core"
SOURCE_URL="https://github.com/libexpat/libexpat/releases/download/R_2_8_1/expat-${PKGVER}.tar.xz"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --disable-static \
        --without-docbook \
        --without-examples \
        --without-tests
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
