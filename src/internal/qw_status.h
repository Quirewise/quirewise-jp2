#ifndef QW_JP2_STATUS_H
#define QW_JP2_STATUS_H

/* Decoder-internal status codes. They match the historical quirewise-base
 * values so ported call sites keep their meaning; the public API only exposes
 * success/failure. */
typedef enum QwJp2Status {
    QW_STATUS_OK = 0,
    QW_STATUS_ERR_INVALID_ARGUMENT = -1,
    QW_STATUS_ERR_OUT_OF_MEMORY = -2,
    QW_STATUS_ERR_IO = -3,
    QW_STATUS_ERR_FORMAT = -4,
    QW_STATUS_ERR_UNSUPPORTED = -5,
    QW_STATUS_ERR_DECODE = -6,
    QW_STATUS_ERR_EMPTY = -8,
    QW_STATUS_ERR_EXTERNAL_DECODER_REQUIRED = -9,
    QW_STATUS_ERR_RESOURCE_LIMIT = -11
} QwJp2Status;

#endif /* QW_JP2_STATUS_H */
