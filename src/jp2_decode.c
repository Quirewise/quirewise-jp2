/* JP2 reconstruction: dequantisation, component finishing, SYCC/RGB
 * conversion, tile mosaics and reduction entry points. */

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "jp2_parser_private.h"

static int qwjp2_internal_dequantize_97_band(
    const QwJp2InternalDecodeContext *context,
    double *coefficients,
    size_t x_origin,
    size_t y_origin,
    size_t band_width,
    size_t band_height,
    size_t subband_index,
    unsigned subband_gain,
    unsigned decomposition_level)
{
    int epsilon;
    uint16_t mantissa;
    int step_exponent;
    double step_size;
    size_t stride;

    if (!context || !coefficients || subband_gain > 2u ||
        x_origin > (size_t)context->width ||
        band_width > (size_t)context->width - x_origin ||
        y_origin > (size_t)context->height ||
        band_height > (size_t)context->height - y_origin) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (context->quantization_style == 1u) {
        if (context->quantization_subband_count != 1u) {
            return QW_STATUS_ERR_FORMAT;
        }
        epsilon = (int)context->quantization_exponents[0] -
                  (int)context->source_decomposition_levels +
                  (int)decomposition_level;
        mantissa = context->quantization_mantissas[0];
    } else if (context->quantization_style == 2u) {
        if (subband_index >=
            (size_t)context->quantization_subband_count) {
            return QW_STATUS_ERR_FORMAT;
        }
        epsilon = (int)context->quantization_exponents[subband_index];
        mantissa = context->quantization_mantissas[subband_index];
    } else {
        return QW_STATUS_ERR_FORMAT;
    }
    step_exponent = (int)context->precision + (int)subband_gain - epsilon;
    step_size = ldexp(1.0 + (double)mantissa / 2048.0, step_exponent);
    if (!isfinite(step_size) || step_size <= 0.0) {
        return QW_STATUS_ERR_FORMAT;
    }

    stride = (size_t)context->width;
    for (size_t y = 0u; y < band_height; ++y) {
        size_t row_offset = (y_origin + y) * stride + x_origin;
        for (size_t x = 0u; x < band_width; ++x) {
            size_t index = row_offset + x;
            double reconstructed = coefficients[index] * step_size;
            if (!isfinite(reconstructed)) return QW_STATUS_ERR_FORMAT;
            coefficients[index] = reconstructed;
        }
    }
    return QW_STATUS_OK;
}

static int qwjp2_internal_dequantize_97(
    QwJp2InternalDecodeContext *context)
{
    uint8_t *plane_bytes;
    double *coefficients;
    int rc;

    if (!context || context->wavelet_transform != 0u ||
        (context->quantization_style != 1u &&
         context->quantization_style != 2u) ||
        sizeof(double) != sizeof(int64_t)) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    plane_bytes = (uint8_t *)context->coefficient_plane;
    coefficients = (double *)context->coefficient_plane;
    for (size_t i = 0u; i < context->pixel_count; ++i) {
        uint64_t encoded;
        uint64_t magnitude;
        uint8_t reconstruction_shift;
        int negative;
        double coefficient;
        memcpy(&encoded, plane_bytes + i * sizeof(encoded), sizeof(encoded));
        magnitude = encoded & ((UINT64_C(1) << 56u) - 1u);
        reconstruction_shift = (uint8_t)((encoded >> 56u) & 0x3fu);
        negative = (encoded & (UINT64_C(1) << 63u)) != 0u;
        if (magnitude == 0u) {
            coefficient = 0.0;
        } else if (reconstruction_shift ==
                   QW_JP2_T1_NO_RECONSTRUCTION_MIDPOINT) {
            coefficient = (double)magnitude;
            if (negative) coefficient = -coefficient;
        } else {
            double reconstructed = (double)magnitude +
                ldexp(0.5, (int)reconstruction_shift);
            coefficient = negative ? -reconstructed : reconstructed;
        }
        if (!isfinite(coefficient)) return QW_STATUS_ERR_FORMAT;
        memcpy(plane_bytes + i * sizeof(coefficient), &coefficient,
               sizeof(coefficient));
    }

    {
        size_t low_width = qwjp2_internal_resolution_extent_at_origin(
            context->component_x_origin, context->width,
            context->decomposition_levels);
        size_t low_height = qwjp2_internal_resolution_extent_at_origin(
            context->component_y_origin, context->height,
            context->decomposition_levels);
        rc = qwjp2_internal_dequantize_97_band(
            context, coefficients, 0u, 0u, low_width, low_height, 0u, 0u,
            context->source_decomposition_levels);
        if (rc != QW_STATUS_OK) return rc;
    }
    for (unsigned resolution = 1u;
         resolution <= context->decomposition_levels; ++resolution) {
        unsigned downshift =
            (unsigned)context->decomposition_levels - resolution;
        size_t level_width = qwjp2_internal_resolution_extent_at_origin(
            context->component_x_origin, context->width, downshift);
        size_t level_height = qwjp2_internal_resolution_extent_at_origin(
            context->component_y_origin, context->height, downshift);
        size_t low_width = qwjp2_internal_resolution_extent_at_origin(
            context->component_x_origin, context->width, downshift + 1u);
        size_t low_height = qwjp2_internal_resolution_extent_at_origin(
            context->component_y_origin, context->height, downshift + 1u);
        size_t subband_index = 1u + 3u * ((size_t)resolution - 1u);
        unsigned band_decomposition_level =
            (unsigned)context->source_decomposition_levels - resolution + 1u;

        rc = qwjp2_internal_dequantize_97_band(
            context, coefficients, low_width, 0u, level_width - low_width,
            low_height, subband_index, 1u, band_decomposition_level);
        if (rc != QW_STATUS_OK) return rc;
        rc = qwjp2_internal_dequantize_97_band(
            context, coefficients, 0u, low_height, low_width,
            level_height - low_height, subband_index + 1u, 1u,
            band_decomposition_level);
        if (rc != QW_STATUS_OK) return rc;
        rc = qwjp2_internal_dequantize_97_band(
            context, coefficients, low_width, low_height,
            level_width - low_width, level_height - low_height,
            subband_index + 2u, 2u, band_decomposition_level);
        if (rc != QW_STATUS_OK) return rc;
    }
    return QW_STATUS_OK;
}

static int qwjp2_internal_decode_finish_component(
    QwJp2InternalDecodeContext *context)
{
    size_t width;

    if (!context || !context->initialized || !context->coefficient_plane ||
        !context->coverage || !context->scratch ||
        context->covered_count != context->pixel_count ||
        context->mosaic_output_mode) {
        return QW_STATUS_ERR_FORMAT;
    }
    width = (size_t)context->width;
    if (context->wavelet_transform == 1u) {
        for (unsigned resolution = 1u;
             resolution <= context->decomposition_levels; ++resolution) {
            unsigned downshift =
                (unsigned)context->decomposition_levels - resolution;
            size_t level_width = qwjp2_internal_resolution_extent_at_origin(
                context->component_x_origin, context->width, downshift);
            size_t level_height = qwjp2_internal_resolution_extent_at_origin(
                context->component_y_origin, context->height, downshift);
            int dwt_status = qwjp2_dwt53_inverse_level(
                (int64_t *)context->coefficient_plane, width,
                level_width, level_height,
                qwjp2_internal_resolution_first_is_high(
                    context->component_x_origin, downshift),
                qwjp2_internal_resolution_first_is_high(
                    context->component_y_origin, downshift),
                (int64_t *)context->scratch, context->scratch_capacity);
            if (dwt_status != QW_JP2_DWT_OK) {
                return QW_STATUS_ERR_FORMAT;
            }
        }
    } else if (context->wavelet_transform == 0u) {
        int rc = qwjp2_internal_dequantize_97(context);
        if (rc != QW_STATUS_OK) return rc;
        for (unsigned resolution = 1u;
             resolution <= context->decomposition_levels; ++resolution) {
            unsigned downshift =
                (unsigned)context->decomposition_levels - resolution;
            size_t level_width = qwjp2_internal_resolution_extent_at_origin(
                context->component_x_origin, context->width, downshift);
            size_t level_height = qwjp2_internal_resolution_extent_at_origin(
                context->component_y_origin, context->height, downshift);
            int dwt_status = qwjp2_dwt97_inverse_level(
                (double *)context->coefficient_plane, width,
                level_width, level_height,
                qwjp2_internal_resolution_first_is_high(
                    context->component_x_origin, downshift),
                qwjp2_internal_resolution_first_is_high(
                    context->component_y_origin, downshift),
                (double *)context->scratch, context->scratch_capacity);
            if (dwt_status != QW_JP2_DWT_OK) {
                return QW_STATUS_ERR_FORMAT;
            }
        }
    } else {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    return QW_STATUS_OK;
}

static int qwjp2_internal_i64_add(int64_t left, int64_t right,
                                   int64_t *out_value)
{
    if (!out_value || (right > 0 && left > INT64_MAX - right) ||
        (right < 0 && left < INT64_MIN - right)) {
        return 0;
    }
    *out_value = left + right;
    return 1;
}

static int qwjp2_internal_i64_subtract(int64_t left, int64_t right,
                                        int64_t *out_value)
{
    if (!out_value || (right < 0 && left > INT64_MAX + right) ||
        (right > 0 && left < INT64_MIN + right)) {
        return 0;
    }
    *out_value = left - right;
    return 1;
}

QW_JP2_LOCAL uint8_t qwjp2_internal_signed_sample_to_u8(int64_t sample,
                                                   uint8_t precision)
{
    int64_t center;
    uint64_t maximum;
    uint64_t value;

    if (precision == 0u || precision > 38u) return 0u;
    if (precision == 8u) {
        if (sample <= -128) return 0u;
        if (sample >= 127) return 255u;
        return (uint8_t)(sample + 128);
    }
    center = (int64_t)(UINT64_C(1) << (precision - 1u));
    if (sample <= -center) return 0u;
    if (sample >= center - 1) return 255u;
    maximum = (UINT64_C(1) << precision) - 1u;
    value = (uint64_t)(sample + center);
    return (uint8_t)((value * 255u + maximum / 2u) / maximum);
}

QW_JP2_LOCAL uint8_t qwjp2_internal_unsigned_sample_to_u8(uint64_t sample,
                                                     uint8_t precision)
{
    uint64_t maximum;

    if (precision == 0u || precision > 38u) return 0u;
    maximum = (UINT64_C(1) << precision) - 1u;
    if (sample > maximum) sample = maximum;
    return (uint8_t)((sample * 255u + maximum / 2u) / maximum);
}

static uint8_t qwjp2_internal_float_sample_to_u8(double sample,
                                                  uint8_t precision)
{
    double center;
    double maximum;

    if (precision == 0u || precision > 32u) return 0u;
    if (precision == 8u) {
        sample += 128.0;
        if (sample <= 0.0) return 0u;
        if (sample >= 255.0) return 255u;
        return (uint8_t)(sample + 0.5);
    }
    center = ldexp(1.0, (int)precision - 1);
    if (sample <= -center) return 0u;
    if (sample >= center - 1.0) return 255u;
    maximum = ldexp(1.0, (int)precision) - 1.0;
    sample = (sample + center) * 255.0 / maximum;
    return (uint8_t)(sample + 0.5);
}

static int qwjp2_internal_sycc_to_rgb8(double y_centered,
                                        double cb_centered,
                                        double cr_centered,
                                        uint8_t *out_red,
                                        uint8_t *out_green,
                                        uint8_t *out_blue)
{
    double cb_term;
    double cr_term;
    int y;
    int red_term;
    int green_term;
    int blue_term;
    int64_t red;
    int64_t green;
    int64_t blue;

    if (!out_red || !out_green || !out_blue ||
        !isfinite(y_centered) || !isfinite(cb_centered) ||
        !isfinite(cr_centered)) {
        return 0;
    }
    if (y_centered + 128.0 <= (double)INT_MIN) {
        y = INT_MIN;
    } else if (y_centered + 128.0 >= (double)INT_MAX) {
        y = INT_MAX;
    } else {
        y = (int)(y_centered + 128.0);
    }
    cb_term = (double)(float)cb_centered;
    cr_term = (double)(float)cr_centered;
    if (!isfinite(cb_term) || !isfinite(cr_term)) return 0;
    cb_term *= 0.344;
    cr_term *= 0.714;
    if (cr_centered * 1.402 >= (double)INT_MAX) {
        red_term = INT_MAX;
    } else if (cr_centered * 1.402 <= (double)INT_MIN) {
        red_term = INT_MIN;
    } else {
        red_term = (int)(1.402 * (double)(float)cr_centered);
    }
    if (cb_term + cr_term >= (double)INT_MAX) {
        green_term = INT_MAX;
    } else if (cb_term + cr_term <= (double)INT_MIN) {
        green_term = INT_MIN;
    } else {
        green_term = (int)(cb_term + cr_term);
    }
    if (cb_centered * 1.772 >= (double)INT_MAX) {
        blue_term = INT_MAX;
    } else if (cb_centered * 1.772 <= (double)INT_MIN) {
        blue_term = INT_MIN;
    } else {
        blue_term = (int)(1.772 * (double)(float)cb_centered);
    }

    red = (int64_t)y + (int64_t)red_term;
    green = (int64_t)y - (int64_t)green_term;
    blue = (int64_t)y + (int64_t)blue_term;
    *out_red = red <= 0 ? 0u : red >= 255 ? 255u : (uint8_t)red;
    *out_green = green <= 0 ? 0u : green >= 255 ? 255u : (uint8_t)green;
    *out_blue = blue <= 0 ? 0u : blue >= 255 ? 255u : (uint8_t)blue;
    return 1;
}

static int qwjp2_internal_decode_finish_rgb(
    QwJp2InternalDecodeContext *context)
{
    const QwJp2InternalDecodeContext *components[3];
    const QwJp2InternalDecodeContext *alpha_component = NULL;
    size_t component_count;
    size_t output_size;
    uint8_t *pixels;

    if (context && context->rgb_mosaic_output_mode) {
        if (!context->initialized || !context->component_contexts ||
            (context->component_context_count != 3u &&
             context->component_context_count != 4u) ||
            (context->output_channels != 3u &&
             context->output_channels != 4u) ||
            !context->pixels ||
            !context->coverage ||
            context->covered_count != context->pixel_count) {
            return QW_STATUS_ERR_FORMAT;
        }
        return QW_STATUS_OK;
    }
    if (!context || (context->component_context_count != 3u &&
                     context->component_context_count != 4u) ||
        !context->component_contexts ||
        (context->output_channels != 3u &&
         context->output_channels != 4u) ||
        (context->component_context_count == 3u &&
         context->alpha_channel_type != 0u) ||
        (context->component_context_count == 4u &&
         context->alpha_channel_type != 1u &&
         context->alpha_channel_type != 2u) ||
        !qwjp2_checked_size_mul(context->pixel_count,
                                context->alpha_channel_type != 0u ? 4u : 3u,
                                &output_size)) {
        return QW_STATUS_ERR_FORMAT;
    }
    component_count = context->component_context_count;
    if (context->sycc_color_space &&
        (component_count != 3u || context->alpha_channel_type != 0u ||
         context->multiple_component_transform != 0u ||
         context->rgb_component_indices[0] != 0u ||
         context->rgb_component_indices[1] != 1u ||
         context->rgb_component_indices[2] != 2u)) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    for (size_t component = 0u; component < component_count; ++component) {
        const QwJp2InternalDecodeContext *component_context =
            &context->component_contexts[component];
        uint8_t x_sampling = context->component_x_sampling[component];
        uint8_t y_sampling = context->component_y_sampling[component];
        uint32_t expected_width;
        uint32_t expected_height;
        if (!x_sampling || !y_sampling) return QW_STATUS_ERR_FORMAT;
        expected_width = context->width / x_sampling +
            (context->width % x_sampling != 0u ? 1u : 0u);
        expected_height = context->height / y_sampling +
            (context->height % y_sampling != 0u ? 1u : 0u);
        if (component_context->width != expected_width ||
            component_context->height != expected_height) {
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        int rc = qwjp2_internal_decode_finish_component(
            context->component_contexts + component);
        if (rc != QW_STATUS_OK) return rc;
    }
    {
        uint8_t seen_components = 0u;
        for (size_t channel = 0u; channel < 3u; ++channel) {
            uint8_t component_index = context->rgb_component_indices[channel];
            uint8_t component_bit;
            if (component_index >= component_count) return QW_STATUS_ERR_FORMAT;
            component_bit = (uint8_t)(1u << component_index);
            if (seen_components & component_bit) return QW_STATUS_ERR_FORMAT;
            seen_components |= component_bit;
            components[channel] =
                &context->component_contexts[component_index];
        }
        if (context->alpha_channel_type != 0u) {
            uint8_t component_index = context->alpha_component_index;
            uint8_t component_bit;
            if (component_index >= component_count) return QW_STATUS_ERR_FORMAT;
            component_bit = (uint8_t)(1u << component_index);
            if (seen_components & component_bit) return QW_STATUS_ERR_FORMAT;
            seen_components |= component_bit;
            alpha_component = &context->component_contexts[component_index];
        }
        if ((context->alpha_channel_type != 0u) !=
                (alpha_component != NULL) ||
            seen_components != (uint8_t)((1u << component_count) - 1u)) {
            return QW_STATUS_ERR_FORMAT;
        }
    }
    if (context->multiple_component_transform == 1u) {
        for (size_t channel = 0u; channel < 3u; ++channel) {
            uint8_t component_index = context->rgb_component_indices[channel];
            if (context->component_x_sampling[component_index] != 1u ||
                context->component_y_sampling[component_index] != 1u) {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
        }
    }
    pixels = (uint8_t *)malloc(output_size ? output_size : 1u);
    if (!pixels) return QW_STATUS_ERR_OUT_OF_MEMORY;

    if (context->wavelet_transform == 1u) {
        const int64_t *first =
            (const int64_t *)components[0]->coefficient_plane;
        const int64_t *second =
            (const int64_t *)components[1]->coefficient_plane;
        const int64_t *third =
            (const int64_t *)components[2]->coefficient_plane;
        const int64_t *alpha = alpha_component
            ? (const int64_t *)alpha_component->coefficient_plane : NULL;
        for (size_t i = 0u; i < context->pixel_count; ++i) {
            size_t output_x = i % context->width;
            size_t output_y = i / context->width;
            uint8_t first_component = context->rgb_component_indices[0];
            uint8_t second_component = context->rgb_component_indices[1];
            uint8_t third_component = context->rgb_component_indices[2];
            size_t first_index =
                (output_y / context->component_y_sampling[first_component]) *
                    components[0]->width +
                output_x / context->component_x_sampling[first_component];
            size_t second_index =
                (output_y / context->component_y_sampling[second_component]) *
                    components[1]->width +
                output_x / context->component_x_sampling[second_component];
            size_t third_index =
                (output_y / context->component_y_sampling[third_component]) *
                    components[2]->width +
                output_x / context->component_x_sampling[third_component];
            size_t alpha_index = alpha
                ? (output_y /
                       context->component_y_sampling[
                           context->alpha_component_index]) *
                      alpha_component->width +
                  output_x /
                      context->component_x_sampling[
                          context->alpha_component_index]
                : 0u;
            int64_t red = first[first_index];
            int64_t green = second[second_index];
            int64_t blue = third[third_index];
            uint8_t red8;
            uint8_t green8;
            uint8_t blue8;
            uint8_t alpha8 = alpha
                ? qwjp2_internal_signed_sample_to_u8(
                      alpha[alpha_index], alpha_component->precision) : 255u;
            if (context->multiple_component_transform == 1u) {
                int64_t chroma_sum;
                int64_t correction;
                if (!qwjp2_internal_i64_add(second[second_index],
                                             third[third_index],
                                             &chroma_sum)) {
                    free(pixels);
                    return QW_STATUS_ERR_FORMAT;
                }
                correction = chroma_sum / 4;
                if (chroma_sum % 4 < 0) --correction;
                if (!qwjp2_internal_i64_subtract(first[first_index],
                                                  correction,
                                                  &green) ||
                    !qwjp2_internal_i64_add(third[third_index], green,
                                             &red) ||
                    !qwjp2_internal_i64_add(second[second_index], green,
                                             &blue)) {
                    free(pixels);
                    return QW_STATUS_ERR_FORMAT;
                }
            }
            red8 = qwjp2_internal_signed_sample_to_u8(
                red, components[0]->precision);
            if (context->sycc_color_space) {
                if (!qwjp2_internal_sycc_to_rgb8(
                        (double)first[first_index],
                        (double)second[second_index],
                        (double)third[third_index],
                        &red8, &green8, &blue8)) {
                    free(pixels);
                    return QW_STATUS_ERR_FORMAT;
                }
            } else {
                green8 = qwjp2_internal_signed_sample_to_u8(
                    green, components[1]->precision);
                blue8 = qwjp2_internal_signed_sample_to_u8(
                    blue, components[2]->precision);
            }
            if (context->alpha_channel_type != 0u) {
                pixels[4u * i] = red8;
                pixels[4u * i + 1u] = green8;
                pixels[4u * i + 2u] = blue8;
                pixels[4u * i + 3u] = alpha8;
            } else {
                pixels[3u * i] = red8;
                pixels[3u * i + 1u] = green8;
                pixels[3u * i + 2u] = blue8;
            }
        }
    } else if (context->wavelet_transform == 0u) {
        const double *first =
            (const double *)components[0]->coefficient_plane;
        const double *second =
            (const double *)components[1]->coefficient_plane;
        const double *third =
            (const double *)components[2]->coefficient_plane;
        const double *alpha = alpha_component
            ? (const double *)alpha_component->coefficient_plane : NULL;
        for (size_t i = 0u; i < context->pixel_count; ++i) {
            size_t output_x = i % context->width;
            size_t output_y = i / context->width;
            uint8_t first_component = context->rgb_component_indices[0];
            uint8_t second_component = context->rgb_component_indices[1];
            uint8_t third_component = context->rgb_component_indices[2];
            size_t first_index =
                (output_y / context->component_y_sampling[first_component]) *
                    components[0]->width +
                output_x / context->component_x_sampling[first_component];
            size_t second_index =
                (output_y / context->component_y_sampling[second_component]) *
                    components[1]->width +
                output_x / context->component_x_sampling[second_component];
            size_t third_index =
                (output_y / context->component_y_sampling[third_component]) *
                    components[2]->width +
                output_x / context->component_x_sampling[third_component];
            size_t alpha_index = alpha
                ? (output_y /
                       context->component_y_sampling[
                           context->alpha_component_index]) *
                      alpha_component->width +
                  output_x /
                      context->component_x_sampling[
                          context->alpha_component_index]
                : 0u;
            double red = first[first_index];
            double green = second[second_index];
            double blue = third[third_index];
            uint8_t red8;
            uint8_t green8;
            uint8_t blue8;
            uint8_t alpha8;
            if (context->multiple_component_transform == 1u) {
                red = first[first_index] + 1.402 * third[third_index];
                green = first[first_index] - 0.34413 * second[second_index] -
                        0.71414 * third[third_index];
                blue = first[first_index] + 1.772 * second[second_index];
            }
            if (!isfinite(red) || !isfinite(green) || !isfinite(blue) ||
                (alpha && !isfinite(alpha[alpha_index]))) {
                free(pixels);
                return QW_STATUS_ERR_FORMAT;
            }
            if (context->sycc_color_space) {
                if (!qwjp2_internal_sycc_to_rgb8(
                        first[first_index], second[second_index],
                        third[third_index], &red8, &green8, &blue8)) {
                    free(pixels);
                    return QW_STATUS_ERR_FORMAT;
                }
            } else {
                red8 = qwjp2_internal_float_sample_to_u8(
                    red, components[0]->precision);
                green8 = qwjp2_internal_float_sample_to_u8(
                    green, components[1]->precision);
                blue8 = qwjp2_internal_float_sample_to_u8(
                    blue, components[2]->precision);
            }
            alpha8 = alpha
                ? qwjp2_internal_float_sample_to_u8(
                      alpha[alpha_index], alpha_component->precision) : 255u;
            if (context->alpha_channel_type != 0u) {
                pixels[4u * i] = red8;
                pixels[4u * i + 1u] = green8;
                pixels[4u * i + 2u] = blue8;
                pixels[4u * i + 3u] = alpha8;
            } else {
                pixels[3u * i] = red8;
                pixels[3u * i + 1u] = green8;
                pixels[3u * i + 2u] = blue8;
            }
        }
    } else {
        free(pixels);
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    context->pixels = pixels;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_internal_decode_finish(
    QwJp2InternalDecodeContext *context)
{
    uint8_t *pixels;
    size_t output_bytes;
    uint8_t output_channels;
    int rc;

    if (!context || !context->initialized) return QW_STATUS_ERR_FORMAT;
    if (context->component_context_count != 0u) {
        return qwjp2_internal_decode_finish_rgb(context);
    }
    if (!context->coverage) return QW_STATUS_ERR_FORMAT;
    if (context->mosaic_output_mode) {
        return context->pixels && context->covered_count == context->pixel_count
            ? QW_STATUS_OK : QW_STATUS_ERR_FORMAT;
    }
    rc = qwjp2_internal_decode_finish_component(context);
    if (rc != QW_STATUS_OK) return rc;

    output_channels = context->output_channels == 4u
                          ? 4u
                          : (context->output_channels == 3u ? 3u : 1u);
    if (!qwjp2_checked_size_mul(context->pixel_count,
                             (size_t)output_channels, &output_bytes)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    pixels = (uint8_t *)malloc(output_bytes ? output_bytes : 1u);
    if (!pixels) return QW_STATUS_ERR_OUT_OF_MEMORY;
    if (context->wavelet_transform == 1u) {
        const int64_t *coefficients =
            (const int64_t *)context->coefficient_plane;
        for (size_t i = 0u; i < context->pixel_count; ++i) {
            pixels[i] = qwjp2_internal_signed_sample_to_u8(
                coefficients[i], context->precision);
        }
    } else {
        const double *coefficients =
            (const double *)context->coefficient_plane;
        for (size_t i = 0u; i < context->pixel_count; ++i) {
            if (!isfinite(coefficients[i])) {
                free(pixels);
                return QW_STATUS_ERR_FORMAT;
            }
            pixels[i] = qwjp2_internal_float_sample_to_u8(
                coefficients[i], context->precision);
        }
    }
    context->output_channels = output_channels;
    context->pixels = pixels;
    return QW_STATUS_OK;
}

QW_JP2_LOCAL uint32_t qwjp2_internal_component_coordinate(
    uint32_t reference_coordinate,
    uint8_t sampling)
{
    if (!sampling) return 0u;
    return reference_coordinate / sampling +
        (reference_coordinate % sampling != 0u ? 1u : 0u);
}

static int qwjp2_internal_mosaic_copy_tile(
    QwJp2InternalDecodeContext *mosaic,
    const QwJp2InternalDecodeContext *tile,
    size_t destination_x,
    size_t destination_y)
{
    size_t channels;

    if (!mosaic || !tile || !mosaic->initialized ||
        (!mosaic->mosaic_output_mode && !mosaic->rgb_mosaic_output_mode) ||
        (mosaic->mosaic_output_mode && mosaic->rgb_mosaic_output_mode) ||
        !mosaic->pixels ||
        !mosaic->coverage || !tile->pixels || !tile->initialized ||
        (mosaic->output_channels != 1u && mosaic->output_channels != 3u) ||
        tile->output_channels != mosaic->output_channels ||
        destination_x > (size_t)mosaic->width ||
        destination_y > (size_t)mosaic->height ||
        (size_t)tile->width > (size_t)mosaic->width - destination_x ||
        (size_t)tile->height > (size_t)mosaic->height - destination_y) {
        return QW_STATUS_ERR_FORMAT;
    }
    channels = (size_t)mosaic->output_channels;
    for (size_t y = 0u; y < (size_t)tile->height; ++y) {
        size_t destination_row = (destination_y + y) * (size_t)mosaic->width;
        size_t source_row = y * (size_t)tile->width;
        for (size_t x = 0u; x < (size_t)tile->width; ++x) {
            size_t destination_index = destination_row + destination_x + x;
            size_t coverage_byte = destination_index >> 3u;
            uint8_t coverage_mask = (uint8_t)(1u << (destination_index & 7u));
            if (destination_index >= mosaic->pixel_count ||
                (mosaic->coverage[coverage_byte] & coverage_mask) != 0u) {
                return QW_STATUS_ERR_FORMAT;
            }
            memcpy(mosaic->pixels + destination_index * channels,
                   tile->pixels + (source_row + x) * channels, channels);
            mosaic->coverage[coverage_byte] |= coverage_mask;
            ++mosaic->covered_count;
        }
    }
    return QW_STATUS_OK;
}

QW_JP2_LOCAL int qwjp2_internal_decode_tile_into_mosaic(
    QwJp2TileCodingState *tile_state,
    QwJp2Tier1Coefficient *tier1_coefficients,
    size_t tier1_coefficient_capacity,
    QwJp2InternalDecodeContext *mosaic)
{
    const QwJp2PacketTileGeometry *geometry;
    const QwJp2PacketComponentGeometry *component;
    uint64_t tiles_x;
    uint64_t tiles_y;
    uint64_t tile_start_x;
    uint64_t tile_start_y;
    uint64_t tile_end_x;
    uint64_t tile_end_y;
    uint64_t clipped_start_x;
    uint64_t clipped_start_y;
    uint64_t clipped_end_x;
    uint64_t clipped_end_y;
    uint32_t component_image_start_x;
    uint32_t component_image_start_y;
    uint32_t component_start_x;
    uint32_t component_start_y;
    uint32_t component_end_x;
    uint32_t component_end_y;
    size_t coverage_bytes;
    size_t reserved_bytes;
    QwJp2InternalDecodeContext tile_decode = {0};
    int rc;

    if (!tile_state || !tile_state->packet_state.initialized ||
        !tier1_coefficients || !mosaic || !mosaic->mosaic_output_mode) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    geometry = &tile_state->packet_state.tile_geometry;
    component = &tile_state->packet_state.component_geometry[0];
    if (component->x_sampling == 0u || component->y_sampling == 0u ||
        component->decomposition_levels !=
            mosaic->source_decomposition_levels ||
        geometry->x_size <= geometry->x_origin ||
        geometry->y_size <= geometry->y_origin ||
        geometry->tile_x_origin > geometry->x_origin ||
        geometry->tile_y_origin > geometry->y_origin ||
        geometry->tile_width == 0u || geometry->tile_height == 0u ||
        component->decomposition_levels >= 63u) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    tiles_x = ((uint64_t)geometry->x_size - geometry->tile_x_origin +
               geometry->tile_width - 1u) / geometry->tile_width;
    tiles_y = ((uint64_t)geometry->y_size - geometry->tile_y_origin +
               geometry->tile_height - 1u) / geometry->tile_height;
    if (tiles_x == 0u || tiles_y == 0u ||
        (uint64_t)geometry->tile_index >= tiles_x * tiles_y) {
        return QW_STATUS_ERR_FORMAT;
    }
    tile_start_x = (uint64_t)geometry->tile_x_origin +
        ((uint64_t)geometry->tile_index % tiles_x) * geometry->tile_width;
    tile_start_y = (uint64_t)geometry->tile_y_origin +
        ((uint64_t)geometry->tile_index / tiles_x) * geometry->tile_height;
    tile_end_x = tile_start_x + geometry->tile_width;
    tile_end_y = tile_start_y + geometry->tile_height;
    clipped_start_x = tile_start_x > geometry->x_origin
        ? tile_start_x : geometry->x_origin;
    clipped_start_y = tile_start_y > geometry->y_origin
        ? tile_start_y : geometry->y_origin;
    clipped_end_x = tile_end_x < geometry->x_size
        ? tile_end_x : geometry->x_size;
    clipped_end_y = tile_end_y < geometry->y_size
        ? tile_end_y : geometry->y_size;
    if (clipped_end_x <= clipped_start_x ||
        clipped_end_y <= clipped_start_y) {
        return QW_STATUS_OK;
    }
    if (clipped_end_x - clipped_start_x > UINT32_MAX ||
        clipped_end_y - clipped_start_y > UINT32_MAX ||
        tile_start_x > UINT32_MAX || tile_start_y > UINT32_MAX ||
        clipped_start_x > UINT32_MAX || clipped_start_y > UINT32_MAX ||
        mosaic->pixel_count > SIZE_MAX - 7u) {
        return QW_STATUS_ERR_FORMAT;
    }
    component_image_start_x = qwjp2_internal_component_coordinate(
        geometry->x_origin, component->x_sampling);
    component_image_start_y = qwjp2_internal_component_coordinate(
        geometry->y_origin, component->y_sampling);
    component_start_x = qwjp2_internal_component_coordinate(
        (uint32_t)clipped_start_x, component->x_sampling);
    component_start_y = qwjp2_internal_component_coordinate(
        (uint32_t)clipped_start_y, component->y_sampling);
    component_end_x = qwjp2_internal_component_coordinate(
        (uint32_t)clipped_end_x, component->x_sampling);
    component_end_y = qwjp2_internal_component_coordinate(
        (uint32_t)clipped_end_y, component->y_sampling);
    if (component_end_x <= component_start_x ||
        component_end_y <= component_start_y) {
        return QW_STATUS_OK;
    }
    coverage_bytes = (mosaic->pixel_count + 7u) / 8u;
    if (mosaic->pixel_count > SIZE_MAX - coverage_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    reserved_bytes = mosaic->pixel_count + coverage_bytes;
    rc = qwjp2_internal_decode_context_init(
        &tile_decode, component_end_x - component_start_x,
        component_end_y - component_start_y,
        component->decomposition_levels, reserved_bytes);
    if (rc != QW_STATUS_OK) goto cleanup;
    tile_decode.source_decomposition_levels =
        mosaic->source_decomposition_levels;
    tile_decode.component_x_origin = component_start_x;
    tile_decode.component_y_origin = component_start_y;
    tile_decode.roi_shift = tile_state->component_roi_shifts[0];
    tile_decode.wavelet_transform = component->wavelet_transform;
    tile_decode.precision = mosaic->precision;
    if (!tile_state->internal_quantization.present ||
        !qwjp2_internal_quantization_supported(
            tile_decode.wavelet_transform,
            &tile_state->internal_quantization)) {
        rc = QW_STATUS_ERR_UNSUPPORTED;
        goto cleanup;
    }
    qwjp2_internal_decode_set_quantization(
        &tile_decode, &tile_state->internal_quantization);
    rc = qwjp2_tile_packet_state_decode_bodies(
        &tile_state->packet_state, tier1_coefficients,
        tier1_coefficient_capacity, &tile_decode);
    if (rc != QW_STATUS_OK) goto cleanup;
    rc = qwjp2_internal_decode_finish(&tile_decode);
    if (rc != QW_STATUS_OK) goto cleanup;
    rc = qwjp2_internal_mosaic_copy_tile(
        mosaic, &tile_decode,
        (size_t)(component_start_x - component_image_start_x),
        (size_t)(component_start_y - component_image_start_y));

cleanup:
    qwjp2_internal_decode_context_clear(&tile_decode);
    return rc;
}

QW_JP2_LOCAL int qwjp2_internal_decode_tile_into_rgb_mosaic(
    QwJp2TileCodingState *tile_state,
    QwJp2Tier1Coefficient *tier1_coefficients,
    size_t tier1_coefficient_capacity,
    QwJp2InternalDecodeContext *mosaic)
{
    const QwJp2PacketTileGeometry *geometry;
    uint64_t tiles_x;
    uint64_t tiles_y;
    uint64_t tile_count;
    uint64_t tile_start_x;
    uint64_t tile_start_y;
    uint64_t tile_end_x;
    uint64_t tile_end_y;
    uint64_t clipped_start_x;
    uint64_t clipped_start_y;
    uint64_t clipped_end_x;
    uint64_t clipped_end_y;
    size_t output_bytes;
    size_t coverage_bytes;
    size_t component_array_bytes;
    size_t reserved_bytes;
    uint8_t decomposition_levels;
    uint8_t wavelet_transform;
    uint16_t component_count;
    uint8_t precisions[4] = {0u};
    uint8_t roi_shifts[4] = {0u};
    QwJp2QuantizationParameters quantizations[4] = {{0}};
    QwJp2InternalDecodeContext tile_decode = {0};
    int rc;

    if (!tile_state || !tile_state->packet_state.initialized ||
        !tier1_coefficients || !mosaic ||
        !mosaic->rgb_mosaic_output_mode) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    geometry = &tile_state->packet_state.tile_geometry;
    component_count = mosaic->component_context_count;
    decomposition_levels =
        tile_state->packet_state.component_geometry[0].decomposition_levels;
    wavelet_transform =
        tile_state->packet_state.component_geometry[0].wavelet_transform;
    if (!mosaic->component_contexts ||
        (component_count != 3u && component_count != 4u) ||
        geometry->x_size <= geometry->x_origin ||
        geometry->y_size <= geometry->y_origin ||
        geometry->tile_x_origin > geometry->x_origin ||
        geometry->tile_y_origin > geometry->y_origin ||
        !geometry->tile_width || !geometry->tile_height ||
        decomposition_levels >= 63u || wavelet_transform > 1u) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    tiles_x = ((uint64_t)geometry->x_size - geometry->tile_x_origin +
               geometry->tile_width - 1u) / geometry->tile_width;
    tiles_y = ((uint64_t)geometry->y_size - geometry->tile_y_origin +
               geometry->tile_height - 1u) / geometry->tile_height;
    if (!tiles_x || !tiles_y || tiles_x > UINT64_MAX / tiles_y) {
        return QW_STATUS_ERR_FORMAT;
    }
    tile_count = tiles_x * tiles_y;
    if ((uint64_t)geometry->tile_index >= tile_count) {
        return QW_STATUS_ERR_FORMAT;
    }
    tile_start_x = (uint64_t)geometry->tile_x_origin +
        ((uint64_t)geometry->tile_index % tiles_x) * geometry->tile_width;
    tile_start_y = (uint64_t)geometry->tile_y_origin +
        ((uint64_t)geometry->tile_index / tiles_x) * geometry->tile_height;
    tile_end_x = tile_start_x + geometry->tile_width;
    tile_end_y = tile_start_y + geometry->tile_height;
    clipped_start_x = tile_start_x > geometry->x_origin
        ? tile_start_x : geometry->x_origin;
    clipped_start_y = tile_start_y > geometry->y_origin
        ? tile_start_y : geometry->y_origin;
    clipped_end_x = tile_end_x < geometry->x_size
        ? tile_end_x : geometry->x_size;
    clipped_end_y = tile_end_y < geometry->y_size
        ? tile_end_y : geometry->y_size;
    if (clipped_end_x <= clipped_start_x ||
        clipped_end_y <= clipped_start_y) {
        return QW_STATUS_OK;
    }
    if (clipped_start_x > UINT32_MAX || clipped_start_y > UINT32_MAX ||
        clipped_end_x > UINT32_MAX || clipped_end_y > UINT32_MAX ||
        clipped_end_x - clipped_start_x > UINT32_MAX ||
        clipped_end_y - clipped_start_y > UINT32_MAX ||
        mosaic->pixel_count > SIZE_MAX - 7u ||
        !qwjp2_checked_size_mul(mosaic->pixel_count, 3u, &output_bytes)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    for (uint16_t component = 0u; component < component_count; ++component) {
        const QwJp2PacketComponentGeometry *geometry_component =
            &tile_state->packet_state.component_geometry[component];
        if (geometry_component->x_sampling != 1u ||
            geometry_component->y_sampling != 1u ||
            geometry_component->decomposition_levels !=
                decomposition_levels ||
            geometry_component->wavelet_transform != wavelet_transform ||
            !mosaic->component_contexts[component].precision ||
            !tile_state->internal_quantizations[component].present ||
            tile_state->component_roi_shifts[component] >= 64u) {
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        precisions[component] =
            mosaic->component_contexts[component].precision;
        roi_shifts[component] = tile_state->component_roi_shifts[component];
        quantizations[component] = tile_state->internal_quantizations[component];
    }
    coverage_bytes = (mosaic->pixel_count + 7u) / 8u;
    if ((size_t)component_count >
        SIZE_MAX / sizeof(*mosaic->component_contexts)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    component_array_bytes = (size_t)component_count *
                            sizeof(*mosaic->component_contexts);
    reserved_bytes = output_bytes;
    if (coverage_bytes > SIZE_MAX - reserved_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    reserved_bytes += coverage_bytes;
    if (component_array_bytes > SIZE_MAX - reserved_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    reserved_bytes += component_array_bytes;
    if (reserved_bytes > (size_t)QW_JP2_MAX_INTERNAL_DECODE_BYTES) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }

    rc = qwjp2_internal_rgb_context_init(
        &tile_decode, (uint32_t)(clipped_end_x - clipped_start_x),
        (uint32_t)(clipped_end_y - clipped_start_y), decomposition_levels,
        NULL, wavelet_transform, mosaic->multiple_component_transform,
        component_count, mosaic->alpha_channel_type,
        mosaic->rgb_component_indices, mosaic->alpha_component_index,
        NULL, NULL,
        precisions, quantizations, roi_shifts, reserved_bytes, 0);
    if (rc != QW_STATUS_OK) goto cleanup;
    tile_decode.sycc_color_space = mosaic->sycc_color_space;
    tile_decode.use_per_coefficient_reconstruction = component_count == 3u;
    for (uint16_t component = 0u; component < component_count; ++component) {
        tile_decode.component_contexts[component].component_x_origin =
            (uint32_t)clipped_start_x;
        tile_decode.component_contexts[component].component_y_origin =
            (uint32_t)clipped_start_y;
    }
    rc = qwjp2_tile_packet_state_decode_bodies(
        &tile_state->packet_state, tier1_coefficients,
        tier1_coefficient_capacity, &tile_decode);
    if (rc != QW_STATUS_OK) goto cleanup;
    rc = qwjp2_internal_decode_finish(&tile_decode);
    if (rc != QW_STATUS_OK) goto cleanup;
    rc = qwjp2_internal_mosaic_copy_tile(
        mosaic, &tile_decode,
        (size_t)(clipped_start_x - geometry->x_origin),
        (size_t)(clipped_start_y - geometry->y_origin));

cleanup:
    qwjp2_internal_decode_context_clear(&tile_decode);
    return rc;
}
