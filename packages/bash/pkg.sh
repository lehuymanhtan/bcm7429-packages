PKGNAME="bash"
PKGVER="5.2.37"
PKGREL="1"
PKG_SECTION="shells"
PKGDESC="GNU Bourne Again SHell"
DEPENDS="bcm7429-core, ncurses"
BUILD_DEPENDS="ncurses"
SOURCE_URL="https://ftp.gnu.org/gnu/bash/bash-${PKGVER}.tar.gz"

build() {
    bash_cv_wcwidth_broken=no \
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --bindir=/bin \
        --without-bash-malloc \
        --with-curses \
        --disable-nls
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
    rm -rf "$PKGDIR/usr/lib/bash"
}
