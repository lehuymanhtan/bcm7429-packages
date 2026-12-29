PKGNAME="wget"
PKGVER="1.25.0"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="GNU Wget network file retriever (HTTPS via OpenSSL)"
DEPENDS="bcm7429-core, openssl, zlib, pcre2"
BUILD_DEPENDS="pcre2"
SOURCE_URL="https://ftp.gnu.org/gnu/wget/wget-${PKGVER}.tar.gz"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --sysconfdir=/etc \
        --with-ssl=openssl \
        --with-zlib \
        --without-libpsl \
        --disable-iri \
        --without-libuuid \
        --without-cares \
        --disable-nls \
        --disable-pcre \
        --enable-pcre2
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}

CONFFILES="/etc/wgetrc"
