PKGNAME="dhcpcd"
PKGVER="10.2.2"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="RFC2131 compliant DHCP / IPv6RA client daemon"
DEPENDS="bcm7429-core"
SOURCE_URL="https://github.com/NetworkConfiguration/dhcpcd/releases/download/v${PKGVER}/dhcpcd-${PKGVER}.tar.xz"

build() {
    CC=mipsel-linux-gcc \
    ./configure \
        --os=linux \
        --prefix=/usr \
        --libexecdir=/lib/dhcpcd \
        --sysconfdir=/etc \
        --dbdir=/var/lib/dhcpcd \
        --rundir=/var/run \
        --disable-privsep \
        --without-udev
    make -j"$(nproc)" BINMODE=755 all
}

package() {
    make DESTDIR="$PKGDIR" BINMODE=755 install
}

CONFFILES="/etc/dhcpcd.conf"
