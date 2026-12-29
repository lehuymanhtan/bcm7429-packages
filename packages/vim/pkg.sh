PKGNAME="vim"
PKGVER="9.1.1000"
PKGREL="1"
PKG_SECTION="editors"
PKGDESC="Vi IMproved text editor"
DEPENDS="bcm7429-core, ncurses"
BUILD_DEPENDS="ncurses"
SOURCE_URL="https://github.com/vim/vim/archive/refs/tags/v${PKGVER}.tar.gz"

build() {
    vim_cv_toupper_broken=no \
    vim_cv_terminfo=yes \
    vim_cv_tgetent=zero \
    vim_cv_tty_group=world \
    vim_cv_tty_mode=0620 \
    vim_cv_getcwd_broken=no \
    vim_cv_stat_ignores_slash=yes \
    vim_cv_memmove_handles_overlap=yes \
    ac_cv_sizeof_int=4 \
    ac_cv_small_wchar_t=no \
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --with-features=normal \
        --with-tlib=ncursesw \
        --enable-gui=no \
        --without-x \
        --disable-acl \
        --disable-nls \
        --disable-gpm \
        --disable-selinux \
        --disable-sysmouse
    make -j"$(nproc)" STRIP=true
}

package() {
    make DESTDIR="$PKGDIR" STRIP=true install
    ln -sf vim "$PKGDIR/usr/bin/vi"
}
