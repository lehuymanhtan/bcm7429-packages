PKGNAME="frp"
PKGVER="0.62.1"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="Fast reverse proxy (frpc client & frps server, static mipsle)"
DEPENDS="bcm7429-core"
SOURCE_URL="https://github.com/fatedier/frp/releases/download/v${PKGVER}/frp_${PKGVER}_linux_mipsle.tar.gz"
NO_STRIP="1"
NO_STAGING="1"

build() {
    # Official static Go linux_mipsle release binary; nothing to compile
    true
}

package() {
    install -Dm755 frpc "$PKGDIR/usr/bin/frpc"
    install -Dm755 frps "$PKGDIR/usr/bin/frps"
    install -Dm644 frpc.toml "$PKGDIR/etc/frp/frpc.toml"
    install -Dm644 frps.toml "$PKGDIR/etc/frp/frps.toml"
}

CONFFILES="/etc/frp/frpc.toml /etc/frp/frps.toml"
