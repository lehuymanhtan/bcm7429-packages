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
    bash_cv_getcwd_malloc=yes \
    bash_cv_job_control_missing=present \
    bash_cv_sys_named_pipes=present \
    bash_cv_func_sigsetjmp=present \
    bash_cv_printf_a_format=yes \
    bash_cv_getenv_redef=yes \
    CFLAGS="$CFLAGS -std=gnu17" \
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
