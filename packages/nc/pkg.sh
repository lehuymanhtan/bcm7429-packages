PKGNAME="nc"
PKGVER="7.95"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="Nmap Ncat feature-rich netcat (TLS, UDP, -k, -e; cleanly overrides BusyBox nc)"
DEPENDS="bcm7429-core, openssl, zlib"
PROVIDES="ncat, netcat"
SOURCE_URL="https://nmap.org/dist/nmap-${PKGVER}.tar.bz2"
NO_STAGING="1"

build() {
    ./configure \
        --build="$(gcc -dumpmachine)" \
        --host=mipsel-linux \
        --prefix=/usr \
        --with-openssl="$SYSROOT/usr" \
        --without-nmap \
        --without-nping \
        --without-zenmap \
        --without-ndiff \
        --without-liblua \
        --without-libpcap \
        --without-pcre \
        --with-libdnet=included
    make -j"$(nproc)" build-ncat
}

package() {
    install -Dm755 ncat/ncat "$PKGDIR/usr/bin/ncat"
    install -d "$PKGDIR/usr/local/bin"
    ln -sf /usr/bin/ncat "$PKGDIR/usr/local/bin/nc"
}
