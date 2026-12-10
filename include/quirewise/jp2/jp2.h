#ifndef QUIREWISE_JP2_H
#define QUIREWISE_JP2_H

/*
 * JPEG 2000 decoder, first-party implementation.
 *
 * Zero dependencies: the translation units under src/ use only the C standard
 * library and its own tables. No OpenJPEG, no Jasper.
 *
 * Scope: the first image of a JP2 container (ISO/IEC 15444-1) or a raw
 * codestream (SOC marker). The decoder covers the tile/partition layout,
 * packet headers (LRCP, RLCP, RPCL, PCRL, CPRL progressions, precincts,
 * packed headers), tier-1 MQ arithmetic decoding, and the 5/3 and 9/7 wavelet
 * transforms, producing 8-bit grayscale, RGB24, or RGBA32 when the
 * container's channel definition declares an alpha channel.
 *
 * Not provided: the JP2 compositing/colour management layers (ICC, palette,
 * channel definitions beyond the common ones), multiple resolution levels
 * beyond the first, and encoding.
 */

#include "quirewise/types/page.h"
#include "quirewise/types/status.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped only for ABI-incompatible changes to the declarations below. */
#define QUIREWISE_JP2_ABI_VERSION 2u

uint32_t qwjp2_abi_version(void);

/* Returns QW_STATUS_OK when the input looks like a JP2 container or a raw
 * codestream, QW_STATUS_ERR_FORMAT otherwise. */
QwStatus qwjp2_probe(const void *data, size_t size);

/*
 * Decodes the first image into `out_image`. On success the caller owns
 * out_image->data and must release it with qwjp2_free().
 * Returns QW_STATUS_OK on success and a negative taxonomy code on invalid,
 * unsupported, truncated or oversized input. Dimensions are capped (32768 per
 * side, 2,000,000 pixels).
 */
QwStatus qwjp2_decode(const void *data, size_t size, QwPageImage *out_image);

/*
 * Structural validation only: parses the container and codestream markers
 * without decoding any pixel data. Returns 0 when the stream is coherent and
 * a negative QwStatus otherwise, so callers can distinguish failure kinds.
 */
QwStatus qwjp2_validate_structure(const void *data, size_t size);

/*
 * Decodes with a resolution reduction (0 = full size, 1 = half, ...), which is
 * how JPEG 2000 delivers lower-resolution proxies. Returns QwStatus with the
 * same ownership contract as qwjp2_decode.
 */
QwStatus qwjp2_decode_reduced(const void *data, size_t size,
                              uint8_t resolution_reduction,
                              QwPageImage *out_image);

/*
 * Same as qwjp2_decode but returns a status code: 0 on success, and a negative
 * code that distinguishes invalid/unsupported input from resource-limit
 * rejections (which callers may want to report differently).
 */
int qwjp2_decode_status(const void *data, size_t size, QwPageImage *out_image);

/* Releases an image returned by qwjp2_decode or qwjp2_decode_reduced.
 * Zeroes the struct. */
void qwjp2_free(QwPageImage *image);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_JP2_H */
