// img_scale.c — area-average downscaling, one source row at a time
// -----------------------------------------------------------------------------
// Coordinates are exact integers: across, a source pixel is dw units wide and a
// destination pixel sw units, so both rows are sw*dw units long (likewise down,
// with dh and sh).  A weight is the length of the overlap; the weights of one
// destination pixel add up to sw * sh.
// -----------------------------------------------------------------------------
#include "img_scale.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

void img_scale_target(int width, int height, uint64_t max_pixels, int max_w, int max_h,
                      int *out_w, int *out_h) {
    const double pixels = (double)width * (double)height;
    double s = 1.0;
    if (max_pixels && pixels > (double)max_pixels) s = sqrt((double)max_pixels / pixels);
    if (max_w > 0 && (double)width  * s > max_w) s = (double)max_w / width;
    if (max_h > 0 && (double)height * s > max_h) s = (double)max_h / height;

    int w = width, h = height;
    if (s < 1.0) {
        w = (int)((double)width * s);
        h = (int)((double)height * s);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        // (a side raised to 1 leaves the other to meet the pixel limit)
        if (max_pixels && (uint64_t)w * (uint64_t)h > max_pixels) {
            if (w > h) w = (int)(max_pixels / (uint64_t)h);
            else       h = (int)(max_pixels / (uint64_t)w);
        }
    }
    *out_w = w;
    *out_h = h;
}

// Reduce a source row to dw cells of 4 sums: colour * alpha * weight, and alpha * weight
static void reduce_row(const uint8_t *src, int sw, uint64_t *cells, int dw) {
    memset(cells, 0, (size_t)dw * 4 * sizeof(*cells));
    int      x    = 0;
    uint64_t edge = (uint64_t)sw;                   // where destination pixel x ends
    for (int i = 0; i < sw; i++, src += 4) {
        const uint64_t start = (uint64_t)i * (uint64_t)dw, end = start + (uint64_t)dw;
        const uint64_t first = end <= edge ? (uint64_t)dw : edge - start;
        const uint32_t a = src[3];
        const uint32_t r = src[0] * a, g = src[1] * a, b = src[2] * a;
        uint64_t *c = cells + (size_t)x * 4;
        c[0] += r * first; c[1] += g * first; c[2] += b * first; c[3] += a * first;
        if (end >= edge && x + 1 < dw) {            // the pixel reaches the next cell
            const uint64_t rest = (uint64_t)dw - first;
            c[4] += r * rest; c[5] += g * rest; c[6] += b * rest; c[7] += a * rest;
            x++;
            edge += (uint64_t)sw;
        }
    }
}

static void emit_row(const uint64_t *acc, int dw, uint64_t total, uint8_t *dst) {
    for (int x = 0; x < dw; x++, acc += 4, dst += 4) {
        const uint64_t a = acc[3];
        for (int k = 0; k < 3; k++) dst[k] = a ? (uint8_t)((acc[k] + a / 2) / a) : 0;
        dst[3] = (uint8_t)((a + total / 2) / total);
    }
}

int img_scale_area(int sw, int sh, ImgRowFn row, void *user,
                   uint8_t *dst, int dw, int dh, size_t pitch) {
    if (dw < 1 || dh < 1 || dw > sw || dh > sh) return 0;
    // The sums reach sw * sh * 255 * 255 and must fit 64 bits
    if ((uint64_t)sw * (uint64_t)sh > UINT64_MAX / (255u * 255u * 2u)) return 0;
    if ((size_t)sw > SIZE_MAX / 4 || (size_t)dw > SIZE_MAX / (4 * sizeof(uint64_t))) return 0;

    const size_t n = (size_t)dw * 4;
    uint8_t  *line  = malloc((size_t)sw * 4);
    uint64_t *cells = malloc(n * sizeof(*cells));
    uint64_t *acc   = calloc(n, sizeof(*acc));
    int ok = line && cells && acc;

    const uint64_t total = (uint64_t)sw * (uint64_t)sh;
    int      y    = 0;
    uint64_t edge = (uint64_t)sh;                   // where destination row y ends
    for (int j = 0; ok && j < sh; j++) {
        if (!row(user, j, line)) { ok = 0; break; }
        reduce_row(line, sw, cells, dw);

        const uint64_t start = (uint64_t)j * (uint64_t)dh, end = start + (uint64_t)dh;
        const uint64_t first = end <= edge ? (uint64_t)dh : edge - start;
        for (size_t i = 0; i < n; i++) acc[i] += cells[i] * first;
        if (end >= edge) {                          // row y is complete
            emit_row(acc, dw, total, dst + (size_t)y * pitch);
            const uint64_t rest = (uint64_t)dh - first;
            for (size_t i = 0; i < n; i++) acc[i] = cells[i] * rest;
            y++;
            edge += (uint64_t)sh;
        }
    }

    free(line);
    free(cells);
    free(acc);
    return ok;
}
