/* JP2 container and codestream header parsing: boxes, palette,
 * channel definitions, COD/COC/RGN/QCD markers and packed headers. */

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "jp2_parser_private.h"

static int qwjp2_container_has_rgb_palette_mapping(
    QwJp2ContainerHeader *header);
static int qwjp2_container_has_gray_palette_mapping(
    QwJp2ContainerHeader *header);

QW_JP2_LOCAL uint16_t qwjp2_read_u16(const uint8_t *data)
{
    return (uint16_t)(((uint16_t)data[0] << 8) | (uint16_t)data[1]);
}

QW_JP2_LOCAL uint32_t qwjp2_read_u32(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | (uint32_t)data[3];
}

static uint64_t qwjp2_read_u64(const uint8_t *data)
{
    return ((uint64_t)qwjp2_read_u32(data) << 32) |
           (uint64_t)qwjp2_read_u32(data + 4u);
}

QW_JP2_LOCAL int qwjp2_collect_packed_headers(
    const QwJp2PackedHeaderSegment *segments,
    size_t segment_count,
    uint8_t **out_data,
    size_t *out_size)
{
    size_t capacity = 0u;
    size_t collected_size = 0u;
    uint8_t *data;
    int rc;

    if (!out_data || !out_size || (!segments && segment_count != 0u)) {
        return QW_STATUS_ERR_FORMAT;
    }
    *out_data = NULL;
    *out_size = 0u;
    if (segment_count == 0u) return QW_STATUS_OK;
    if (segment_count > (size_t)QW_JP2_PACKED_HEADER_MAX_SEGMENTS) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    for (size_t i = 0u; i < segment_count; ++i) {
        if (segments[i].payload_size >
            (size_t)QW_JP2_PACKED_HEADER_MAX_BYTES - capacity) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        capacity += segments[i].payload_size;
    }
    data = (uint8_t *)malloc(capacity ? capacity : 1u);
    if (!data) return QW_STATUS_ERR_OUT_OF_MEMORY;
    rc = qwjp2_packed_header_collect(segments, segment_count, data,
                                      capacity, &collected_size);
    if (rc != QW_JP2_PACKED_HEADER_OK) {
        free(data);
        return rc == QW_JP2_PACKED_HEADER_ERR_RESOURCE
                   ? QW_STATUS_ERR_RESOURCE_LIMIT : QW_STATUS_ERR_FORMAT;
    }
    *out_data = data;
    *out_size = collected_size;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_read_box(const uint8_t *data,
                           size_t parent_end,
                           size_t offset,
                           QwJp2Box *out_box)
{
    uint32_t box_length;
    uint64_t extended_length;
    size_t header_size = 8u;
    uint64_t resolved_length;

    if (!data || !out_box || offset > parent_end ||
        parent_end - offset < 8u) {
        return 0;
    }
    box_length = qwjp2_read_u32(data + offset);
    out_box->type = qwjp2_read_u32(data + offset + 4u);
    if (box_length == 1u) {
        if (parent_end - offset < 16u) return 0;
        extended_length = qwjp2_read_u64(data + offset + 8u);
        resolved_length = extended_length;
        header_size = 16u;
    } else if (box_length == 0u) {
        resolved_length = (uint64_t)(parent_end - offset);
    } else {
        resolved_length = (uint64_t)box_length;
    }
    if (resolved_length < (uint64_t)header_size ||
        resolved_length > (uint64_t)(parent_end - offset) ||
        resolved_length > (uint64_t)SIZE_MAX) {
        return 0;
    }
    out_box->payload_offset = offset + header_size;
    out_box->payload_size = (size_t)resolved_length - header_size;
    out_box->end_offset = offset + (size_t)resolved_length;
    return 1;
}

QW_JP2_LOCAL int qwjp2_brand_is_jpx(uint32_t brand)
{
    return brand == QW_JP2_BRAND_JPX ||
           brand == QW_JP2_BRAND_JPX_BASELINE;
}

static int qwjp2_validate_component_bits(uint8_t bits)
{
    unsigned precision;
    if (bits == 0xffu) return 0;
    precision = (unsigned)(bits & 0x7fu) + 1u;
    return precision <= 32u;
}

static int qwjp2_parse_palette_layout(QwJp2ContainerHeader *header)
{
    const uint8_t *palette;
    uint16_t entry_count;
    uint8_t column_count;
    size_t entry_stride = 0u;
    size_t entries_offset;
    size_t entries_size;

    if (!header || !header->has_palette || !header->palette_payload) {
        return QW_STATUS_ERR_FORMAT;
    }
    palette = header->palette_payload;
    if (header->palette_payload_size < 3u) return QW_STATUS_ERR_FORMAT;
    entry_count = qwjp2_read_u16(palette);
    column_count = palette[2];
    if (entry_count == 0u || column_count == 0u) {
        return QW_STATUS_ERR_FORMAT;
    }
    entries_offset = 3u + (size_t)column_count;
    if (entries_offset > header->palette_payload_size) {
        return QW_STATUS_ERR_FORMAT;
    }

    for (uint16_t column = 0u; column < (uint16_t)column_count; ++column) {
        uint8_t bits = palette[3u + (size_t)column];
        uint8_t precision = (uint8_t)((bits & 0x7fu) + 1u);
        size_t column_width;

        if (precision > 38u) return QW_STATUS_ERR_UNSUPPORTED;
        column_width = ((size_t)precision + 7u) / 8u;
        if (entry_stride > SIZE_MAX - column_width) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        header->palette_column_offsets[column] = entry_stride;
        header->palette_column_precision[column] = precision;
        header->palette_column_signed[column] = (uint8_t)(bits >> 7);
        entry_stride += column_width;
    }
    if (entry_stride == 0u ||
        !qwjp2_checked_size_mul((size_t)entry_count, entry_stride,
                             &entries_size)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (entries_size != header->palette_payload_size - entries_offset) {
        return QW_STATUS_ERR_FORMAT;
    }

    header->palette_entries = palette + entries_offset;
    header->palette_entry_stride = entry_stride;
    header->palette_column_count = column_count;
    header->palette_entry_count = entry_count;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_parse_image_header(const uint8_t *data,
                                    size_t size,
                                    QwJp2ContainerHeader *header)
{
    size_t offset = 0u;
    int rc;
    if (!data || !header) return QW_STATUS_ERR_FORMAT;
    while (offset < size) {
        QwJp2Box box;
        if (!qwjp2_read_box(data, size, offset, &box)) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (box.type == QW_JP2_BOX_IMAGE_HEADER) {
            const uint8_t *payload = data + box.payload_offset;
            if (header->has_image_header || box.payload_size != 14u) {
                return QW_STATUS_ERR_FORMAT;
            }
            header->height = qwjp2_read_u32(payload);
            header->width = qwjp2_read_u32(payload + 4u);
            header->component_count = qwjp2_read_u16(payload + 8u);
            header->bits_per_component = payload[10];
            if (payload[11] != 7u || payload[12] > 1u || payload[13] > 1u ||
                !header->width || !header->height ||
                !header->component_count) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (header->component_count > 4u) {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
            if (header->bits_per_component != 0xffu &&
                !qwjp2_validate_component_bits(header->bits_per_component)) {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
            if (!qwjp2_dimensions_within_limits(header->width,
                                                   header->height)) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            header->has_image_header = 1;
        } else if (box.type == QW_JP2_BOX_COMPONENT_BITS) {
            if (!header->has_image_header || header->has_component_bits ||
                header->bits_per_component != 0xffu) {
                return QW_STATUS_ERR_FORMAT;
            }
            header->component_bits = data + box.payload_offset;
            header->component_bits_size = box.payload_size;
            header->has_component_bits = 1;
        } else if (box.type == QW_JP2_BOX_COLOR) {
            const uint8_t *payload = data + box.payload_offset;
            if (box.payload_size < 3u) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (payload[0] == 1u) {
                if (box.payload_size < 7u) return QW_STATUS_ERR_FORMAT;
            } else if (payload[0] == 2u || payload[0] == 3u) {
                if (box.payload_size <= 3u) return QW_STATUS_ERR_FORMAT;
            } else {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
            if (header->color_box_count == SIZE_MAX) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            if (header->color_box_count == 0u) {
                header->color_method = payload[0];
                if (payload[0] == 1u) {
                    header->has_enumerated_color_space = 1;
                    header->enumerated_color_space =
                        qwjp2_read_u32(payload + 3u);
                }
            }
            ++header->color_box_count;
            header->has_color = 1;
        } else if (box.type == QW_JP2_BOX_COMPONENT_MAPPING) {
            if (header->has_component_mapping_box) {
                return QW_STATUS_ERR_FORMAT;
            }
            header->component_mapping_payload = data + box.payload_offset;
            header->component_mapping_payload_size = box.payload_size;
            header->has_component_mapping_box = 1;
            header->has_channel_mapping = 1;
        } else if (box.type == QW_JP2_BOX_PALETTE) {
            if (header->has_palette) return QW_STATUS_ERR_FORMAT;
            header->palette_payload = data + box.payload_offset;
            header->palette_payload_size = box.payload_size;
            header->has_palette = 1;
            header->has_channel_mapping = 1;
        } else if (box.type == QW_JP2_BOX_CHANNEL_DEFINITION) {
            const uint8_t *payload = data + box.payload_offset;
            uint16_t definition_count;
            size_t expected_size;
            if (header->has_channel_definition || box.payload_size < 2u) {
                return QW_STATUS_ERR_FORMAT;
            }
            definition_count = qwjp2_read_u16(payload);
            expected_size = 2u + (size_t)definition_count * 6u;
            if (box.payload_size != expected_size) {
                return QW_STATUS_ERR_FORMAT;
            }
            header->has_channel_definition = 1;
            header->channel_definition = payload;
            header->channel_definition_size = box.payload_size;
        }
        offset = box.end_offset;
    }
    if (!header->has_image_header || !header->has_color) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (header->bits_per_component == 0xffu) {
        if (!header->has_component_bits ||
            header->component_bits_size != header->component_count) {
            return QW_STATUS_ERR_FORMAT;
        }
        for (size_t i = 0u; i < header->component_bits_size; ++i) {
            if (!qwjp2_validate_component_bits(header->component_bits[i])) {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
        }
    } else if (header->has_component_bits) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (header->has_palette) {
        rc = qwjp2_parse_palette_layout(header);
        if (rc != QW_STATUS_OK) return rc;
    }
    header->has_rgb_palette_mapping =
        qwjp2_container_has_rgb_palette_mapping(header);
    header->has_gray_palette_mapping =
        qwjp2_container_has_gray_palette_mapping(header);
    return QW_STATUS_OK;
}

static int qwjp2_container_has_rgb_palette_mapping(
    QwJp2ContainerHeader *header)
{
    const uint8_t *mapping;

    if (!header || !header->has_palette ||
        !header->has_component_mapping_box ||
        header->component_count != 1u || header->has_channel_definition ||
        header->color_box_count != 1u || header->color_method != 1u ||
        !header->has_enumerated_color_space ||
        header->enumerated_color_space != 16u ||
        !header->palette_entries || header->palette_entry_count == 0u ||
        header->palette_column_count == 0u ||
        header->component_mapping_payload_size != 12u) {
        return 0;
    }

    mapping = header->component_mapping_payload;
    for (uint16_t channel = 0u; channel < 3u; ++channel) {
        const uint8_t *entry = mapping + 4u * (size_t)channel;
        uint8_t mapping_type = entry[2];
        uint8_t column = entry[3];
        if (qwjp2_read_u16(entry) != 0u || mapping_type > 1u ||
            (mapping_type == 0u && column != 0u) ||
            (mapping_type == 1u && column >= header->palette_column_count)) {
            return 0;
        }
        header->palette_mapping_types[channel] = mapping_type;
        header->palette_columns[channel] = column;
    }
    return 1;
}

static int qwjp2_container_has_gray_palette_mapping(
    QwJp2ContainerHeader *header)
{
    const uint8_t *mapping;

    if (!header || !header->has_palette ||
        !header->has_component_mapping_box ||
        header->component_count != 1u || header->has_channel_definition ||
        header->color_box_count != 1u || header->color_method != 1u ||
        !header->has_enumerated_color_space ||
        header->enumerated_color_space != 17u ||
        !header->palette_entries || header->palette_entry_count == 0u ||
        header->palette_column_count == 0u ||
        header->component_mapping_payload_size != 4u) {
        return 0;
    }

    mapping = header->component_mapping_payload;
    if (qwjp2_read_u16(mapping) != 0u || mapping[2] > 1u ||
        (mapping[2] == 0u && mapping[3] != 0u) ||
        (mapping[2] == 1u && mapping[3] >= header->palette_column_count)) {
        return 0;
    }

    header->palette_mapping_types[0] = mapping[2];
    header->palette_columns[0] = mapping[3];
    return 1;
}

QW_JP2_LOCAL int qwjp2_apply_rgb_palette_mapping(
    QwJp2InternalDecodeContext *context,
    const QwJp2ContainerHeader *container)
{
    size_t output_size;

    if (!context || !context->initialized || !context->pixels ||
        context->output_channels != 3u || !container ||
        !container->has_rgb_palette_mapping ||
        !container->palette_entries ||
        container->palette_entry_count == 0u ||
        !qwjp2_checked_size_mul(context->pixel_count, 3u, &output_size)) {
        return QW_STATUS_ERR_FORMAT;
    }
    (void)output_size;
    for (size_t pixel = context->pixel_count; pixel > 0u; --pixel) {
        size_t index = pixel - 1u;
        uint8_t palette_index = context->pixels[index];
        if ((uint16_t)palette_index >= container->palette_entry_count) {
            return QW_STATUS_ERR_FORMAT;
        }
        for (size_t channel = 0u; channel < 3u; ++channel) {
            uint8_t value = palette_index;
            if (container->palette_mapping_types[channel] == 1u) {
                uint8_t column = container->palette_columns[channel];
                const uint8_t *sample = container->palette_entries +
                    (size_t)palette_index * container->palette_entry_stride +
                    container->palette_column_offsets[column];
                uint8_t precision =
                    container->palette_column_precision[column];
                size_t sample_bytes = ((size_t)precision + 7u) / 8u;
                uint64_t raw = 0u;
                uint64_t range = UINT64_C(1) << precision;

                for (size_t byte = 0u; byte < sample_bytes; ++byte) {
                    raw = (raw << 8) | sample[byte];
                }
                raw &= range - 1u;
                if (container->palette_column_signed[column]) {
                    uint64_t sign_bit = UINT64_C(1) << (precision - 1u);
                    int64_t signed_sample = (raw & sign_bit) != 0u
                        ? (int64_t)raw - (int64_t)range
                        : (int64_t)raw;
                    value = qwjp2_internal_signed_sample_to_u8(
                        signed_sample, precision);
                } else {
                    value = qwjp2_internal_unsigned_sample_to_u8(
                        raw, precision);
                }
            }
            context->pixels[3u * index + channel] = value;
        }
    }
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_apply_gray_palette_mapping(
    QwJp2InternalDecodeContext *context,
    const QwJp2ContainerHeader *container)
{
    if (!context || !context->initialized || !context->pixels ||
        context->output_channels != 1u || !container ||
        !container->has_gray_palette_mapping ||
        !container->palette_entries || container->palette_entry_count == 0u) {
        return QW_STATUS_ERR_FORMAT;
    }
    for (size_t pixel = 0u; pixel < context->pixel_count; ++pixel) {
        uint8_t palette_index = context->pixels[pixel];
        if ((uint16_t)palette_index >= container->palette_entry_count) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (container->palette_mapping_types[0] == 1u) {
            uint8_t column = container->palette_columns[0];
            const uint8_t *sample = container->palette_entries +
                (size_t)palette_index * container->palette_entry_stride +
                container->palette_column_offsets[column];
            uint8_t precision = container->palette_column_precision[column];
            size_t sample_bytes = ((size_t)precision + 7u) / 8u;
            uint64_t raw = 0u;
            uint64_t range = UINT64_C(1) << precision;

            for (size_t byte = 0u; byte < sample_bytes; ++byte) {
                raw = (raw << 8) | sample[byte];
            }
            raw &= range - 1u;
            if (container->palette_column_signed[column]) {
                uint64_t sign_bit = UINT64_C(1) << (precision - 1u);
                int64_t signed_sample = (raw & sign_bit) != 0u
                    ? (int64_t)raw - (int64_t)range
                    : (int64_t)raw;
                context->pixels[pixel] =
                    qwjp2_internal_signed_sample_to_u8(signed_sample,
                                                        precision);
            } else {
                context->pixels[pixel] =
                    qwjp2_internal_unsigned_sample_to_u8(raw, precision);
            }
        }
    }
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_channel_definition_rgb_alpha_type(
    const QwJp2ContainerHeader *container,
    uint16_t component_count,
    uint8_t *out_alpha_channel_type,
    uint8_t out_rgb_component_indices[3],
    uint8_t *out_alpha_component_index)
{
    uint16_t definition_count;
    uint8_t seen_channels = 0u;
    uint8_t seen_color_associations = 0u;
    uint8_t alpha_channel_type = 0u;
    uint8_t alpha_component_index = 0u;

    if (!container || !out_alpha_channel_type ||
        !out_rgb_component_indices || !out_alpha_component_index ||
        (component_count != 3u && component_count != 4u)) {
        return 0;
    }
    if (!container->has_channel_definition) {
        if (component_count != 3u) return 0;
        out_rgb_component_indices[0] = 0u;
        out_rgb_component_indices[1] = 1u;
        out_rgb_component_indices[2] = 2u;
        *out_alpha_component_index = 0u;
        *out_alpha_channel_type = 0u;
        return 1;
    }
    if (!container->channel_definition ||
        container->channel_definition_size < 2u) {
        return 0;
    }
    definition_count = qwjp2_read_u16(container->channel_definition);
    if (definition_count != component_count ||
        container->channel_definition_size !=
            2u + (size_t)definition_count * 6u) {
        return 0;
    }
    for (uint16_t i = 0u; i < definition_count; ++i) {
        const uint8_t *description =
            container->channel_definition + 2u + (size_t)i * 6u;
        uint16_t channel = qwjp2_read_u16(description);
        uint16_t type = qwjp2_read_u16(description + 2u);
        uint16_t association = qwjp2_read_u16(description + 4u);
        uint8_t channel_bit;

        if (channel >= component_count) return 0;
        channel_bit = (uint8_t)(1u << channel);
        if (seen_channels & channel_bit) return 0;
        seen_channels |= channel_bit;
        if (type == 0u) {
            uint8_t association_bit;
            if (association < 1u || association > 3u) {
                return 0;
            }
            association_bit = (uint8_t)(1u << (association - 1u));
            if (seen_color_associations & association_bit) return 0;
            seen_color_associations |= association_bit;
            out_rgb_component_indices[association - 1u] =
                (uint8_t)channel;
        } else if (component_count == 4u && alpha_channel_type == 0u &&
                   association == 0u && (type == 1u || type == 2u)) {
            alpha_channel_type = (uint8_t)type;
            alpha_component_index = (uint8_t)channel;
        } else {
            return 0;
        }
    }
    if (seen_channels != (uint8_t)((1u << component_count) - 1u) ||
        seen_color_associations != 0x07u ||
        (component_count == 4u && alpha_channel_type == 0u)) {
        return 0;
    }
    *out_alpha_channel_type = alpha_channel_type;
    *out_alpha_component_index = alpha_component_index;
    return 1;
}

QW_JP2_LOCAL int qwjp2_check_component_bits(const QwJp2ContainerHeader *container,
                                       uint16_t component_index,
                                       uint8_t codestream_bits)
{
    uint8_t expected_bits;
    if (!container) return 1;
    expected_bits = container->bits_per_component == 0xffu
        ? container->component_bits[component_index]
        : container->bits_per_component;
    return expected_bits == codestream_bits;
}

QW_JP2_LOCAL int qwjp2_parse_quantization_marker(
    const uint8_t *payload,
    size_t payload_size,
    uint16_t component_count,
    int component_specific,
    QwJp2QuantizationParameters *out_parameters,
    uint16_t *out_component_index)
{
    size_t component_width = component_specific
                                ? (component_count < 257u ? 1u : 2u)
                                : 0u;
    size_t step_size_count;
    size_t step_size_bytes;
    size_t step_offset;
    size_t quantization_bytes;
    uint16_t component_index = 0u;
    uint8_t style;
    QwJp2QuantizationParameters parameters = {0};

    if (!payload || !out_parameters || !component_count ||
        (component_specific && !out_component_index) ||
        payload_size < component_width + 1u) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (component_specific) {
        component_index = component_width == 1u
                              ? payload[0]
                              : qwjp2_read_u16(payload);
        if (component_index >= component_count) return QW_STATUS_ERR_FORMAT;
    }
    step_offset = component_width + 1u;
    style = (uint8_t)(payload[component_width] & 0x1fu);
    if (style > 2u) return QW_STATUS_ERR_UNSUPPORTED;
    step_size_bytes = style == 0u ? 1u : 2u;
    quantization_bytes = payload_size - step_offset;
    if (style == 1u) {
        step_size_count = 1u;
        if (quantization_bytes != step_size_bytes) {
            return QW_STATUS_ERR_FORMAT;
        }
    } else {
        if (style == 2u && quantization_bytes % step_size_bytes != 0u) {
            return QW_STATUS_ERR_FORMAT;
        }
        step_size_count = quantization_bytes / step_size_bytes;
    }
    if (step_size_count == 0u ||
        step_size_count > (size_t)QW_JP2_MAX_SUBBANDS ||
        (style != 1u && (step_size_count - 1u) % 3u != 0u)) {
        return QW_STATUS_ERR_FORMAT;
    }

    parameters.style = style;
    parameters.guard_bits = (uint8_t)(payload[component_width] >> 5u);
    parameters.present = 1u;
    parameters.subband_count = (uint8_t)step_size_count;
    for (size_t i = 0u; i < step_size_count; ++i) {
        if (style == 0u) {
            parameters.exponents[i] = (uint8_t)(payload[step_offset + i] >> 3u);
            parameters.mantissas[i] = 0u;
        } else {
            uint16_t step = qwjp2_read_u16(payload + step_offset + 2u * i);
            parameters.exponents[i] = (uint8_t)(step >> 11u);
            parameters.mantissas[i] = (uint16_t)(step & 0x07ffu);
        }
    }
    *out_parameters = parameters;
    if (component_specific) *out_component_index = component_index;
    return QW_STATUS_OK;
}

static int qwjp2_quantization_max_bitplanes(
    const QwJp2QuantizationParameters *parameters,
    uint8_t decomposition_levels,
    uint8_t resolution_level,
    size_t subband_index,
    uint8_t *out_max_bitplanes)
{
    int exponent;
    int bitplanes;
    if (!parameters || !parameters->present || !out_max_bitplanes ||
        decomposition_levels > 32u || resolution_level > decomposition_levels) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (parameters->style == 1u) {
        int decomposition_level;
        if (parameters->subband_count != 1u) return QW_STATUS_ERR_FORMAT;
        decomposition_level = resolution_level == 0u
            ? (int)decomposition_levels
            : (int)decomposition_levels - (int)resolution_level + 1;
        exponent = (int)parameters->exponents[0] -
                   (int)decomposition_levels + decomposition_level;
    } else {
        if (subband_index >= (size_t)parameters->subband_count) {
            return QW_STATUS_ERR_FORMAT;
        }
        exponent = (int)parameters->exponents[subband_index];
    }
    bitplanes = (int)parameters->guard_bits + exponent - 1;
    if (bitplanes < 1 || bitplanes > QW_JP2_PACKET_MAX_BIT_PLANES) {
        return QW_STATUS_ERR_FORMAT;
    }
    *out_max_bitplanes = (uint8_t)bitplanes;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_quantization_fill_component_bitplanes(
    const QwJp2QuantizationParameters *parameters,
    uint8_t decomposition_levels,
    uint8_t roi_shift,
    uint8_t out_subband_max_bitplanes[QW_JP2_MAX_SUBBANDS])
{
    if (!parameters || !parameters->present || !out_subband_max_bitplanes ||
        decomposition_levels > 32u) {
        return QW_STATUS_ERR_FORMAT;
    }
    memset(out_subband_max_bitplanes, 0, QW_JP2_MAX_SUBBANDS);
    for (uint8_t resolution = 0u; resolution <= decomposition_levels;
         ++resolution) {
        size_t resolution_band_count = resolution == 0u ? 1u : 3u;
        for (size_t band = 0u; band < resolution_band_count; ++band) {
            size_t subband_index = resolution == 0u
                ? 0u
                : 1u + 3u * ((size_t)resolution - 1u) + band;
            int rc = qwjp2_quantization_max_bitplanes(
                parameters, decomposition_levels, resolution, subband_index,
                &out_subband_max_bitplanes[subband_index]);
            if (rc != QW_STATUS_OK) return rc;
            if ((unsigned)out_subband_max_bitplanes[subband_index] +
                    (unsigned)roi_shift >
                (unsigned)QW_JP2_PACKET_MAX_BIT_PLANES) {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
            out_subband_max_bitplanes[subband_index] = (uint8_t)(
                out_subband_max_bitplanes[subband_index] + roi_shift);
        }
    }
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_marker_has_no_segment(uint8_t marker)
{
    /* T.800 A.1.3 reserves FF30-FF3F as marker codes without parameters. */
    return marker >= 0x30u && marker <= 0x3fu;
}

QW_JP2_LOCAL int qwjp2_parse_coc_payload(const uint8_t *payload,
                                   size_t payload_size,
                                   uint16_t component_count,
                                   uint16_t *out_component_index,
                                   QwJp2ComponentCodingParameters *out_parameters)
{
    size_t component_width = component_count < 257u ? 1u : 2u;
    size_t sp_offset = component_width + 1u;
    size_t expected_payload_size = component_width + 6u;
    uint16_t component_index;
    uint8_t coding_style;
    QwJp2ComponentCodingParameters parameters = {0};

    if (!payload || !out_component_index || !out_parameters ||
        component_count == 0u) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (payload_size < expected_payload_size) return QW_STATUS_ERR_FORMAT;
    component_index = component_width == 1u
                          ? payload[0]
                          : qwjp2_read_u16(payload);
    coding_style = payload[component_width];
    parameters.decomposition_levels = payload[sp_offset];
    parameters.codeblock_width_exponent = payload[sp_offset + 1u];
    parameters.codeblock_height_exponent = payload[sp_offset + 2u];
    parameters.codeblock_style = payload[sp_offset + 3u];
    parameters.wavelet_transform = payload[sp_offset + 4u];
    if (component_index >= component_count || (coding_style & 0xfeu) ||
        parameters.decomposition_levels > 32u) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (coding_style & 0x01u) {
        expected_payload_size +=
            (size_t)parameters.decomposition_levels + 1u;
    }
    if (payload_size != expected_payload_size) return QW_STATUS_ERR_FORMAT;
    if (parameters.wavelet_transform > 1u) return QW_STATUS_ERR_UNSUPPORTED;
    parameters.precinct_sizes_signaled = (uint8_t)(coding_style & 0x01u);
    for (uint32_t resolution = 0u;
         resolution <= parameters.decomposition_levels; ++resolution) {
        uint8_t packed_precinct = parameters.precinct_sizes_signaled
            ? payload[sp_offset + 5u + resolution] : 0xffu;
        uint8_t precinct_x = (uint8_t)(packed_precinct & 0x0fu);
        uint8_t precinct_y = (uint8_t)(packed_precinct >> 4u);
        if (resolution != 0u && (!precinct_x || !precinct_y)) {
            return QW_STATUS_ERR_FORMAT;
        }
        parameters.precinct_x_exponents[resolution] = precinct_x;
        parameters.precinct_y_exponents[resolution] = precinct_y;
    }
    *out_component_index = component_index;
    *out_parameters = parameters;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_parse_rgn_payload(const uint8_t *payload,
                                   size_t payload_size,
                                   uint16_t component_count,
                                   uint16_t *out_component_index,
                                   uint8_t *out_roi_shift)
{
    size_t component_width = component_count < 257u ? 1u : 2u;
    uint16_t component_index;

    if (!payload || !out_component_index || !out_roi_shift ||
        component_count == 0u ||
        payload_size != component_width + 2u) {
        return QW_STATUS_ERR_FORMAT;
    }
    component_index = component_width == 1u
        ? payload[0] : qwjp2_read_u16(payload);
    if (component_index >= component_count) return QW_STATUS_ERR_FORMAT;
    if (payload[component_width] != 0u) return QW_STATUS_ERR_UNSUPPORTED;
    *out_component_index = component_index;
    *out_roi_shift = payload[component_width + 1u];
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_parse_cod_payload(const uint8_t *payload,
                                   size_t payload_size,
                                   uint16_t component_count,
                                   QwJp2CodParameters *out_parameters)
{
    QwJp2CodParameters parameters;
    size_t expected_payload_size = 10u;

    if (!payload || !out_parameters || component_count == 0u ||
        payload_size < expected_payload_size || (payload[0] & 0xf8u) ||
        payload[1] > QW_JP2_PROGRESSION_CPRL || payload[4] > 1u) {
        return QW_STATUS_ERR_FORMAT;
    }
    memset(&parameters, 0, sizeof(parameters));
    parameters.layer_count = qwjp2_read_u16(payload + 2u);
    parameters.decomposition_levels = payload[5];
    parameters.component.decomposition_levels = payload[5];
    parameters.component.codeblock_width_exponent = payload[6];
    parameters.component.codeblock_height_exponent = payload[7];
    parameters.component.codeblock_style = payload[8];
    parameters.component.wavelet_transform = payload[9];
    if (!parameters.layer_count || parameters.decomposition_levels > 32u ||
        (payload[4] && component_count < 3u)) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (payload[0] & 0x01u) {
        expected_payload_size +=
            (size_t)parameters.decomposition_levels + 1u;
    }
    if (payload_size != expected_payload_size) return QW_STATUS_ERR_FORMAT;
    if (parameters.component.wavelet_transform > 1u)
        return QW_STATUS_ERR_UNSUPPORTED;
    parameters.progression_order = payload[1];
    parameters.multiple_component_transform = payload[4];
    parameters.wavelet_transform = parameters.component.wavelet_transform;
    parameters.coding_style_flags = payload[0];
    parameters.component.precinct_sizes_signaled =
        (uint8_t)(payload[0] & 0x01u);
    for (uint32_t resolution = 0u;
         resolution <= parameters.decomposition_levels; ++resolution) {
        uint8_t packed_precinct = parameters.component.precinct_sizes_signaled
            ? payload[10u + resolution] : 0xffu;
        uint8_t precinct_x = (uint8_t)(packed_precinct & 0x0fu);
        uint8_t precinct_y = (uint8_t)(packed_precinct >> 4u);
        if (resolution != 0u && (!precinct_x || !precinct_y)) {
            return QW_STATUS_ERR_FORMAT;
        }
        parameters.component.precinct_x_exponents[resolution] = precinct_x;
        parameters.component.precinct_y_exponents[resolution] = precinct_y;
    }
    *out_parameters = parameters;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL void qwjp2_apply_component_coding(
    QwJp2PacketComponentGeometry *geometry,
    const QwJp2ComponentCodingParameters *coding)
{
    if (!geometry || !coding) return;
    geometry->decomposition_levels = coding->decomposition_levels;
    geometry->wavelet_transform = coding->wavelet_transform;
    geometry->codeblock_width_exponent =
        coding->codeblock_width_exponent;
    geometry->codeblock_height_exponent =
        coding->codeblock_height_exponent;
    geometry->codeblock_style = coding->codeblock_style;
    memcpy(geometry->precinct_x_exponents, coding->precinct_x_exponents,
           sizeof(geometry->precinct_x_exponents));
    memcpy(geometry->precinct_y_exponents, coding->precinct_y_exponents,
           sizeof(geometry->precinct_y_exponents));
}
