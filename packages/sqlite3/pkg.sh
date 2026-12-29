PKGNAME="sqlite3"
PKGVER="3.49.1"
PKGREL="1"
PKG_SECTION="libs"
PKGDESC="SQLite 3 embedded SQL database library and CLI"
DEPENDS="bcm7429-core, zlib"
SOURCE_URL="https://www.sqlite.org/2025/sqlite-autoconf-3490100.tar.gz"

build() {
    CFLAGS="$CFLAGS -DSQLITE_ENABLE_FTS4 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_RTREE -DSQLITE_ENABLE_COLUMN_METADATA" \
    ./configure \
        --build="$(gcc -dumpmachine)" \
        --host=mipsel-linux \
        --prefix=/usr \
        --sysroot="$SYSROOT" \
        --disable-static \
        --disable-rpath \
        --disable-readline \
        --soname=legacy
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
