PKGNAME="iptables"
PKGVER="1.8.11"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="Linux IPv4/IPv6 packet filtering and NAT userspace tools (legacy + nft)"
DEPENDS="bcm7429-core, libmnl, libnftnl"
BUILD_DEPENDS="libmnl libnftnl"
SOURCE_URL="https://www.netfilter.org/projects/iptables/files/iptables-${PKGVER}.tar.xz"
NO_STAGING="1"

build() {
    ./configure \
        --host=mipsel-linux \
        --prefix=/usr \
        --sbindir=/usr/sbin \
        --sysconfdir=/etc \
        --disable-static \
        --enable-nftables \
        --enable-ipv4 \
        --enable-ipv6 \
        --disable-connlabel \
        --disable-bpf-compiler
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
