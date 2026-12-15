#ifndef QUIREWISE_JP2_PARSER_PRIVATE_H
#define QUIREWISE_JP2_PARSER_PRIVATE_H

/* Shared JP2 parser state and the contracts between the container,
 * packet, reconstruction and validation units. Not installed API. */

#include "jp2_compat.h"
#include "jp2_packed_headers.h"
#include "jp2_packet_body.h"
#include "jp2_packet_header.h"
#include "jp2_packet_progression.h"
#include "jp2_dwt.h"
#include "quirewise/types/status.h"

#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) && !defined(_WIN32)
#define QW_JP2_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_JP2_LOCAL
#endif

#define QW_JP2_BOX_TYPE(a, b, c, d) \
    (((uint32_t)(uint8_t)(a) << 24) | ((uint32_t)(uint8_t)(b) << 16) | \
     ((uint32_t)(uint8_t)(c) << 8) | (uint32_t)(uint8_t)(d))

enum {
    QW_JP2_BOX_SIGNATURE = QW_JP2_BOX_TYPE('j', 'P', ' ', ' '),
    QW_JP2_BOX_FILE_TYPE = QW_JP2_BOX_TYPE('f', 't', 'y', 'p'),
    QW_JP2_BOX_HEADER = QW_JP2_BOX_TYPE('j', 'p', '2', 'h'),
    QW_JP2_BOX_CODESTREAM = QW_JP2_BOX_TYPE('j', 'p', '2', 'c'),
    QW_JP2_BOX_IMAGE_HEADER = QW_JP2_BOX_TYPE('i', 'h', 'd', 'r'),
    QW_JP2_BOX_COMPONENT_BITS = QW_JP2_BOX_TYPE('b', 'p', 'c', 'c'),
    QW_JP2_BOX_COLOR = QW_JP2_BOX_TYPE('c', 'o', 'l', 'r'),
    QW_JP2_BOX_COMPONENT_MAPPING = QW_JP2_BOX_TYPE('c', 'm', 'a', 'p'),
    QW_JP2_BOX_PALETTE = QW_JP2_BOX_TYPE('p', 'c', 'l', 'r'),
    QW_JP2_BOX_CHANNEL_DEFINITION = QW_JP2_BOX_TYPE('c', 'd', 'e', 'f'),
    QW_JP2_BRAND_JP2 = QW_JP2_BOX_TYPE('j', 'p', '2', ' '),
    QW_JP2_BRAND_JPX = QW_JP2_BOX_TYPE('j', 'p', 'x', ' '),
    QW_JP2_BRAND_JPX_BASELINE = QW_JP2_BOX_TYPE('j', 'p', 'x', 'b'),
    QW_J2K_MARKER_SOC = 0x4fu,
    QW_J2K_MARKER_SIZ = 0x51u,
    QW_J2K_MARKER_COD = 0x52u,
    QW_J2K_MARKER_COC = 0x53u,
    QW_J2K_MARKER_RGN = 0x5eu,
    QW_J2K_MARKER_PPM = 0x60u,
    QW_J2K_MARKER_PPT = 0x61u,
    QW_J2K_MARKER_POC = 0x5fu,
    QW_J2K_MARKER_QCD = 0x5cu,
    QW_J2K_MARKER_QCC = 0x5du,
    QW_J2K_MARKER_SOT = 0x90u,
    QW_J2K_MARKER_SOP = 0x91u,
    QW_J2K_MARKER_EPH = 0x92u,
    QW_J2K_MARKER_SOD = 0x93u,
    QW_J2K_MARKER_EOC = 0xd9u,
    QW_JP2_MAX_TRACKED_TILE_STATES = 262144u,
    QW_JP2_MAX_TRACKED_PACKET_KEYS = 262144u,
    QW_JP2_MAX_TRACKED_PACKET_CODEBLOCKS = 262144u,
    QW_JP2_MAX_TRACKED_PACKET_BODY_BYTES = 64u * 1024u * 1024u,
    QW_JP2_MAX_TRACKED_PACKET_SEGMENT_METADATA_BYTES =
        QW_JP2_PACKET_SEGMENT_METADATA_MAX_BYTES,
    QW_JP2_MAX_PACKET_SEGMENT_LENGTHS = 1048576u,
    QW_JP2_MAX_TRACKED_QUANTIZATION_BYTES = 16u * 1024u * 1024u,
    QW_JP2_MAX_INTERNAL_DECODE_BYTES = 384u * 1024u * 1024u,
    QW_JP2_MAX_CODEBLOCK_COEFFICIENTS = 4096u,
    QW_JP2_MAX_CODEBLOCK_DIMENSION = 1024u
};

typedef struct QwJp2Box {
    uint32_t type;
    size_t payload_offset;
    size_t payload_size;
    size_t end_offset;
} QwJp2Box;

typedef struct QwJp2ContainerHeader {
    uint32_t width;
    uint32_t height;
    uint16_t component_count;
    uint8_t bits_per_component;
    const uint8_t *component_bits;
    size_t component_bits_size;
    const uint8_t *palette_payload;
    size_t palette_payload_size;
    const uint8_t *component_mapping_payload;
    size_t component_mapping_payload_size;
    const uint8_t *palette_entries;
    size_t palette_entry_stride;
    size_t palette_column_offsets[UINT8_MAX];
    uint8_t palette_column_precision[UINT8_MAX];
    uint8_t palette_column_signed[UINT8_MAX];
    uint8_t palette_column_count;
    uint16_t palette_entry_count;
    uint8_t palette_columns[3];
    uint8_t palette_mapping_types[3];
    int has_image_header;
    int has_component_bits;
    int has_palette;
    int has_component_mapping_box;
    int has_color;
    int has_channel_mapping;
    int has_channel_definition;
    int has_rgb_palette_mapping;
    int has_gray_palette_mapping;
    const uint8_t *channel_definition;
    size_t channel_definition_size;
    int has_enumerated_color_space;
    uint8_t color_method;
    size_t color_box_count;
    uint32_t enumerated_color_space;
} QwJp2ContainerHeader;

typedef struct QwJp2CodestreamHeader {
    uint32_t width;
    uint32_t height;
    uint32_t tile_count;
    uint16_t component_count;
    uint16_t layer_count;
    uint8_t decomposition_levels;
    uint8_t progression_order;
    uint8_t multiple_component_transform;
    uint8_t wavelet_transform;
} QwJp2CodestreamHeader;

typedef struct QwJp2InternalDecodeContext {
    struct QwJp2InternalDecodeContext *component_contexts;
    void *coefficient_plane;
    void *scratch;
    uint8_t *coverage;
    uint8_t *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t component_x_origin;
    uint32_t component_y_origin;
    uint8_t decomposition_levels;
    uint8_t source_decomposition_levels;
    uint8_t resolution_reduction;
    uint8_t roi_shift;
    uint8_t wavelet_transform;
    uint8_t precision;
    uint8_t quantization_style;
    uint8_t quantization_guard_bits;
    uint8_t quantization_subband_count;
    uint8_t quantization_exponents[
        3u * (QW_JP2_PACKET_MAX_RESOLUTION_LEVELS - 1u) + 1u];
    uint16_t quantization_mantissas[
        3u * (QW_JP2_PACKET_MAX_RESOLUTION_LEVELS - 1u) + 1u];
    size_t pixel_count;
    size_t covered_count;
    size_t scratch_capacity;
    uint16_t component_context_count;
    uint8_t multiple_component_transform;
    uint8_t sycc_color_space;
    uint8_t alpha_channel_type;
    uint8_t rgb_component_indices[3];
    uint8_t alpha_component_index;
    uint8_t component_x_sampling[4];
    uint8_t component_y_sampling[4];
    uint8_t output_channels;
    uint8_t mosaic_output_mode;
    uint8_t rgb_mosaic_output_mode;
    uint8_t use_per_coefficient_reconstruction;
    int initialized;
} QwJp2InternalDecodeContext;

typedef struct QwJp2ComponentCodingParameters {
    uint8_t decomposition_levels;
    uint8_t codeblock_width_exponent;
    uint8_t codeblock_height_exponent;
    uint8_t codeblock_style;
    uint8_t wavelet_transform;
    uint8_t precinct_sizes_signaled;
    uint8_t precinct_x_exponents[QW_JP2_PACKET_MAX_RESOLUTION_LEVELS];
    uint8_t precinct_y_exponents[QW_JP2_PACKET_MAX_RESOLUTION_LEVELS];
} QwJp2ComponentCodingParameters;

typedef struct QwJp2CodParameters {
    uint16_t layer_count;
    uint8_t progression_order;
    uint8_t decomposition_levels;
    uint8_t multiple_component_transform;
    uint8_t wavelet_transform;
    uint8_t coding_style_flags;
    QwJp2ComponentCodingParameters component;
} QwJp2CodParameters;

enum {
    QW_JP2_MAX_SUBBANDS =
        3u * (QW_JP2_PACKET_MAX_RESOLUTION_LEVELS - 1u) + 1u
};

typedef struct QwJp2QuantizationMarker {
    const uint8_t *payload;
    size_t payload_size;
    uint8_t present;
} QwJp2QuantizationMarker;

typedef struct QwJp2QuantizationParameters {
    uint8_t style;
    uint8_t guard_bits;
    uint8_t present;
    uint8_t subband_count;
    uint8_t exponents[QW_JP2_MAX_SUBBANDS];
    uint16_t mantissas[QW_JP2_MAX_SUBBANDS];
} QwJp2QuantizationParameters;

typedef struct QwJp2PacketPrecinctState {
    uint16_t component_index;
    uint8_t resolution_level;
    uint32_t precinct_index;
    uint64_t reference_x;
    uint64_t reference_y;
    QwJp2PacketSubbandHeaderState subbands[3];
    QwJp2PacketTagTree *trees[6];
    QwJp2PacketCodeBlockState *codeblocks[3];
    QwJp2PacketCodeBlockBody *bodies[3];
} QwJp2PacketPrecinctState;

typedef struct QwJp2TilePacketState {
    QwJp2PacketOrderEntry *packet_order;
    size_t packet_count;
    size_t packet_order_capacity;
    QwJp2PacketCodeBlockContribution *contributions;
    size_t contribution_capacity;
    uint32_t *segment_lengths;
    size_t segment_length_capacity;
    size_t next_packet_index;
    size_t *packet_precinct_indices;
    size_t packet_precinct_capacity;
    QwJp2PacketPrecinctState *precinct_states;
    size_t precinct_state_count;
    size_t precinct_state_capacity;
    uint8_t *subband_max_bitplanes;
    QwJp2PacketTileGeometry tile_geometry;
    QwJp2PacketComponentGeometry component_geometry[4];
    uint8_t component_codeblock_styles[4];
    uint8_t coding_style_flags;
    uint8_t initialized;
} QwJp2TilePacketState;

typedef struct QwJp2TileCodingState {
    uint16_t layer_count;
    uint8_t component_resolution_counts[4];
    uint8_t tile_coc_resolution_counts[4];
    uint8_t tile_coc_mask;
    uint8_t component_roi_shifts[4];
    uint8_t tile_rgn_mask;
    uint8_t initialized;
    uint8_t first_tile_part_seen;
    uint8_t tile_cod_seen;
    uint8_t tile_poc_seen;
    QwJp2QuantizationParameters internal_quantization;
    QwJp2QuantizationParameters internal_quantizations[4];
    QwJp2TilePacketState packet_state;
} QwJp2TileCodingState;

QW_JP2_LOCAL void qwjp2_internal_decode_context_clear( QwJp2InternalDecodeContext *context);
QW_JP2_LOCAL int qwjp2_internal_decode_context_init( QwJp2InternalDecodeContext *context, uint32_t width, uint32_t height, uint8_t decomposition_levels, size_t reserved_bytes);
QW_JP2_LOCAL int qwjp2_internal_mosaic_context_init( QwJp2InternalDecodeContext *context, uint32_t width, uint32_t height, uint8_t decomposition_levels);
QW_JP2_LOCAL int qwjp2_internal_quantization_supported( uint8_t wavelet_transform, const QwJp2QuantizationParameters *quantization);
QW_JP2_LOCAL void qwjp2_internal_decode_set_quantization( QwJp2InternalDecodeContext *context, const QwJp2QuantizationParameters *quantization);
QW_JP2_LOCAL int qwjp2_internal_rgb_context_init( QwJp2InternalDecodeContext *context, uint32_t width, uint32_t height, uint8_t decomposition_levels, const uint8_t component_decomposition_levels[4], uint8_t wavelet_transform, uint8_t multiple_component_transform, uint16_t component_count, uint8_t alpha_channel_type, const uint8_t rgb_component_indices[3], uint8_t alpha_component_index, const uint8_t component_x_sampling[4], const uint8_t component_y_sampling[4], const uint8_t precisions[4], const QwJp2QuantizationParameters quantizations[4], const uint8_t roi_shifts[4], size_t externally_reserved_bytes, int rgb_mosaic_mode);
QW_JP2_LOCAL QwJp2InternalDecodeContext *qwjp2_internal_component_context( QwJp2InternalDecodeContext *context, uint16_t component_index);
QW_JP2_LOCAL uint16_t qwjp2_read_u16(const uint8_t *data);
QW_JP2_LOCAL uint32_t qwjp2_read_u32(const uint8_t *data);
QW_JP2_LOCAL int qwjp2_collect_packed_headers( const QwJp2PackedHeaderSegment *segments, size_t segment_count, uint8_t **out_data, size_t *out_size);
QW_JP2_LOCAL int qwjp2_read_box(const uint8_t *data, size_t parent_end, size_t offset, QwJp2Box *out_box);
QW_JP2_LOCAL int qwjp2_brand_is_jpx(uint32_t brand);
QW_JP2_LOCAL int qwjp2_parse_image_header(const uint8_t *data, size_t size, QwJp2ContainerHeader *header);
QW_JP2_LOCAL int qwjp2_apply_rgb_palette_mapping( QwJp2InternalDecodeContext *context, const QwJp2ContainerHeader *container);
QW_JP2_LOCAL int qwjp2_apply_gray_palette_mapping( QwJp2InternalDecodeContext *context, const QwJp2ContainerHeader *container);
QW_JP2_LOCAL int qwjp2_channel_definition_rgb_alpha_type( const QwJp2ContainerHeader *container, uint16_t component_count, uint8_t *out_alpha_channel_type, uint8_t out_rgb_component_indices[3], uint8_t *out_alpha_component_index);
QW_JP2_LOCAL int qwjp2_check_component_bits(const QwJp2ContainerHeader *container, uint16_t component_index, uint8_t codestream_bits);
QW_JP2_LOCAL int qwjp2_parse_quantization_marker( const uint8_t *payload, size_t payload_size, uint16_t component_count, int component_specific, QwJp2QuantizationParameters *out_parameters, uint16_t *out_component_index);
QW_JP2_LOCAL int qwjp2_quantization_fill_component_bitplanes( const QwJp2QuantizationParameters *parameters, uint8_t decomposition_levels, uint8_t roi_shift, uint8_t out_subband_max_bitplanes[QW_JP2_MAX_SUBBANDS]);
QW_JP2_LOCAL int qwjp2_marker_has_no_segment(uint8_t marker);
QW_JP2_LOCAL int qwjp2_parse_coc_payload(const uint8_t *payload, size_t payload_size, uint16_t component_count, uint16_t *out_component_index, QwJp2ComponentCodingParameters *out_parameters);
QW_JP2_LOCAL int qwjp2_parse_rgn_payload(const uint8_t *payload, size_t payload_size, uint16_t component_count, uint16_t *out_component_index, uint8_t *out_roi_shift);
QW_JP2_LOCAL int qwjp2_parse_cod_payload(const uint8_t *payload, size_t payload_size, uint16_t component_count, QwJp2CodParameters *out_parameters);
QW_JP2_LOCAL void qwjp2_apply_component_coding( QwJp2PacketComponentGeometry *geometry, const QwJp2ComponentCodingParameters *coding);
QW_JP2_LOCAL int qwjp2_packet_status_to_image(int status);
QW_JP2_LOCAL void qwjp2_tile_coding_states_clear(QwJp2TileCodingState *states, uint32_t tile_count);
QW_JP2_LOCAL int qwjp2_tile_packet_state_init( QwJp2TileCodingState *tile_state, const QwJp2PacketTileGeometry *tile, const QwJp2PacketComponentGeometry *components, const QwJp2QuantizationParameters *quantizations, const uint8_t *roi_shifts, uint16_t component_count, uint8_t progression_order, uint8_t coding_style_flags, const uint8_t *poc_payload, size_t poc_payload_size, size_t *packet_budget_remaining, size_t *codeblock_budget_remaining, size_t *quantization_budget_remaining);
QW_JP2_LOCAL int qwjp2_tile_packet_state_append_poc( QwJp2TilePacketState *state, uint16_t component_count, uint16_t layer_count, const uint8_t *poc_payload, size_t poc_payload_size, size_t *packet_budget_remaining, size_t *codeblock_budget_remaining);
QW_JP2_LOCAL int qwjp2_traverse_tile_part_packets( QwJp2TilePacketState *state, uint16_t component_count, const uint8_t *header_data, size_t header_size, const uint8_t *body_data, size_t body_size, int packed_headers, size_t *body_budget_remaining, size_t *segment_metadata_budget_remaining);
QW_JP2_LOCAL int qwjp2_validate_tile_precinct_grids( const QwJp2PacketTileGeometry *tile, const QwJp2PacketComponentGeometry *components, uint16_t component_count);
QW_JP2_LOCAL int qwjp2_read_marker(const uint8_t *data, size_t size, size_t limit, size_t *position, size_t *marker_offset, uint8_t *marker);
QW_JP2_LOCAL size_t qwjp2_internal_resolution_extent_at_origin( uint32_t origin, uint32_t extent, unsigned downshift);
QW_JP2_LOCAL uint8_t qwjp2_internal_resolution_first_is_high( uint32_t origin, unsigned downshift);
QW_JP2_LOCAL int qwjp2_tile_packet_state_decode_bodies( const QwJp2TilePacketState *state, QwJp2Tier1Coefficient *coefficients, size_t coefficient_capacity, QwJp2InternalDecodeContext *internal_decode);
QW_JP2_LOCAL uint8_t qwjp2_internal_signed_sample_to_u8(int64_t sample, uint8_t precision);
QW_JP2_LOCAL uint8_t qwjp2_internal_unsigned_sample_to_u8(uint64_t sample, uint8_t precision);
QW_JP2_LOCAL int qwjp2_internal_decode_finish( QwJp2InternalDecodeContext *context);
QW_JP2_LOCAL uint32_t qwjp2_internal_component_coordinate( uint32_t reference_coordinate, uint8_t sampling);
QW_JP2_LOCAL int qwjp2_internal_decode_tile_into_mosaic( QwJp2TileCodingState *tile_state, QwJp2Tier1Coefficient *tier1_coefficients, size_t tier1_coefficient_capacity, QwJp2InternalDecodeContext *mosaic);
QW_JP2_LOCAL int qwjp2_internal_decode_tile_into_rgb_mosaic( QwJp2TileCodingState *tile_state, QwJp2Tier1Coefficient *tier1_coefficients, size_t tier1_coefficient_capacity, QwJp2InternalDecodeContext *mosaic);
QW_JP2_LOCAL int qwjp2_validate_codestream(const uint8_t *data, size_t size, const QwJp2ContainerHeader *container, QwJp2CodestreamHeader *out_header, QwJp2InternalDecodeContext *internal_decode);

#endif /* QUIREWISE_JP2_PARSER_PRIVATE_H */
