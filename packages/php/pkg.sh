PKGNAME="php"
PKGVER="8.4.7"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="PHP 8.4 scripting language (CLI, FPM, CGI with OpenSSL, cURL, SQLite3, XML)"
DEPENDS="bcm7429-core, openssl, zlib, libcurl, pcre2, sqlite3, libxml2"
BUILD_DEPENDS="pcre2 sqlite3 libxml2"
SOURCE_URL="https://www.php.net/distributions/php-${PKGVER}.tar.xz"
NO_STAGING="1"

build() {
    ac_cv_func_mprotect=yes \
    ac_cv_func_getaddrinfo=yes \
    ac_cv_c_bigendian_php=no \
    ac_cv_pwrite=yes \
    ac_cv_pread=yes \
    php_cv_cc_rpath=no \
    EXTRA_LIBS="-latomic" \
    ./configure \
        --build="$(gcc -dumpmachine)" \
        --host=mipsel-linux \
        --prefix=/usr \
        --sysconfdir=/etc/php \
        --localstatedir=/var \
        --with-config-file-path=/etc/php \
        --with-config-file-scan-dir=/etc/php/conf.d \
        --disable-all \
        --disable-rpath \
        --disable-phpdbg \
        --disable-opcache-jit \
        --without-pear \
        --enable-cli \
        --enable-fpm \
        --enable-cgi \
        --enable-ctype \
        --enable-filter \
        --enable-fileinfo \
        --enable-session \
        --enable-tokenizer \
        --enable-posix \
        --enable-sockets \
        --enable-phar \
        --enable-opcache \
        --enable-mbstring \
        --disable-mbregex \
        --enable-xml \
        --enable-dom \
        --enable-simplexml \
        --enable-xmlreader \
        --enable-xmlwriter \
        --enable-pdo \
        --with-pdo-sqlite \
        --with-sqlite3 \
        --with-libxml \
        --with-external-pcre \
        --with-openssl \
        --with-zlib \
        --with-curl
    make -j"$(nproc)"
}

package() {
    # Install SAPIs + shared extensions directly without executing target MIPS php for phar.phar
    make INSTALL_ROOT="$PKGDIR" install-cli install-fpm install-cgi install-modules

    install -d "$PKGDIR/etc/php/conf.d" "$PKGDIR/etc/php/php-fpm.d" "$PKGDIR/etc/init.d"
    install -Dm644 php.ini-production "$PKGDIR/etc/php/php.ini"
    if [[ -f "$PKGDIR/etc/php/php-fpm.conf.default" ]]; then
        cp "$PKGDIR/etc/php/php-fpm.conf.default" "$PKGDIR/etc/php/php-fpm.conf"
    fi
    if [[ -f "$PKGDIR/etc/php/php-fpm.d/www.conf.default" ]]; then
        sed -e 's/^user = .*/user = www-data/' \
            -e 's/^group = .*/group = www-data/' \
            "$PKGDIR/etc/php/php-fpm.d/www.conf.default" > "$PKGDIR/etc/php/php-fpm.d/www.conf"
    fi

    cat > "$PKGDIR/etc/init.d/S49php-fpm" <<'EOF'
#!/bin/sh
DAEMON=/usr/sbin/php-fpm
PIDFILE=/var/run/php-fpm.pid

case "$1" in
  start)
    echo "Starting php-fpm..."
    mkdir -p /var/run
    start-stop-daemon -S -x "$DAEMON" -p "$PIDFILE" -- --daemonize --pid "$PIDFILE"
    ;;
  stop)
    echo "Stopping php-fpm..."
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
    chmod 0755 "$PKGDIR/etc/init.d/S49php-fpm"
}

CONFFILES="/etc/php/php.ini /etc/php/php-fpm.conf /etc/php/php-fpm.d/www.conf"
