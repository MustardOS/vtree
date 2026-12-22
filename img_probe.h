#ifndef IMG_PROBE_H
#define IMG_PROBE_H

#include <stddef.h>
#include <stdint.h>

/* Reads an image's dimensions from its header, before anything is decoded, so
 * that an oversized image can be refused.  The input is untrusted: every read is
 * checked, and at most IMG_PROBE_SCAN_LIMIT bytes are examined.  No SDL. */

/* Images of more pixels than this are refused without being decoded. */
#define IMG_PROBE_MAX_PIXELS 50000000ULL

/* How far into a file the dimensions are looked for */
#define IMG_PROBE_SCAN_LIMIT (32u * 1024u * 1024u)

typedef enum {
    IMG_FMT_UNKNOWN,    /* none of the below: the header is not examined */
    IMG_FMT_PNG,
    IMG_FMT_JPEG,
    IMG_FMT_BMP,
    IMG_FMT_GIF,
    IMG_FMT_TGA,
    IMG_FMT_PNM,
    IMG_FMT_QOI,
    IMG_FMT_WEBP
} ImgFormat;

typedef enum {
    IMG_PROBE_OK,        /* format, width and height are set */
    IMG_PROBE_BAD,       /* a known format whose dimensions cannot be read: do not decode */
    IMG_PROBE_UNKNOWN    /* not a format probed here */
} ImgProbeResult;

typedef struct {
    ImgFormat format;
    uint32_t  width, height;   /* both non-zero when the result is IMG_PROBE_OK */
} ImgInfo;

/* Copy up to n bytes starting at offset into buf; return how many, 0 at the end
 * of the data or on error. */
typedef size_t (*ImgReadFn)(void *user, uint64_t offset, void *buf, size_t n);

/* The format is judged by content.  TGA has no signature, so the caller says
 * with is_tga that the file is to be read as one (by its extension, as SDL_image
 * decides it); the content is then not looked at for other signatures.
 * For GIF the larger of the screen and first frame sizes is reported. */
ImgProbeResult img_probe(ImgReadFn read, void *user, int is_tga, ImgInfo *out);

/* Non-zero if width x height is more than IMG_PROBE_MAX_PIXELS */
int img_probe_too_large(uint32_t width, uint32_t height);

#endif /* IMG_PROBE_H */
