PKGNAME="pcre2"
PKGVER="10.45"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="Perl Compatible Regular Expressions library (v2)"
DEPENDS="bcm7429-core"
SOURCE_URL="https://github.com/PCRE2Project/pcre2/releases/download/pcre2-${PKGVER}/pcre2-${PKGVER}.tar.bz2"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --enable-pcre2-16 \
        --enable-pcre2-32 \
        --disable-static
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
