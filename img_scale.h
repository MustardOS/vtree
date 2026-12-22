#ifndef IMG_SCALE_H
#define IMG_SCALE_H

#include <stddef.h>
#include <stdint.h>

/* Downscaling of large images by area averaging.  No SDL.  Pixels are 8-bit
 * R, G, B, A bytes with straight (not premultiplied) alpha. */

/* The size to keep a width x height image at: unchanged if within the limits,
 * else the largest of about the same shape with at most max_pixels pixels and
 * sides no longer than max_w and max_h.  A limit of 0 means none.  width and
 * height must be positive; the results are at least 1. */
void img_scale_target(int width, int height, uint64_t max_pixels, int max_w, int max_h,
                      int *out_w, int *out_h);

/* Write source row y (width * 4 bytes) into row; return 0 on failure. */
typedef int (*ImgRowFn)(void *user, int y, uint8_t *row);

/* Average an sw x sh image down to dw x dh (1 <= dw <= sw, 1 <= dh <= sh) into
 * dst, whose rows are pitch bytes apart.  Each source row is asked for once, in
 * order.  Colour is weighted by alpha, so that the colour of transparent pixels
 * does not bleed into visible ones.  Returns 0 on bad sizes, out of memory or a
 * failed row. */
int img_scale_area(int sw, int sh, ImgRowFn row, void *user,
                   uint8_t *dst, int dw, int dh, size_t pitch);

#endif /* IMG_SCALE_H */
