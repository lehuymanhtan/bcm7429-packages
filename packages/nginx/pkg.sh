PKGNAME="nginx"
PKGVER="1.30.2"
PKGREL="1"
PKG_SECTION="net"
PKGDESC="High-performance HTTP server, reverse proxy, and FastCGI gateway"
DEPENDS="bcm7429-core, openssl, zlib, pcre2"
BUILD_DEPENDS="pcre2"
SOURCE_URL="https://nginx.org/download/nginx-${PKGVER}.tar.gz"
NO_STAGING="1"

build() {
    ngx_force_c_compiler=yes \
    ngx_force_c99_have_variadic_macros=yes \
    ngx_force_gcc_have_variadic_macros=yes \
    ngx_force_gcc_have_atomic=yes \
    ngx_force_have_epoll=yes \
    ngx_force_have_sendfile=yes \
    ngx_force_have_sendfile64=yes \
    ngx_force_have_pr_set_dumpable=yes \
    ngx_force_have_timer_event=yes \
    ngx_force_have_map_anon=yes \
    ngx_force_have_map_devzero=yes \
    ngx_force_have_sysvshm=yes \
    ngx_force_have_posix_sem=yes \
    ngx_force_have_libatomic=no \
    ./configure \
        --crossbuild=Linux::mipsel \
        --force-endianness=little \
        --with-cc=mipsel-linux-gcc \
        --with-cpp=mipsel-linux-gcc \
        --with-cc-opt="$CFLAGS $CPPFLAGS -D_FILE_OFFSET_BITS=64" \
        --with-ld-opt="$LDFLAGS" \
        --prefix=/usr \
        --conf-path=/etc/nginx/nginx.conf \
        --sbin-path=/usr/sbin/nginx \
        --pid-path=/var/run/nginx.pid \
        --lock-path=/var/lock/nginx.lock \
        --user=www-data \
        --group=www-data \
        --error-log-path=/var/log/nginx/error.log \
        --http-log-path=/var/log/nginx/access.log \
        --http-client-body-temp-path=/var/cache/nginx/client-body \
        --http-proxy-temp-path=/var/cache/nginx/proxy \
        --http-fastcgi-temp-path=/var/cache/nginx/fastcgi \
        --http-scgi-temp-path=/var/cache/nginx/scgi \
        --http-uwsgi-temp-path=/var/cache/nginx/uwsgi \
        --with-threads \
        --with-pcre \
        --with-http_ssl_module \
        --with-http_v2_module \
        --with-http_realip_module \
        --with-http_gzip_static_module \
        --with-http_stub_status_module \
        --with-stream \
        --with-stream_ssl_module
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
    install -d "$PKGDIR/var/log/nginx" "$PKGDIR/var/cache/nginx" "$PKGDIR/etc/nginx/conf.d"
    rm -rf "$PKGDIR/var/run" "$PKGDIR/var/lock"

    install -d "$PKGDIR/etc/init.d"
    cat > "$PKGDIR/etc/init.d/S50nginx" <<'EOF'
#!/bin/sh
NGINX=/usr/sbin/nginx
PIDFILE=/var/run/nginx.pid

case "$1" in
  start)
    echo "Starting nginx..."
    mkdir -p /var/log/nginx /var/cache/nginx /var/run /var/lock
    start-stop-daemon -S -x "$NGINX" -p "$PIDFILE"
    ;;
  stop)
    echo "Stopping nginx..."
    start-stop-daemon -K -x "$NGINX" -p "$PIDFILE" -o
    ;;
  reload|force-reload)
    "$NGINX" -s reload
    ;;
  restart)
    "$0" stop
    sleep 1
    "$0" start
    ;;
  *)
    echo "Usage: $0 {start|stop|restart|reload|force-reload}"
    exit 1
    ;;
esac
EOF
    chmod 0755 "$PKGDIR/etc/init.d/S50nginx"
}

CONFFILES="/etc/nginx/nginx.conf /etc/nginx/mime.types /etc/nginx/fastcgi_params"
