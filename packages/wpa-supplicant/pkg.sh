PKGNAME="wpa-supplicant"
PKGVER="2.11"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="WPA/WPA2/WPA3 Wi-Fi supplicant (nl80211 + OpenSSL)"
DEPENDS="bcm7429-core, libnl, openssl"
BUILD_DEPENDS="libnl"
SOURCE_URL="https://w1.fi/releases/wpa_supplicant-${PKGVER}.tar.gz"

build() {
    cd wpa_supplicant
    cat > .config <<EOF
CONFIG_DRIVER_NL80211=y
CONFIG_LIBNL32=y
CONFIG_TLS=openssl
CONFIG_CTRL_IFACE=y
CONFIG_BACKEND=file
CONFIG_IEEE80211N=y
CONFIG_IEEE80211AC=y
CONFIG_IEEE80211W=y
CONFIG_SAE=y
CONFIG_OWE=y
CONFIG_PKCS12=y
CONFIG_SMARTCARD=n
CONFIG_WPS=y
CONFIG_NO_DBUS=y
CFLAGS += -I${SYSROOT}/usr/include/libnl3
LIBS += -L${SYSROOT}/usr/lib
EOF
    make -j"$(nproc)" \
        CC=mipsel-linux-gcc \
        PKG_CONFIG="$PKG_CONFIG" \
        BINDIR=/usr/sbin \
        LIBDIR=/usr/lib \
        INCDIR=/usr/include \
        wpa_supplicant wpa_cli wpa_passphrase
}

package() {
    cd wpa_supplicant
    install -Dm755 wpa_supplicant "$PKGDIR/usr/sbin/wpa_supplicant"
    install -Dm755 wpa_cli        "$PKGDIR/usr/sbin/wpa_cli"
    install -Dm755 wpa_passphrase "$PKGDIR/usr/bin/wpa_passphrase"
    install -d "$PKGDIR/etc/wpa_supplicant"
    cat > "$PKGDIR/etc/wpa_supplicant/wpa_supplicant.conf" <<'EOF'
ctrl_interface=/var/run/wpa_supplicant
update_config=1
EOF
}

CONFFILES="/etc/wpa_supplicant/wpa_supplicant.conf"
