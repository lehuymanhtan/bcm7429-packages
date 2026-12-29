PKGNAME="alsa-lib"
PKGVER="1.2.13"
PKGREL="1"
PKG_SECTION="sound"
PKGDESC="Advanced Linux Sound Architecture (ALSA) userspace library"
DEPENDS="bcm7429-core"
SOURCE_URL="https://www.alsa-project.org/files/pub/lib/alsa-lib-${PKGVER}.tar.bz2"

build() {
    ./configure \
        --host=mipsel-linux \
        --with-sysroot="$SYSROOT" \
        --prefix=/usr \
        --enable-static=no \
        --disable-python \
        --disable-old-symbols \
        --disable-topology \
        --with-configdir=/usr/share/alsa
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
    install -d "$PKGDIR/etc"
    cat > "$PKGDIR/etc/asound.conf" <<'EOF'
pcm.!default {
    type hw
    card 0
}

ctl.!default {
    type hw
    card 0
}
EOF
}

CONFFILES="/etc/asound.conf"
