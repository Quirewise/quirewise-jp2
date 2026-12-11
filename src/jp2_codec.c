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

QwStatus qwjp2_probe(const void *data, size_t size)
{
    const uint8_t *bytes = (const uint8_t *)data;
    if (!bytes || size < 4u) return QW_STATUS_ERR_FORMAT;
    if (size < sizeof(qwjp2_signature) &&
        memcmp(bytes, qwjp2_signature, size) == 0) {
        return QW_STATUS_OK;
    }
    if (qwjp2_is_container(bytes, size)) return QW_STATUS_OK;
    return (bytes[0] == 0xffu && bytes[1] == 0x4fu &&
            bytes[2] == 0xffu && bytes[3] == 0x51u)
               ? QW_STATUS_OK
               : QW_STATUS_ERR_FORMAT;
}

static int qwjp2_decode_impl(const void *data, size_t size,
                            uint8_t resolution_reduction,
                            QwPageImage *out_image)
{
    const uint8_t *bytes = (const uint8_t *)data;
    QwPageImage page;
    int rc;

    if (bytes == NULL || size == 0u || out_image == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_image, 0, sizeof(*out_image));
    memset(&page, 0, sizeof(page));
    if (qwjp2_probe(bytes, size) != QW_STATUS_OK) {
        return QW_STATUS_ERR_FORMAT;
    }
    rc = resolution_reduction == 0u
             ? qwjp2_decode_internal_gray8(bytes, size, &page)
             : qwjp2_decode_internal_gray8_reduced(bytes, size,
                                                   resolution_reduction, &page);
    if (rc != QW_STATUS_OK) {
        free((void *)page.data);
        return rc;
    }
    if (page.data == NULL || page.width == 0u || page.height == 0u) {
        free((void *)page.data);
        return QW_STATUS_ERR_DECODE;
    }
    *out_image = page;
    return QW_STATUS_OK;
}

QwStatus qwjp2_decode(const void *data, size_t size, QwPageImage *out_image)
{
    return qwjp2_decode_impl(data, size, 0u, out_image);
}

QwStatus qwjp2_decode_reduced(const void *data, size_t size,
                              uint8_t resolution_reduction,
                              QwPageImage *out_image)
{
    return qwjp2_decode_impl(data, size, resolution_reduction, out_image);
}

int qwjp2_decode_status(const void *data, size_t size, QwPageImage *out_image)
{
    return qwjp2_decode_impl(data, size, 0u, out_image);
}

void qwjp2_free(QwPageImage *image)
{
    if (image == NULL) return;
    free((void *)image->data);
    memset(image, 0, sizeof(*image));
}
