PKGNAME="libevent"
PKGVER="2.1.12"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="Asynchronous event notification library"
DEPENDS="bcm7429-core, openssl"
SOURCE_URL="https://github.com/libevent/libevent/releases/download/release-${PKGVER}-stable/libevent-${PKGVER}-stable.tar.gz"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --disable-static \
        --disable-samples \
        --disable-libevent-regress
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
