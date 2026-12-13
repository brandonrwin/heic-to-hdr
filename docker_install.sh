#!/bin/sh
# Build and install heic-to-hdr inside an Alpine-based image (e.g. node:26-alpine).
# Runtime libraries stay; compilers and headers are removed again to keep the image small.
#
#   RUN apk add --no-cache git \
#    && git clone --depth 1 https://github.com/brandonrwin/heic-to-hdr /tmp/heic-to-hdr \
#    && sh /tmp/heic-to-hdr/docker_install.sh \
#    && rm -rf /tmp/heic-to-hdr
set -eu
cd "$(dirname "$0")"
PREFIX=${PREFIX:-/usr/local}

command -v apk >/dev/null || { echo "docker_install.sh is for Alpine images (apk). On Ubuntu/Debian use ubuntu_install.sh." >&2; exit 1; }

# Runtime: libheif (+ its HEVC decoder plugin, split out since Alpine 3.24) and libavif (aom encoder).
apk add --no-cache libheif libavif
apk add --no-cache libheif-libde265 2>/dev/null || echo "no libheif-libde265 package: assuming libheif has HEVC decoding built in"
apk add --no-cache --virtual .heic-to-hdr-build build-base pkgconf libheif-dev libavif-dev

make PREFIX="$PREFIX" install
make clean
apk del .heic-to-hdr-build

"$PREFIX/bin/heic-to-hdr" --version
