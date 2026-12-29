PKGNAME="vnstat"
PKGVER="2.13"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="Console-based network traffic monitor (vnstat + vnstatd with SQLite backend)"
DEPENDS="bcm7429-core, sqlite3"
BUILD_DEPENDS="sqlite3"
SOURCE_URL="https://humdi.net/vnstat/vnstat-${PKGVER}.tar.gz"
NO_STAGING="1"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --sysconfdir=/etc \
        --localstatedir=/var \
        --disable-extra-paths \
        --disable-image-output
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
    install -d "$PKGDIR/var/lib/vnstat" "$PKGDIR/etc/init.d"

    cat > "$PKGDIR/etc/init.d/S55vnstatd" <<'EOF'
#!/bin/sh
DAEMON=/usr/sbin/vnstatd
PIDFILE=/var/run/vnstatd.pid

case "$1" in
  start)
    echo "Starting vnstatd..."
    mkdir -p /var/lib/vnstat /var/run
    start-stop-daemon -S -x "$DAEMON" -p "$PIDFILE" -- -d -p "$PIDFILE"
    ;;
  stop)
    echo "Stopping vnstatd..."
    start-stop-daemon -K -p "$PIDFILE" -o
    ;;
  restart|reload)
    "$0" stop
    sleep 1
    "$0" start
    ;;
  *)
    echo "Usage: $0 {start|stop|restart|reload}"
    exit 1
    ;;
esac
EOF
    chmod 0755 "$PKGDIR/etc/init.d/S55vnstatd"
}

CONFFILES="/etc/vnstat.conf"
