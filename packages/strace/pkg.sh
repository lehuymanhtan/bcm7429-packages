PKGNAME="strace"
PKGVER="6.13"
PKGREL="1"
PKG_SECTION="devel"
PKGDESC="Linux diagnostic, debugging and instructional syscall tracer"
DEPENDS="bcm7429-core"
SOURCE_URL="https://github.com/strace/strace/releases/download/v${PKGVER}/strace-${PKGVER}.tar.xz"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --enable-mpers=no \
        --without-libunwind \
        --without-libiberty
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
