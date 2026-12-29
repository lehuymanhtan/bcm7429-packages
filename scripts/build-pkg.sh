#!/usr/bin/env bash
set -euo pipefail

# Arch PKGBUILD-style cross-compiler & .ipk packer for BCM7429 (mips32el)
# Usage: ./scripts/build-pkg.sh <pkg_name> [feed_dir] [staging_dir]

PKG_NAME="${1:?Usage: $0 <pkg_name> [feed_dir] [staging_dir]}"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_RECIPE_DIR="$REPO_ROOT/packages/$PKG_NAME"
FEED_DIR="${2:-$REPO_ROOT/out/v1/mips32el}"
STAGING_DIR="${3:-$REPO_ROOT/out/v1/staging}"
WORK_ROOT="${WORK_DIR:-$REPO_ROOT/build}/$PKG_NAME"
OPKG_ARCH="${OPKG_ARCH:-mips32el}"
SYSROOT="${SYSROOT:-$(${CC:-mipsel-linux-gcc} -print-sysroot)}"

if [[ ! -f "$PKG_RECIPE_DIR/pkg.sh" ]]; then
    echo "ERROR: Package recipe not found: $PKG_RECIPE_DIR/pkg.sh" >&2
    exit 1
fi

# Reset recipe variables before sourcing
PKGNAME=""
PKGVER=""
PKGREL="1"
PKGDESC=""
DEPENDS="bcm7429-core"
PROVIDES=""
BUILD_DEPENDS=""
CONFFILES=""
SOURCE_URL=""
SOURCE_DIR=""
PKG_SECTION="misc"
PKG_GROUP=""
NO_STRIP=""
NO_STAGING=""

# shellcheck source=/dev/null
source "$PKG_RECIPE_DIR/pkg.sh"

PKGNAME="${PKGNAME:-$PKG_NAME}"
FULL_VER="${PKGVER}-${PKGREL}"

# Map PKG_SECTION -> simple top-level feed group unless overridden by PKG_GROUP
if [[ -z "$PKG_GROUP" ]]; then
    case "$PKG_SECTION" in
        shells|editors|utils|devel|system|base) PKG_GROUP="system" ;;
        net)                                    PKG_GROUP="net" ;;
        sound|audio|video|media)                PKG_GROUP="media" ;;
        libs)                                   PKG_GROUP="libs" ;;
        gui)                                    PKG_GROUP="gui" ;;
        x11|xorg)                               PKG_GROUP="gui/xorg" ;;
        *)                                      PKG_GROUP="other" ;;
    esac
fi

echo "================================================================"
echo "  Building ${PKGNAME} ${FULL_VER} (${OPKG_ARCH})"
echo "================================================================"

mkdir -p "$FEED_DIR" "$STAGING_DIR"
rm -rf "$WORK_ROOT"
mkdir -p "$WORK_ROOT"/{src,pkg}

# 1. Stage BUILD_DEPENDS headers & libs into SDK sysroot
for dep in $BUILD_DEPENDS; do
    dep_tar="$STAGING_DIR/${dep}-dev.tar.xz"
    if [[ -f "$dep_tar" ]]; then
        echo ">>> Staging build dependency into sysroot: ${dep}"
        tar -xJf "$dep_tar" -C "$SYSROOT"
    else
        echo "ERROR: Required build dependency staging tarball missing: $dep_tar" >&2
        exit 1
    fi
done

# 2. Download and extract source tarball
if [[ -n "$SOURCE_URL" ]]; then
    TAR_FILE="$WORK_ROOT/$(basename "$SOURCE_URL")"
    echo ">>> Downloading ${SOURCE_URL} ..."
    curl -fL --connect-timeout 30 --retry 3 -o "$TAR_FILE" "$SOURCE_URL"
    echo ">>> Extracting $(basename "$TAR_FILE") ..."
    tar -xf "$TAR_FILE" -C "$WORK_ROOT/src"
fi

if [[ -n "$SOURCE_DIR" ]]; then
    SRCDIR="$WORK_ROOT/src/$SOURCE_DIR"
else
    SRCDIR="$(find "$WORK_ROOT/src" -mindepth 1 -maxdepth 1 -type d | head -n 1)"
fi
SRCDIR="${SRCDIR:-$WORK_ROOT/src}"
PKGDIR="$WORK_ROOT/pkg"

# 3. Apply optional per-package patches
if [[ -d "$PKG_RECIPE_DIR/patches" ]]; then
    for p in "$PKG_RECIPE_DIR"/patches/*.patch; do
        [[ -f "$p" ]] || continue
        echo ">>> Applying patch: $(basename "$p")"
        patch -d "$SRCDIR" -p1 < "$p"
    done
fi

# 4. Run build() and package()
# Keep SRCDIR unexported so upstream scripts (e.g., vim's top-level configure stub
# `cd "${SRCDIR:-src}" && exec ./configure`) do not inherit it and loop infinitely.
export -n SRCDIR 2>/dev/null || true
export PKGDIR SYSROOT PKGNAME PKGVER PKGREL OPKG_ARCH
export CFLAGS="${CFLAGS:--O2 -pipe}"
export CXXFLAGS="${CXXFLAGS:--O2 -pipe}"
export CPPFLAGS="${CPPFLAGS:--I${SYSROOT}/usr/include}"
export LDFLAGS="${LDFLAGS:--L${SYSROOT}/usr/lib -Wl,-rpath-link,${SYSROOT}/usr/lib}"

pushd "$SRCDIR" >/dev/null
# Disable GNU libtool cross-relinking (Buildroot standard fix) so DESTDIR install never injects -L/usr/lib
find "$SRCDIR" -name ltmain.sh -type f -exec sed -i 's/need_relink=yes/need_relink=no/g' {} +

echo ">>> Running build() ..."
build

# Ensure no generated libtool .la files trigger relinking during DESTDIR install
find "$SRCDIR" -name '*.la' -type f -exec sed -i 's|^relink_command=.*|relink_command=""|' {} +
find "$SRCDIR" -name libtool -type f -exec sed -i \
    -e 's|^hardcode_libdir_flag_spec=.*|hardcode_libdir_flag_spec=""|g' \
    -e 's|^runpath_var=LD_RUN_PATH|runpath_var=DIE_RPATH_DIE|g' \
    -e 's|need_relink=yes|need_relink=no|g' \
    {} +

echo ">>> Running package() ..."
cd "$SRCDIR"
package
popd >/dev/null

# 5. Remove libtool .la files (they break cross-linking in sysroot) & export -dev staging tarball
find "$PKGDIR" -type f -name '*.la' -delete 2>/dev/null || true

STAGE_PATHS=()
[[ -d "$PKGDIR/usr/include" ]]       && STAGE_PATHS+=("usr/include")
[[ -d "$PKGDIR/usr/lib" ]]           && STAGE_PATHS+=("usr/lib")
[[ -d "$PKGDIR/usr/share/aclocal" ]] && STAGE_PATHS+=("usr/share/aclocal")

if [[ -z "$NO_STAGING" ]] && (( ${#STAGE_PATHS[@]} > 0 )); then
    # Only create staging tarball if headers, pkgconfig, or shared/static libs exist
    if find "$PKGDIR/usr" -maxdepth 3 \( -name '*.h' -o -name '*.pc' -o -name '*.so*' -o -name '*.a' \) 2>/dev/null | grep -q .; then
        echo ">>> Exporting staging tarball: ${PKGNAME}-dev.tar.xz"
        tar -cJf "$STAGING_DIR/${PKGNAME}-dev.tar.xz" -C "$PKGDIR" "${STAGE_PATHS[@]}"
        # Also stage immediately into current SYSROOT for subsequent builds in this run
        tar -xJf "$STAGING_DIR/${PKGNAME}-dev.tar.xz" -C "$SYSROOT"
    fi
fi

# 6. Trim dev/doc bloat from runtime .ipk
rm -rf \
    "$PKGDIR/usr/include" \
    "$PKGDIR/usr/lib/pkgconfig" \
    "$PKGDIR/usr/share/man" \
    "$PKGDIR/usr/share/doc" \
    "$PKGDIR/usr/share/info" \
    "$PKGDIR/usr/share/aclocal" \
    "$PKGDIR/usr/share/gtk-doc"
find "$PKGDIR" -type f \( -name '*.a' -o -name '*.la' \) -delete 2>/dev/null || true

# 7. Strip MIPS32 ELF binaries and shared libraries
if [[ -z "$NO_STRIP" ]]; then
    echo ">>> Stripping MIPS32 ELF binaries ..."
    while IFS= read -r -d '' f; do
        if file -b "$f" | grep -q "ELF 32-bit LSB"; then
            "${STRIP:-mipsel-linux-strip}" --strip-unneeded "$f" 2>/dev/null || true
        fi
    done < <(find "$PKGDIR" -type f -print0)
fi

# 8. Write opkg CONTROL metadata
mkdir -p "$PKGDIR/CONTROL"
{
    echo "Package: ${PKGNAME}"
    echo "Version: ${FULL_VER}"
    echo "Architecture: ${OPKG_ARCH}"
    echo "Section: ${PKG_SECTION}"
    echo "Priority: optional"
    echo "Maintainer: BCM7429 Linux <https://github.com/lehuymanhtan/bcm7429-packages>"
    echo "Depends: ${DEPENDS}"
    if [[ -n "$PROVIDES" ]]; then
        echo "Provides: ${PROVIDES}"
    fi
    echo "Description: ${PKGDESC}"
} > "$PKGDIR/CONTROL/control"

if [[ -n "$CONFFILES" ]]; then
    : > "$PKGDIR/CONTROL/conffiles"
    for cf in $CONFFILES; do
        echo "$cf" >> "$PKGDIR/CONTROL/conffiles"
    done
fi

for hook in preinst postinst prerm postrm; do
    if [[ -f "$PKG_RECIPE_DIR/$hook" ]]; then
        install -m 0755 "$PKG_RECIPE_DIR/$hook" "$PKGDIR/CONTROL/$hook"
    fi
done

# 9. Pack .ipk into <group>/<pkg>/ while preserving older versions
PKG_OUT_DIR="$FEED_DIR/${PKG_GROUP}/${PKGNAME}"
mkdir -p "$PKG_OUT_DIR"
rm -f "$PKG_OUT_DIR/${PKGNAME}_${FULL_VER}_${OPKG_ARCH}.ipk"
opkg-build -o 0 -g 0 "$PKGDIR" "$PKG_OUT_DIR"

echo ">>> Built: $(ls -lh "$PKG_OUT_DIR/${PKGNAME}_${FULL_VER}_${OPKG_ARCH}.ipk")"
