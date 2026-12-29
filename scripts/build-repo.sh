#!/usr/bin/env bash
set -euo pipefail

# Resolves BUILD_DEPENDS topological order, builds requested packages, and regenerates opkg index.
# Usage: ./scripts/build-repo.sh [pkg1 pkg2 ... | all]

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_ROOT="${OUT_ROOT:-$REPO_ROOT/out}"
FEED_DIR="$OUT_ROOT/v1/mips32el"
STAGING_DIR="$OUT_ROOT/v1/staging"

mkdir -p "$FEED_DIR" "$STAGING_DIR"

declare -a TARGETS=()
if [[ $# -eq 0 || "${1:-}" == "all" ]]; then
    for d in "$REPO_ROOT"/packages/*/; do
        [[ -f "$d/pkg.sh" ]] && TARGETS+=("$(basename "$d")")
    done
else
    TARGETS=("$@")
fi

# Recursive topological sort over BUILD_DEPENDS
declare -A VISITED=()
declare -a BUILD_ORDER=()

get_build_deps() {
    local pkg="$1"
    (
        BUILD_DEPENDS=""
        # shellcheck source=/dev/null
        source "$REPO_ROOT/packages/$pkg/pkg.sh"
        echo "$BUILD_DEPENDS"
    )
}

visit() {
    local pkg="$1"
    [[ -n "${VISITED[$pkg]:-}" ]] && return 0
    VISITED[$pkg]=1

    local deps
    deps="$(get_build_deps "$pkg")"
    for dep in $deps; do
        # If staging tarball doesn't exist yet (or dep was also requested), ensure dep builds first
        if [[ ! -f "$STAGING_DIR/${dep}-dev.tar.xz" ]] || printf '%s\n' "${TARGETS[@]}" | grep -qx "$dep"; then
            if [[ -f "$REPO_ROOT/packages/$dep/pkg.sh" ]]; then
                visit "$dep"
            fi
        fi
    done
    BUILD_ORDER+=("$pkg")
}

for pkg in "${TARGETS[@]}"; do
    [[ -f "$REPO_ROOT/packages/$pkg/pkg.sh" ]] || { echo "WARN: Skipping unknown package: $pkg"; continue; }
    visit "$pkg"
done

echo ">>> Build order: ${BUILD_ORDER[*]:-(none)}"
for pkg in "${BUILD_ORDER[@]}"; do
    "$REPO_ROOT/scripts/build-pkg.sh" "$pkg" "$FEED_DIR" "$STAGING_DIR"
done

# Regenerate opkg Packages + Packages.gz index (recursive, multi-version, MD5 + SHA256)
echo ">>> Generating opkg index in ${FEED_DIR} ..."
(
    cd "$FEED_DIR"
    rm -f Packages Packages.gz Packages.stamps
    opkg-make-index -a --checksum md5 --checksum sha256 -p Packages .
    rm -f Packages.stamps
    gzip -9 -n -c Packages > Packages.gz
)

# Write simple landing page for GitHub Pages root
cat > "$OUT_ROOT/index.html" <<'EOF'
<!doctype html>
<html lang="en">
<head><meta charset="utf-8"><title>BCM7429 Linux opkg Repository</title></head>
<body>
<h1>BCM7429 Linux opkg Repository (mips32el hard-float glibc)</h1>
<p>Add to <code>/etc/opkg/feeds.conf</code>:</p>
<pre>src/gz bcm7429_base https://lehuymanhtan.github.io/bcm7429-packages/v1/mips32el</pre>
<p>Feed index: <a href="v1/mips32el/Packages">v1/mips32el/Packages</a></p>
</body>
</html>
EOF

echo ">>> Repository index complete! ($(find "$FEED_DIR" -name '*.ipk' | wc -l) .ipk packages)"
ls -lh "$FEED_DIR"
