#ifndef QUIREWISE_JP2_INTERNAL_H
#define QUIREWISE_JP2_INTERNAL_H

#include "quirewise/jp2/jp2.h"
#include "quirewise/types/status.h"

/* Decoder-internal page view; the public API converts this to QwJp2Image. */
typedef struct QwJp2Page {
    uint8_t *data; /* malloc-owned */
    size_t size;
    int kind;
    uint32_t width;
    uint32_t height;
} QwJp2Page;

#define QWJP2_PAGE_RGB24 3
#define QWJP2_PAGE_GRAY8 2

#include <stddef.h>
#include <stdint.h>

/* Internal entry points shared by the JP2 sources. */
QwStatus qwjp2_validate_structure(const void *input, size_t size);
int qwjp2_decode_internal_gray8_reduced(const void *input, size_t size,
                                             uint8_t resolution_reduction,
                                             QwJp2Page *out_page);
int qwjp2_decode_internal_gray8(const void *input, size_t size,
                                     QwJp2Page *out_page);

#define QWJP2_MAX_DIMENSION ((size_t)32768u)
#define QWJP2_MAX_DECODED_PIXELS ((size_t)2000000u)

static inline int qwjp2_dimensions_within_limits(uint32_t width,
                                                      uint32_t height)
{
    return width != 0u && height != 0u &&
           (size_t)width <= QWJP2_MAX_DIMENSION &&
           (size_t)height <= QWJP2_MAX_DIMENSION &&
           (size_t)width <=
               QWJP2_MAX_DECODED_PIXELS / (size_t)height;
}

static inline int qwjp2_checked_size_mul(size_t left, size_t right,
                                              size_t *out)
{
    if (out == NULL) {
        return 0;
    }
    if (left != 0u && right > (size_t)-1 / left) {
        return 0;
    }
    *out = left * right;
    return 1;
}

#endif /* QUIREWISE_JP2_INTERNAL_H */
