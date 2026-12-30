PKGNAME="locales"
PKGVER="2.41"
PKGREL="1"
PKG_SECTION="system"
PKGDESC="GNU libc locales, full i18n data, locale-gen, iconv/gconv modules, and precompiled UTF-8 locales"
DEPENDS="bcm7429-core"
PROVIDES="glibc-locales, locales-utf8"
NO_STAGING="1"
CONFFILES="/etc/locale.gen /etc/locale.conf /etc/profile.d/locale.sh"
SOURCE_URL="https://ftp.gnu.org/gnu/glibc/glibc-${PKGVER}.tar.xz"

# Default UTF-8 locales precompiled into /usr/lib/locale/locale-archive at build time.
# Users can enable any additional locale in /etc/locale.gen and run `locale-gen`.
DEFAULT_LOCALES=(
    "en_US.UTF-8 UTF-8"
    "en_GB.UTF-8 UTF-8"
    "vi_VN UTF-8"
    "vi_VN.UTF-8 UTF-8"
    "zh_CN.UTF-8 UTF-8"
    "ja_JP.UTF-8 UTF-8"
    "ko_KR.UTF-8 UTF-8"
    "de_DE.UTF-8 UTF-8"
    "fr_FR.UTF-8 UTF-8"
    "es_ES.UTF-8 UTF-8"
    "ru_RU.UTF-8 UTF-8"
    "pt_BR.UTF-8 UTF-8"
)

build() {
    # All locale definitions and charmaps are compiled in package() using host localedef
    # with --little-endian for mips32el; target MIPS32EL glibc utilities & gconv modules
    # are copied from the matching Bootlin glibc 2.41 SDK sysroot.
    command -v localedef >/dev/null 2>&1 || {
        echo "ERROR: host localedef not found in PATH" >&2
        exit 1
    }
    echo ">>> Using host localedef: $(localedef --version | head -n 1)"
}

package() {
    # 1. Install full glibc i18n source data (all ~350 locales + charmaps + repertoiremaps)
    install -d \
        "$PKGDIR/usr/share/i18n/locales" \
        "$PKGDIR/usr/share/i18n/charmaps" \
        "$PKGDIR/usr/share/locale" \
        "$PKGDIR/usr/lib/locale" \
        "$PKGDIR/usr/bin" \
        "$PKGDIR/usr/sbin" \
        "$PKGDIR/etc/profile.d" \
        "$PKGDIR/usr/share/fish/vendor_conf.d"

    cp -a "$PWD/localedata/locales/." "$PKGDIR/usr/share/i18n/locales/"
    cp -a "$PWD/localedata/charmaps/." "$PKGDIR/usr/share/i18n/charmaps/"
    if [[ -d "$PWD/localedata/repertoiremaps" ]]; then
        install -d "$PKGDIR/usr/share/i18n/repertoiremaps"
        cp -a "$PWD/localedata/repertoiremaps/." "$PKGDIR/usr/share/i18n/repertoiremaps/"
    fi
    install -m 0644 "$PWD/localedata/SUPPORTED" "$PKGDIR/usr/share/i18n/SUPPORTED"
    ALIAS_ARGS=()
    if [[ -f "$PWD/intl/locale.alias" ]]; then
        install -m 0644 "$PWD/intl/locale.alias" "$PKGDIR/usr/share/locale/locale.alias"
        ALIAS_ARGS=(-A "$PWD/intl/locale.alias")
    fi

    # Compress charmaps (glibc localedef reads .gz charmaps transparently, saving ~5.5 MB)
    find "$PKGDIR/usr/share/i18n/charmaps" -type f ! -name '*.gz' -exec gzip -9 -n {} +

    # 2. Install MIPS32EL target glibc locale/iconv binaries & gconv modules from SDK sysroot
    for bin in locale localedef iconv; do
        if [[ -x "$SYSROOT/usr/bin/$bin" ]]; then
            echo ">>> Installing target utility from sysroot: /usr/bin/$bin"
            install -m 0755 "$SYSROOT/usr/bin/$bin" "$PKGDIR/usr/bin/$bin"
        else
            echo "WARN: $SYSROOT/usr/bin/$bin not found in SDK sysroot" >&2
        fi
    done

    if [[ -x "$SYSROOT/usr/sbin/iconvconfig" ]]; then
        echo ">>> Installing target utility from sysroot: /usr/sbin/iconvconfig"
        install -m 0755 "$SYSROOT/usr/sbin/iconvconfig" "$PKGDIR/usr/sbin/iconvconfig"
    fi

    if [[ -d "$SYSROOT/usr/lib/gconv" ]]; then
        echo ">>> Installing glibc gconv character conversion modules from sysroot"
        cp -a "$SYSROOT/usr/lib/gconv" "$PKGDIR/usr/lib/gconv"
    else
        echo "WARN: $SYSROOT/usr/lib/gconv not found in SDK sysroot" >&2
    fi

    # 3. Generate Arch-style /etc/locale.gen listing every supported glibc 2.41 locale
    {
        echo "# Configuration file for locale-gen (BCM7429 Linux)"
        echo "# Uncomment desired locales and run 'locale-gen' to rebuild /usr/lib/locale/locale-archive."
        echo "# Note: C.UTF-8 is always available in /usr/lib/locale/C.utf8."
        echo "#"
        sed -e '/^SUPPORTED-LOCALES=/d' \
            -e '/^#/d' \
            -e 's/[[:space:]]*\\$//' \
            -e 's|/| |' \
            -e '/^$/d' \
            "$PWD/localedata/SUPPORTED" | sed 's/^/#/'
    } > "$PKGDIR/etc/locale.gen"

    # Uncomment default precompiled locales (append if not listed verbatim, e.g. vi_VN.UTF-8)
    for entry in "${DEFAULT_LOCALES[@]}"; do
        if grep -qxF "#${entry}" "$PKGDIR/etc/locale.gen"; then
            sed -i "s|^#${entry}$|${entry}|" "$PKGDIR/etc/locale.gen"
        elif ! grep -qxF "${entry}" "$PKGDIR/etc/locale.gen"; then
            echo "${entry}" >> "$PKGDIR/etc/locale.gen"
        fi
    done

    # 4. Precompile standalone C.utf8 (always survives locale-gen rebuilds)
    #    and compile default UTF-8 locales into /usr/lib/locale/locale-archive
    export I18NPATH="$PWD/localedata"

    echo ">>> Precompiling standalone C.utf8 (little-endian) ..."
    rc=0
    localedef -c --little-endian --no-archive \
        -i C -f UTF-8 \
        "$PKGDIR/usr/lib/locale/C.utf8" || rc=$?
    if [[ "$rc" -gt 1 ]]; then
        echo "ERROR: localedef failed for C.utf8 (exit ${rc})" >&2
        exit "$rc"
    fi

    while read -r locale charset; do
        [[ -z "$locale" || "$locale" == \#* ]] && continue

        locale_base="${locale%%.*}"
        locale_base="${locale_base%%@*}"
        locale_at="${locale#*@}"
        [[ "$locale_at" == "$locale" ]] && locale_at="" || locale_at="@$locale_at"

        if [[ -e "$PWD/localedata/locales/$locale" ]]; then
            input="$locale"
        else
            input="${locale_base}${locale_at}"
        fi

        echo ">>> Precompiling ${locale} (${charset}) into locale-archive ..."
        rc=0
        localedef -c --little-endian \
            --prefix="$PKGDIR" \
            -i "$input" -f "$charset" \
            "${ALIAS_ARGS[@]}" \
            "$locale" || rc=$?
        if [[ "$rc" -gt 1 ]]; then
            echo "ERROR: localedef failed for ${locale} (exit ${rc})" >&2
            exit "$rc"
        fi
    done < "$PKGDIR/etc/locale.gen"

    echo ">>> Precompiled locales in locale-archive:"
    localedef --list-archive "$PKGDIR/usr/lib/locale/locale-archive"

    # 5. Install POSIX-compatible locale-gen script (works on BusyBox ash, bash, fish)
    cat > "$PKGDIR/usr/sbin/locale-gen" <<'EOF'
#!/bin/sh
set -e

LOCALEGEN=/etc/locale.gen
LOCALES=/usr/share/i18n/locales
LOCALES_OVERRIDES=/usr/local/share/i18n/locales
ALIAS_FILE=/usr/share/locale/locale.alias

if [ -n "${POSIXLY_CORRECT:-}" ]; then
    unset POSIXLY_CORRECT
fi

if ! command -v localedef >/dev/null 2>&1; then
    echo "ERROR: localedef not found in PATH" >&2
    exit 1
fi

[ -f "$LOCALEGEN" ] && [ -s "$LOCALEGEN" ] || exit 0

mkdir -p /usr/lib/locale
rm -f /usr/lib/locale/locale-archive
umask 022

echo "Generating locales..."
while read -r locale charset _rest; do
    case "$locale" in
        ""|\#*) continue ;;
    esac
    if [ -z "$charset" ]; then
        echo "error: Bad entry '$locale'" >&2
        continue
    fi

    locale_base="${locale%%.*}"
    locale_base="${locale_base%%@*}"
    locale_at="${locale#*@}"
    [ "$locale_at" = "$locale" ] && locale_at="" || locale_at="@$locale_at"

    printf "  %s (%s)..." "$locale" "$charset"

    if [ -e "$LOCALES_OVERRIDES/$locale" ]; then
        input="$LOCALES_OVERRIDES/$locale"
    elif [ -e "$LOCALES/$locale" ]; then
        input="$locale"
    else
        input="${locale_base}${locale_at}"
        if [ -e "$LOCALES_OVERRIDES/$input" ]; then
            input="$LOCALES_OVERRIDES/$input"
        fi
    fi

    if [ -f "$ALIAS_FILE" ]; then
        localedef -i "$input" -c -f "$charset" -A "$ALIAS_FILE" "$locale" || :
    else
        localedef -i "$input" -c -f "$charset" "$locale" || :
    fi
    echo " done"
done < "$LOCALEGEN"
echo "Generation complete."
EOF
    chmod 0755 "$PKGDIR/usr/sbin/locale-gen"
    ln -sf ../sbin/locale-gen "$PKGDIR/usr/bin/locale-gen"

    # 6. Install default /etc/locale.conf and shell startup hooks (ash/bash + fish)
    cat > "$PKGDIR/etc/locale.conf" <<'EOF'
LANG=en_US.UTF-8
EOF
    chmod 0644 "$PKGDIR/etc/locale.conf"

    cat > "$PKGDIR/etc/profile.d/locale.sh" <<'EOF'
# Load system default locale from /etc/locale.conf if LANG is unset
if [ -z "${LANG:-}" ]; then
    if [ -r /etc/locale.conf ]; then
        set -a
        # shellcheck disable=SC1091
        . /etc/locale.conf
        set +a
    else
        export LANG="C.UTF-8"
    fi
fi
EOF
    chmod 0644 "$PKGDIR/etc/profile.d/locale.sh"

    cat > "$PKGDIR/usr/share/fish/vendor_conf.d/locale.fish" <<'EOF'
# Load system default locale from /etc/locale.conf if LANG is unset
if not set -q LANG; or test -z "$LANG"
    if test -r /etc/locale.conf
        while read -l line
            switch "$line"
                case '#*' ''
                    continue
                case '*=*'
                    set -l kv (string split -m 1 '=' -- "$line")
                    set -gx $kv[1] (string trim -c "\"'" -- $kv[2])
            end
        end < /etc/locale.conf
    else
        set -gx LANG C.UTF-8
    end
end
EOF
    chmod 0644 "$PKGDIR/usr/share/fish/vendor_conf.d/locale.fish"
}
