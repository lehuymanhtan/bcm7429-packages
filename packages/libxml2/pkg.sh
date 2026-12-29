PKGNAME="libxml2"
PKGVER="2.15.3"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="XML C parser and toolkit"
DEPENDS="bcm7429-core, zlib"
SOURCE_URL="https://download.gnome.org/sources/libxml2/2.15/libxml2-${PKGVER}.tar.xz"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --disable-static \
        --without-python \
        --without-lzma \
        --with-zlib
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
