PKGNAME="wireless-regdb"
PKGVER="2025.02.20"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="Central Regulatory Domain Database for Linux cfg80211"
DEPENDS="bcm7429-core"
SOURCE_URL="https://mirrors.edge.kernel.org/pub/software/network/wireless-regdb/wireless-regdb-${PKGVER}.tar.xz"

build() {
    : # Pre-signed binary regulatory database
}

package() {
    install -Dm644 regulatory.db     "$PKGDIR/lib/firmware/regulatory.db"
    install -Dm644 regulatory.db.p7s "$PKGDIR/lib/firmware/regulatory.db.p7s"
}
