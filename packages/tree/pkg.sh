PKGNAME="tree"
PKGVER="2.2.1"
PKGREL="1"
PKG_SECTION="utils"
PKGDESC="Recursive directory listing command"
DEPENDS="bcm7429-core"
SOURCE_URL="https://gitlab.com/OldManProgrammer/unix-tree/-/archive/${PKGVER}/unix-tree-${PKGVER}.tar.gz"

build() {
    make CC=mipsel-linux-gcc CFLAGS="-O2 -Wall -fomit-frame-pointer" LDFLAGS="$LDFLAGS"
}

package() {
    install -Dm755 tree "$PKGDIR/usr/bin/tree"
}
