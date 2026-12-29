PKGNAME="alsa-utils"
PKGVER="1.2.13"
PKGREL="1"
PKG_SECTION="sound"
PKGDESC="ALSA command-line utilities (aplay, arecord, amixer, alsamixer)"
DEPENDS="bcm7429-core, alsa-lib, ncurses"
BUILD_DEPENDS="alsa-lib ncurses"
SOURCE_URL="https://www.alsa-project.org/files/pub/utils/alsa-utils-${PKGVER}.tar.bz2"

build() {
    ac_cv_prog_ncurses5_config=false \
    ac_cv_header_alsa_topology_h=no \
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --disable-nls \
        --disable-xmlto \
        --disable-rst2man \
        --disable-bat \
        --disable-alsaconf \
        --disable-alsaloop \
        --disable-alsatest \
        --with-curses=ncursesw
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
