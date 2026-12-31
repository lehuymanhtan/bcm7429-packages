PKGNAME="xf86-video-bcm7429"
PKGVER="0.3.0"
PKGREL="1"
PKGDESC="X.Org EXA 2D + XVideo + RandR 1.2 hardware-accelerated video driver for Broadcom BCM7429 M2MC"
PKG_SECTION="xorg"
DEPENDS="bcm7429-core, xorg-server"
BUILD_DEPENDS="xorg"
NO_STAGING="1"
CONFFILES="/etc/X11/xorg.conf.d/05-bcm7429-m2mc.conf"

build() {
    cp -a "$PKG_RECIPE_DIR/src/." "$SRCDIR/"
    cd "$SRCDIR"
    make CC="${CC:-mipsel-linux-gcc}" \
         PKG_CONFIG="${PKG_CONFIG:-pkg-config}" \
         CFLAGS="${CFLAGS:--O2} -Wall -Wextra -Wno-unused-parameter -Werror"
}

package() {
    cd "$SRCDIR"
    make DESTDIR="$PKGDIR" install
    install -d "$PKGDIR/etc/X11/xorg.conf.d"
    install -m 0644 "$PKG_RECIPE_DIR/files/05-bcm7429-m2mc.conf" \
        "$PKGDIR/etc/X11/xorg.conf.d/05-bcm7429-m2mc.conf"
}
