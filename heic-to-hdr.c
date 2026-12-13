// heic-to-hdr: Apple HDR HEIC -> AVIF with an ISO 21496-1 gain map.
//
// The base image, alpha, ICC profile, Exif and XMP are carried over. Apple's gain
// map (urn:com:apple:photo:2020:aux:hdrgainmap) is kept at its own resolution;
// only its pixel values are remapped onto the ISO 21496-1 scale:
//
//   Apple: hdr = sdr * (1 + (H-1) * eotf_srgb(g))
//   ISO:   hdr = sdr * 2^(g' * log2 H)   (min 0, max log2 H, gamma 1, offsets 0)
//   so     g' = log2(1 + (H-1) * eotf_srgb(g)) / log2 H
//
// H is the headroom from the Apple maker note (tags 33 and 48), per
// https://developer.apple.com/documentation/appkit/applying-apple-hdr-effect-to-your-photos
// A HEIC without a gain map becomes a plain AVIF.
#include <libheif/heif.h>
#include <avif/avif.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VERSION "0.1.0"
#define APPLE_GAIN_MAP "urn:com:apple:photo:2020:aux:hdrgainmap"

static const char *usage =
    "usage: heic-to-hdr [options] input.heic output.avif\n"
    "  -q, --quality N           color quality 0-100 (default 90)\n"
    "  -g, --gain-map-quality N  gain map quality 0-100 (default 90)\n"
    "  -s, --speed N             encoder speed 0-10 (default 6)\n"
    "  -y, --yuv 420|444         chroma subsampling (default 420, as iPhone HEICs)\n"
    "      --headroom STOPS      override the headroom read from the maker note\n"
    "      --sdr                 drop the gain map: plain AVIF\n"
    "  -v, --verbose             print what was found\n"
    "      --version\n";

static void die(const char *what, const char *why) {
  fprintf(stderr, "heic-to-hdr: %s: %s\n", what, why);
  exit(1);
}
static void heif_check(struct heif_error e, const char *what) {
  if (e.code != heif_error_Ok) die(what, e.message);
}
static void avif_check(avifResult r, const char *what) {
  if (r != AVIF_RESULT_OK) die(what, avifResultToString(r));
}
static double eotf_srgb(double v) {
  return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

// ---- Exif (TIFF) reading, bounds-checked: the file is untrusted ----

typedef struct { uint8_t *p; size_t n; int be; } Tiff;

static int rd16(const Tiff *t, size_t o, uint32_t *v) {
  if (o + 2 > t->n) return 0;
  *v = t->be ? (t->p[o] << 8 | t->p[o + 1]) : (t->p[o + 1] << 8 | t->p[o]);
  return 1;
}
static int rd32(const Tiff *t, size_t o, uint32_t *v) {
  if (o + 4 > t->n) return 0;
  const uint8_t *b = t->p + o;
  *v = t->be ? ((uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3])
             : ((uint32_t)b[3] << 24 | b[2] << 16 | b[1] << 8 | b[0]);
  return 1;
}
// Finds tag in the IFD at ifd (offsets relative to base). Returns the entry's offset or 0.
static size_t find_tag(const Tiff *t, size_t base, size_t ifd, uint32_t tag) {
  uint32_t count;
  if (!rd16(t, base + ifd, &count)) return 0;
  for (uint32_t i = 0; i < count; i++) {
    size_t e = base + ifd + 2 + 12 * i;
    uint32_t id;
    if (!rd16(t, e, &id)) return 0;
    if (id == tag) return e;
  }
  return 0;
}
// Reads a rational (type 5 or 10) entry as double.
static int rational(const Tiff *t, size_t base, size_t e, double *out) {
  uint32_t type, off, num, den;
  if (!e || !rd16(t, e + 2, &type) || !rd32(t, e + 8, &off)) return 0;
  if ((type != 5 && type != 10) || !rd32(t, base + off, &num) || !rd32(t, base + off + 4, &den) || !den) return 0;
  *out = type == 10 ? (double)(int32_t)num / (int32_t)den : (double)num / den;
  return 1;
}

// tiff: Exif payload starting at the TIFF header. Sets *stops if the Apple maker note
// has the HDR tags, and sets Orientation to 1 (pixels are already rotated by libheif).
static int read_exif(uint8_t *tiff, size_t n, double *stops, int verbose) {
  Tiff t = {tiff, n, 0};
  if (n < 8) return 0;
  if (!memcmp(tiff, "MM\0*", 4)) t.be = 1;
  else if (memcmp(tiff, "II*\0", 4)) return 0;
  uint32_t ifd0, v;
  if (!rd32(&t, 4, &ifd0)) return 0;

  size_t orient = find_tag(&t, 0, ifd0, 0x0112);
  if (orient && rd16(&t, orient + 8, &v) && v != 1) {
    if (t.be) { tiff[orient + 8] = 0; tiff[orient + 9] = 1; }
    else { tiff[orient + 8] = 1; tiff[orient + 9] = 0; }
  }

  size_t exifPtr = find_tag(&t, 0, ifd0, 0x8769);
  uint32_t exifIfd, mnLen, mnOff;
  if (!exifPtr || !rd32(&t, exifPtr + 8, &exifIfd)) return 0;
  size_t mn = find_tag(&t, 0, exifIfd, 0x927c);
  if (!mn || !rd32(&t, mn + 4, &mnLen) || !rd32(&t, mn + 8, &mnOff)) return 0;
  // Apple maker note: "Apple iOS\0", version (2), "MM", IFD at 14; offsets from its start.
  if (mnOff + 16 > n || mnLen < 16 || memcmp(tiff + mnOff, "Apple iOS\0", 10)) return 0;
  Tiff m = {tiff + mnOff, mnOff + mnLen <= n ? mnLen : n - mnOff, !memcmp(tiff + mnOff + 12, "MM", 2)};
  double m33, m48;
  if (!rational(&m, 0, find_tag(&m, 0, 14, 33), &m33)) return 0;
  if (!rational(&m, 0, find_tag(&m, 0, 14, 48), &m48)) m48 = 0;
  double s = m33 < 1.0 ? (m48 <= 0.01 ? -20.0 * m48 + 1.8 : -0.101 * m48 + 1.601)
                       : (m48 <= 0.01 ? -70.0 * m48 + 3.0 : -0.303 * m48 + 2.303);
  *stops = s > 0 ? s : 0;
  if (verbose) fprintf(stderr, "maker note: HDRHeadroom %.4f, HDRGain %.4f -> %.3f stops\n", m33, m48, *stops);
  return 1;
}

static int arg_int(const char *s, int lo, int hi, const char *name) {
  char *end;
  long v = strtol(s, &end, 10);
  if (*end || v < lo || v > hi) die(name, "out of range");
  return (int)v;
}

int main(int argc, char **argv) {
  int quality = 90, gmQuality = 90, speed = 6, verbose = 0, sdr = 0;
  avifPixelFormat yuv = AVIF_PIXEL_FORMAT_YUV420;
  double stops = -1, forcedStops = -1;
  const char *in = NULL, *outPath = NULL;

  for (int i = 1; i < argc; i++) {
    const char *a = argv[i];
    const char *next = i + 1 < argc ? argv[i + 1] : NULL;
#define NEED() do { if (!next) die(a, "needs a value"); i++; } while (0)
    if (!strcmp(a, "-q") || !strcmp(a, "--quality")) { NEED(); quality = arg_int(next, 0, 100, a); }
    else if (!strcmp(a, "-g") || !strcmp(a, "--gain-map-quality")) { NEED(); gmQuality = arg_int(next, 0, 100, a); }
    else if (!strcmp(a, "-s") || !strcmp(a, "--speed")) { NEED(); speed = arg_int(next, 0, 10, a); }
    else if (!strcmp(a, "-y") || !strcmp(a, "--yuv")) {
      NEED();
      if (!strcmp(next, "420")) yuv = AVIF_PIXEL_FORMAT_YUV420;
      else if (!strcmp(next, "444")) yuv = AVIF_PIXEL_FORMAT_YUV444;
      else die(a, "420 or 444");
    }
    else if (!strcmp(a, "--headroom")) { NEED(); forcedStops = atof(next); if (forcedStops < 0) die(a, "must be >= 0"); }
    else if (!strcmp(a, "--sdr")) sdr = 1;
    else if (!strcmp(a, "-v") || !strcmp(a, "--verbose")) verbose = 1;
    else if (!strcmp(a, "--version")) { printf("heic-to-hdr %s (libheif %s, libavif %s)\n", VERSION, heif_get_version(), avifVersion()); return 0; }
    else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { fputs(usage, stdout); return 0; }
    else if (a[0] == '-' && a[1]) die(a, "unknown option");
    else if (!in) in = a;
    else if (!outPath) outPath = a;
    else die(a, "unexpected argument");
  }
  if (!in || !outPath) { fputs(usage, stderr); return 2; }

  struct heif_context *ctx = heif_context_alloc();
  heif_check(heif_context_read_from_file(ctx, in, NULL), in);
  struct heif_image_handle *h;
  heif_check(heif_context_get_primary_image_handle(ctx, &h), "primary image");
  int hasAlpha = heif_image_handle_has_alpha_channel(h);

  struct heif_image *rgb;
  heif_check(heif_decode_image(h, &rgb, heif_colorspace_RGB,
                               hasAlpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB, NULL),
             "decode");
  if (heif_image_get_bits_per_pixel_range(rgb, heif_channel_interleaved) != 8) die("decode", "only 8-bit HEIC is supported");
  int w = heif_image_get_width(rgb, heif_channel_interleaved);
  int ht = heif_image_get_height(rgb, heif_channel_interleaved);
  int stride;
  const uint8_t *px = heif_image_get_plane_readonly(rgb, heif_channel_interleaved, &stride);

  avifImage *img = avifImageCreate(w, ht, 8, yuv);
  // Display P3 primaries and sRGB transfer, as iPhone photos; the ICC profile, when present, is authoritative.
  img->colorPrimaries = AVIF_COLOR_PRIMARIES_SMPTE432;
  img->transferCharacteristics = AVIF_TRANSFER_CHARACTERISTICS_SRGB;
  img->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_BT601;
  img->yuvRange = AVIF_RANGE_FULL;
  img->alphaPremultiplied = hasAlpha && heif_image_handle_is_premultiplied_alpha(h);

  size_t iccSize = heif_image_handle_get_raw_color_profile_size(h);
  if (iccSize) {
    uint8_t *icc = malloc(iccSize);
    heif_check(heif_image_handle_get_raw_color_profile(h, icc), "icc");
    avif_check(avifImageSetProfileICC(img, icc, iccSize), "icc");
    free(icc);
  }

  heif_item_id mid;
  if (heif_image_handle_get_list_of_metadata_block_IDs(h, "Exif", &mid, 1) == 1) {
    size_t n = heif_image_handle_get_metadata_size(h, mid);
    uint8_t *buf = malloc(n);
    heif_check(heif_image_handle_get_metadata(h, mid, buf), "exif");
    // A HEIF Exif block starts with a 4-byte offset to the TIFF header.
    if (n > 4) {
      size_t skip = 4 + ((size_t)buf[0] << 24 | buf[1] << 16 | buf[2] << 8 | buf[3]);
      if (skip < n) {
        read_exif(buf + skip, n - skip, &stops, verbose);
        avif_check(avifImageSetMetadataExif(img, buf + skip, n - skip), "exif");
      }
    }
    free(buf);
  }
  if (heif_image_handle_get_list_of_metadata_block_IDs(h, "mime", &mid, 1) == 1) {
    size_t n = heif_image_handle_get_metadata_size(h, mid);
    uint8_t *buf = malloc(n);
    heif_check(heif_image_handle_get_metadata(h, mid, buf), "xmp");
    avif_check(avifImageSetMetadataXMP(img, buf, n), "xmp");
    free(buf);
  }
  if (forcedStops >= 0) stops = forcedStops;

  avifRGBImage r;
  avifRGBImageSetDefaults(&r, img);
  r.format = hasAlpha ? AVIF_RGB_FORMAT_RGBA : AVIF_RGB_FORMAT_RGB;
  r.alphaPremultiplied = img->alphaPremultiplied;
  r.pixels = (uint8_t *)px;
  r.rowBytes = stride;
  avif_check(avifImageRGBToYUV(img, &r), "rgb to yuv");

  // Apple's gain map among the auxiliary images.
  struct heif_image_handle *gh = NULL;
  int nAux = heif_image_handle_get_number_of_auxiliary_images(h, LIBHEIF_AUX_IMAGE_FILTER_OMIT_ALPHA);
  if (nAux > 0) {
    heif_item_id *ids = calloc(nAux, sizeof *ids);
    heif_image_handle_get_list_of_auxiliary_image_IDs(h, LIBHEIF_AUX_IMAGE_FILTER_OMIT_ALPHA, ids, nAux);
    for (int i = 0; i < nAux && !gh; i++) {
      struct heif_image_handle *a;
      const char *type;
      if (heif_image_handle_get_auxiliary_image_handle(h, ids[i], &a).code != heif_error_Ok) continue;
      if (heif_image_handle_get_auxiliary_type(a, &type).code == heif_error_Ok) {
        if (!strcmp(type, APPLE_GAIN_MAP)) gh = a;
        heif_image_handle_release_auxiliary_type(a, &type);
      }
      if (gh != a) heif_image_handle_release(a);
    }
    free(ids);
  }

  if (gh && !sdr && stops > 0) {
    struct heif_image *g;
    heif_check(heif_decode_image(gh, &g, heif_colorspace_monochrome, heif_chroma_monochrome, NULL), "decode gain map");
    if (heif_image_get_bits_per_pixel_range(g, heif_channel_Y) != 8) die("gain map", "not 8-bit");
    int gw = heif_image_get_width(g, heif_channel_Y), ghh = heif_image_get_height(g, heif_channel_Y);
    // The gain map must cover the image the same way up; a rotation mismatch would misplace it.
    if (fabs((double)gw / ghh - (double)w / ht) > 0.02 * w / ht)
      die("gain map", "aspect ratio differs from the image (rotation mismatch?)");
    int gstride;
    const uint8_t *gp = heif_image_get_plane_readonly(g, heif_channel_Y, &gstride);

    double H = exp2(stops);
    uint8_t lut[256];
    for (int v = 0; v < 256; v++) lut[v] = (uint8_t)lround(255 * log2(1 + (H - 1) * eotf_srgb(v / 255.0)) / stops);

    avifGainMap *gm = avifGainMapCreate();
    gm->image = avifImageCreate(gw, ghh, 8, AVIF_PIXEL_FORMAT_YUV400);
    gm->image->yuvRange = AVIF_RANGE_FULL;
    gm->image->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_BT601;
    avif_check(avifImageAllocatePlanes(gm->image, AVIF_PLANES_YUV), "gain map planes");
    for (int y = 0; y < ghh; y++) {
      uint8_t *row = gm->image->yuvPlanes[AVIF_CHAN_Y] + (size_t)y * gm->image->yuvRowBytes[AVIF_CHAN_Y];
      for (int x = 0; x < gw; x++) row[x] = lut[gp[(size_t)y * gstride + x]];
    }

    avifSignedFraction zero = {0, 1}, max;
    avifUnsignedFraction one = {1, 1}, headroom;
    if (!avifDoubleToSignedFraction(stops, &max) || !avifDoubleToUnsignedFraction(stops, &headroom))
      die("headroom", "cannot represent");
    for (int c = 0; c < 3; c++) {
      gm->gainMapMin[c] = zero;
      gm->gainMapMax[c] = max;
      gm->gainMapGamma[c] = one;
      gm->baseOffset[c] = zero;
      gm->alternateOffset[c] = zero;
    }
    gm->baseHdrHeadroom = (avifUnsignedFraction){0, 1};
    gm->alternateHdrHeadroom = headroom;
    gm->useBaseColorSpace = AVIF_TRUE;  // Apple applies the map in the base (Display P3) space
    gm->altColorPrimaries = img->colorPrimaries;
    gm->altTransferCharacteristics = AVIF_TRANSFER_CHARACTERISTICS_UNSPECIFIED;
    gm->altMatrixCoefficients = AVIF_MATRIX_COEFFICIENTS_UNSPECIFIED;
    gm->altYUVRange = AVIF_RANGE_FULL;
    gm->altDepth = 10;
    gm->altPlaneCount = 3;
    img->gainMap = gm;
    heif_image_release(g);
    if (verbose) fprintf(stderr, "gain map %dx%d kept (image %dx%d), headroom %.3f stops\n", gw, ghh, w, ht, stops);
  } else if (verbose) {
    fprintf(stderr, "%s\n", sdr ? "--sdr: no gain map" : !gh ? "no Apple gain map: plain AVIF" : "headroom 0: plain AVIF");
  }
  if (gh) heif_image_handle_release(gh);

  avifEncoder *enc = avifEncoderCreate();
  enc->quality = quality;
  enc->qualityAlpha = AVIF_QUALITY_LOSSLESS;
  enc->qualityGainMap = gmQuality;
  enc->speed = speed;
  enc->maxThreads = 4;
  avifRWData out = AVIF_DATA_EMPTY;
  avif_check(avifEncoderWrite(enc, img, &out), "encode");
  FILE *f = fopen(outPath, "wb");
  if (!f || fwrite(out.data, 1, out.size, f) != out.size || fclose(f)) die("write", outPath);
  if (verbose) fprintf(stderr, "wrote %s: %zu bytes, %dx%d, alpha %s\n", outPath, out.size, w, ht, hasAlpha ? "yes" : "no");

  avifRWDataFree(&out);
  avifEncoderDestroy(enc);
  avifImageDestroy(img);
  heif_image_release(rgb);
  heif_image_handle_release(h);
  heif_context_free(ctx);
  return 0;
}
