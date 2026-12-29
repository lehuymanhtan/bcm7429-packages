PKGNAME="python3"
PKGVER="3.14.11"
PKGREL="1"
PKG_SECTION="system"
PKGDESC="Python 3.14 programming language with bundled pip"
DEPENDS="bcm7429-core, openssl, zlib, xz, zstd, ncurses, sqlite3, bzip2, libffi, expat"
PROVIDES="python, pip, python3-pip"
BUILD_DEPENDS="ncurses sqlite3 bzip2 libffi expat"
SOURCE_URL="https://www.python.org/ftp/python/${PKGVER}/Python-${PKGVER}.tar.xz"
NO_STAGING="1"

build() {
    ac_cv_file__dev_ptmx=yes \
    ac_cv_file__dev_ptc=no \
    ac_cv_buggy_getaddrinfo=no \
    ac_cv_have_long_long_format=yes \
    ./configure \
        --build="$(gcc -dumpmachine)" \
        --host=mipsel-linux \
        --prefix=/usr \
        --with-build-python=/opt/bcm7429-sdk/bin/python3 \
        --enable-shared \
        --enable-ipv6 \
        --with-system-expat \
        --with-openssl="$SYSROOT/usr" \
        --with-ensurepip=no \
        --disable-test-modules
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install

    local pyver_mm="${PKGVER%.*}"

    # Unpack bundled pip wheel directly (avoids executing target MIPS binary on x86_64 host)
    local site_pkg="$PKGDIR/usr/lib/python${pyver_mm}/site-packages"
    mkdir -p "$site_pkg"
    local pip_whl
    pip_whl="$(find Lib/ensurepip/_bundled -maxdepth 1 -name 'pip-*.whl' | head -n 1)"
    if [[ -n "$pip_whl" ]]; then
        /opt/bcm7429-sdk/bin/python3 -m zipfile -e "$pip_whl" "$site_pkg"
        cat > "$PKGDIR/usr/bin/pip3" <<'EOF'
#!/usr/bin/env python3
import sys
from pip._internal.cli.main import main
if __name__ == "__main__":
    sys.exit(main())
EOF
        chmod 0755 "$PKGDIR/usr/bin/pip3"
        ln -sf pip3 "$PKGDIR/usr/bin/pip${pyver_mm}"
        ln -sf pip3 "$PKGDIR/usr/bin/pip"
    fi

    # Convenience python -> python3 symlink
    ln -sf python3 "$PKGDIR/usr/bin/python"

    # Trim tests, GUI stdlib, and redundant wheel copy to save eMMC space
    rm -rf \
        "$PKGDIR/usr/lib/python${pyver_mm}/test" \
        "$PKGDIR/usr/lib/python${pyver_mm}/idlelib" \
        "$PKGDIR/usr/lib/python${pyver_mm}/tkinter" \
        "$PKGDIR/usr/lib/python${pyver_mm}/turtledemo" \
        "$PKGDIR/usr/lib/python${pyver_mm}/ensurepip/_bundled"
}
