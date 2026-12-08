#include "jp2_compat.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t qwjp2_signature[12] = {
    0x00u, 0x00u, 0x00u, 0x0cu, 0x6au, 0x50u, 0x20u, 0x20u,
    0x0du, 0x0au, 0x87u, 0x0au
};

static int qwjp2_is_container(const uint8_t *data, size_t size)
{
    return data && size >= sizeof(qwjp2_signature) &&
           memcmp(data, qwjp2_signature, sizeof(qwjp2_signature)) == 0;
}

uint32_t qwjp2_abi_version(void)
{
    return QUIREWISE_JP2_ABI_VERSION;
}

int qwjp2_probe(const void *data, size_t size)
{
    const uint8_t *bytes = (const uint8_t *)data;
    if (!bytes || size < 4u) return 0;
    if (size < sizeof(qwjp2_signature) &&
        memcmp(bytes, qwjp2_signature, size) == 0) {
        return 1;
    }
    return qwjp2_is_container(bytes, size) ||
           (bytes[0] == 0xffu && bytes[1] == 0x4fu &&
            bytes[2] == 0xffu && bytes[3] == 0x51u);
}

static int qwjp2_page_to_image(QwJp2Page *page, QwJp2Image *out_image)
{
    if (page->data == NULL || page->width == 0u || page->height == 0u) {
        free(page->data);
        return 0;
    }
    out_image->pixels = page->data;
    out_image->size = page->size;
    out_image->width = page->width;
    out_image->height = page->height;
    out_image->channels = page->kind == QWJP2_PAGE_RGB24
                              ? QWJP2_CHANNELS_RGB24
                              : QWJP2_CHANNELS_GRAY8;
    return 1;
}

static int qwjp2_decode_impl(const void *data, size_t size,
                            uint8_t resolution_reduction,
                            QwJp2Image *out_image)
{
    const uint8_t *bytes = (const uint8_t *)data;
    QwJp2Page page;
    int rc;

    if (bytes == NULL || size == 0u || out_image == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_image, 0, sizeof(*out_image));
    memset(&page, 0, sizeof(page));
    if (!qwjp2_probe(bytes, size)) {
        return QW_STATUS_ERR_FORMAT;
    }
    rc = resolution_reduction == 0u
             ? qwjp2_decode_internal_gray8(bytes, size, &page)
             : qwjp2_decode_internal_gray8_reduced(bytes, size,
                                                   resolution_reduction, &page);
    if (rc != QW_STATUS_OK) {
        free(page.data);
        return rc;
    }
    if (!qwjp2_page_to_image(&page, out_image)) {
        return QW_STATUS_ERR_DECODE;
    }
    return QW_STATUS_OK;
}

int qwjp2_decode_status(const void *data, size_t size, QwJp2Image *out_image)
{
    return qwjp2_decode_impl(data, size, 0u, out_image);
}

int qwjp2_decode(const void *data, size_t size, QwJp2Image *out_image)
{
    return qwjp2_decode_impl(data, size, 0u, out_image) == QW_STATUS_OK;
}

int qwjp2_decode_reduced(const void *data, size_t size,
                         uint8_t resolution_reduction, QwJp2Image *out_image)
{
    return qwjp2_decode_impl(data, size, resolution_reduction, out_image) ==
           QW_STATUS_OK;
}

void qwjp2_free(QwJp2Image *image)
{
    if (image == NULL) return;
    free(image->pixels);
    memset(image, 0, sizeof(*image));
}
