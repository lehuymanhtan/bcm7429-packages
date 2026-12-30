PKGNAME="chrony"
PKGVER="4.8"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="Lightweight NTP client and daemon (chronyd + chronyc) for automatic clock sync"
DEPENDS="bcm7429-core"
PROVIDES="ntp, ntpd"
SOURCE_URL="https://chrony-project.org/releases/chrony-${PKGVER}.tar.gz"
NO_STAGING="1"

build() {
    CC=mipsel-linux-gcc \
    ./configure \
        --host-system=Linux \
        --host-machine=mipsel \
        --prefix=/usr \
        --sysconfdir=/etc \
        --localstatedir=/var \
        --disable-privdrop \
        --without-libcap \
        --without-seccomp \
        --without-editline \
        --disable-readline \
        --without-nettle \
        --without-gnutls \
        --without-nss \
        --without-tomcrypt \
        --without-aes-gcm-siv \
        --disable-debug
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
    install -d "$PKGDIR/etc/init.d" "$PKGDIR/var/lib/chrony" "$PKGDIR/var/run/chrony"

    cat > "$PKGDIR/etc/chrony.conf" <<'EOF'
# BCM7429 default NTP configuration (handles RTC-less cold boots from 1970)
pool pool.ntp.org iburst
driftfile /var/lib/chrony/drift
makestep 1.0 -1
EOF
    chmod 0644 "$PKGDIR/etc/chrony.conf"

    cat > "$PKGDIR/etc/init.d/S49chronyd" <<'EOF'
#!/bin/sh
DAEMON=/usr/sbin/chronyd
PIDFILE=/var/run/chrony/chronyd.pid

case "$1" in
  start)
    echo "Starting chronyd..."
    mkdir -p /var/lib/chrony /var/run/chrony
    start-stop-daemon -S -x "$DAEMON" -p "$PIDFILE"
    ;;
  stop)
    echo "Stopping chronyd..."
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
    chmod 0755 "$PKGDIR/etc/init.d/S49chronyd"
}

CONFFILES="/etc/chrony.conf"
