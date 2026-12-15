/* JP2 packet handling: precinct/tile packet state, POC ordering,
 * packet traversal and code-block body decoding. */

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "jp2_parser_private.h"

QW_JP2_LOCAL int qwjp2_packet_status_to_image(int status)
{
    if (status == QW_JP2_PACKET_OK) return QW_STATUS_OK;
    if (status == QW_JP2_PACKET_ERR_RESOURCE) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (status == QW_JP2_PACKET_ERR_MEMORY) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (status == QW_JP2_PACKET_ERR_UNSUPPORTED) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    return QW_STATUS_ERR_FORMAT;
}

static void qwjp2_packet_precinct_state_clear(
    QwJp2PacketPrecinctState *state)
{
    if (!state) return;
    for (size_t band = 0u; band < 3u; ++band) {
        if (state->bodies[band]) {
            for (size_t i = 0u;
                 i < state->subbands[band].codeblock_state_capacity; ++i) {
                free(state->bodies[band][i].data);
                free(state->bodies[band][i].segment_lengths);
            }
        }
        free(state->bodies[band]);
        qwjp2_packet_tag_tree_free(state->trees[band * 2u]);
        qwjp2_packet_tag_tree_free(state->trees[band * 2u + 1u]);
        free(state->codeblocks[band]);
    }
    memset(state, 0, sizeof(*state));
}

static void qwjp2_tile_packet_state_clear(QwJp2TilePacketState *state)
{
    if (!state) return;
    for (size_t i = 0u; i < state->precinct_state_count; ++i) {
        qwjp2_packet_precinct_state_clear(&state->precinct_states[i]);
    }
    free(state->precinct_states);
    free(state->packet_precinct_indices);
    free(state->packet_order);
    free(state->contributions);
    free(state->segment_lengths);
    free(state->subband_max_bitplanes);
    memset(state, 0, sizeof(*state));
}

QW_JP2_LOCAL void qwjp2_tile_coding_states_clear(QwJp2TileCodingState *states,
                                            uint32_t tile_count)
{
    if (!states) return;
    for (uint32_t tile = 0u; tile < tile_count; ++tile) {
        qwjp2_tile_packet_state_clear(&states[tile].packet_state);
    }
}

static uint64_t qwjp2_packet_precinct_key(
    const QwJp2PacketOrderEntry *packet)
{
    return ((uint64_t)packet->component_index << 40u) |
           ((uint64_t)packet->resolution_level << 32u) |
           (uint64_t)packet->precinct_index;
}

static size_t qwjp2_packet_precinct_hash(uint64_t key)
{
    key ^= key >> 30u;
    key *= UINT64_C(0xbf58476d1ce4e5b9);
    key ^= key >> 27u;
    key *= UINT64_C(0x94d049bb133111eb);
    key ^= key >> 31u;
    return (size_t)key;
}

static int qwjp2_packet_precinct_state_init(
    QwJp2PacketPrecinctState *state,
    const QwJp2PacketTileGeometry *tile,
    const QwJp2PacketComponentGeometry *component,
    const uint8_t *subband_max_bitplanes,
    const QwJp2PacketOrderEntry *packet,
    size_t codeblock_budget_remaining,
    size_t *out_codeblock_count)
{
    QwJp2PacketPrecinctState parsed = {0};
    size_t band_count;
    size_t codeblock_count = 0u;

    if (!state || !tile || !component || !subband_max_bitplanes || !packet ||
        !out_codeblock_count) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    band_count = packet->resolution_level == 0u ? 1u : 3u;
    parsed.component_index = packet->component_index;
    parsed.resolution_level = packet->resolution_level;
    parsed.precinct_index = packet->precinct_index;
    parsed.reference_x = packet->reference_x;
    parsed.reference_y = packet->reference_y;

    for (size_t band = 0u; band < band_count; ++band) {
        uint8_t orientation = packet->resolution_level == 0u
                                  ? QW_JP2_SUBBAND_LL
                                  : (uint8_t)(QW_JP2_SUBBAND_HL + band);
        size_t subband_index = packet->resolution_level == 0u
            ? 0u
            : 1u + 3u * ((size_t)packet->resolution_level - 1u) + band;
        QwJp2PacketPrecinctCodeBlockGrid grid;
        int packet_rc = qwjp2_packet_precinct_codeblock_grid_compute(
            tile, component, packet, orientation, &grid);
        if (packet_rc != QW_JP2_PACKET_OK) {
            qwjp2_packet_precinct_state_clear(&parsed);
            return qwjp2_packet_status_to_image(packet_rc);
        }
        if (grid.codeblock_count == 0u) continue;
        if ((size_t)grid.codeblock_count >
                codeblock_budget_remaining - codeblock_count ||
            (size_t)grid.codeblock_count >
                SIZE_MAX / sizeof(*parsed.codeblocks[band])) {
            qwjp2_packet_precinct_state_clear(&parsed);
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }

        packet_rc = qwjp2_packet_tag_tree_create(
            grid.codeblocks_wide, grid.codeblocks_high,
            &parsed.trees[band * 2u]);
        if (packet_rc == QW_JP2_PACKET_OK) {
            packet_rc = qwjp2_packet_tag_tree_create(
                grid.codeblocks_wide, grid.codeblocks_high,
                &parsed.trees[band * 2u + 1u]);
        }
        if (packet_rc != QW_JP2_PACKET_OK) {
            qwjp2_packet_precinct_state_clear(&parsed);
            return qwjp2_packet_status_to_image(packet_rc);
        }
        parsed.codeblocks[band] = (QwJp2PacketCodeBlockState *)calloc(
            (size_t)grid.codeblock_count, sizeof(*parsed.codeblocks[band]));
        if (!parsed.codeblocks[band]) {
            qwjp2_packet_precinct_state_clear(&parsed);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        parsed.subbands[band].codeblocks_wide = grid.codeblocks_wide;
        parsed.subbands[band].codeblocks_high = grid.codeblocks_high;
        parsed.subbands[band].codeblock_state_capacity =
            (size_t)grid.codeblock_count;
        parsed.bodies[band] = (QwJp2PacketCodeBlockBody *)calloc(
            (size_t)grid.codeblock_count, sizeof(*parsed.bodies[band]));
        if (!parsed.bodies[band]) {
            qwjp2_packet_precinct_state_clear(&parsed);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        for (uint32_t i = 0u; i < grid.codeblock_count; ++i) {
            packet_rc = qwjp2_packet_codeblock_state_init(
                &parsed.codeblocks[band][i],
                subband_max_bitplanes[subband_index]);
            if (packet_rc != QW_JP2_PACKET_OK) {
                qwjp2_packet_precinct_state_clear(&parsed);
                return qwjp2_packet_status_to_image(packet_rc);
            }
        }
        parsed.subbands[band].inclusion_tree = parsed.trees[band * 2u];
        parsed.subbands[band].zero_bitplane_tree =
            parsed.trees[band * 2u + 1u];
        parsed.subbands[band].codeblocks = parsed.codeblocks[band];
        codeblock_count += (size_t)grid.codeblock_count;
    }

    *state = parsed;
    *out_codeblock_count = codeblock_count;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_tile_packet_state_init(
    QwJp2TileCodingState *tile_state,
    const QwJp2PacketTileGeometry *tile,
    const QwJp2PacketComponentGeometry *components,
    const QwJp2QuantizationParameters *quantizations,
    const uint8_t *roi_shifts,
    uint16_t component_count,
    uint8_t progression_order,
    uint8_t coding_style_flags,
    const uint8_t *poc_payload,
    size_t poc_payload_size,
    size_t *packet_budget_remaining,
    size_t *codeblock_budget_remaining,
    size_t *quantization_budget_remaining)
{
    QwJp2TilePacketState parsed = {0};
    QwJp2PacketProgressionVolume *volumes = NULL;
    QwJp2PacketOrderEntry *packet_order = NULL;
    uint64_t *map_keys = NULL;
    uint32_t *map_values = NULL;
    size_t volume_count = 0u;
    size_t packet_count = 0u;
    size_t filled_packet_count = 0u;
    size_t map_capacity = 0u;
    size_t codeblock_count = 0u;
    int packet_rc;
    int status = QW_STATUS_ERR_FORMAT;

    if (!tile_state || !tile || !components || !quantizations || !roi_shifts ||
        !component_count ||
        component_count > 4u || !packet_budget_remaining ||
        !codeblock_budget_remaining || !quantization_budget_remaining ||
        tile_state->packet_state.initialized) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (poc_payload) {
        packet_rc = qwjp2_packet_progression_parse_poc(
            poc_payload, poc_payload_size, component_count,
            tile_state->layer_count, tile_state->component_resolution_counts,
            NULL, 0u, &volume_count);
        if (packet_rc != QW_JP2_PACKET_OK) {
            return qwjp2_packet_status_to_image(packet_rc);
        }
        if (volume_count > SIZE_MAX / sizeof(*volumes)) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        volumes = (QwJp2PacketProgressionVolume *)malloc(
            volume_count * sizeof(*volumes));
        if (!volumes) return QW_STATUS_ERR_OUT_OF_MEMORY;
        packet_rc = qwjp2_packet_progression_parse_poc(
            poc_payload, poc_payload_size, component_count,
            tile_state->layer_count, tile_state->component_resolution_counts,
            volumes, volume_count, &filled_packet_count);
        if (packet_rc != QW_JP2_PACKET_OK || filled_packet_count != volume_count) {
            status = packet_rc == QW_JP2_PACKET_OK
                         ? QW_STATUS_ERR_FORMAT
                         : qwjp2_packet_status_to_image(packet_rc);
            goto cleanup;
        }
    }

    packet_rc = qwjp2_packet_progression_expand_volumes(
        tile, components, component_count, tile_state->layer_count,
        progression_order, volumes, volume_count, NULL, 0u, &packet_count);
    if (packet_rc != QW_JP2_PACKET_OK) {
        status = qwjp2_packet_status_to_image(packet_rc);
        goto cleanup;
    }
    if (packet_count > *packet_budget_remaining ||
        packet_count > SIZE_MAX / sizeof(*packet_order) ||
        packet_count > SIZE_MAX / sizeof(*parsed.packet_precinct_indices) ||
        packet_count > SIZE_MAX / 2u) {
        status = QW_STATUS_ERR_RESOURCE_LIMIT;
        goto cleanup;
    }
    if (packet_count != 0u) {
        size_t quantization_bytes;
        if ((size_t)component_count >
                SIZE_MAX / (size_t)QW_JP2_MAX_SUBBANDS) {
            status = QW_STATUS_ERR_RESOURCE_LIMIT;
            goto cleanup;
        }
        quantization_bytes = (size_t)component_count *
                             (size_t)QW_JP2_MAX_SUBBANDS;
        if (quantization_bytes > *quantization_budget_remaining) {
            status = QW_STATUS_ERR_RESOURCE_LIMIT;
            goto cleanup;
        }
        parsed.subband_max_bitplanes = (uint8_t *)calloc(
            quantization_bytes, sizeof(*parsed.subband_max_bitplanes));
        if (!parsed.subband_max_bitplanes) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto cleanup;
        }
        for (uint16_t component = 0u; component < component_count;
             ++component) {
            status = qwjp2_quantization_fill_component_bitplanes(
                &quantizations[component],
                components[component].decomposition_levels,
                roi_shifts[component],
                parsed.subband_max_bitplanes +
                    (size_t)component * (size_t)QW_JP2_MAX_SUBBANDS);
            if (status != QW_STATUS_OK) goto cleanup;
        }
    }
    if (packet_count != 0u) {
        packet_order = (QwJp2PacketOrderEntry *)malloc(
            packet_count * sizeof(*packet_order));
        parsed.packet_precinct_indices = (size_t *)malloc(
            packet_count * sizeof(*parsed.packet_precinct_indices));
        if (!packet_order || !parsed.packet_precinct_indices) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto cleanup;
        }
        packet_rc = qwjp2_packet_progression_expand_volumes(
            tile, components, component_count, tile_state->layer_count,
            progression_order, volumes, volume_count, packet_order,
            packet_count, &filled_packet_count);
        if (packet_rc != QW_JP2_PACKET_OK ||
            filled_packet_count != packet_count) {
            status = packet_rc == QW_JP2_PACKET_OK
                         ? QW_STATUS_ERR_FORMAT
                         : qwjp2_packet_status_to_image(packet_rc);
            goto cleanup;
        }
        parsed.precinct_states = (QwJp2PacketPrecinctState *)calloc(
            packet_count, sizeof(*parsed.precinct_states));
        if (!parsed.precinct_states) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto cleanup;
        }
        map_capacity = 1u;
        while (map_capacity < packet_count * 2u) map_capacity *= 2u;
        map_keys = (uint64_t *)calloc(map_capacity, sizeof(*map_keys));
        map_values = (uint32_t *)calloc(map_capacity, sizeof(*map_values));
        if (!map_keys || !map_values) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto cleanup;
        }
        for (size_t packet_index = 0u; packet_index < packet_count;
             ++packet_index) {
            const QwJp2PacketOrderEntry *packet = &packet_order[packet_index];
            uint64_t stored_key;
            size_t slot;
            size_t context_index;

            if (packet->component_index >= component_count) {
                status = QW_STATUS_ERR_FORMAT;
                goto cleanup;
            }
            stored_key = qwjp2_packet_precinct_key(packet) + 1u;
            slot = qwjp2_packet_precinct_hash(stored_key - 1u) &
                   (map_capacity - 1u);
            while (map_keys[slot] != 0u && map_keys[slot] != stored_key) {
                slot = (slot + 1u) & (map_capacity - 1u);
            }
            if (map_keys[slot] == stored_key) {
                context_index = (size_t)map_values[slot] - 1u;
            } else {
                size_t context_codeblocks = 0u;
                if (parsed.precinct_state_count >=
                    (size_t)QW_JP2_MAX_TRACKED_PACKET_KEYS) {
                    status = QW_STATUS_ERR_RESOURCE_LIMIT;
                    goto cleanup;
                }
                context_index = parsed.precinct_state_count;
                status = qwjp2_packet_precinct_state_init(
                    &parsed.precinct_states[context_index], tile,
                    &components[packet->component_index],
                    parsed.subband_max_bitplanes +
                        (size_t)packet->component_index *
                            (size_t)QW_JP2_MAX_SUBBANDS,
                    packet,
                    *codeblock_budget_remaining - codeblock_count,
                    &context_codeblocks);
                if (status != QW_STATUS_OK) goto cleanup;
                if (context_codeblocks >
                    *codeblock_budget_remaining - codeblock_count) {
                    qwjp2_packet_precinct_state_clear(
                        &parsed.precinct_states[context_index]);
                    status = QW_STATUS_ERR_RESOURCE_LIMIT;
                    goto cleanup;
                }
                codeblock_count += context_codeblocks;
                ++parsed.precinct_state_count;
                map_keys[slot] = stored_key;
                map_values[slot] = (uint32_t)(context_index + 1u);
            }
            parsed.packet_precinct_indices[packet_index] = context_index;
        }
    }

    parsed.packet_order = packet_order;
    parsed.packet_count = packet_count;
    parsed.packet_order_capacity = packet_count;
    parsed.packet_precinct_capacity = packet_count;
    parsed.precinct_state_capacity = packet_count;
    parsed.tile_geometry = *tile;
    memcpy(parsed.component_geometry, components,
           (size_t)component_count * sizeof(*components));
    parsed.coding_style_flags = coding_style_flags;
    parsed.initialized = 1u;
    for (uint16_t component = 0u; component < component_count; ++component) {
        parsed.component_codeblock_styles[component] =
            components[component].codeblock_style;
    }
    tile_state->packet_state = parsed;
    *packet_budget_remaining -= packet_count;
    *codeblock_budget_remaining -= codeblock_count;
    if (parsed.subband_max_bitplanes) {
        *quantization_budget_remaining -=
            (size_t)component_count * (size_t)QW_JP2_MAX_SUBBANDS;
    }
    packet_order = NULL;
    memset(&parsed, 0, sizeof(parsed));
    status = QW_STATUS_OK;

cleanup:
    free(volumes);
    free(packet_order);
    free(map_keys);
    free(map_values);
    if (status != QW_STATUS_OK) {
        qwjp2_tile_packet_state_clear(&parsed);
    }
    return status;
}

static uint64_t qwjp2_packet_order_key(
    const QwJp2PacketOrderEntry *packet)
{
    return ((uint64_t)packet->layer_index << 48u) |
           ((uint64_t)packet->component_index << 40u) |
           ((uint64_t)packet->resolution_level << 32u) |
           (uint64_t)packet->precinct_index;
}

static int qwjp2_packet_hash_capacity(size_t item_count,
                                       size_t *out_capacity)
{
    size_t required;
    size_t capacity = 1u;
    if (!out_capacity || item_count > SIZE_MAX / 2u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    required = item_count * 2u;
    while (capacity < required) {
        if (capacity > SIZE_MAX / 2u) return QW_STATUS_ERR_RESOURCE_LIMIT;
        capacity *= 2u;
    }
    *out_capacity = capacity;
    return QW_STATUS_OK;
}

static int qwjp2_packet_array_reserve(void **array,
                                       size_t element_size,
                                       size_t *capacity,
                                       size_t required,
                                       size_t maximum_count)
{
    size_t new_capacity;
    void *grown;
    if (!array || !element_size || !capacity || required > maximum_count) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (required <= *capacity) return QW_STATUS_OK;
    new_capacity = *capacity ? *capacity : 8u;
    if (new_capacity > maximum_count) new_capacity = maximum_count;
    while (new_capacity < required) {
        if (new_capacity > maximum_count / 2u) {
            new_capacity = maximum_count;
            break;
        }
        new_capacity *= 2u;
    }
    if (new_capacity < required || new_capacity > SIZE_MAX / element_size) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    grown = realloc(*array, new_capacity * element_size);
    if (!grown) return QW_STATUS_ERR_OUT_OF_MEMORY;
    *array = grown;
    *capacity = new_capacity;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_tile_packet_state_append_poc(
    QwJp2TilePacketState *state,
    uint16_t component_count,
    uint16_t layer_count,
    const uint8_t *poc_payload,
    size_t poc_payload_size,
    size_t *packet_budget_remaining,
    size_t *codeblock_budget_remaining)
{
    QwJp2PacketProgressionVolume *volumes = NULL;
    QwJp2PacketOrderEntry *new_packets = NULL;
    uint64_t *packet_keys = NULL;
    uint64_t *context_keys = NULL;
    uint32_t *context_values = NULL;
    uint8_t resolution_counts[4] = {0u};
    size_t volume_count = 0u;
    size_t filled_volume_count = 0u;
    size_t candidate_count = 0u;
    size_t filled_packet_count = 0u;
    size_t packet_map_capacity = 0u;
    size_t context_map_capacity = 0u;
    size_t maximum_packet_count =
        (size_t)QW_JP2_MAX_TRACKED_PACKET_KEYS;
    int packet_rc;
    int status = QW_STATUS_ERR_FORMAT;

    if (!state || !state->initialized || component_count == 0u ||
        component_count > 4u || !layer_count || !poc_payload ||
        poc_payload_size == 0u || !packet_budget_remaining ||
        !codeblock_budget_remaining) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (uint16_t component = 0u; component < component_count; ++component) {
        if (state->component_geometry[component].decomposition_levels > 32u) {
            return QW_STATUS_ERR_FORMAT;
        }
        resolution_counts[component] = (uint8_t)(
            state->component_geometry[component].decomposition_levels + 1u);
    }
    packet_rc = qwjp2_packet_progression_parse_poc(
        poc_payload, poc_payload_size, component_count, layer_count,
        resolution_counts, NULL, 0u, &volume_count);
    if (packet_rc != QW_JP2_PACKET_OK) {
        return qwjp2_packet_status_to_image(packet_rc);
    }
    if (volume_count > SIZE_MAX / sizeof(*volumes)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    volumes = (QwJp2PacketProgressionVolume *)malloc(
        volume_count * sizeof(*volumes));
    if (!volumes) return QW_STATUS_ERR_OUT_OF_MEMORY;
    packet_rc = qwjp2_packet_progression_parse_poc(
        poc_payload, poc_payload_size, component_count, layer_count,
        resolution_counts, volumes, volume_count, &filled_volume_count);
    if (packet_rc != QW_JP2_PACKET_OK || filled_volume_count != volume_count) {
        status = packet_rc == QW_JP2_PACKET_OK
                     ? QW_STATUS_ERR_FORMAT
                     : qwjp2_packet_status_to_image(packet_rc);
        goto cleanup;
    }
    packet_rc = qwjp2_packet_progression_expand_volumes(
        &state->tile_geometry, state->component_geometry, component_count,
        layer_count, 0u, volumes, volume_count, NULL, 0u, &candidate_count);
    if (packet_rc != QW_JP2_PACKET_OK) {
        status = qwjp2_packet_status_to_image(packet_rc);
        goto cleanup;
    }
    if (candidate_count > maximum_packet_count ||
        state->packet_count > maximum_packet_count - candidate_count ||
        candidate_count > SIZE_MAX / sizeof(*new_packets)) {
        status = QW_STATUS_ERR_RESOURCE_LIMIT;
        goto cleanup;
    }
    if (candidate_count != 0u) {
        new_packets = (QwJp2PacketOrderEntry *)malloc(
            candidate_count * sizeof(*new_packets));
        if (!new_packets) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto cleanup;
        }
        packet_rc = qwjp2_packet_progression_expand_volumes(
            &state->tile_geometry, state->component_geometry, component_count,
            layer_count, 0u, volumes, volume_count, new_packets,
            candidate_count, &filled_packet_count);
        if (packet_rc != QW_JP2_PACKET_OK ||
            filled_packet_count != candidate_count) {
            status = packet_rc == QW_JP2_PACKET_OK
                         ? QW_STATUS_ERR_FORMAT
                         : qwjp2_packet_status_to_image(packet_rc);
            goto cleanup;
        }
    }

    status = qwjp2_packet_hash_capacity(
        state->packet_count + candidate_count, &packet_map_capacity);
    if (status != QW_STATUS_OK) goto cleanup;
    status = qwjp2_packet_hash_capacity(
        state->precinct_state_count + candidate_count,
        &context_map_capacity);
    if (status != QW_STATUS_OK) goto cleanup;
    packet_keys = (uint64_t *)calloc(packet_map_capacity, sizeof(*packet_keys));
    context_keys = (uint64_t *)calloc(context_map_capacity,
                                      sizeof(*context_keys));
    context_values = (uint32_t *)calloc(context_map_capacity,
                                        sizeof(*context_values));
    if (!packet_keys || !context_keys || !context_values) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    for (size_t i = 0u; i < state->packet_count; ++i) {
        uint64_t stored_key = qwjp2_packet_order_key(&state->packet_order[i]) + 1u;
        size_t slot = qwjp2_packet_precinct_hash(stored_key - 1u) &
                      (packet_map_capacity - 1u);
        while (packet_keys[slot] != 0u && packet_keys[slot] != stored_key) {
            slot = (slot + 1u) & (packet_map_capacity - 1u);
        }
        packet_keys[slot] = stored_key;
    }
    for (size_t i = 0u; i < state->precinct_state_count; ++i) {
        const QwJp2PacketPrecinctState *precinct = &state->precinct_states[i];
        uint64_t stored_key = (((uint64_t)precinct->component_index << 40u) |
                               ((uint64_t)precinct->resolution_level << 32u) |
                               (uint64_t)precinct->precinct_index) + 1u;
        size_t slot = qwjp2_packet_precinct_hash(stored_key - 1u) &
                      (context_map_capacity - 1u);
        while (context_keys[slot] != 0u && context_keys[slot] != stored_key) {
            slot = (slot + 1u) & (context_map_capacity - 1u);
        }
        context_keys[slot] = stored_key;
        context_values[slot] = (uint32_t)(i + 1u);
    }

    status = qwjp2_packet_array_reserve(
        (void **)&state->packet_order, sizeof(*state->packet_order),
        &state->packet_order_capacity,
        state->packet_count + candidate_count, maximum_packet_count);
    if (status != QW_STATUS_OK) goto cleanup;
    status = qwjp2_packet_array_reserve(
        (void **)&state->packet_precinct_indices,
        sizeof(*state->packet_precinct_indices),
        &state->packet_precinct_capacity,
        state->packet_count + candidate_count, maximum_packet_count);
    if (status != QW_STATUS_OK) goto cleanup;
    status = qwjp2_packet_array_reserve(
        (void **)&state->precinct_states, sizeof(*state->precinct_states),
        &state->precinct_state_capacity,
        state->precinct_state_count + candidate_count, maximum_packet_count);
    if (status != QW_STATUS_OK) goto cleanup;

    for (size_t i = 0u; i < candidate_count; ++i) {
        const QwJp2PacketOrderEntry *packet = &new_packets[i];
        uint64_t packet_stored_key = qwjp2_packet_order_key(packet) + 1u;
        size_t packet_slot = qwjp2_packet_precinct_hash(
            packet_stored_key - 1u) & (packet_map_capacity - 1u);
        size_t context_index;
        while (packet_keys[packet_slot] != 0u &&
               packet_keys[packet_slot] != packet_stored_key) {
            packet_slot = (packet_slot + 1u) & (packet_map_capacity - 1u);
        }
        if (packet_keys[packet_slot] == packet_stored_key) continue;
        if (packet->component_index >= component_count ||
            *packet_budget_remaining == 0u) {
            status = packet->component_index >= component_count
                         ? QW_STATUS_ERR_FORMAT
                         : QW_STATUS_ERR_RESOURCE_LIMIT;
            goto cleanup;
        }
        packet_keys[packet_slot] = packet_stored_key;

        {
            uint64_t context_stored_key =
                qwjp2_packet_precinct_key(packet) + 1u;
            size_t context_slot = qwjp2_packet_precinct_hash(
                context_stored_key - 1u) & (context_map_capacity - 1u);
            while (context_keys[context_slot] != 0u &&
                   context_keys[context_slot] != context_stored_key) {
                context_slot = (context_slot + 1u) &
                               (context_map_capacity - 1u);
            }
            if (context_keys[context_slot] != context_stored_key) {
                size_t context_codeblocks = 0u;
                if (state->precinct_state_count >= maximum_packet_count) {
                    status = QW_STATUS_ERR_RESOURCE_LIMIT;
                    goto cleanup;
                }
                if (!state->subband_max_bitplanes) {
                    status = QW_STATUS_ERR_FORMAT;
                    goto cleanup;
                }
                context_index = state->precinct_state_count;
                status = qwjp2_packet_precinct_state_init(
                    &state->precinct_states[context_index],
                    &state->tile_geometry,
                    &state->component_geometry[packet->component_index],
                    state->subband_max_bitplanes +
                        (size_t)packet->component_index *
                            (size_t)QW_JP2_MAX_SUBBANDS,
                    packet, *codeblock_budget_remaining,
                    &context_codeblocks);
                if (status != QW_STATUS_OK) goto cleanup;
                ++state->precinct_state_count;
                *codeblock_budget_remaining -= context_codeblocks;
                context_keys[context_slot] = context_stored_key;
                context_values[context_slot] = (uint32_t)(context_index + 1u);
            } else {
                context_index = (size_t)context_values[context_slot] - 1u;
            }
        }
        state->packet_order[state->packet_count] = *packet;
        state->packet_precinct_indices[state->packet_count] = context_index;
        ++state->packet_count;
        --*packet_budget_remaining;
    }
    status = QW_STATUS_OK;

cleanup:
    free(context_values);
    free(context_keys);
    free(packet_keys);
    free(new_packets);
    free(volumes);
    return status;
}

static int qwjp2_packet_codeblock_body_reserve(
    QwJp2PacketCodeBlockBody *body,
    size_t additional_size,
    size_t *budget_remaining)
{
    size_t required_size;
    size_t new_capacity;
    size_t growth;
    uint8_t *replacement;

    if (!body || !budget_remaining || body->size > body->capacity ||
        body->capacity > (size_t)QW_JP2_PACKET_CODEBLOCK_MAX_BYTES) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (additional_size >
        (size_t)QW_JP2_PACKET_CODEBLOCK_MAX_BYTES - body->size) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    required_size = body->size + additional_size;
    if (required_size <= body->capacity) return QW_STATUS_OK;

    new_capacity = body->capacity ? body->capacity : 64u;
    while (new_capacity < required_size) {
        if (new_capacity >
            (size_t)QW_JP2_PACKET_CODEBLOCK_MAX_BYTES / 2u) {
            new_capacity = (size_t)QW_JP2_PACKET_CODEBLOCK_MAX_BYTES;
            break;
        }
        new_capacity *= 2u;
    }
    if (new_capacity > (size_t)QW_JP2_PACKET_CODEBLOCK_MAX_BYTES) {
        new_capacity = (size_t)QW_JP2_PACKET_CODEBLOCK_MAX_BYTES;
    }
    growth = new_capacity - body->capacity;
    if (growth > *budget_remaining) {
        new_capacity = required_size;
        growth = new_capacity - body->capacity;
    }
    if (growth > *budget_remaining) return QW_STATUS_ERR_RESOURCE_LIMIT;

    replacement = (uint8_t *)realloc(body->data, new_capacity);
    if (!replacement) return QW_STATUS_ERR_OUT_OF_MEMORY;
    body->data = replacement;
    body->capacity = new_capacity;
    *budget_remaining -= growth;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_traverse_tile_part_packets(
    QwJp2TilePacketState *state,
    uint16_t component_count,
    const uint8_t *header_data,
    size_t header_size,
    const uint8_t *body_data,
    size_t body_size,
    int packed_headers,
    size_t *body_budget_remaining,
    size_t *segment_metadata_budget_remaining)
{
    QwJp2PacketBitReader reader;
    size_t body_offset = 0u;
    uint8_t has_sop;
    uint8_t has_eph;
    int packet_rc;

    if (!state || !state->initialized || !body_budget_remaining ||
        !segment_metadata_budget_remaining ||
        component_count == 0u ||
        (!header_data && header_size != 0u) ||
        (!body_data && body_size != 0u) ||
        (!packed_headers && header_size != body_size)) {
        return QW_STATUS_ERR_FORMAT;
    }
    has_sop = (uint8_t)((state->coding_style_flags & 0x02u) != 0u);
    has_eph = (uint8_t)((state->coding_style_flags & 0x04u) != 0u);
    packet_rc = qwjp2_packet_bit_reader_init(&reader, header_data, header_size);
    if (packet_rc != QW_JP2_PACKET_OK) {
        return qwjp2_packet_status_to_image(packet_rc);
    }

    while (state->next_packet_index < state->packet_count &&
           reader.byte_offset < reader.size) {
        const QwJp2PacketOrderEntry *packet =
            &state->packet_order[state->next_packet_index];
        size_t context_index =
            state->packet_precinct_indices[state->next_packet_index];
        QwJp2PacketPrecinctState *precinct_state;
        size_t contribution_count = 0u;
        size_t segment_length_count = 0u;
        size_t header_bytes = 0u;
        size_t packet_body_bytes = 0u;
        uint8_t is_empty = 0u;
        size_t subband_count;
        size_t sop_offset;
        size_t maximum_contributions = 0u;
        size_t packet_body_offset;
        const uint8_t *packet_body_data = NULL;
        QwJp2PacketBodyCursor body_cursor;

        if (packet->component_index >= component_count ||
            context_index >= state->precinct_state_count) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (has_sop) {
            sop_offset = packed_headers ? body_offset : reader.byte_offset;
            if (sop_offset > body_size || body_size - sop_offset < 6u ||
                body_data[sop_offset] != 0xffu ||
                body_data[sop_offset + 1u] != QW_J2K_MARKER_SOP ||
                body_data[sop_offset + 2u] != 0u ||
                body_data[sop_offset + 3u] != 4u ||
                body_data[sop_offset + 4u] !=
                    (uint8_t)(state->next_packet_index >> 8u) ||
                body_data[sop_offset + 5u] !=
                    (uint8_t)state->next_packet_index) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (packed_headers) {
                body_offset += 6u;
            } else {
                reader.byte_offset += 6u;
            }
        }
        precinct_state = &state->precinct_states[context_index];
        subband_count = packet->resolution_level == 0u ? 1u : 3u;
        for (size_t band = 0u; band < subband_count; ++band) {
            size_t band_count =
                precinct_state->subbands[band].codeblock_state_capacity;
            if (band_count >
                (size_t)QW_JP2_MAX_TRACKED_PACKET_CODEBLOCKS -
                    maximum_contributions) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            maximum_contributions += band_count;
        }
        if (maximum_contributions > state->contribution_capacity) {
            size_t allocation_size;
            QwJp2PacketCodeBlockContribution *replacement;
            if (maximum_contributions >
                    SIZE_MAX / sizeof(*state->contributions)) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            allocation_size = maximum_contributions *
                              sizeof(*state->contributions);
            replacement = (QwJp2PacketCodeBlockContribution *)realloc(
                state->contributions, allocation_size);
            if (!replacement) return QW_STATUS_ERR_OUT_OF_MEMORY;
            state->contributions = replacement;
            state->contribution_capacity = maximum_contributions;
        }
        {
            uint8_t component_codeblock_style =
                state->component_codeblock_styles[packet->component_index];
            if ((component_codeblock_style & 0x04u) != 0u) {
                size_t segment_capacity =
                    maximum_contributions >
                            (size_t)QW_JP2_MAX_PACKET_SEGMENT_LENGTHS /
                                QW_JP2_PACKET_MAX_PASSES
                        ? (size_t)QW_JP2_MAX_PACKET_SEGMENT_LENGTHS
                        : maximum_contributions *
                              QW_JP2_PACKET_MAX_PASSES;
                uint32_t *replacement;
                if (segment_capacity == 0u) segment_capacity = 1u;
                if (segment_capacity > state->segment_length_capacity) {
                    size_t growth_bytes =
                        (segment_capacity - state->segment_length_capacity) *
                        sizeof(*state->segment_lengths);
                    if (segment_capacity > SIZE_MAX /
                                               sizeof(*state->segment_lengths) ||
                        growth_bytes > *segment_metadata_budget_remaining) {
                        return QW_STATUS_ERR_RESOURCE_LIMIT;
                    }
                    replacement = (uint32_t *)realloc(
                        state->segment_lengths,
                        segment_capacity * sizeof(*state->segment_lengths));
                    if (!replacement) return QW_STATUS_ERR_OUT_OF_MEMORY;
                    state->segment_lengths = replacement;
                    state->segment_length_capacity = segment_capacity;
                    *segment_metadata_budget_remaining -= growth_bytes;
                }
                packet_rc = qwjp2_packet_read_header_with_segments(
                    &reader, precinct_state->subbands, subband_count,
                    packet->layer_index, component_codeblock_style,
                    state->contributions, state->contribution_capacity,
                    &contribution_count, &is_empty, &header_bytes,
                    &packet_body_bytes, state->segment_lengths,
                    state->segment_length_capacity, &segment_length_count);
            } else {
                packet_rc = qwjp2_packet_read_header(
                    &reader, precinct_state->subbands, subband_count,
                    packet->layer_index, component_codeblock_style,
                    state->contributions, state->contribution_capacity,
                    &contribution_count, &is_empty, &header_bytes,
                    &packet_body_bytes);
            }
        }
        if (packet_rc != QW_JP2_PACKET_OK) {
            return qwjp2_packet_status_to_image(packet_rc);
        }
        if (contribution_count != (is_empty ? 0u : maximum_contributions)) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (has_eph) {
            if (reader.byte_offset > reader.size ||
                reader.size - reader.byte_offset < 2u ||
                reader.data[reader.byte_offset] != 0xffu ||
                reader.data[reader.byte_offset + 1u] != QW_J2K_MARKER_EPH) {
                return QW_STATUS_ERR_FORMAT;
            }
            reader.byte_offset += 2u;
        }
        if (header_bytes == 0u) {
            return QW_STATUS_ERR_FORMAT;
        }
        packet_body_offset = packed_headers ? body_offset : reader.byte_offset;
        if (packet_body_offset > body_size ||
            packet_body_bytes > body_size - packet_body_offset ||
            (!packed_headers &&
             (reader.byte_offset > reader.size ||
              packet_body_bytes > reader.size - reader.byte_offset))) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (body_data) packet_body_data = body_data + packet_body_offset;
        packet_rc = qwjp2_packet_body_cursor_init(
            &body_cursor, packet_body_data, packet_body_bytes);
        if (packet_rc != QW_JP2_PACKET_OK) {
            return qwjp2_packet_status_to_image(packet_rc);
        }
        if (!is_empty) {
            size_t contribution_index = 0u;
            for (size_t band = 0u; band < subband_count; ++band) {
                size_t band_count =
                    precinct_state->subbands[band].codeblock_state_capacity;
                for (size_t i = 0u; i < band_count; ++i) {
                    QwJp2PacketCodeBlockContribution *contribution;
                    QwJp2PacketCodeBlockBody *body;
                    if (contribution_index >= contribution_count) {
                        return QW_STATUS_ERR_FORMAT;
                    }
                    contribution = &state->contributions[contribution_index++];
                    body = &precinct_state->bodies[band][i];
                    if (contribution->included &&
                        contribution->codeword_segment_length != 0u) {
                        int reserve_status =
                            qwjp2_packet_codeblock_body_reserve(
                                body,
                                (size_t)contribution->codeword_segment_length,
                                body_budget_remaining);
                        if (reserve_status != QW_STATUS_OK) {
                            return reserve_status;
                        }
                    }
                    if ((state->component_codeblock_styles[
                             packet->component_index] & 0x04u) != 0u) {
                        const uint32_t *codeblock_segment_lengths = NULL;
                        size_t codeblock_segment_count = 0u;
                        if (contribution->segment_count != 0u) {
                            if (contribution->segment_offset >
                                    segment_length_count ||
                                contribution->segment_count >
                                    segment_length_count -
                                        contribution->segment_offset) {
                                return QW_STATUS_ERR_FORMAT;
                            }
                            codeblock_segment_lengths =
                                state->segment_lengths +
                                contribution->segment_offset;
                            codeblock_segment_count =
                                contribution->segment_count;
                        }
                        packet_rc =
                            qwjp2_packet_body_append_codeblock_with_segments(
                                &body_cursor, contribution,
                                &precinct_state->codeblocks[band][i], body,
                                state->component_codeblock_styles[
                                    packet->component_index],
                                codeblock_segment_lengths,
                                codeblock_segment_count,
                                segment_metadata_budget_remaining);
                    } else {
                        packet_rc = qwjp2_packet_body_append_codeblock(
                            &body_cursor, contribution,
                            &precinct_state->codeblocks[band][i], body);
                    }
                    if (packet_rc != QW_JP2_PACKET_OK) {
                        return qwjp2_packet_status_to_image(packet_rc);
                    }
                }
            }
            if (contribution_index != contribution_count) {
                return QW_STATUS_ERR_FORMAT;
            }
        }
        packet_rc = qwjp2_packet_body_cursor_finish(&body_cursor);
        if (packet_rc != QW_JP2_PACKET_OK) {
            return qwjp2_packet_status_to_image(packet_rc);
        }
        if (packed_headers) {
            body_offset += packet_body_bytes;
        } else {
            reader.byte_offset += packet_body_bytes;
        }
        reader.current_byte = 0u;
        reader.bits_remaining = 0u;
        reader.previous_was_ff = 0u;
        ++state->next_packet_index;
    }

    if (reader.byte_offset != reader.size ||
        (packed_headers && body_offset != body_size)) {
        return QW_STATUS_ERR_FORMAT;
    }
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_validate_tile_precinct_grids(
    const QwJp2PacketTileGeometry *tile,
    const QwJp2PacketComponentGeometry *components,
    uint16_t component_count)
{
    size_t total_precincts = 0u;

    if (!tile || !components || component_count == 0u || component_count > 4u) {
        return QW_STATUS_ERR_FORMAT;
    }
    for (uint16_t component = 0u; component < component_count; ++component) {
        const QwJp2PacketComponentGeometry *component_geometry =
            &components[component];
        for (uint8_t resolution = 0u;
             resolution <= component_geometry->decomposition_levels;
             ++resolution) {
            QwJp2PacketPrecinctGrid grid;
            int rc = qwjp2_packet_precinct_grid_compute(
                tile, component_geometry, resolution, &grid);
            if (rc == QW_JP2_PACKET_ERR_RESOURCE) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            if (rc != QW_JP2_PACKET_OK) return QW_STATUS_ERR_FORMAT;
            if ((size_t)grid.precinct_count >
                (size_t)QW_JP2_PACKET_PROGRESSION_MAX_PACKETS -
                    total_precincts) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            total_precincts += grid.precinct_count;
        }
    }
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_read_marker(const uint8_t *data,
                              size_t size,
                              size_t limit,
                              size_t *position,
                              size_t *marker_offset,
                              uint8_t *marker)
{
    size_t cursor;

    if (!data || !position || !marker_offset || !marker || limit > size ||
        *position >= limit || data[*position] != 0xffu) {
        return QW_STATUS_ERR_FORMAT;
    }
    cursor = *position;
    *marker_offset = cursor;
    while (cursor < limit && data[cursor] == 0xffu) ++cursor;
    if (cursor >= limit || data[cursor] == 0x00u) {
        return QW_STATUS_ERR_FORMAT;
    }
    *marker = data[cursor++];
    *position = cursor;
    return QW_STATUS_OK;
}

static int qwjp2_tier1_orientation_from_subband(
    uint8_t subband_orientation,
    QwJp2Tier1Orientation *out_orientation)
{
    if (!out_orientation) return QW_STATUS_ERR_INVALID_ARGUMENT;
    switch (subband_orientation) {
    case QW_JP2_SUBBAND_LL:
    case QW_JP2_SUBBAND_LH:
        *out_orientation = QW_JP2_T1_ORIENTATION_LL_LH;
        return QW_STATUS_OK;
    case QW_JP2_SUBBAND_HL:
        *out_orientation = QW_JP2_T1_ORIENTATION_HL;
        return QW_STATUS_OK;
    case QW_JP2_SUBBAND_HH:
        *out_orientation = QW_JP2_T1_ORIENTATION_HH;
        return QW_STATUS_OK;
    default:
        return QW_STATUS_ERR_FORMAT;
    }
}

QW_JP2_LOCAL size_t qwjp2_internal_resolution_extent_at_origin(
    uint32_t origin,
    uint32_t extent,
    unsigned downshift)
{
    uint64_t scale;
    uint64_t start;
    uint64_t end;

    if (downshift >= 63u) return 0u;
    scale = UINT64_C(1) << downshift;
    start = origin;
    end = start + extent;
    start = start / scale + (start % scale != 0u ? 1u : 0u);
    end = end / scale + (end % scale != 0u ? 1u : 0u);
    return (size_t)(end - start);
}

QW_JP2_LOCAL uint8_t qwjp2_internal_resolution_first_is_high(
    uint32_t origin,
    unsigned downshift)
{
    uint64_t scale;
    uint64_t first;

    if (downshift >= 63u) return 0u;
    scale = UINT64_C(1) << downshift;
    first = origin / scale + (origin % scale != 0u ? 1u : 0u);
    return (uint8_t)(first & 1u);
}

static uint64_t qwjp2_internal_subband_coordinate_origin(
    uint32_t component_origin,
    uint8_t source_decomposition_levels,
    uint8_t resolution_level,
    int high_pass)
{
    uint64_t scale;
    uint64_t phase = 0u;
    uint64_t coordinate = component_origin;

    if (resolution_level == 0u) {
        scale = UINT64_C(1) << source_decomposition_levels;
    } else {
        unsigned decomposition_level =
            (unsigned)source_decomposition_levels - resolution_level + 1u;
        scale = UINT64_C(1) << decomposition_level;
        if (high_pass) phase = scale >> 1u;
    }
    if (coordinate <= phase) return 0u;
    coordinate -= phase;
    return coordinate / scale + (coordinate % scale != 0u ? 1u : 0u);
}

static int qwjp2_internal_codeblock_reconstruction_shift(
    const QwJp2PacketCodeBlockBody *body,
    uint8_t *out_shift)
{
    unsigned available_bitplanes;
    unsigned decoded_bitplanes;
    unsigned shift;

    if (!body || !out_shift) return QW_STATUS_ERR_INVALID_ARGUMENT;
    *out_shift = 0u;
    if (!body->initialized) return QW_STATUS_OK;
    if (body->max_bitplanes <= body->zero_bitplanes ||
        body->coding_passes == 0u) {
        return QW_STATUS_ERR_FORMAT;
    }
    available_bitplanes =
        (unsigned)body->max_bitplanes - (unsigned)body->zero_bitplanes;
    decoded_bitplanes = ((unsigned)body->coding_passes + 2u) / 3u;
    if (decoded_bitplanes == 0u || decoded_bitplanes > available_bitplanes) {
        return QW_STATUS_ERR_FORMAT;
    }
    shift = available_bitplanes - decoded_bitplanes;
    if (shift > 63u) return QW_STATUS_ERR_FORMAT;
    *out_shift = (uint8_t)shift;
    return QW_STATUS_OK;
}

static int qwjp2_internal_scatter_codeblock(
    QwJp2InternalDecodeContext *context,
    uint8_t resolution_level,
    uint8_t subband_orientation,
    uint64_t x0,
    uint64_t y0,
    size_t width,
    size_t height,
    const QwJp2Tier1Coefficient *coefficients,
    uint8_t reconstruction_shift,
    int use_per_coefficient_reconstruction)
{
    size_t current_width;
    size_t current_height;
    size_t low_width;
    size_t low_height;
    size_t band_width;
    size_t band_height;
    size_t x_offset;
    size_t y_offset;
    uint64_t subband_origin_x;
    uint64_t subband_origin_y;
    int high_x;
    int high_y;

    if (!context || !context->initialized || !coefficients ||
        resolution_level > context->decomposition_levels || width == 0u ||
        height == 0u || subband_orientation > QW_JP2_SUBBAND_HH) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (context->roi_shift >= 64u) return QW_STATUS_ERR_UNSUPPORTED;
    high_x = (subband_orientation & 1u) != 0u;
    high_y = (subband_orientation & 2u) != 0u;
    if (resolution_level == 0u && (high_x || high_y)) {
        return QW_STATUS_ERR_FORMAT;
    }
    current_width = qwjp2_internal_resolution_extent_at_origin(
        context->component_x_origin, context->width,
        context->decomposition_levels - resolution_level);
    current_height = qwjp2_internal_resolution_extent_at_origin(
        context->component_y_origin, context->height,
        context->decomposition_levels - resolution_level);
    if (resolution_level == 0u) {
        low_width = current_width;
        low_height = current_height;
    } else {
        low_width = qwjp2_internal_resolution_extent_at_origin(
            context->component_x_origin, context->width,
            context->decomposition_levels - resolution_level + 1u);
        low_height = qwjp2_internal_resolution_extent_at_origin(
            context->component_y_origin, context->height,
            context->decomposition_levels - resolution_level + 1u);
    }
    band_width = high_x ? current_width - low_width : low_width;
    band_height = high_y ? current_height - low_height : low_height;
    x_offset = high_x ? low_width : 0u;
    y_offset = high_y ? low_height : 0u;
    subband_origin_x = qwjp2_internal_subband_coordinate_origin(
        context->component_x_origin, context->source_decomposition_levels,
        resolution_level, high_x);
    subband_origin_y = qwjp2_internal_subband_coordinate_origin(
        context->component_y_origin, context->source_decomposition_levels,
        resolution_level, high_y);
    if (x0 < subband_origin_x || y0 < subband_origin_y) {
        return QW_STATUS_ERR_FORMAT;
    }
    x0 -= subband_origin_x;
    y0 -= subband_origin_y;
    if (x0 > band_width || width > band_width - (size_t)x0 ||
        y0 > band_height || height > band_height - (size_t)y0) {
        return QW_STATUS_ERR_FORMAT;
    }

    for (size_t y = 0u; y < height; ++y) {
        size_t packed_y = y_offset + (size_t)y0 + y;
        for (size_t x = 0u; x < width; ++x) {
            size_t packed_x = x_offset + (size_t)x0 + x;
            size_t index = packed_y * (size_t)context->width + packed_x;
            size_t coverage_byte = index >> 3u;
            uint8_t coverage_mask = (uint8_t)(1u << (index & 7u));
            const QwJp2Tier1Coefficient *coefficient =
                &coefficients[y * width + x];
            uint64_t magnitude = coefficient->magnitude;
            uint8_t coefficient_reconstruction_shift =
                use_per_coefficient_reconstruction
                    ? coefficient->reconstruction_shift
                    : reconstruction_shift;
            int64_t value;

            if (packed_x >= current_width || packed_y >= current_height ||
                index >= context->pixel_count ||
                (context->coverage[coverage_byte] & coverage_mask) != 0u) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (context->roi_shift != 0u) {
                uint64_t threshold = UINT64_C(1) << context->roi_shift;
                if (magnitude >= threshold) {
                    magnitude >>= context->roi_shift;
                    if (coefficient_reconstruction_shift !=
                            QW_JP2_T1_NO_RECONSTRUCTION_MIDPOINT &&
                        coefficient_reconstruction_shift > context->roi_shift) {
                        coefficient_reconstruction_shift =
                            (uint8_t)(coefficient_reconstruction_shift -
                                      context->roi_shift);
                    } else if (coefficient_reconstruction_shift !=
                               QW_JP2_T1_NO_RECONSTRUCTION_MIDPOINT) {
                        coefficient_reconstruction_shift = 0u;
                    }
                }
            }
            if (magnitude > (uint64_t)(INT64_MAX / INT64_C(128))) {
                return QW_STATUS_ERR_FORMAT;
            }
            value = (int64_t)magnitude;
            if (coefficient->negative && value != 0) value = -value;
            if (context->wavelet_transform == 0u) {
                uint64_t encoded;
                if (coefficient_reconstruction_shift > 63u) {
                    return QW_STATUS_ERR_FORMAT;
                }
                encoded = magnitude |
                    ((uint64_t)coefficient_reconstruction_shift << 56u);
                if (coefficient->negative && magnitude != 0u) {
                    encoded |= UINT64_C(1) << 63u;
                }
                memcpy((uint8_t *)context->coefficient_plane +
                           index * sizeof(encoded),
                       &encoded, sizeof(encoded));
            } else {
                ((int64_t *)context->coefficient_plane)[index] = value;
            }
            context->coverage[coverage_byte] |= coverage_mask;
            ++context->covered_count;
        }
    }
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_tile_packet_state_decode_bodies(
    const QwJp2TilePacketState *state,
    QwJp2Tier1Coefficient *coefficients,
    size_t coefficient_capacity,
    QwJp2InternalDecodeContext *internal_decode)
{
    if (!state || !state->initialized || !coefficients ||
        coefficient_capacity < (size_t)QW_JP2_MAX_CODEBLOCK_COEFFICIENTS) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }

    for (size_t precinct_index = 0u;
         precinct_index < state->precinct_state_count; ++precinct_index) {
        const QwJp2PacketPrecinctState *precinct =
            &state->precinct_states[precinct_index];
        QwJp2InternalDecodeContext *component_decode = internal_decode
            ? qwjp2_internal_component_context(
                  internal_decode, precinct->component_index)
            : NULL;
        QwJp2PacketOrderEntry packet = {0};
        size_t band_count;

        if (precinct->component_index >= 4u ||
            precinct->resolution_level >= QW_JP2_PACKET_MAX_RESOLUTION_LEVELS) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (internal_decode && !component_decode) {
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        if (component_decode && precinct->resolution_level >
                                    component_decode->decomposition_levels) {
            continue;
        }
        packet.component_index = precinct->component_index;
        packet.resolution_level = precinct->resolution_level;
        packet.precinct_index = precinct->precinct_index;
        packet.reference_x = precinct->reference_x;
        packet.reference_y = precinct->reference_y;
        band_count = precinct->resolution_level == 0u ? 1u : 3u;

        for (size_t band = 0u; band < band_count; ++band) {
            uint8_t subband_orientation = precinct->resolution_level == 0u
                ? QW_JP2_SUBBAND_LL
                : (uint8_t)(QW_JP2_SUBBAND_HL + band);
            QwJp2Tier1Orientation tier1_orientation;
            QwJp2PacketPrecinctCodeBlockGrid grid;
            int packet_rc;

            packet_rc = qwjp2_tier1_orientation_from_subband(
                subband_orientation, &tier1_orientation);
            if (packet_rc != QW_STATUS_OK) return packet_rc;
            packet_rc = qwjp2_packet_precinct_codeblock_grid_compute(
                &state->tile_geometry,
                &state->component_geometry[precinct->component_index],
                &packet, subband_orientation, &grid);
            if (packet_rc != QW_JP2_PACKET_OK) {
                return qwjp2_packet_status_to_image(packet_rc);
            }
            if (grid.codeblock_count !=
                    precinct->subbands[band].codeblock_state_capacity ||
                (grid.codeblock_count != 0u &&
                 (!precinct->bodies[band] || !precinct->codeblocks[band]))) {
                return QW_STATUS_ERR_FORMAT;
            }

            uint64_t codeblock_width =
                UINT64_C(1) << grid.codeblock_width_exponent;
            uint64_t codeblock_height =
                UINT64_C(1) << grid.codeblock_height_exponent;
            for (uint32_t codeblock_index = 0u;
                 codeblock_index < grid.codeblock_count; ++codeblock_index) {
                const QwJp2PacketCodeBlockBody *body =
                    &precinct->bodies[band][codeblock_index];
                uint64_t codeblock_x = (uint64_t)grid.codeblock_x0 +
                    (uint64_t)(codeblock_index % grid.codeblocks_wide);
                uint64_t codeblock_y = (uint64_t)grid.codeblock_y0 +
                    (uint64_t)(codeblock_index / grid.codeblocks_wide);
                uint64_t x0 = codeblock_x * codeblock_width;
                uint64_t y0 = codeblock_y * codeblock_height;
                uint64_t x1 = x0 + codeblock_width;
                uint64_t y1 = y0 + codeblock_height;
                uint64_t clipped_width;
                uint64_t clipped_height;
                size_t coefficient_count;
                uint8_t reconstruction_shift = 0u;

                if (!body->initialized && !internal_decode) continue;
                if (x0 < grid.subband_x0) x0 = grid.subband_x0;
                if (y0 < grid.subband_y0) y0 = grid.subband_y0;
                if (x1 > grid.subband_x1) x1 = grid.subband_x1;
                if (y1 > grid.subband_y1) y1 = grid.subband_y1;
                if (x1 <= x0 || y1 <= y0) return QW_STATUS_ERR_FORMAT;
                clipped_width = x1 - x0;
                clipped_height = y1 - y0;
                if (clipped_width > QW_JP2_MAX_CODEBLOCK_DIMENSION ||
                    clipped_height > QW_JP2_MAX_CODEBLOCK_DIMENSION ||
                    clipped_width > SIZE_MAX / clipped_height) {
                    return QW_STATUS_ERR_RESOURCE_LIMIT;
                }
                coefficient_count =
                    (size_t)(clipped_width * clipped_height);
                if (coefficient_count > coefficient_capacity) {
                    return QW_STATUS_ERR_RESOURCE_LIMIT;
                }
                if (component_decode &&
                    component_decode->wavelet_transform == 0u &&
                    body->initialized &&
                    !internal_decode->use_per_coefficient_reconstruction) {
                    int shift_status =
                        qwjp2_internal_codeblock_reconstruction_shift(
                            body, &reconstruction_shift);
                    if (shift_status != QW_STATUS_OK) return shift_status;
                }
                if (body->initialized) {
                    packet_rc = qwjp2_packet_codeblock_decode(
                        body, (uint32_t)clipped_width,
                        (uint32_t)clipped_height, tier1_orientation,
                        state->component_codeblock_styles[
                            precinct->component_index],
                        coefficients, coefficient_count);
                    if (packet_rc != QW_JP2_PACKET_OK) {
                        if (!internal_decode &&
                            packet_rc == QW_JP2_PACKET_ERR_UNSUPPORTED) {
                            /* Structural validation can defer unsupported
                             * Tier-1 modes to the dispatched decoder. */
                            continue;
                        }
                        return qwjp2_packet_status_to_image(packet_rc);
                    }
                } else {
                    memset(coefficients, 0,
                           coefficient_count * sizeof(*coefficients));
                }
                if (component_decode) {
                    packet_rc = qwjp2_internal_scatter_codeblock(
                        component_decode, precinct->resolution_level,
                        subband_orientation, x0, y0,
                        (size_t)clipped_width, (size_t)clipped_height,
                        coefficients, reconstruction_shift,
                        internal_decode->use_per_coefficient_reconstruction);
                    if (packet_rc != QW_STATUS_OK) return packet_rc;
                }
            }
        }
    }
    return QW_STATUS_OK;
}
