# bcm7429-packages

Arch `PKGBUILD`-style `opkg` package recipes and automated GitHub Pages repository for **BCM7429 Linux** (`mips32el` hard-float glibc).

## Usage on BCM7429 Linux

The feed is pre-configured in `bcm7429-os` (`/etc/opkg/feeds.conf`):

```text
src/gz bcm7429_base https://lehuymanhtan.github.io/bcm7429-packages/v1/mips32el
```

Install or upgrade packages:

```bash
opkg update
opkg install bash nano htop alsa-utils
opkg upgrade
```

## Adding or Updating a Package

Create or edit `packages/<name>/pkg.sh`:

```bash
PKGNAME="htop"
PKGVER="3.4.1"
PKGREL="1"
PKG_SECTION="utils"
PKGDESC="Interactive process viewer"
DEPENDS="bcm7429-core, ncurses"
BUILD_DEPENDS="ncurses"
SOURCE_URL="https://github.com/htop-dev/htop/releases/download/${PKGVER}/htop-${PKGVER}.tar.xz"

build() {
    ac_cv_file__proc_stat=yes \
    ac_cv_file__proc_meminfo=yes \
    ./configure --host=mipsel-linux --prefix=/usr --enable-unicode
    make -j"$(nproc)"
}

package() {
    make DESTDIR="$PKGDIR" install
}
```

Push to `main` — GitHub Actions automatically cross-compiles changed packages inside **`ghcr.io/lehuymanhtan/bcm7429-sdk:latest`**, exports `-dev` staging tarballs for downstream dependencies, strips MIPS32 ELFs, packs `.ipk` files, updates `Packages.gz`, and publishes to `gh-pages`.

## Repository Layout

- **`main` branch:** Source build recipes (`packages/<name>/pkg.sh`) and CI scripts.
- **`gh-pages` branch:** Live `opkg` feed (`v1/mips32el/`) and CI `-dev` staging tarballs (`v1/staging/`), force-pushed as a clean single commit.

## License

Build scripts and recipes are licensed under **GPL-2.0**. Upstream software retains its respective licenses.
