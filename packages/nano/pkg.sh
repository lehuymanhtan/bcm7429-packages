PKGNAME="nano"
PKGVER="8.3"
PKGREL="1"
PKG_SECTION="editors"
PKGDESC="Small, friendly text editor"
DEPENDS="bcm7429-core, ncurses"
BUILD_DEPENDS="ncurses"
SOURCE_URL="https://www.nano-editor.org/dist/v8/nano-${PKGVER}.tar.xz"

build() {
    ac_cv_prog_NCURSESW_CONFIG=false \
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --enable-utf8 \
        --disable-nls \
        --disable-libmagic \
        --disable-speller
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
