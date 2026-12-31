PKGNAME="neofetch"
PKGVER="7.1.0"
PKGREL="1"
PKG_SECTION="utils"
PKGDESC="Command-line system information tool written in Bash"
DEPENDS="bcm7429-core, bash"
NO_STRIP="1"
NO_STAGING="1"
SOURCE_URL="https://github.com/dylanaraps/neofetch/archive/refs/tags/${PKGVER}.tar.gz"

build() {
    : # Pure Bash script
}

package() {
    make DESTDIR="$PKGDIR" PREFIX=/usr install
}
