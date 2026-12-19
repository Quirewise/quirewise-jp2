/* JP2 codestream validation: tile-part sequence, packet structure and
 * header consistency checks. */

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "jp2_parser_private.h"

static int qwjp2_validate_tile_parts_impl(
    const uint8_t *data,
    size_t size,
    size_t first_sot_offset,
    uint32_t tile_count,
    uint16_t component_count,
    uint16_t main_layer_count,
    const uint8_t *main_component_resolution_counts,
    const QwJp2PacketTileGeometry *siz_tile_geometry,
    const QwJp2PacketComponentGeometry *main_component_geometry,
    const QwJp2CodParameters *main_cod_parameters,
    const QwJp2QuantizationParameters *main_qcd_parameters,
    const QwJp2QuantizationParameters *main_qcc_parameters,
    const uint8_t *main_roi_shifts,
    const uint8_t *main_poc_payload,
    size_t main_poc_payload_size,
    const uint8_t *main_ppm_data,
    size_t main_ppm_size,
    size_t main_ppm_segment_count,
    QwJp2TileCodingState *tile_states,
    QwJp2InternalDecodeContext *internal_decode)
{
    size_t position = first_sot_offset;
    size_t tile_part_ordinal = 0u;
    size_t packet_budget_remaining =
        (size_t)QW_JP2_MAX_TRACKED_PACKET_KEYS;
    size_t codeblock_budget_remaining =
        (size_t)QW_JP2_MAX_TRACKED_PACKET_CODEBLOCKS;
    size_t body_budget_remaining =
        (size_t)QW_JP2_MAX_TRACKED_PACKET_BODY_BYTES;
    size_t segment_metadata_budget_remaining =
        (size_t)QW_JP2_MAX_TRACKED_PACKET_SEGMENT_METADATA_BYTES;
    size_t quantization_budget_remaining =
        (size_t)QW_JP2_MAX_TRACKED_QUANTIZATION_BYTES;

    for (;;) {
        size_t sot_start;
        size_t marker_offset;
        size_t tile_part_end = 0u;
        size_t header_limit = size;
        uint8_t marker;
        uint16_t marker_length;
        uint16_t tile_index;
        uint32_t tile_part_size;
        uint8_t tile_part_index;
        uint8_t tile_part_count;
        QwJp2TileCodingState *tile_state;
        QwJp2CodParameters tile_cod_parameters;
        QwJp2QuantizationMarker tile_qcd_marker = {0};
        QwJp2QuantizationMarker tile_qcc_markers[4] = {{0}};
        QwJp2QuantizationParameters tile_qcd_parameters = {0};
        QwJp2QuantizationParameters tile_qcc_parameters[4] = {{0}};
        QwJp2QuantizationParameters effective_quantizations[4] = {{0}};
        QwJp2PacketComponentGeometry effective_geometry[4] = {{0}};
        QwJp2PacketTileGeometry effective_tile_geometry = {0};
        QwJp2ComponentCodingParameters tile_coc_parameters[4] = {{0}};
        QwJp2PackedHeaderSegment tile_ppt_segments[
            QW_JP2_PACKED_HEADER_MAX_SEGMENTS] = {{0}};
        size_t tile_ppt_segment_count = 0u;
        size_t tile_ppt_payload_size = 0u;
        uint8_t tile_coc_local_mask = 0u;
        uint8_t tile_cod_local_seen = 0u;
        const uint8_t *tile_poc_payload = NULL;
        size_t tile_poc_payload_size = 0u;
        const uint8_t *packed_header_data = NULL;
        size_t packed_header_size = 0u;
        uint8_t *packed_tile_headers = NULL;
        int seen_poc = 0;
        int has_packed_headers = 0;

        if (qwjp2_read_marker(data, size, size, &position, &marker_offset,
                               &marker) != QW_STATUS_OK) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (marker == QW_J2K_MARKER_EOC) {
            QwJp2Tier1Coefficient *tier1_coefficients;
            if (position != size) return QW_STATUS_ERR_FORMAT;
            for (uint32_t tile = 0u; tile < tile_count; ++tile) {
                const QwJp2TileCodingState *tile_state = &tile_states[tile];
                if (tile_state->initialized &&
                    (!tile_state->packet_state.initialized ||
                     tile_state->packet_state.next_packet_index !=
                         tile_state->packet_state.packet_count)) {
                    return QW_STATUS_ERR_FORMAT;
                }
            }
            if (main_ppm_segment_count != 0u) {
                int ppm_rc = qwjp2_ppm_validate_tile_part_count(
                    main_ppm_data, main_ppm_size, tile_part_ordinal);
                if (ppm_rc == QW_JP2_PACKED_HEADER_ERR_RESOURCE) {
                    return QW_STATUS_ERR_RESOURCE_LIMIT;
                }
                if (ppm_rc != QW_JP2_PACKED_HEADER_OK) {
                    return QW_STATUS_ERR_FORMAT;
                }
            }
            tier1_coefficients = (QwJp2Tier1Coefficient *)malloc(
                (size_t)QW_JP2_MAX_CODEBLOCK_COEFFICIENTS *
                sizeof(*tier1_coefficients));
            if (!tier1_coefficients) return QW_STATUS_ERR_OUT_OF_MEMORY;
            for (uint32_t tile = 0u; tile < tile_count; ++tile) {
                QwJp2TileCodingState *tile_state = &tile_states[tile];
                if (!tile_state->initialized ||
                    !tile_state->packet_state.initialized) {
                    continue;
                }
                int tier1_status;
                if (internal_decode &&
                    !internal_decode->mosaic_output_mode &&
                    !internal_decode->rgb_mosaic_output_mode) {
                    for (uint16_t component = 0u;
                         component < component_count; ++component) {
                        QwJp2InternalDecodeContext *component_decode =
                            qwjp2_internal_component_context(
                                internal_decode, component);
                        if (!component_decode) {
                            free(tier1_coefficients);
                            return QW_STATUS_ERR_UNSUPPORTED;
                        }
                        component_decode->roi_shift =
                            tile_state->component_roi_shifts[component];
                    }
                }
                if (internal_decode &&
                    internal_decode->rgb_mosaic_output_mode) {
                    tier1_status =
                        qwjp2_internal_decode_tile_into_rgb_mosaic(
                            tile_state, tier1_coefficients,
                            (size_t)QW_JP2_MAX_CODEBLOCK_COEFFICIENTS,
                            internal_decode);
                } else if (internal_decode &&
                    internal_decode->mosaic_output_mode) {
                    tier1_status = qwjp2_internal_decode_tile_into_mosaic(
                        tile_state, tier1_coefficients,
                        (size_t)QW_JP2_MAX_CODEBLOCK_COEFFICIENTS,
                        internal_decode);
                } else {
                    tier1_status = qwjp2_tile_packet_state_decode_bodies(
                        &tile_state->packet_state, tier1_coefficients,
                        (size_t)QW_JP2_MAX_CODEBLOCK_COEFFICIENTS,
                        internal_decode);
                }
                if (tier1_status != QW_STATUS_OK) {
                    free(tier1_coefficients);
                    return tier1_status;
                }
            }
            free(tier1_coefficients);
            if (internal_decode) {
                int decode_status =
                    qwjp2_internal_decode_finish(internal_decode);
                if (decode_status != QW_STATUS_OK) return decode_status;
            }
            return QW_STATUS_OK;
        }
        if (marker != QW_J2K_MARKER_SOT) return QW_STATUS_ERR_FORMAT;

        sot_start = marker_offset;
        if (size - position < 10u) return QW_STATUS_ERR_FORMAT;
        marker_length = qwjp2_read_u16(data + position);
        if (marker_length != 10u) return QW_STATUS_ERR_FORMAT;
        tile_index = qwjp2_read_u16(data + position + 2u);
        tile_part_size = qwjp2_read_u32(data + position + 4u);
        tile_part_index = data[position + 8u];
        tile_part_count = data[position + 9u];
        if (tile_index >= tile_count ||
            (tile_part_count && tile_part_index >= tile_part_count)) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (!siz_tile_geometry || !main_component_geometry ||
            !main_roi_shifts ||
            !main_cod_parameters) {
            return QW_STATUS_ERR_FORMAT;
        }
        tile_cod_parameters = *main_cod_parameters;
        tile_state = &tile_states[tile_index];
        if (!tile_state->initialized) {
            tile_state->layer_count = main_layer_count;
            memcpy(tile_state->component_resolution_counts,
                   main_component_resolution_counts, component_count);
            memcpy(tile_state->component_roi_shifts, main_roi_shifts,
                   component_count);
            tile_state->initialized = 1u;
        }
        if (tile_part_index == 0u) {
            if (tile_state->first_tile_part_seen) {
                return QW_STATUS_ERR_FORMAT;
            }
            tile_state->first_tile_part_seen = 1u;
        } else if (!tile_state->first_tile_part_seen) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (tile_part_size) {
            if (tile_part_size < 14u ||
                (uint64_t)tile_part_size > (uint64_t)(size - sot_start)) {
                return QW_STATUS_ERR_FORMAT;
            }
            tile_part_end = sot_start + (size_t)tile_part_size;
            header_limit = tile_part_end;
        } else {
            if (size < 2u || data[size - 2u] != 0xffu ||
                data[size - 1u] != QW_J2K_MARKER_EOC) {
                return QW_STATUS_ERR_FORMAT;
            }
            tile_part_end = size - 2u;
            header_limit = tile_part_end;
        }
        position += (size_t)marker_length;

        for (;;) {
            size_t tile_header_marker_offset;
            if (qwjp2_read_marker(data, size, header_limit, &position,
                                   &tile_header_marker_offset,
                                   &marker) != QW_STATUS_OK) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (marker == QW_J2K_MARKER_SOD) break;
            if (marker == QW_J2K_MARKER_SOC ||
                marker == QW_J2K_MARKER_SOT ||
                marker == QW_J2K_MARKER_EOC || marker == 0x91u ||
                marker == 0x92u || marker == 0x01u ||
                (marker >= 0xd0u && marker <= 0xd7u)) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (qwjp2_marker_has_no_segment(marker)) continue;
            if (header_limit - position < 2u) return QW_STATUS_ERR_FORMAT;
            marker_length = qwjp2_read_u16(data + position);
            if (marker_length < 2u ||
                (size_t)marker_length > header_limit - position) {
                return QW_STATUS_ERR_FORMAT;
            }
            const uint8_t *tile_marker_payload = data + position + 2u;
            size_t tile_marker_payload_size = (size_t)marker_length - 2u;
            if (marker == QW_J2K_MARKER_PPM) {
                return QW_STATUS_ERR_FORMAT;
            } else if (marker == QW_J2K_MARKER_RGN) {
                uint16_t component_index;
                uint8_t roi_shift;
                uint8_t component_mask;
                int rc = qwjp2_parse_rgn_payload(
                    tile_marker_payload, tile_marker_payload_size,
                    component_count, &component_index, &roi_shift);
                if (rc != QW_STATUS_OK) return rc;
                if (tile_part_index != 0u) return QW_STATUS_ERR_FORMAT;
                component_mask = (uint8_t)(1u << component_index);
                if (tile_state->tile_rgn_mask & component_mask) {
                    return QW_STATUS_ERR_FORMAT;
                }
                tile_state->tile_rgn_mask |= component_mask;
                tile_state->component_roi_shifts[component_index] = roi_shift;
            } else if (marker == QW_J2K_MARKER_PPT) {
                size_t packed_payload_size;
                if (main_ppm_segment_count != 0u ||
                    tile_marker_payload_size < 2u) {
                    return QW_STATUS_ERR_FORMAT;
                }
                if (tile_ppt_segment_count >=
                    (size_t)QW_JP2_PACKED_HEADER_MAX_SEGMENTS) {
                    return QW_STATUS_ERR_RESOURCE_LIMIT;
                }
                if (tile_marker_payload[0] !=
                    (uint8_t)tile_ppt_segment_count) {
                    return QW_STATUS_ERR_FORMAT;
                }
                packed_payload_size = tile_marker_payload_size - 1u;
                if (packed_payload_size >
                    (size_t)QW_JP2_PACKED_HEADER_MAX_BYTES -
                        tile_ppt_payload_size) {
                    return QW_STATUS_ERR_RESOURCE_LIMIT;
                }
                tile_ppt_segments[tile_ppt_segment_count].sequence_index =
                    tile_marker_payload[0];
                tile_ppt_segments[tile_ppt_segment_count].payload =
                    tile_marker_payload + 1u;
                tile_ppt_segments[tile_ppt_segment_count].payload_size =
                    packed_payload_size;
                tile_ppt_payload_size += packed_payload_size;
                ++tile_ppt_segment_count;
            } else if (marker == QW_J2K_MARKER_QCD) {
                if (tile_part_index != 0u || tile_qcd_marker.present) {
                    return QW_STATUS_ERR_FORMAT;
                }
                tile_qcd_marker.payload = tile_marker_payload;
                tile_qcd_marker.payload_size = tile_marker_payload_size;
                tile_qcd_marker.present = 1u;
            } else if (marker == QW_J2K_MARKER_QCC) {
                size_t component_width = component_count < 257u ? 1u : 2u;
                uint16_t component_index;
                if (tile_part_index != 0u ||
                    tile_marker_payload_size < component_width + 1u) {
                    return QW_STATUS_ERR_FORMAT;
                }
                component_index = component_width == 1u
                    ? tile_marker_payload[0]
                    : qwjp2_read_u16(tile_marker_payload);
                if (component_index >= component_count ||
                    tile_qcc_markers[component_index].present) {
                    return QW_STATUS_ERR_FORMAT;
                }
                tile_qcc_markers[component_index].payload =
                    tile_marker_payload;
                tile_qcc_markers[component_index].payload_size =
                    tile_marker_payload_size;
                tile_qcc_markers[component_index].present = 1u;
            } else if (marker == QW_J2K_MARKER_POC) {
                if (seen_poc) return QW_STATUS_ERR_FORMAT;
                tile_poc_payload = data + position + 2u;
                tile_poc_payload_size = (size_t)marker_length - 2u;
                seen_poc = 1;
            } else if (marker == QW_J2K_MARKER_COC) {
                uint16_t component_index;
                uint8_t component_mask;
                QwJp2ComponentCodingParameters component_coding = {0};
                int rc = qwjp2_parse_coc_payload(
                    data + position + 2u,
                    (size_t)marker_length - 2u,
                    component_count, &component_index, &component_coding);
                if (rc != QW_STATUS_OK) return rc;
                if (tile_part_index != 0u) return QW_STATUS_ERR_FORMAT;
                component_mask = (uint8_t)(1u << component_index);
                if (tile_state->tile_coc_mask & component_mask) {
                    return QW_STATUS_ERR_FORMAT;
                }
                tile_state->tile_coc_mask |= component_mask;
                tile_coc_local_mask |= component_mask;
                tile_coc_parameters[component_index] = component_coding;
                tile_state->tile_coc_resolution_counts[component_index] =
                    (uint8_t)(component_coding.decomposition_levels + 1u);
                tile_state->component_resolution_counts[component_index] =
                    (uint8_t)(component_coding.decomposition_levels + 1u);
            } else if (marker == QW_J2K_MARKER_COD) {
                QwJp2CodParameters cod;
                int rc;
                if (tile_part_index != 0u || tile_state->tile_cod_seen) {
                    return QW_STATUS_ERR_FORMAT;
                }
                rc = qwjp2_parse_cod_payload(
                    data + position + 2u,
                    (size_t)marker_length - 2u,
                    component_count, &cod);
                if (rc != QW_STATUS_OK) return rc;
                tile_cod_parameters = cod;
                tile_cod_local_seen = 1u;
                tile_state->tile_cod_seen = 1u;
                tile_state->layer_count = cod.layer_count;
                for (uint16_t component = 0u; component < component_count;
                     ++component) {
                    tile_state->component_resolution_counts[component] =
                        (uint8_t)(cod.decomposition_levels + 1u);
                    if (tile_state->tile_coc_mask &
                        (uint8_t)(1u << component)) {
                        tile_state->component_resolution_counts[component] =
                            tile_state->tile_coc_resolution_counts[component];
                    }
                }
            }
            position += (size_t)marker_length;
            (void)tile_header_marker_offset;
        }

        if (main_ppm_segment_count != 0u) {
            QwJp2PacketHeaderSpan packet_header_span = {NULL, 0u};
            int ppm_rc = qwjp2_ppm_tile_part_header(
                main_ppm_data, main_ppm_size, tile_part_ordinal,
                &packet_header_span);
            if (ppm_rc == QW_JP2_PACKED_HEADER_ERR_RESOURCE) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            if (ppm_rc != QW_JP2_PACKED_HEADER_OK) {
                return QW_STATUS_ERR_FORMAT;
            }
            packed_header_data = packet_header_span.data;
            packed_header_size = packet_header_span.size;
            has_packed_headers = 1;
        }

        if (tile_part_index == 0u) {
            if (internal_decode) {
                for (uint16_t component = 0u;
                     component < component_count; ++component) {
                    if (tile_state->component_roi_shifts[component] >= 64u) {
                        return QW_STATUS_ERR_UNSUPPORTED;
                    }
                }
            }
            effective_tile_geometry = *siz_tile_geometry;
            memcpy(effective_geometry, main_component_geometry,
                   (size_t)component_count * sizeof(*effective_geometry));
            effective_tile_geometry.tile_index = tile_index;
            for (uint16_t component = 0u; component < component_count;
                 ++component) {
                /* T.800 A.6.1: tile COD overrides main COD/COC; tile COC wins. */
                if (tile_cod_local_seen) {
                    qwjp2_apply_component_coding(
                        &effective_geometry[component],
                        &tile_cod_parameters.component);
                }
                if (tile_coc_local_mask & (uint8_t)(1u << component)) {
                    qwjp2_apply_component_coding(
                        &effective_geometry[component],
                        &tile_coc_parameters[component]);
                }
            }
            {
                if (!main_qcd_parameters || !main_qcd_parameters->present ||
                    !main_qcc_parameters) {
                    return QW_STATUS_ERR_FORMAT;
                }
                if (tile_qcd_marker.present) {
                    int quantization_rc = qwjp2_parse_quantization_marker(
                        tile_qcd_marker.payload,
                        tile_qcd_marker.payload_size, component_count,
                        0,
                        &tile_qcd_parameters, NULL);
                    if (quantization_rc != QW_STATUS_OK) {
                        return quantization_rc;
                    }
                }
                for (uint16_t component = 0u; component < component_count;
                     ++component) {
                    uint16_t parsed_component = UINT16_MAX;
                    const QwJp2QuantizationParameters *selected;
                    if (tile_qcc_markers[component].present) {
                        int quantization_rc = qwjp2_parse_quantization_marker(
                            tile_qcc_markers[component].payload,
                            tile_qcc_markers[component].payload_size,
                            component_count, 1,
                            &tile_qcc_parameters[component],
                            &parsed_component);
                        if (quantization_rc != QW_STATUS_OK) {
                            return quantization_rc;
                        }
                        if (parsed_component != component) {
                            return QW_STATUS_ERR_FORMAT;
                        }
                    }
                    if (tile_qcc_parameters[component].present) {
                        selected = &tile_qcc_parameters[component];
                    } else if (tile_qcd_parameters.present) {
                        selected = &tile_qcd_parameters;
                    } else if (main_qcc_parameters[component].present) {
                        selected = &main_qcc_parameters[component];
                    } else {
                        selected = main_qcd_parameters;
                    }
                    effective_quantizations[component] = *selected;
                }
                if (internal_decode) {
                    for (uint16_t component = 0u;
                         component < component_count; ++component) {
                        QwJp2InternalDecodeContext *component_decode =
                            qwjp2_internal_component_context(
                                internal_decode, component);
                        const QwJp2QuantizationParameters *selected =
                            &effective_quantizations[component];
                        if (!component_decode ||
                            component_decode->source_decomposition_levels !=
                                effective_geometry[component].decomposition_levels ||
                            component_decode->wavelet_transform !=
                                effective_geometry[component].wavelet_transform ||
                            !qwjp2_internal_quantization_supported(
                                component_decode->wavelet_transform, selected)) {
                            return QW_STATUS_ERR_UNSUPPORTED;
                        }
                        if (!internal_decode->mosaic_output_mode &&
                            !internal_decode->rgb_mosaic_output_mode) {
                            qwjp2_internal_decode_set_quantization(
                                component_decode, selected);
                        }
                    }
                    memcpy(tile_state->internal_quantizations,
                           effective_quantizations,
                           (size_t)component_count *
                               sizeof(*effective_quantizations));
                    tile_state->internal_quantization =
                        effective_quantizations[0];
                }
            }
            {
                int geometry_rc = qwjp2_validate_tile_precinct_grids(
                    &effective_tile_geometry, effective_geometry,
                    component_count);
                if (geometry_rc != QW_STATUS_OK) return geometry_rc;
            }
        }

        if (tile_poc_payload) {
            size_t progression_count = 0u;
            int poc_rc;
            if (tile_part_index == 0u) {
                tile_state->tile_poc_seen = 1u;
            } else if (!tile_state->tile_poc_seen) {
                return QW_STATUS_ERR_FORMAT;
            }
            poc_rc = qwjp2_packet_progression_parse_poc(
                tile_poc_payload, tile_poc_payload_size, component_count,
                tile_state->layer_count,
                tile_state->component_resolution_counts, NULL, 0u,
                &progression_count);
            if (poc_rc != QW_JP2_PACKET_OK) {
                return qwjp2_packet_status_to_image(poc_rc);
            }
        } else if (tile_part_index == 0u && main_poc_payload) {
            size_t progression_count = 0u;
            int poc_rc = qwjp2_packet_progression_parse_poc(
                main_poc_payload, main_poc_payload_size, component_count,
                tile_state->layer_count,
                tile_state->component_resolution_counts, NULL, 0u,
                &progression_count);
            if (poc_rc != QW_JP2_PACKET_OK) {
                return qwjp2_packet_status_to_image(poc_rc);
            }
        }

        if (tile_part_index == 0u) {
            const uint8_t *effective_poc_payload =
                tile_poc_payload ? tile_poc_payload : main_poc_payload;
            size_t effective_poc_payload_size = tile_poc_payload
                ? tile_poc_payload_size : main_poc_payload_size;
            int packet_state_rc = qwjp2_tile_packet_state_init(
                tile_state, &effective_tile_geometry, effective_geometry,
                effective_quantizations, tile_state->component_roi_shifts,
                component_count, tile_cod_parameters.progression_order,
                tile_cod_parameters.coding_style_flags,
                effective_poc_payload, effective_poc_payload_size,
                &packet_budget_remaining, &codeblock_budget_remaining,
                &quantization_budget_remaining);
            if (packet_state_rc != QW_STATUS_OK) return packet_state_rc;
        } else if (!tile_state->packet_state.initialized) {
            return QW_STATUS_ERR_FORMAT;
        } else if (tile_poc_payload) {
            int packet_state_rc = qwjp2_tile_packet_state_append_poc(
                &tile_state->packet_state, component_count,
                tile_state->layer_count, tile_poc_payload,
                tile_poc_payload_size, &packet_budget_remaining,
                &codeblock_budget_remaining);
            if (packet_state_rc != QW_STATUS_OK) return packet_state_rc;
        }

        if (tile_ppt_segment_count != 0u) {
            int collect_rc = qwjp2_collect_packed_headers(
                tile_ppt_segments, tile_ppt_segment_count,
                &packed_tile_headers, &packed_header_size);
            if (collect_rc != QW_STATUS_OK) return collect_rc;
            packed_header_data = packed_tile_headers;
            has_packed_headers = 1;
        }
        if (position > tile_part_end) {
            free(packed_tile_headers);
            return QW_STATUS_ERR_FORMAT;
        }
        {
            const uint8_t *header_data = has_packed_headers
                ? packed_header_data : data + position;
            size_t header_size = has_packed_headers
                ? packed_header_size : tile_part_end - position;
            int traversal_rc = qwjp2_traverse_tile_part_packets(
                &tile_state->packet_state, component_count, header_data,
                header_size, data + position, tile_part_end - position,
                has_packed_headers, &body_budget_remaining,
                &segment_metadata_budget_remaining);
            free(packed_tile_headers);
            if (traversal_rc != QW_STATUS_OK) return traversal_rc;
        }
        if (tile_part_ordinal == SIZE_MAX) return QW_STATUS_ERR_RESOURCE_LIMIT;
        ++tile_part_ordinal;
        position = tile_part_end;
    }
}

static int qwjp2_validate_tile_parts(
    const uint8_t *data,
    size_t size,
    size_t first_sot_offset,
    uint32_t tile_count,
    uint16_t component_count,
    uint16_t main_layer_count,
    const uint8_t *main_component_resolution_counts,
    const QwJp2PacketTileGeometry *siz_tile_geometry,
    const QwJp2PacketComponentGeometry *main_component_geometry,
    const QwJp2CodParameters *main_cod_parameters,
    const QwJp2QuantizationParameters *main_qcd_parameters,
    const QwJp2QuantizationParameters *main_qcc_parameters,
    const uint8_t *main_roi_shifts,
    const uint8_t *main_poc_payload,
    size_t main_poc_payload_size,
    const QwJp2PackedHeaderSegment *main_ppm_segments,
    size_t main_ppm_segment_count,
    QwJp2InternalDecodeContext *internal_decode)
{
    QwJp2TileCodingState *tile_states;
    uint8_t *main_ppm_data = NULL;
    size_t main_ppm_size = 0u;
    int rc;

    if (tile_count == 0u ||
        tile_count > (uint32_t)QW_JP2_MAX_TRACKED_TILE_STATES ||
        (size_t)tile_count > SIZE_MAX / sizeof(*tile_states)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    tile_states = (QwJp2TileCodingState *)calloc(
        (size_t)tile_count, sizeof(*tile_states));
    if (!tile_states) return QW_STATUS_ERR_OUT_OF_MEMORY;
    rc = qwjp2_collect_packed_headers(main_ppm_segments,
                                       main_ppm_segment_count,
                                       &main_ppm_data, &main_ppm_size);
    if (rc != QW_STATUS_OK) {
        free(tile_states);
        return rc;
    }
    rc = qwjp2_validate_tile_parts_impl(
        data, size, first_sot_offset, tile_count, component_count,
        main_layer_count, main_component_resolution_counts,
        siz_tile_geometry, main_component_geometry, main_cod_parameters,
        main_qcd_parameters, main_qcc_parameters, main_roi_shifts,
        main_poc_payload, main_poc_payload_size, main_ppm_data,
        main_ppm_size, main_ppm_segment_count, tile_states,
        internal_decode);
    free(main_ppm_data);
    qwjp2_tile_coding_states_clear(tile_states, tile_count);
    free(tile_states);
    return rc;
}

QW_JP2_LOCAL int qwjp2_validate_codestream(const uint8_t *data,
                                     size_t size,
                                     const QwJp2ContainerHeader *container,
                                     QwJp2CodestreamHeader *out_header,
                                     QwJp2InternalDecodeContext *internal_decode)
{
    uint32_t x_size;
    uint32_t y_size;
    uint32_t x_origin;
    uint32_t y_origin;
    uint32_t tile_width;
    uint32_t tile_height;
    uint32_t tile_x_origin;
    uint32_t tile_y_origin;
    uint32_t tiles_x;
    uint32_t tiles_y;
    uint32_t expected_siz_length;
    uint16_t siz_length;
    uint16_t component_count;
    size_t position;
    uint8_t component_transform = 0u;
    QwJp2QuantizationMarker main_qcd_marker = {0};
    QwJp2QuantizationMarker main_qcc_markers[4] = {{0}};
    QwJp2QuantizationParameters main_qcd_parameters = {0};
    QwJp2QuantizationParameters main_qcc_parameters[4] = {{0}};
    const uint8_t *main_poc_payload = NULL;
    size_t main_poc_payload_size = 0u;
    QwJp2PackedHeaderSegment main_ppm_segments[
        QW_JP2_PACKED_HEADER_MAX_SEGMENTS] = {{0}};
    size_t main_ppm_segment_count = 0u;
    uint8_t component_resolution_counts[4] = {0u};
    uint8_t seen_main_coc[4] = {0u};
    uint8_t main_roi_shifts[4] = {0u};
    uint8_t seen_main_rgn_mask = 0u;
    QwJp2ComponentCodingParameters main_coc_parameters[4] = {{0}};
    QwJp2PacketComponentGeometry main_component_geometry[4] = {{0}};
    QwJp2PacketTileGeometry siz_tile_geometry = {0};
    QwJp2CodParameters main_cod_parameters = {0};
    int seen_cod = 0;
    int seen_poc = 0;

    if (!data || !out_header || size < 4u || data[0] != 0xffu ||
        data[1] != QW_J2K_MARKER_SOC) {
        return QW_STATUS_ERR_FORMAT;
    }
    memset(out_header, 0, sizeof(*out_header));
    if (data[2] != 0xffu || data[3] != QW_J2K_MARKER_SIZ || size < 6u) {
        return QW_STATUS_ERR_FORMAT;
    }
    siz_length = qwjp2_read_u16(data + 4u);
    if (siz_length < 38u || (size_t)siz_length > size - 4u) {
        return QW_STATUS_ERR_FORMAT;
    }
    component_count = qwjp2_read_u16(data + 40u);
    if (!component_count) return QW_STATUS_ERR_FORMAT;
    expected_siz_length = 38u + 3u * (uint32_t)component_count;
    if ((uint32_t)siz_length != expected_siz_length)
        return QW_STATUS_ERR_FORMAT;
    if (component_count > 4u) return QW_STATUS_ERR_UNSUPPORTED;

    x_size = qwjp2_read_u32(data + 8u);
    y_size = qwjp2_read_u32(data + 12u);
    x_origin = qwjp2_read_u32(data + 16u);
    y_origin = qwjp2_read_u32(data + 20u);
    tile_width = qwjp2_read_u32(data + 24u);
    tile_height = qwjp2_read_u32(data + 28u);
    tile_x_origin = qwjp2_read_u32(data + 32u);
    tile_y_origin = qwjp2_read_u32(data + 36u);
    if (x_size <= x_origin || y_size <= y_origin || !tile_width ||
        !tile_height || tile_x_origin > x_origin ||
        tile_y_origin > y_origin) {
        return QW_STATUS_ERR_FORMAT;
    }
    siz_tile_geometry.x_size = x_size;
    siz_tile_geometry.y_size = y_size;
    siz_tile_geometry.x_origin = x_origin;
    siz_tile_geometry.y_origin = y_origin;
    siz_tile_geometry.tile_width = tile_width;
    siz_tile_geometry.tile_height = tile_height;
    siz_tile_geometry.tile_x_origin = tile_x_origin;
    siz_tile_geometry.tile_y_origin = tile_y_origin;
    out_header->width = x_size - x_origin;
    out_header->height = y_size - y_origin;
    out_header->component_count = component_count;
    if (!qwjp2_dimensions_within_limits(out_header->width,
                                           out_header->height)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    {
        uint64_t tiles_x_64 =
            ((uint64_t)x_size - tile_x_origin + tile_width - 1u) / tile_width;
        uint64_t tiles_y_64 =
            ((uint64_t)y_size - tile_y_origin + tile_height - 1u) / tile_height;
        if (!tiles_x_64 || !tiles_y_64 ||
            tiles_x_64 > UINT32_MAX || tiles_y_64 > UINT32_MAX ||
            tiles_x_64 > UINT32_MAX / tiles_y_64) {
            return QW_STATUS_ERR_FORMAT;
        }
        tiles_x = (uint32_t)tiles_x_64;
        tiles_y = (uint32_t)tiles_y_64;
    }
    if (!tiles_x || !tiles_y) {
        return QW_STATUS_ERR_FORMAT;
    }
    out_header->tile_count = tiles_x * tiles_y;

    if (container && (container->width != out_header->width ||
                      container->height != out_header->height ||
                      container->component_count != component_count)) {
        return QW_STATUS_ERR_FORMAT;
    }
    for (uint16_t i = 0u; i < component_count; ++i) {
        const uint8_t *component = data + 42u + 3u * (size_t)i;
        uint8_t component_bits = component[0];
        unsigned precision = (unsigned)(component_bits & 0x7fu) + 1u;
        if (!component[1] || !component[2]) return QW_STATUS_ERR_FORMAT;
        main_component_geometry[i].x_sampling = component[1];
        main_component_geometry[i].y_sampling = component[2];
        if (precision > 32u) return QW_STATUS_ERR_UNSUPPORTED;
        if (!qwjp2_check_component_bits(container, i, component_bits)) {
            return QW_STATUS_ERR_FORMAT;
        }
    }

    position = 4u + (size_t)siz_length;
    while (position < size) {
        size_t marker_offset = position;
        size_t segment_end;
        uint8_t marker;
        uint16_t marker_length;
        const uint8_t *payload;
        size_t payload_size;

        if (data[position] != 0xffu) return QW_STATUS_ERR_FORMAT;
        while (position < size && data[position] == 0xffu) ++position;
        if (position >= size) return QW_STATUS_ERR_FORMAT;
        marker = data[position++];
        if (marker == 0xffu || marker == 0x00u) return QW_STATUS_ERR_FORMAT;
        if (marker == QW_J2K_MARKER_SOT) {
            size_t progression_count = 0u;
            if (!seen_cod || !main_qcd_marker.present) {
                return QW_STATUS_ERR_FORMAT;
            }
            for (uint16_t component = 0u; component < component_count;
                 ++component) {
                const QwJp2ComponentCodingParameters *coding =
                    seen_main_coc[component]
                        ? &main_coc_parameters[component]
                        : &main_cod_parameters.component;
                if (!seen_main_coc[component]) {
                    component_resolution_counts[component] =
                        (uint8_t)(out_header->decomposition_levels + 1u);
                }
                qwjp2_apply_component_coding(
                    &main_component_geometry[component], coding);
            }
            {
                int quantization_rc = qwjp2_parse_quantization_marker(
                    main_qcd_marker.payload, main_qcd_marker.payload_size,
                    component_count, 0,
                    &main_qcd_parameters, NULL);
                if (quantization_rc != QW_STATUS_OK) return quantization_rc;
            }
            for (uint16_t component = 0u; component < component_count;
                 ++component) {
                if (main_qcc_markers[component].present) {
                    uint16_t parsed_component = UINT16_MAX;
                    int quantization_rc = qwjp2_parse_quantization_marker(
                        main_qcc_markers[component].payload,
                        main_qcc_markers[component].payload_size,
                        component_count, 1,
                        &main_qcc_parameters[component], &parsed_component);
                    if (quantization_rc != QW_STATUS_OK) {
                        return quantization_rc;
                    }
                    if (parsed_component != component) {
                        return QW_STATUS_ERR_FORMAT;
                    }
                }
            }
            if (seen_poc &&
                qwjp2_packet_progression_parse_poc(
                    main_poc_payload, main_poc_payload_size,
                    component_count, 0u, NULL, NULL, 0u,
                    &progression_count) != QW_JP2_PACKET_OK) {
                return QW_STATUS_ERR_FORMAT;
            }
            out_header->multiple_component_transform = component_transform;
            if (internal_decode) {
                if (component_count == 3u || component_count == 4u) {
                    QwJp2QuantizationParameters internal_quantizations[4] =
                        {{0}};
                    uint8_t internal_roi_shifts[4] = {0u};
                    uint8_t internal_precisions[4] = {0u};
                    uint8_t internal_decomposition_levels[4] = {0u};
                    uint8_t internal_component_x_sampling[4] = {0u};
                    uint8_t internal_component_y_sampling[4] = {0u};
                    uint8_t alpha_channel_type = 0u;
                    uint8_t rgb_component_indices[3] = {0u, 1u, 2u};
                    uint8_t alpha_component_index = 3u;
                    uint8_t wavelet_transform =
                        main_component_geometry[0].wavelet_transform;
                    int sycc_color_space = container &&
                        container->has_enumerated_color_space &&
                        container->color_method == 1u &&
                        container->enumerated_color_space == 18u;
                    int rgb_tile_mosaic_mode = out_header->tile_count > 1u;
                    uint8_t resolution_reduction =
                        internal_decode->resolution_reduction;
                    int raw_independent_rgb_mode =
                        !container && component_count == 3u &&
                        main_cod_parameters.multiple_component_transform ==
                            0u && wavelet_transform == 1u;

                    /* Nonzero tile origins are supported only when aligned
                     * with the image origin for this single-tile RGB path. */
                    if ((tile_x_origin != 0u &&
                         tile_x_origin != x_origin) ||
                        (tile_y_origin != 0u &&
                         tile_y_origin != y_origin) ||
                        (rgb_tile_mosaic_mode &&
                         (resolution_reduction != 0u || x_origin != 0u ||
                          y_origin != 0u)) ||
                        main_cod_parameters.multiple_component_transform > 1u ||
                        (wavelet_transform != 0u && wavelet_transform != 1u)) {
                        return QW_STATUS_ERR_UNSUPPORTED;
                    }
                    if (resolution_reduction > 32u) {
                        return QW_STATUS_ERR_UNSUPPORTED;
                    }
                    for (uint16_t component_index = 0u;
                         component_index < component_count; ++component_index) {
                        uint8_t x_sampling =
                            main_component_geometry[component_index].x_sampling;
                        uint8_t y_sampling =
                            main_component_geometry[component_index].y_sampling;
                        uint8_t source_levels = main_component_geometry[
                            component_index].decomposition_levels;
                        uint64_t reduction_scale =
                            UINT64_C(1) << resolution_reduction;
                        uint64_t source_scale;
                        uint64_t x_alignment;
                        uint64_t y_alignment;
                        if (!x_sampling || !y_sampling || source_levels > 32u) {
                            return QW_STATUS_ERR_UNSUPPORTED;
                        }
                        source_scale = UINT64_C(1) << source_levels;
                        x_alignment = reduction_scale * x_sampling;
                        y_alignment = reduction_scale * y_sampling;
                        if ((uint64_t)x_origin % x_alignment != 0u ||
                            (uint64_t)y_origin % y_alignment != 0u ||
                            (uint64_t)qwjp2_internal_component_coordinate(
                                x_origin, x_sampling) % source_scale != 0u ||
                            (uint64_t)qwjp2_internal_component_coordinate(
                                y_origin, y_sampling) % source_scale != 0u) {
                            return QW_STATUS_ERR_UNSUPPORTED;
                        }
                    }
                    if (container) {
                        if (container->color_box_count != 1u ||
                            container->color_method != 1u ||
                            !container->has_enumerated_color_space ||
                            (container->enumerated_color_space != 16u &&
                             container->enumerated_color_space != 18u) ||
                            container->has_channel_mapping ||
                            !qwjp2_channel_definition_rgb_alpha_type(
                                container, component_count,
                                &alpha_channel_type,
                                rgb_component_indices,
                                &alpha_component_index)) {
                            return QW_STATUS_ERR_UNSUPPORTED;
                        }
                        if (sycc_color_space &&
                            (component_count != 3u ||
                             main_cod_parameters.multiple_component_transform !=
                                 0u ||
                             alpha_channel_type != 0u ||
                             container->has_channel_definition ||
                             rgb_component_indices[0] != 0u ||
                             rgb_component_indices[1] != 1u ||
                             rgb_component_indices[2] != 2u)) {
                            return QW_STATUS_ERR_UNSUPPORTED;
                        }
                    } else {
                        uint8_t mct =
                            main_cod_parameters.multiple_component_transform;
                        if (component_count != 3u ||
                            (mct == 0u && wavelet_transform != 1u)) {
                            return QW_STATUS_ERR_UNSUPPORTED;
                        }
                    }
                    if (main_cod_parameters.multiple_component_transform == 1u &&
                        (rgb_component_indices[0] != 0u ||
                         rgb_component_indices[1] != 1u ||
                         rgb_component_indices[2] != 2u ||
                         (component_count == 4u &&
                          alpha_component_index != 3u))) {
                        return QW_STATUS_ERR_UNSUPPORTED;
                    }
                    for (uint16_t component_index = 0u;
                         component_index < component_count; ++component_index) {
                        const uint8_t *component =
                            data + 42u + 3u * (size_t)component_index;
                        unsigned precision =
                            (unsigned)(component[0] & 0x7fu) + 1u;
                        internal_component_x_sampling[component_index] =
                            main_component_geometry[component_index].x_sampling;
                        internal_component_y_sampling[component_index] =
                            main_component_geometry[component_index].y_sampling;
                        const QwJp2QuantizationParameters *quantization =
                            main_qcc_parameters[component_index].present
                                ? &main_qcc_parameters[component_index]
                                : &main_qcd_parameters;
                        uint8_t source_decomposition_levels =
                            main_component_geometry[component_index]
                                .decomposition_levels;
                        if ((!raw_independent_rgb_mode &&
                             (component[0] & 0x80u) != 0u) ||
                            (sycc_color_space &&
                             (precision != 8u || component[1] != 1u ||
                              component[2] != 1u)) ||
                            (rgb_tile_mosaic_mode &&
                             (component[1] != 1u || component[2] != 1u)) ||
                            (main_cod_parameters.multiple_component_transform ==
                                 1u &&
                             (component[1] != 1u || component[2] != 1u)) ||
                            resolution_reduction >
                                source_decomposition_levels ||
                            ((!raw_independent_rgb_mode ||
                              rgb_tile_mosaic_mode) &&
                             main_component_geometry[component_index]
                                     .decomposition_levels !=
                                 main_component_geometry[0]
                                     .decomposition_levels) ||
                            main_component_geometry[component_index]
                                    .wavelet_transform != wavelet_transform ||
                            !qwjp2_internal_quantization_supported(
                                wavelet_transform, quantization)) {
                            return QW_STATUS_ERR_UNSUPPORTED;
                        }
                        internal_quantizations[component_index] = *quantization;
                        internal_precisions[component_index] =
                            (uint8_t)precision;
                        internal_decomposition_levels[component_index] =
                            (uint8_t)(source_decomposition_levels -
                                      resolution_reduction);
                        internal_roi_shifts[component_index] =
                            main_roi_shifts[component_index];
                    }
                    uint32_t internal_width = (uint32_t)
                        qwjp2_internal_resolution_extent_at_origin(
                            x_origin, out_header->width, resolution_reduction);
                    uint32_t internal_height = (uint32_t)
                        qwjp2_internal_resolution_extent_at_origin(
                            y_origin, out_header->height, resolution_reduction);
                    int init_status = qwjp2_internal_rgb_context_init(
                        internal_decode, internal_width, internal_height,
                        internal_decomposition_levels[0],
                        internal_decomposition_levels, wavelet_transform,
                        main_cod_parameters.multiple_component_transform,
                        component_count, alpha_channel_type,
                        rgb_component_indices, alpha_component_index,
                        internal_component_x_sampling,
                        internal_component_y_sampling,
                        internal_precisions,
                        internal_quantizations, internal_roi_shifts,
                        0u, rgb_tile_mosaic_mode);
                    if (init_status != QW_STATUS_OK) return init_status;
                    internal_decode->sycc_color_space =
                        (uint8_t)sycc_color_space;
                    internal_decode->source_decomposition_levels =
                        main_component_geometry[0].decomposition_levels;
                    for (uint16_t component_index = 0u;
                         component_index < component_count; ++component_index) {
                        internal_decode->component_contexts[component_index]
                            .component_x_origin =
                                qwjp2_internal_component_coordinate(
                                    x_origin,
                                    internal_component_x_sampling[
                                        component_index]);
                        internal_decode->component_contexts[component_index]
                            .component_y_origin =
                                qwjp2_internal_component_coordinate(
                                    y_origin,
                                    internal_component_y_sampling[
                                        component_index]);
                        internal_decode->component_contexts[component_index]
                            .source_decomposition_levels =
                                main_component_geometry[component_index]
                                    .decomposition_levels;
                    }
                    if (!container && component_count == 3u) {
                        internal_decode->use_per_coefficient_reconstruction =
                            1u;
                    }
                } else if (component_count == 1u) {
                    const uint8_t *component = data + 42u;
                    unsigned component_precision =
                        (unsigned)(component[0] & 0x7fu) + 1u;
                    int palette_rgb_mode = container &&
                        container->has_rgb_palette_mapping;
                    int palette_gray_mode = container &&
                        container->has_gray_palette_mapping;
                    int palette_mapping_mode = palette_rgb_mode ||
                        palette_gray_mode;
                    const QwJp2ComponentCodingParameters *internal_coding =
                        seen_main_coc[0] ? &main_coc_parameters[0]
                                         : &main_cod_parameters.component;
                    const QwJp2QuantizationParameters *internal_quantization =
                        main_qcc_parameters[0].present
                            ? &main_qcc_parameters[0]
                            : &main_qcd_parameters;
                    int tile_mosaic_mode = out_header->tile_count > 1u ||
                        tile_x_origin != x_origin || tile_y_origin != y_origin;
                    if ((tile_mosaic_mode &&
                         internal_decode->resolution_reduction != 0u) ||
                        !qwjp2_internal_quantization_supported(
                            internal_coding->wavelet_transform,
                            internal_quantization) ||
                        main_cod_parameters.multiple_component_transform != 0u ||
                        (container &&
                         (container->color_box_count != 1u ||
                          container->color_method != 1u ||
                          !container->has_enumerated_color_space ||
                          (palette_rgb_mode
                               ? (container->enumerated_color_space != 16u ||
                                  !container->has_channel_mapping)
                               : palette_gray_mode
                                   ? (container->enumerated_color_space != 17u ||
                                      !container->has_channel_mapping)
                                   : (container->enumerated_color_space != 17u ||
                                      container->has_channel_mapping))))) {
                        return QW_STATUS_ERR_UNSUPPORTED;
                    }
                    if (palette_mapping_mode &&
                        (tile_mosaic_mode || component_precision != 8u ||
                         (component[0] & 0x80u) != 0u ||
                         component[1] != 1u || component[2] != 1u)) {
                        return QW_STATUS_ERR_UNSUPPORTED;
                    }
                    {
                    uint64_t origin_alignment;
                    uint32_t component_origin_x =
                        qwjp2_internal_component_coordinate(
                            x_origin, component[1]);
                    uint32_t component_origin_y =
                        qwjp2_internal_component_coordinate(
                            y_origin, component[2]);
                    uint32_t component_end_x =
                        qwjp2_internal_component_coordinate(
                            x_size, component[1]);
                    uint32_t component_end_y =
                        qwjp2_internal_component_coordinate(
                            y_size, component[2]);
                    uint32_t component_width;
                    uint32_t component_height;
                    unsigned resolution_reduction =
                        internal_decode->resolution_reduction;
                    uint32_t reduced_component_width;
                    uint32_t reduced_component_height;
                    if (component_end_x <= component_origin_x ||
                        component_end_y <= component_origin_y) {
                        return QW_STATUS_ERR_FORMAT;
                    }
                    component_width = component_end_x - component_origin_x;
                    component_height = component_end_y - component_origin_y;
                    if (resolution_reduction >
                        internal_coding->decomposition_levels) {
                        return QW_STATUS_ERR_UNSUPPORTED;
                    }
                    origin_alignment = UINT64_C(1) <<
                        internal_coding->decomposition_levels;
                    if (!tile_mosaic_mode &&
                        (x_origin != 0u || y_origin != 0u) &&
                        (component[1] != 1u || component[2] != 1u ||
                         (uint64_t)x_origin % origin_alignment != 0u ||
                         (uint64_t)y_origin % origin_alignment != 0u)) {
                        return QW_STATUS_ERR_UNSUPPORTED;
                    }
                    reduced_component_width = (uint32_t)
                        qwjp2_internal_resolution_extent_at_origin(
                            component_origin_x, component_width,
                            resolution_reduction);
                    reduced_component_height = (uint32_t)
                        qwjp2_internal_resolution_extent_at_origin(
                            component_origin_y, component_height,
                            resolution_reduction);
                    internal_decode->source_decomposition_levels =
                        internal_coding->decomposition_levels;
                    if (palette_rgb_mode) {
                        internal_decode->output_channels = 3u;
                    }
                    int init_status = tile_mosaic_mode
                        ? qwjp2_internal_mosaic_context_init(
                              internal_decode, component_width,
                              component_height,
                              internal_coding->decomposition_levels)
                        : qwjp2_internal_decode_context_init(
                              internal_decode, reduced_component_width,
                              reduced_component_height,
                              (uint8_t)(internal_coding->decomposition_levels -
                                        resolution_reduction),
                              0u);
                    if (init_status != QW_STATUS_OK) return init_status;
                    internal_decode->component_x_origin = component_origin_x;
                    internal_decode->component_y_origin = component_origin_y;
                    internal_decode->wavelet_transform =
                        internal_coding->wavelet_transform;
                    internal_decode->precision =
                        (uint8_t)component_precision;
                    qwjp2_internal_decode_set_quantization(
                        internal_decode, internal_quantization);
                    }
                } else {
                    return QW_STATUS_ERR_UNSUPPORTED;
                }
            }
            {
                int tile_parts_status = qwjp2_validate_tile_parts(
                    data, size, marker_offset, out_header->tile_count,
                    component_count, out_header->layer_count,
                    component_resolution_counts, &siz_tile_geometry,
                    main_component_geometry, &main_cod_parameters,
                    &main_qcd_parameters, main_qcc_parameters,
                    main_roi_shifts,
                    main_poc_payload, main_poc_payload_size,
                    main_ppm_segments, main_ppm_segment_count,
                    internal_decode);
                return tile_parts_status;
            }
        }
        if (qwjp2_marker_has_no_segment(marker)) {
            continue;
        }
        if (marker == QW_J2K_MARKER_EOC || marker == QW_J2K_MARKER_SOD ||
            marker == QW_J2K_MARKER_SOC || marker == 0x92u ||
            marker == 0x01u || (marker >= 0xd0u && marker <= 0xd7u)) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (size - position < 2u) return QW_STATUS_ERR_FORMAT;
        marker_length = qwjp2_read_u16(data + position);
        if (marker_length < 2u ||
            (size_t)marker_length > size - position) {
            return QW_STATUS_ERR_FORMAT;
        }
        payload = data + position + 2u;
        payload_size = (size_t)marker_length - 2u;
        segment_end = position + (size_t)marker_length;
        if (marker == QW_J2K_MARKER_SIZ) return QW_STATUS_ERR_FORMAT;
        if (marker == QW_J2K_MARKER_RGN) {
            uint16_t component_index;
            uint8_t roi_shift;
            uint8_t component_mask;
            int rc = qwjp2_parse_rgn_payload(
                payload, payload_size, component_count,
                &component_index, &roi_shift);
            if (rc != QW_STATUS_OK) return rc;
            component_mask = (uint8_t)(1u << component_index);
            if (seen_main_rgn_mask & component_mask) {
                return QW_STATUS_ERR_FORMAT;
            }
            seen_main_rgn_mask |= component_mask;
            main_roi_shifts[component_index] = roi_shift;
        } else if (marker == QW_J2K_MARKER_COC) {
            uint16_t component_index;
            QwJp2ComponentCodingParameters component_coding = {0};
            int rc = qwjp2_parse_coc_payload(
                payload, payload_size, component_count, &component_index,
                &component_coding);
            if (rc != QW_STATUS_OK) return rc;
            if (seen_main_coc[component_index]) return QW_STATUS_ERR_FORMAT;
            seen_main_coc[component_index] = 1u;
            main_coc_parameters[component_index] = component_coding;
            component_resolution_counts[component_index] =
                (uint8_t)(component_coding.decomposition_levels + 1u);
        } else if (marker == QW_J2K_MARKER_PPM) {
            if (payload_size < 5u) return QW_STATUS_ERR_FORMAT;
            if (main_ppm_segment_count >=
                (size_t)QW_JP2_PACKED_HEADER_MAX_SEGMENTS) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            if (payload[0] != (uint8_t)main_ppm_segment_count) {
                return QW_STATUS_ERR_FORMAT;
            }
            main_ppm_segments[main_ppm_segment_count].sequence_index =
                payload[0];
            main_ppm_segments[main_ppm_segment_count].payload = payload + 1u;
            main_ppm_segments[main_ppm_segment_count].payload_size =
                payload_size - 1u;
            ++main_ppm_segment_count;
        } else if (marker == QW_J2K_MARKER_PPT) {
            return QW_STATUS_ERR_FORMAT;
        } else if (marker == QW_J2K_MARKER_POC) {
            if (seen_poc) return QW_STATUS_ERR_FORMAT;
            main_poc_payload = payload;
            main_poc_payload_size = payload_size;
            seen_poc = 1;
        } else if (marker == QW_J2K_MARKER_COD) {
            QwJp2CodParameters cod;
            int rc;
            if (seen_cod) return QW_STATUS_ERR_FORMAT;
            rc = qwjp2_parse_cod_payload(payload, payload_size,
                                          component_count, &cod);
            if (rc != QW_STATUS_OK) return rc;
            main_cod_parameters = cod;
            out_header->layer_count = cod.layer_count;
            out_header->decomposition_levels = cod.decomposition_levels;
            out_header->progression_order = cod.progression_order;
            out_header->multiple_component_transform =
                cod.multiple_component_transform;
            out_header->wavelet_transform = cod.wavelet_transform;
            component_transform = cod.multiple_component_transform;
            seen_cod = 1;
        } else if (marker == QW_J2K_MARKER_QCD) {
            if (main_qcd_marker.present || !payload_size) {
                return QW_STATUS_ERR_FORMAT;
            }
            main_qcd_marker.payload = payload;
            main_qcd_marker.payload_size = payload_size;
            main_qcd_marker.present = 1u;
        } else if (marker == QW_J2K_MARKER_QCC) {
            size_t component_width = component_count < 257u ? 1u : 2u;
            uint16_t component_index;
            if (payload_size < component_width + 1u) {
                return QW_STATUS_ERR_FORMAT;
            }
            component_index = component_width == 1u
                ? payload[0] : qwjp2_read_u16(payload);
            if (component_index >= component_count ||
                main_qcc_markers[component_index].present) {
                return QW_STATUS_ERR_FORMAT;
            }
            main_qcc_markers[component_index].payload = payload;
            main_qcc_markers[component_index].payload_size = payload_size;
            main_qcc_markers[component_index].present = 1u;
        }
        position = segment_end;
    }
    return QW_STATUS_ERR_FORMAT;
}
