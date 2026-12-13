#!/bin/sh
# Build and install heic-to-hdr on Ubuntu (or Debian). Run from a clone:
#
#   git clone https://github.com/brandonrwin/heic-to-hdr && cd heic-to-hdr && ./ubuntu_install.sh
#
# Needs libavif >= 1.2.0 (gain map API). Ubuntu 26.04 ships 1.3.0; on older releases
# (24.04 has 1.0.4) libavif is built from source into $PREFIX first.
set -eu
cd "$(dirname "$0")"
PREFIX=${PREFIX:-/usr/local}
LIBAVIF_TAG=${LIBAVIF_TAG:-v1.4.2}
SUDO=$([ "$(id -u)" = 0 ] && echo "" || echo sudo)

command -v apt-get >/dev/null || { echo "ubuntu_install.sh needs apt-get. On Alpine use docker_install.sh." >&2; exit 1; }

$SUDO apt-get update
$SUDO apt-get install -y --no-install-recommends build-essential pkg-config ca-certificates zlib1g-dev libheif-dev
# HEVC decoding is a separate plugin on newer releases; older ones build it in.
$SUDO apt-get install -y --no-install-recommends libheif-plugin-libde265 2>/dev/null \
  || echo "no libheif-plugin-libde265 package: assuming libheif has HEVC decoding built in"

if apt-cache show libavif-dev >/dev/null 2>&1; then
  $SUDO apt-get install -y --no-install-recommends libavif-dev
fi

if ! pkg-config --atleast-version=1.2.0 libavif 2>/dev/null; then
  echo "libavif $(pkg-config --modversion libavif 2>/dev/null || echo none) is too old: building $LIBAVIF_TAG into $PREFIX"
  $SUDO apt-get install -y --no-install-recommends git cmake ninja-build libaom-dev libdav1d-dev
  src=$(mktemp -d)
  git clone --depth 1 --branch "$LIBAVIF_TAG" https://github.com/AOMediaCodec/libavif "$src/libavif"
  cmake -S "$src/libavif" -B "$src/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" -DBUILD_SHARED_LIBS=ON \
    -DAVIF_CODEC_AOM=SYSTEM -DAVIF_CODEC_DAV1D=SYSTEM -DAVIF_LIBYUV=OFF -DAVIF_BUILD_APPS=OFF
  cmake --build "$src/build"
  $SUDO cmake --install "$src/build"
  $SUDO ldconfig
  rm -rf "$src"
  export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig:$PREFIX/lib/$(gcc -dumpmachine)/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
fi

make
$SUDO make PREFIX="$PREFIX" install
make clean

"$PREFIX/bin/heic-to-hdr" --version
