PKGNAME="7zip"
PKGVER="25.01"
PKGREL="1"
PKG_SECTION="utils"
PKGDESC="7-Zip file archiver (7zz / 7z) supporting 7z, zip, tar, xz, zstd, rar, iso"
DEPENDS="bcm7429-core"
PROVIDES="7z, p7zip"
SOURCE_URL="https://github.com/ip7z/7zip/releases/download/${PKGVER}/7z2501-src.tar.xz"
SOURCE_DIR="."
NO_STAGING="1"

build() {
    make -C CPP/7zip/Bundles/Alone2 -f makefile.gcc -j"$(nproc)" \
        CC=mipsel-linux-gcc \
        CXX=mipsel-linux-g++ \
        AR=mipsel-linux-ar \
        CFLAGS_WARN_WALL="-Wall -Wextra"
}

package() {
    install -Dm755 CPP/7zip/Bundles/Alone2/_o/7zz "$PKGDIR/usr/bin/7zz"
    ln -sf 7zz "$PKGDIR/usr/bin/7z"
    ln -sf 7zz "$PKGDIR/usr/bin/7za"
}
