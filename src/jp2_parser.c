#include "jp2_compat.h"
#include <limits.h>
#include "jp2_packed_headers.h"
#include "jp2_packet_body.h"
#include "jp2_packet_header.h"
#include "jp2_packet_progression.h"
#include "jp2_dwt.h"

#include "quirewise/types/status.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "jp2_parser_private.h"



QW_JP2_LOCAL void qwjp2_internal_decode_context_clear(
    QwJp2InternalDecodeContext *context)
{
    if (!context) return;
    if (context->component_contexts) {
        for (uint16_t i = 0u; i < context->component_context_count; ++i) {
            qwjp2_internal_decode_context_clear(
                &context->component_contexts[i]);
        }
        free(context->component_contexts);
    }
    free(context->coefficient_plane);
    free(context->scratch);
    free(context->coverage);
    free(context->pixels);
    memset(context, 0, sizeof(*context));
}

QW_JP2_LOCAL int qwjp2_internal_decode_context_init(
    QwJp2InternalDecodeContext *context,
    uint32_t width,
    uint32_t height,
    uint8_t decomposition_levels,
    size_t reserved_bytes)
{
    size_t coefficient_bytes;
    size_t coverage_bytes;
    size_t scratch_bytes;
    size_t scratch_capacity;
    size_t allocation_bytes;
    size_t output_bytes;
    uint8_t output_channels;

    if (!context || context->initialized || width == 0u || height == 0u ||
        !qwjp2_dimensions_within_limits(width, height)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (!qwjp2_checked_size_mul((size_t)width, (size_t)height,
                             &context->pixel_count) ||
        context->pixel_count > SIZE_MAX / sizeof(int64_t) ||
        context->pixel_count > SIZE_MAX - 7u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    output_channels = context->output_channels == 4u
                          ? 4u
                          : (context->output_channels == 3u ? 3u : 1u);
    if (!qwjp2_checked_size_mul(context->pixel_count,
                             (size_t)output_channels, &output_bytes)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    coefficient_bytes = context->pixel_count *
                        sizeof(int64_t);
    coverage_bytes = (context->pixel_count + 7u) / 8u;
    scratch_capacity = width > height ? (size_t)width : (size_t)height;
    if (reserved_bytes > (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES ||
        coefficient_bytes >
            (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES - reserved_bytes ||
        !qwjp2_checked_size_mul(scratch_capacity,
                             sizeof(int64_t), &scratch_bytes) ||
        scratch_bytes >
            (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES - reserved_bytes -
                coefficient_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    allocation_bytes = reserved_bytes + coefficient_bytes + scratch_bytes;
    if (coverage_bytes >
            (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES - allocation_bytes ||
        output_bytes >
            (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES - allocation_bytes -
                coverage_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }

    context->coefficient_plane = calloc(
        context->pixel_count, sizeof(int64_t));
    context->coverage = (uint8_t *)calloc(coverage_bytes, 1u);
    context->scratch = malloc(scratch_bytes);
    if (!context->coefficient_plane || !context->coverage ||
        !context->scratch) {
        qwjp2_internal_decode_context_clear(context);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    context->width = width;
    context->height = height;
    context->decomposition_levels = decomposition_levels;
    context->scratch_capacity = scratch_capacity;
    context->output_channels = output_channels;
    context->initialized = 1;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_internal_mosaic_context_init(
    QwJp2InternalDecodeContext *context,
    uint32_t width,
    uint32_t height,
    uint8_t decomposition_levels)
{
    size_t coverage_bytes;
    size_t allocation_bytes;

    if (!context || context->initialized || width == 0u || height == 0u ||
        !qwjp2_dimensions_within_limits(width, height)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (!qwjp2_checked_size_mul((size_t)width, (size_t)height,
                             &context->pixel_count) ||
        context->pixel_count > SIZE_MAX - 7u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    coverage_bytes = (context->pixel_count + 7u) / 8u;
    if (coverage_bytes > (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES ||
        context->pixel_count >
            (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES - coverage_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    allocation_bytes = context->pixel_count + coverage_bytes;
    if (allocation_bytes > (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    context->pixels = (uint8_t *)calloc(context->pixel_count, 1u);
    context->coverage = (uint8_t *)calloc(coverage_bytes, 1u);
    if (!context->pixels || !context->coverage) {
        qwjp2_internal_decode_context_clear(context);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    context->width = width;
    context->height = height;
    context->decomposition_levels = decomposition_levels;
    context->output_channels = 1u;
    context->mosaic_output_mode = 1u;
    context->initialized = 1;
    return QW_STATUS_OK;
}


QW_JP2_LOCAL int qwjp2_internal_quantization_supported(
    uint8_t wavelet_transform,
    const QwJp2QuantizationParameters *quantization)
{
    if (!quantization || !quantization->present) return 0;
    if (wavelet_transform == 1u) return quantization->style == 0u;
    if (wavelet_transform == 0u) {
        return (quantization->style == 1u || quantization->style == 2u) &&
               sizeof(double) == sizeof(int64_t);
    }
    return 0;
}

QW_JP2_LOCAL void qwjp2_internal_decode_set_quantization(
    QwJp2InternalDecodeContext *context,
    const QwJp2QuantizationParameters *quantization)
{
    if (!context || !quantization) return;
    context->quantization_style = quantization->style;
    context->quantization_guard_bits = quantization->guard_bits;
    context->quantization_subband_count = quantization->subband_count;
    memcpy(context->quantization_exponents, quantization->exponents,
           sizeof(context->quantization_exponents));
    memcpy(context->quantization_mantissas, quantization->mantissas,
           sizeof(context->quantization_mantissas));
}

QW_JP2_LOCAL int qwjp2_internal_rgb_context_init(
    QwJp2InternalDecodeContext *context,
    uint32_t width,
    uint32_t height,
    uint8_t decomposition_levels,
    const uint8_t component_decomposition_levels[4],
    uint8_t wavelet_transform,
    uint8_t multiple_component_transform,
    uint16_t component_count,
    uint8_t alpha_channel_type,
    const uint8_t rgb_component_indices[3],
    uint8_t alpha_component_index,
    const uint8_t component_x_sampling[4],
    const uint8_t component_y_sampling[4],
    const uint8_t precisions[4],
    const QwJp2QuantizationParameters quantizations[4],
    const uint8_t roi_shifts[4],
    size_t externally_reserved_bytes,
    int rgb_mosaic_mode)
{
    size_t pixel_count;
    size_t output_bytes;
    size_t coefficient_bytes;
    size_t coverage_bytes;
    size_t scratch_bytes;
    size_t component_reservation;
    size_t component_array_bytes;
    size_t reserved_bytes;
    size_t scratch_capacity;
    uint8_t resolved_decomposition_levels[4] = {0u};
    uint32_t resolved_component_widths[4] = {0u};
    uint32_t resolved_component_heights[4] = {0u};
    uint8_t resolved_component_x_sampling[4] = {0u};
    uint8_t resolved_component_y_sampling[4] = {0u};
    uint8_t used_components = 0u;
    uint8_t all_components;

    if (!context || context->initialized || !width || !height ||
        !quantizations || !roi_shifts ||
        !precisions || !rgb_component_indices ||
        ((component_x_sampling == NULL) !=
         (component_y_sampling == NULL)) ||
        (component_count != 3u && component_count != 4u) ||
        (component_count == 3u && alpha_channel_type != 0u) ||
        (component_count == 4u && alpha_channel_type == 0u) ||
        (component_count == 4u &&
         alpha_channel_type != 1u && alpha_channel_type != 2u) ||
        (rgb_mosaic_mode != 0 && rgb_mosaic_mode != 1) ||
        externally_reserved_bytes >
            (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES ||
        !qwjp2_dimensions_within_limits(width, height) ||
        (wavelet_transform != 0u && wavelet_transform != 1u)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    all_components = (uint8_t)((1u << component_count) - 1u);
    for (uint16_t component = 0u; component < component_count; ++component) {
        uint8_t x_sampling = component_x_sampling
            ? component_x_sampling[component] : 1u;
        uint8_t y_sampling = component_y_sampling
            ? component_y_sampling[component] : 1u;
        resolved_decomposition_levels[component] =
            component_decomposition_levels
                ? component_decomposition_levels[component]
                : decomposition_levels;
        if (!x_sampling || !y_sampling) return QW_STATUS_ERR_INVALID_ARGUMENT;
        if (rgb_mosaic_mode && (x_sampling != 1u || y_sampling != 1u)) {
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        resolved_component_x_sampling[component] = x_sampling;
        resolved_component_y_sampling[component] = y_sampling;
        resolved_component_widths[component] =
            width / x_sampling + (width % x_sampling != 0u ? 1u : 0u);
        resolved_component_heights[component] =
            height / y_sampling + (height % y_sampling != 0u ? 1u : 0u);
        if (resolved_decomposition_levels[component] > 32u ||
            (rgb_mosaic_mode &&
             resolved_decomposition_levels[component] !=
                 decomposition_levels)) {
            return QW_STATUS_ERR_UNSUPPORTED;
        }
    }
    for (size_t channel = 0u; channel < 3u; ++channel) {
        uint8_t component_index = rgb_component_indices[channel];
        uint8_t component_bit;
        if (component_index >= component_count) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        component_bit = (uint8_t)(1u << component_index);
        if (used_components & component_bit) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        used_components |= component_bit;
    }
    if (alpha_channel_type != 0u) {
        uint8_t alpha_bit;
        if (alpha_component_index >= component_count) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        alpha_bit = (uint8_t)(1u << alpha_component_index);
        if (used_components & alpha_bit) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        used_components |= alpha_bit;
    }
    if (used_components != all_components ||
        (multiple_component_transform == 1u &&
         (rgb_component_indices[0] != 0u ||
          rgb_component_indices[1] != 1u ||
          rgb_component_indices[2] != 2u ||
          (component_count == 4u && alpha_component_index != 3u)))) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (!qwjp2_checked_size_mul((size_t)width, (size_t)height, &pixel_count) ||
        pixel_count > SIZE_MAX / 3u || pixel_count > SIZE_MAX - 7u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    output_bytes = pixel_count * 3u;
    coverage_bytes = (pixel_count + 7u) / 8u;
    coefficient_bytes = 0u;
    scratch_bytes = 0u;
    scratch_capacity = 0u;
    component_reservation = 0u;
    if (!rgb_mosaic_mode) {
        if (pixel_count > SIZE_MAX / sizeof(int64_t)) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        coefficient_bytes = pixel_count * sizeof(int64_t);
        scratch_capacity = width > height ? (size_t)width : (size_t)height;
        if (!qwjp2_checked_size_mul(scratch_capacity, sizeof(int64_t),
                                 &scratch_bytes)) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        component_reservation = coefficient_bytes;
        if (scratch_bytes > SIZE_MAX - component_reservation) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        component_reservation += scratch_bytes;
        if (coverage_bytes > SIZE_MAX - component_reservation) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        component_reservation += coverage_bytes;
        if (pixel_count > SIZE_MAX - component_reservation) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        component_reservation += pixel_count;
    }
    component_array_bytes = (size_t)component_count *
                            sizeof(*context->component_contexts);
    reserved_bytes = externally_reserved_bytes;
    if (output_bytes > (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES -
                           reserved_bytes ||
        component_array_bytes >
            (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES - reserved_bytes -
                output_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    reserved_bytes += output_bytes + component_array_bytes;
    if (rgb_mosaic_mode) {
        if (coverage_bytes >
            (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES - reserved_bytes) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        reserved_bytes += coverage_bytes;
    }
    for (size_t i = 0u; i < component_count; ++i) {
        if (!qwjp2_internal_quantization_supported(wavelet_transform,
                                                     &quantizations[i])) {
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        if (rgb_mosaic_mode) continue;
        if (component_reservation >
            (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES - reserved_bytes) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        reserved_bytes += component_reservation;
    }

    context->component_contexts = (QwJp2InternalDecodeContext *)calloc(
        component_count, sizeof(*context->component_contexts));
    if (!context->component_contexts) return QW_STATUS_ERR_OUT_OF_MEMORY;
    context->component_context_count = component_count;
    if (rgb_mosaic_mode) {
        context->pixels = (uint8_t *)malloc(output_bytes ? output_bytes : 1u);
        context->coverage = (uint8_t *)calloc(coverage_bytes, 1u);
        if (!context->pixels || !context->coverage) {
            qwjp2_internal_decode_context_clear(context);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    context->width = width;
    context->height = height;
    context->pixel_count = pixel_count;
    context->decomposition_levels = decomposition_levels;
    context->source_decomposition_levels = decomposition_levels;
    context->wavelet_transform = wavelet_transform;
    context->multiple_component_transform = multiple_component_transform;
    context->alpha_channel_type = alpha_channel_type;
    memcpy(context->rgb_component_indices, rgb_component_indices,
           sizeof(context->rgb_component_indices));
    context->alpha_component_index = alpha_component_index;
    memcpy(context->component_x_sampling, resolved_component_x_sampling,
           sizeof(context->component_x_sampling));
    memcpy(context->component_y_sampling, resolved_component_y_sampling,
           sizeof(context->component_y_sampling));
    context->output_channels = alpha_channel_type != 0u ? 4u : 3u;
    context->rgb_mosaic_output_mode = (uint8_t)rgb_mosaic_mode;

    for (uint16_t i = 0u; i < component_count; ++i) {
        QwJp2InternalDecodeContext *component =
            &context->component_contexts[i];
        if (!rgb_mosaic_mode) {
            int rc = qwjp2_internal_decode_context_init(
                component, resolved_component_widths[i],
                resolved_component_heights[i],
                resolved_decomposition_levels[i],
                reserved_bytes - component_reservation);
            if (rc != QW_STATUS_OK) {
                qwjp2_internal_decode_context_clear(context);
                return rc;
            }
        }
        component->width = rgb_mosaic_mode
            ? width : resolved_component_widths[i];
        component->height = rgb_mosaic_mode
            ? height : resolved_component_heights[i];
        component->decomposition_levels =
            resolved_decomposition_levels[i];
        component->source_decomposition_levels =
            resolved_decomposition_levels[i];
        component->wavelet_transform = wavelet_transform;
        component->precision = precisions[i];
        component->roi_shift = roi_shifts[i];
        qwjp2_internal_decode_set_quantization(component, &quantizations[i]);
    }
    context->initialized = 1;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL QwJp2InternalDecodeContext *qwjp2_internal_component_context(
    QwJp2InternalDecodeContext *context,
    uint16_t component_index)
{
    if (!context) return NULL;
    if (context->component_context_count == 0u) {
        return component_index == 0u ? context : NULL;
    }
    if (!context->component_contexts ||
        component_index >= context->component_context_count) {
        return NULL;
    }
    return &context->component_contexts[component_index];
}



































































static int qwjp2_process_input(const void *input,
                                size_t size,
                                QwJp2InternalDecodeContext *internal_decode)
{
    static const uint8_t signature[12] = {
        0x00u, 0x00u, 0x00u, 0x0cu, 0x6au, 0x50u, 0x20u, 0x20u,
        0x0du, 0x0au, 0x87u, 0x0au
    };
    const uint8_t *data = (const uint8_t *)input;
    const uint8_t *codestream = NULL;
    size_t codestream_size = 0u;
    QwJp2ContainerHeader container = {0};
    QwJp2CodestreamHeader header = {0};
    int has_file_type = 0;
    int has_jp2_brand = 0;
    int has_header = 0;
    int has_codestream = 0;
    int is_container;
    int rc;
    size_t offset = 0u;

    if (!data || size < 4u) return QW_STATUS_ERR_FORMAT;
    if (size < sizeof(signature) &&
        memcmp(data, signature, size) == 0) {
        return QW_STATUS_ERR_FORMAT;
    }
    is_container = size >= sizeof(signature) &&
                   memcmp(data, signature, sizeof(signature)) == 0;
    if (!is_container) {
        if (data[0] != 0xffu || data[1] != QW_J2K_MARKER_SOC) {
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        return qwjp2_validate_codestream(data, size, NULL, &header,
                                          internal_decode);
    }

    while (offset < size) {
        QwJp2Box box;
        if (!qwjp2_read_box(data, size, offset, &box)) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (offset == 0u) {
            if (box.type != QW_JP2_BOX_SIGNATURE || box.end_offset != 12u) {
                return QW_STATUS_ERR_FORMAT;
            }
        } else if (box.type == QW_JP2_BOX_FILE_TYPE) {
            const uint8_t *payload = data + box.payload_offset;
            uint32_t major_brand;
            if (has_file_type || offset != 12u || box.payload_size < 8u ||
                ((box.payload_size - 8u) % 4u) != 0u) {
                return QW_STATUS_ERR_FORMAT;
            }
            major_brand = qwjp2_read_u32(payload);
            if (qwjp2_brand_is_jpx(major_brand)) {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
            has_jp2_brand = major_brand == QW_JP2_BRAND_JP2;
            /* A baseline JP2 can also advertise compatibility with JPX
             * readers. Only the major brand selects the required format. */
            for (size_t i = 8u; i < box.payload_size; i += 4u) {
                uint32_t brand = qwjp2_read_u32(payload + i);
                if (brand == QW_JP2_BRAND_JP2) has_jp2_brand = 1;
            }
            if (!has_jp2_brand) return QW_STATUS_ERR_UNSUPPORTED;
            has_file_type = 1;
        } else if (box.type == QW_JP2_BOX_HEADER) {
            int rc;
            if (!has_file_type || has_header || has_codestream) {
                return QW_STATUS_ERR_FORMAT;
            }
            rc = qwjp2_parse_image_header(data + box.payload_offset,
                                           box.payload_size, &container);
            if (rc != QW_STATUS_OK) return rc;
            has_header = 1;
        } else if (box.type == QW_JP2_BOX_CODESTREAM) {
            if (!has_file_type || !has_header || has_codestream) {
                return QW_STATUS_ERR_FORMAT;
            }
            codestream = data + box.payload_offset;
            codestream_size = box.payload_size;
            has_codestream = 1;
        }
        offset = box.end_offset;
    }
    if (!has_file_type || !has_header || !has_codestream) {
        return QW_STATUS_ERR_FORMAT;
    }
    rc = qwjp2_validate_codestream(codestream, codestream_size,
                                    &container, &header, internal_decode);
    if (rc != QW_STATUS_OK) return rc;
    if (internal_decode && container.has_rgb_palette_mapping) {
        return qwjp2_apply_rgb_palette_mapping(internal_decode, &container);
    }
    if (internal_decode && container.has_gray_palette_mapping) {
        return qwjp2_apply_gray_palette_mapping(internal_decode, &container);
    }
    return QW_STATUS_OK;
}

QwStatus qwjp2_validate_structure(const void *input, size_t size)
{
    return qwjp2_process_input(input, size, NULL);
}

int qwjp2_decode_internal_gray8_reduced(const void *input,
                                         size_t size,
                                         uint8_t resolution_reduction,
                                         QwPageImage *out_page)
{
    QwJp2InternalDecodeContext context = {0};
    size_t output_size;
    int rc;

    if (!out_page) return QW_STATUS_ERR_INVALID_ARGUMENT;
    memset(out_page, 0, sizeof(*out_page));
    context.resolution_reduction = resolution_reduction;
    rc = qwjp2_process_input(input, size, &context);
    if (rc == QW_STATUS_OK) {
        if (!context.pixels || !context.initialized ||
            (context.output_channels != 1u && context.output_channels != 3u &&
             context.output_channels != 4u) ||
            !qwjp2_checked_size_mul(context.pixel_count,
                                 (size_t)context.output_channels,
                                 &output_size)) {
            rc = QW_STATUS_ERR_FORMAT;
        } else {
            out_page->data = context.pixels;
            out_page->size = output_size;
            if (context.output_channels == 4u) {
                out_page->kind = QW_PAGE_IMAGE_RGBA32;
            } else if (context.output_channels == 3u) {
                out_page->kind = QW_PAGE_IMAGE_RGB24;
            } else {
                out_page->kind = QW_PAGE_IMAGE_GRAY8;
            }
            out_page->width = context.width;
            out_page->height = context.height;
            context.pixels = NULL;
        }
    }
    qwjp2_internal_decode_context_clear(&context);
    return rc;
}

int qwjp2_decode_internal_gray8(const void *input,
                                 size_t size,
                                 QwPageImage *out_page)
{
    return qwjp2_decode_internal_gray8_reduced(input, size, 0u, out_page);
}
