PKGNAME="fastfetch"
PKGVER="2.73.1"
PKGREL="1"
PKG_SECTION="utils"
PKGDESC="Fast, feature-rich and customizable system information tool written in C"
DEPENDS="bcm7429-core"
NO_STAGING="1"
SOURCE_URL="https://github.com/fastfetch-cli/fastfetch/archive/refs/tags/${PKGVER}.tar.gz"

build() {
    cmake -B build -G Ninja \
        -DCMAKE_SYSTEM_NAME=Linux \
        -DCMAKE_SYSTEM_PROCESSOR=mipsel \
        -DCMAKE_C_COMPILER=mipsel-linux-gcc \
        -DCMAKE_SYSROOT="$SYSROOT" \
        -DCMAKE_FIND_ROOT_PATH="$SYSROOT" \
        -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
        -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
        -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
        -DCMAKE_INSTALL_PREFIX=/usr \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_FLASHFETCH=OFF \
        -DBUILD_TESTS=OFF \
        -DENABLE_SYSTEM_YYJSON=OFF \
        -DENABLE_DIRECTX_HEADERS=OFF \
        -DENABLE_RPM=OFF \
        -DENABLE_IMAGEMAGICK6=OFF \
        -DENABLE_IMAGEMAGICK7=OFF \
        -DENABLE_CHAFA=OFF \
        -DENABLE_WAYLAND=OFF \
        -DENABLE_GLX=OFF \
        -DENABLE_OPENCL=OFF \
        -DENABLE_VULKAN=OFF \
        -DENABLE_ELF=OFF
    cmake --build build -j"$(nproc)"
}

package() {
    DESTDIR="$PKGDIR" cmake --install build
}
