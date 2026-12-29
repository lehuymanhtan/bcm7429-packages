PKGNAME="fish"
PKGVER="3.7.1"
PKGREL="1"
PKG_SECTION="shells"
PKGDESC="Friendly Interactive SHell (C++11 3.7 LTS release for MIPS32r1)"
DEPENDS="bcm7429-core, ncurses, pcre2"
BUILD_DEPENDS="ncurses pcre2"
SOURCE_URL="https://github.com/fish-shell/fish-shell/releases/download/${PKGVER}/fish-${PKGVER}.tar.xz"

build() {
    cmake -B build -G Ninja \
        -DCMAKE_SYSTEM_NAME=Linux \
        -DCMAKE_SYSTEM_PROCESSOR=mipsel \
        -DCMAKE_C_COMPILER=mipsel-linux-gcc \
        -DCMAKE_CXX_COMPILER=mipsel-linux-g++ \
        -DCMAKE_SYSROOT="$SYSROOT" \
        -DCMAKE_FIND_ROOT_PATH="$SYSROOT" \
        -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
        -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
        -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
        -DCMAKE_INSTALL_PREFIX=/usr \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_DOCS=OFF \
        -DWITH_GETTEXT=OFF \
        -DCURSES_NEED_WIDE=TRUE \
        -DCURSES_INCLUDE_PATH="$SYSROOT/usr/include" \
        -DCURSES_CURSES_LIBRARY="$SYSROOT/usr/lib/libncursesw.so" \
        -DCURSES_NCURSES_LIBRARY="$SYSROOT/usr/lib/libncursesw.so" \
        -DCURSES_HAVE_CURSES_H=1 \
        -DCURSES_HAVE_NCURSES_H=1 \
        -DHAVE_TERM_H=1
    cmake --build build -j"$(nproc)"
}

package() {
    DESTDIR="$PKGDIR" cmake --install build
}
