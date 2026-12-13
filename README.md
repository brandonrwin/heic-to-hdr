# heic-to-hdr

Converts iPhone HDR photos (HEIC) to AVIF that shows in HDR in browsers, keeping
transparency. Chrome 116+ and Safari show the HDR; other viewers show the normal image.

```
heic-to-hdr IMG_1234.HEIC IMG_1234.avif
```

## What it keeps

- **HDR:** Apple's gain map (`urn:com:apple:photo:2020:aux:hdrgainmap`) becomes an
  ISO 21496-1 gain map in the AVIF, **at its own resolution** (no resampling, no
  rendering an HDR image and estimating a new map from it).
- **Transparency:** alpha is encoded losslessly.
- **Color and metadata:** ICC profile (Display P3), Exif and XMP. Exif orientation
  is set to 1 because libheif has already rotated the pixels.
- A HEIC without a gain map becomes a plain AVIF.

It does not remove GPS or other metadata: do that first (e.g. `exiftool -gps:all= in.heic`).

## How the gain map is converted

Apple's gain map ([Apple: Applying Apple HDR effect to your photos](https://developer.apple.com/documentation/appkit/applying-apple-hdr-effect-to-your-photos)):

```
hdr = sdr × (1 + (H − 1) × eotf_srgb(g))
```

ISO 21496-1 with min 0, max log2 H, gamma 1 and offsets 0:

```
hdr = sdr × 2^(g′ × log2 H)
```

so each gain map pixel is remapped with `g′ = log2(1 + (H − 1) × eotf_srgb(g)) / log2 H`
(a 256-entry table). H, the headroom, comes from the Apple maker note (tags 33 and 48) by
Apple's formula. `--headroom` overrides it.

Checked against a reference render of Apple's formula on an iPhone 14 photo with
transparency: 57 dB PSNR at lossless settings, 43.9 dB at the defaults (62 KB vs the 57 KB HEIC); alpha identical.

## Install

Ubuntu or Debian (builds libavif from source when the packaged one is older than 1.2.0,
as on 24.04):

```
git clone https://github.com/brandonrwin/heic-to-hdr && cd heic-to-hdr && ./ubuntu_install.sh
```

Alpine Docker image (e.g. `node:26-alpine`); build tools are removed afterwards:

```dockerfile
RUN apk add --no-cache git \
 && git clone --depth 1 https://github.com/brandonrwin/heic-to-hdr /tmp/heic-to-hdr \
 && sh /tmp/heic-to-hdr/docker_install.sh \
 && rm -rf /tmp/heic-to-hdr
```

macOS: `brew install libheif libavif pkg-config && make && sudo make install`.

Needs libheif (with an HEVC decoder, e.g. libde265) and libavif ≥ 1.2.0 (with an AV1
encoder, e.g. aom).

## Options

```
-q, --quality N           color quality 0-100 (default 90)
-g, --gain-map-quality N  gain map quality 0-100 (default 90)
-s, --speed N             encoder speed 0-10 (default 6)
-y, --yuv 420|444         chroma subsampling (default 420, as iPhone HEICs)
    --headroom STOPS      override the headroom read from the maker note
    --sdr                 drop the gain map: plain AVIF
-v, --verbose             print what was found
```

## Limits

- 8-bit HEIC only (what iPhones write).
- Reads Apple's gain map. HEICs that carry only an ISO 21496-1 `tmap` gain map are
  converted without HDR (libheif has no public API for `tmap` yet:
  [libheif #1685](https://github.com/strukturag/libheif/issues/1685),
  [PR #1503](https://github.com/strukturag/libheif/pull/1503)).
- Refuses a gain map whose aspect ratio differs from the image, rather than misplacing it.

## Test

`sh test/smoke.sh` converts an RGBA HEIC and checks alpha. CI runs it on Alpine
(`node:26-alpine`), Ubuntu 24.04 and 26.04, and macOS.

## License

[0BSD](LICENSE): use it for anything, no attribution required.
