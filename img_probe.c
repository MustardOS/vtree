// img_probe.c — image dimensions from the header alone
// -----------------------------------------------------------------------------
// The walkers are as lenient as the decoders where leniency changes which header
// is found (JPEG and GIF skip stray bytes), so that the dimensions reported are
// the ones the decoder will use.  Anything else that is unexpected is refused.
// -----------------------------------------------------------------------------
#include "img_probe.h"
#include <string.h>

// A window on the input, so that byte-wise walking does not mean byte-wise reads
typedef struct {
    ImgReadFn read;
    void     *user;
    uint64_t  base;
    size_t    len;
    uint8_t   buf[4096];
} Src;

// The byte at off, or -1 past the end of the data or of the scan limit
static int src_byte(Src *s, uint64_t off) {
    if (off >= IMG_PROBE_SCAN_LIMIT) return -1;
    if (off < s->base || off - s->base >= s->len) {
        size_t got = s->read(s->user, off, s->buf, sizeof(s->buf));
        if (got > sizeof(s->buf)) got = 0;
        s->base = off;
        s->len  = got;
        if (got == 0) return -1;
    }
    return s->buf[off - s->base];
}

static int src_bytes(Src *s, uint64_t off, uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        const int c = src_byte(s, off + i);
        if (c < 0) return 0;
        out[i] = (uint8_t)c;
    }
    return 1;
}

static uint32_t be16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint32_t le16(const uint8_t *p) { return ((uint32_t)p[1] << 8) | p[0]; }
static uint32_t be32(const uint8_t *p) { return (be16(p) << 16) | be16(p + 2); }
static uint32_t le32(const uint8_t *p) { return (le16(p + 2) << 16) | le16(p); }
static uint32_t le24(const uint8_t *p) { return ((uint32_t)p[2] << 16) | le16(p); }

static ImgProbeResult found(ImgInfo *out, uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return IMG_PROBE_BAD;
    out->width  = w;
    out->height = h;
    return IMG_PROBE_OK;
}

// Signature, then IHDR as the first chunk: length 13, "IHDR", width, height
static ImgProbeResult probe_png(Src *s, ImgInfo *out) {
    static const uint8_t head[16] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R' };
    uint8_t h[24];
    if (!src_bytes(s, 0, h, sizeof(h)) || memcmp(h, head, sizeof(head)) != 0) return IMG_PROBE_BAD;
    const uint32_t w = be32(h + 16), ht = be32(h + 20);
    if (w > 0x7FFFFFFFu || ht > 0x7FFFFFFFu) return IMG_PROBE_BAD;
    return found(out, w, ht);
}

// Walk the marker segments to the frame header (SOFn)
static ImgProbeResult probe_jpeg(Src *s, ImgInfo *out) {
    uint64_t pos = 2;
    for (;;) {
        int c = src_byte(s, pos++);
        if (c < 0) return IMG_PROBE_BAD;
        if (c != 0xFF) continue;                                // stray byte between segments
        do { c = src_byte(s, pos++); } while (c == 0xFF);       // fill bytes
        if (c < 0) return IMG_PROBE_BAD;
        if (c == 0x00 || c == 0x01 || (c >= 0xD0 && c <= 0xD7)) continue;   // no payload
        // Reserved codes, a second SOI, EOI, or scan data before any frame header
        if (c < 0xC0 || c == 0xD8 || c == 0xD9 || c == 0xDA) return IMG_PROBE_BAD;

        uint8_t l[2];
        if (!src_bytes(s, pos, l, sizeof(l))) return IMG_PROBE_BAD;
        const uint32_t len = be16(l);                           // includes its own two bytes
        if (len < 2) return IMG_PROBE_BAD;

        if (c >= 0xC0 && c <= 0xCF && c != 0xC4 && c != 0xC8 && c != 0xCC) {
            uint8_t f[5];                                       // precision, height, width
            if (len < 8 || !src_bytes(s, pos + 2, f, sizeof(f))) return IMG_PROBE_BAD;
            return found(out, be16(f + 3), be16(f + 1));
        }
        pos += len;
    }
}

// File header (14 bytes), then a DIB header whose size says how wide its fields are
static ImgProbeResult probe_bmp(Src *s, ImgInfo *out) {
    uint8_t h[26];
    if (!src_bytes(s, 0, h, 22)) return IMG_PROBE_BAD;
    const uint32_t dib = le32(h + 14);
    if (dib == 12) return found(out, le16(h + 18), le16(h + 20));   // OS/2 1.x
    if (dib < 16 || !src_bytes(s, 0, h, sizeof(h))) return IMG_PROBE_BAD;
    const uint32_t w = le32(h + 18);
    uint32_t       ht = le32(h + 22);
    if (w > 0x7FFFFFFFu || ht == 0x80000000u) return IMG_PROBE_BAD;
    if (ht > 0x7FFFFFFFu) ht = 0u - ht;                             // negative: rows stored top-down
    return found(out, w, ht);
}

// Skip one GIF data sub-block; its length, or -1 at the end of the data
static int gif_skip_block(Src *s, uint64_t *pos) {
    const int n = src_byte(s, *pos);
    if (n >= 0) *pos += 1u + (unsigned)n;
    return n;
}

// Logical screen, then on to the first image descriptor, whose frame may be larger
static ImgProbeResult probe_gif(Src *s, ImgInfo *out) {
    uint8_t h[13];
    if (!src_bytes(s, 0, h, sizeof(h))) return IMG_PROBE_BAD;
    if (memcmp(h, "GIF87a", 6) != 0 && memcmp(h, "GIF89a", 6) != 0) return IMG_PROBE_BAD;
    const uint32_t sw = le16(h + 6), sh = le16(h + 8);
    uint64_t pos = sizeof(h);
    if (h[10] & 0x80) pos += 3u << ((h[10] & 7) + 1);               // global colour table

    for (;;) {
        const int c = src_byte(s, pos++);
        if (c < 0 || c == ';') return IMG_PROBE_BAD;                // no image
        if (c == '!') {
            const int label = src_byte(s, pos++);
            if (label < 0) return IMG_PROBE_BAD;
            // The decoder takes a graphic control block's first sub-block whatever its length
            if (label == 0xF9 && gif_skip_block(s, &pos) < 0) return IMG_PROBE_BAD;
            int n;
            do { n = gif_skip_block(s, &pos); } while (n > 0);
            if (n < 0) return IMG_PROBE_BAD;
        } else if (c == ',') {
            uint8_t d[8];                                           // left, top, width, height
            if (!src_bytes(s, pos, d, sizeof(d))) return IMG_PROBE_BAD;
            const uint32_t fw = le16(d + 4), fh = le16(d + 6);
            if (fw == 0 || fh == 0) return IMG_PROBE_BAD;
            return found(out, fw > sw ? fw : sw, fh > sh ? fh : sh);
        }                                                           // else: stray byte, ignored
    }
}

static ImgProbeResult probe_tga(Src *s, ImgInfo *out) {
    uint8_t h[18];
    if (!src_bytes(s, 0, h, sizeof(h))) return IMG_PROBE_BAD;
    return found(out, le16(h + 12), le16(h + 14));
}

static int is_space(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

// The next number of a PNM header, read as the decoder reads it: white space and
// comments before it, and one more byte after it.  Refused if that byte is not
// white space, or if the number would not fit an int.
static int pnm_number(Src *s, uint64_t *pos, uint32_t *out) {
    int c;
    do {
        c = src_byte(s, (*pos)++);
        if (c == '#') {
            do { c = src_byte(s, (*pos)++); } while (c >= 0 && c != '\r' && c != '\n');
        }
    } while (is_space(c));

    if (c < '0' || c > '9') return 0;
    uint32_t n = 0;
    do {
        const uint32_t digit = (uint32_t)(c - '0');
        if (n > (0x7FFFFFFFu - digit) / 10u) return 0;
        n = n * 10u + digit;
        c = src_byte(s, (*pos)++);
    } while (c >= '0' && c <= '9');
    *out = n;
    return is_space(c);
}

// "P1" to "P6", then width and height as text
static ImgProbeResult probe_pnm(Src *s, ImgInfo *out) {
    uint64_t pos = 2;
    uint32_t w, h;
    if (!pnm_number(s, &pos, &w) || !pnm_number(s, &pos, &h)) return IMG_PROBE_BAD;
    return found(out, w, h);
}

// "qoif", width, height, channels, colour space
static ImgProbeResult probe_qoi(Src *s, ImgInfo *out) {
    uint8_t h[14];
    if (!src_bytes(s, 0, h, sizeof(h))) return IMG_PROBE_BAD;
    return found(out, be32(h + 4), be32(h + 8));
}

// RIFF header, then the first chunk: the extended header (VP8X), which gives the
// canvas the decoder allocates, or a lossy (VP8) or lossless (VP8L) image
static ImgProbeResult probe_webp(Src *s, ImgInfo *out) {
    uint8_t h[30];
    if (!src_bytes(s, 0, h, 25)) return IMG_PROBE_BAD;
    if (memcmp(h + 12, "VP8L", 4) == 0) {
        if (h[20] != 0x2F) return IMG_PROBE_BAD;
        const uint32_t bits = le32(h + 21);                         // 14 bits each, less one
        return found(out, (bits & 0x3FFFu) + 1u, ((bits >> 14) & 0x3FFFu) + 1u);
    }
    if (!src_bytes(s, 0, h, sizeof(h))) return IMG_PROBE_BAD;
    if (memcmp(h + 12, "VP8X", 4) == 0)
        return found(out, le24(h + 24) + 1u, le24(h + 27) + 1u);
    if (memcmp(h + 12, "VP8 ", 4) == 0) {
        // A key frame (bit 0 clear) and its start code; the top 2 bits of a size are scaling
        if ((h[20] & 1) || h[23] != 0x9D || h[24] != 0x01 || h[25] != 0x2A) return IMG_PROBE_BAD;
        return found(out, le16(h + 26) & 0x3FFFu, le16(h + 28) & 0x3FFFu);
    }
    return IMG_PROBE_BAD;
}

ImgProbeResult img_probe(ImgReadFn read, void *user, int is_tga, ImgInfo *out) {
    Src s;
    s.read = read;
    s.user = user;
    s.base = 0;
    s.len  = 0;
    out->format = IMG_FMT_UNKNOWN;
    out->width  = out->height = 0;

    if (is_tga) {
        out->format = IMG_FMT_TGA;
        return probe_tga(&s, out);
    }

    // Signatures no longer than the ones SDL_image goes by, so that nothing it
    // would take for one of these formats passes as unknown
    uint8_t m[12] = { 0 };
    for (size_t i = 0; i < sizeof(m); i++) {
        const int c = src_byte(&s, i);
        if (c < 0) break;
        m[i] = (uint8_t)c;
    }
    if (memcmp(m, "\x89PNG", 4) == 0) { out->format = IMG_FMT_PNG;  return probe_png(&s, out); }
    if (m[0] == 0xFF && m[1] == 0xD8) { out->format = IMG_FMT_JPEG; return probe_jpeg(&s, out); }
    if (m[0] == 'B' && m[1] == 'M')   { out->format = IMG_FMT_BMP;  return probe_bmp(&s, out); }
    if (memcmp(m, "GIF8", 4) == 0)    { out->format = IMG_FMT_GIF;  return probe_gif(&s, out); }
    if (m[0] == 'P' && m[1] >= '1' && m[1] <= '6') { out->format = IMG_FMT_PNM; return probe_pnm(&s, out); }
    if (memcmp(m, "qoif", 4) == 0)    { out->format = IMG_FMT_QOI;  return probe_qoi(&s, out); }
    if (memcmp(m, "RIFF", 4) == 0 && memcmp(m + 8, "WEBP", 4) == 0) { out->format = IMG_FMT_WEBP; return probe_webp(&s, out); }
    return IMG_PROBE_UNKNOWN;
}

int img_probe_too_large(uint32_t width, uint32_t height) {
    return (uint64_t)width * height > IMG_PROBE_MAX_PIXELS;
}
