PKGNAME="tmux"
PKGVER="3.5a"
PKGREL="2"
PKG_SECTION="utils"
PKGDESC="Terminal multiplexer"
# tmux 3.x requires a compiled UTF-8 locale in /usr/lib/locale
DEPENDS="bcm7429-core, libevent, ncurses, locales"
BUILD_DEPENDS="libevent ncurses"
SOURCE_URL="https://github.com/tmux/tmux/releases/download/${PKGVER}/tmux-${PKGVER}.tar.gz"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --disable-static \
        --disable-jemalloc \
        --disable-systemd \
        --disable-utf8proc
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
