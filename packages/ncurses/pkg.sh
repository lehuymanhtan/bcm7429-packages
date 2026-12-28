PKGNAME="ncurses"
PKGVER="6.5"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="System V Release 4.0 curses emulation library (wide-char)"
DEPENDS="bcm7429-core"
SOURCE_URL="https://ftp.gnu.org/gnu/ncurses/ncurses-${PKGVER}.tar.gz"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --with-build-cc=gcc \
        --with-shared \
        --without-normal \
        --without-debug \
        --without-cxx-binding \
        --without-ada \
        --without-tests \
        --disable-stripping \
        --enable-widec \
        --enable-overwrite \
        --enable-pc-files \
        --with-pkg-config-libdir=/usr/lib/pkgconfig
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
    # Provide non-wide compatibility symlinks & pkg-config aliases
    for lib in ncurses form panel menu; do
        ln -sf "lib${lib}w.so.6" "$PKGDIR/usr/lib/lib${lib}.so.6"
        ln -sf "lib${lib}w.so"   "$PKGDIR/usr/lib/lib${lib}.so"
        if [[ -f "$PKGDIR/usr/lib/pkgconfig/${lib}w.pc" ]]; then
            ln -sf "${lib}w.pc" "$PKGDIR/usr/lib/pkgconfig/${lib}.pc"
        fi
    done
    ln -sf libncursesw.so.6 "$PKGDIR/usr/lib/libtinfo.so.6"
    ln -sf libncursesw.so   "$PKGDIR/usr/lib/libtinfo.so"
}
