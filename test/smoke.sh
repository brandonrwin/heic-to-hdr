#!/bin/sh
# Smoke test: make an RGBA HEIC (no gain map) with heif-enc, convert it, check alpha survived.
# Needs heif-enc with an HEVC encoder, and python3 for the test image.
# The gain map path is checked by hand against real iPhone photos (see README).
set -eu
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT

python3 - "$dir/in.png" <<'EOF'
import struct, sys, zlib
w, h = 64, 48
rows = b"".join(b"\0" + b"".join(bytes((x * 4, y * 5, 128, 255 if x < 32 else 0)) for x in range(w)) for y in range(h))
chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
open(sys.argv[1], "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                              + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
EOF

heif-enc -q 90 -o "$dir/in.heic" "$dir/in.png"
heic-to-hdr -v "$dir/in.heic" "$dir/out.avif" 2>"$dir/log"
cat "$dir/log"
grep -q "64x48, alpha yes" "$dir/log"
head -c 12 "$dir/out.avif" | grep -q ftypavif
echo "smoke test passed"
