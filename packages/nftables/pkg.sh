PKGNAME="nftables"
PKGVER="1.1.3"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="Netfilter nftables packet filtering and NAT userspace CLI (nft)"
DEPENDS="bcm7429-core, libmnl, libnftnl"
PROVIDES="nft"
BUILD_DEPENDS="libmnl libnftnl"
SOURCE_URL="https://www.netfilter.org/projects/nftables/files/nftables-${PKGVER}.tar.xz"
NO_STAGING="1"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --sbindir=/usr/sbin \
        --sysconfdir=/etc \
        --disable-static \
        --disable-man-doc \
        --disable-python \
        --with-mini-gmp \
        --without-cli
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install

    install -d "$PKGDIR/etc/init.d"
    cat > "$PKGDIR/etc/nftables.conf" <<'EOF'
#!/usr/sbin/nft -f
flush ruleset

table inet filter {
    chain input {
        type filter hook input priority 0; policy accept;
    }
    chain forward {
        type filter hook forward priority 0; policy accept;
    }
    chain output {
        type filter hook output priority 0; policy accept;
    }
}
EOF
    chmod 0644 "$PKGDIR/etc/nftables.conf"

    cat > "$PKGDIR/etc/init.d/S35nftables" <<'EOF'
#!/bin/sh
NFT=/usr/sbin/nft
CONF=/etc/nftables.conf

case "$1" in
  start|reload|restart)
    modprobe nf_tables 2>/dev/null || true
    if [ -f "$CONF" ]; then
      echo "Loading nftables ruleset..."
      "$NFT" -f "$CONF"
    fi
    ;;
  stop)
    echo "Flushing nftables ruleset..."
    "$NFT" flush ruleset 2>/dev/null || true
    ;;
  *)
    echo "Usage: $0 {start|stop|restart|reload}"
    exit 1
    ;;
esac
EOF
    chmod 0755 "$PKGDIR/etc/init.d/S35nftables"
}

CONFFILES="/etc/nftables.conf"
