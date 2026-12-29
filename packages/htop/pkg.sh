PKGNAME="htop"
PKGVER="3.4.1"
PKGREL="1"
PKG_SECTION="utils"
PKGDESC="Interactive process viewer"
DEPENDS="bcm7429-core, ncurses"
BUILD_DEPENDS="ncurses"
SOURCE_URL="https://github.com/htop-dev/htop/releases/download/${PKGVER}/htop-${PKGVER}.tar.xz"

build() {
    HTOP_NCURSES_CONFIG_SCRIPT=false \
    ac_cv_file__proc_stat=yes \
    ac_cv_file__proc_meminfo=yes \
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --disable-static \
        --disable-hwloc \
        --disable-capabilities \
        --disable-sensors \
        --enable-unicode
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
