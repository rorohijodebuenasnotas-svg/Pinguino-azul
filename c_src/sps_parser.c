#include "sps_parser.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t bit_pos;
} BitReader;

static uint32_t br_read_bits(BitReader *br, int n) {
    uint32_t val = 0;
    for (int i = 0; i < n; i++) {
        size_t byte_idx = br->bit_pos >> 3;
        if (byte_idx >= br->len) return val << (n - i);
        int bit_idx = 7 - (int)(br->bit_pos & 7);
        uint32_t bit = (br->data[byte_idx] >> bit_idx) & 1u;
        val = (val << 1) | bit;
        br->bit_pos++;
    }
    return val;
}

static uint32_t br_read_ue(BitReader *br) {
    int zeros = 0;
    while (zeros < 32 && (br->bit_pos >> 3) < br->len && br_read_bits(br, 1) == 0) {
        zeros++;
    }
    if (zeros == 0) return 0;
    return ((1u << zeros) - 1u) + br_read_bits(br, zeros);
}

static int32_t br_read_se(BitReader *br) {
    uint32_t v = br_read_ue(br);
    return (v & 1u) ? (int32_t)((v + 1u) >> 1) : -(int32_t)(v >> 1);
}

static size_t strip_emulation_prevention(const uint8_t *src, size_t len, uint8_t *dst, size_t cap) {
    size_t j = 0;
    int zeros = 0;
    for (size_t i = 0; i < len && j < cap; i++) {
        uint8_t b = src[i];
        if (zeros >= 2 && b == 0x03) {
            zeros = 0;
            continue;
        }
        dst[j++] = b;
        zeros = (b == 0x00) ? (zeros + 1) : 0;
    }
    return j;
}

static bool parse_h264_sps_rbsp(const uint8_t *rbsp, size_t len, int *out_w, int *out_h) {
    if (len < 4) return false;
    BitReader br = {rbsp, len, 0};

    uint32_t profile_idc = br_read_bits(&br, 8);
    (void)br_read_bits(&br, 8); /* constraint flags + reserved */
    (void)br_read_bits(&br, 8); /* level_idc */
    (void)br_read_ue(&br);      /* seq_parameter_set_id */

    uint32_t chroma_format_idc = 1;
    uint32_t separate_colour_plane_flag = 0;

    if (profile_idc == 100 || profile_idc == 110 || profile_idc == 122 ||
        profile_idc == 244 || profile_idc == 44  || profile_idc == 83  ||
        profile_idc == 86  || profile_idc == 118 || profile_idc == 128 ||
        profile_idc == 138 || profile_idc == 139 || profile_idc == 134 ||
        profile_idc == 135) {
        chroma_format_idc = br_read_ue(&br);
        if (chroma_format_idc == 3) {
            separate_colour_plane_flag = br_read_bits(&br, 1);
        }
        (void)br_read_ue(&br);      /* bit_depth_luma_minus8 */
        (void)br_read_ue(&br);      /* bit_depth_chroma_minus8 */
        (void)br_read_bits(&br, 1); /* qpprime_y_zero_transform_bypass_flag */
        uint32_t seq_scaling_matrix_present = br_read_bits(&br, 1);
        if (seq_scaling_matrix_present) {
            int count = (chroma_format_idc != 3) ? 8 : 12;
            for (int i = 0; i < count; i++) {
                if (br_read_bits(&br, 1)) {
                    int size = (i < 6) ? 16 : 64;
                    int last_scale = 8, next_scale = 8;
                    for (int k = 0; k < size; k++) {
                        if (next_scale != 0) {
                            int32_t delta = br_read_se(&br);
                            next_scale = (last_scale + delta + 256) % 256;
                        }
                        last_scale = (next_scale == 0) ? last_scale : next_scale;
                    }
                }
            }
        }
    }

    (void)br_read_ue(&br); /* log2_max_frame_num_minus4 */
    uint32_t pic_order_cnt_type = br_read_ue(&br);
    if (pic_order_cnt_type == 0) {
        (void)br_read_ue(&br); /* log2_max_pic_order_cnt_lsb_minus4 */
    } else if (pic_order_cnt_type == 1) {
        (void)br_read_bits(&br, 1); /* delta_pic_order_always_zero_flag */
        (void)br_read_se(&br);      /* offset_for_non_ref_pic */
        (void)br_read_se(&br);      /* offset_for_top_to_bottom_field */
        uint32_t nref = br_read_ue(&br);
        for (uint32_t i = 0; i < nref && i < 256; i++) {
            (void)br_read_se(&br);
        }
    }

    (void)br_read_ue(&br);      /* max_num_ref_frames */
    (void)br_read_bits(&br, 1); /* gaps_in_frame_num_value_allowed_flag */

    uint32_t pic_width_in_mbs_minus1 = br_read_ue(&br);
    uint32_t pic_height_in_map_units_minus1 = br_read_ue(&br);
    uint32_t frame_mbs_only_flag = br_read_bits(&br, 1);
    if (!frame_mbs_only_flag) {
        (void)br_read_bits(&br, 1); /* mb_adaptive_frame_field_flag */
    }
    (void)br_read_bits(&br, 1); /* direct_8x8_inference_flag */

    uint32_t crop_left = 0, crop_right = 0, crop_top = 0, crop_bottom = 0;
    if (br_read_bits(&br, 1)) { /* frame_cropping_flag */
        crop_left = br_read_ue(&br);
        crop_right = br_read_ue(&br);
        crop_top = br_read_ue(&br);
        crop_bottom = br_read_ue(&br);
    }

    int w = (int)(pic_width_in_mbs_minus1 + 1u) * 16;
    int h = (int)(pic_height_in_map_units_minus1 + 1u) * 16 * (int)(2u - frame_mbs_only_flag);

    uint32_t sub_width_c = 1, sub_height_c = 1;
    if (separate_colour_plane_flag == 0) {
        if (chroma_format_idc == 1) { sub_width_c = 2; sub_height_c = 2; }
        else if (chroma_format_idc == 2) { sub_width_c = 2; sub_height_c = 1; }
    }
    uint32_t crop_unit_x = sub_width_c;
    uint32_t crop_unit_y = sub_height_c * (2u - frame_mbs_only_flag);

    w -= (int)((crop_left + crop_right) * crop_unit_x);
    h -= (int)((crop_top + crop_bottom) * crop_unit_y);

    if (w < 16 || h < 16 || w > 8192 || h > 8192) return false;
    *out_w = w;
    *out_h = h;
    return true;
}

static bool parse_hevc_sps_rbsp(const uint8_t *rbsp, size_t len, int *out_w, int *out_h) {
    if (len < 6) return false;
    /* Skip 1-byte NAL header remainder already stripped before calling */
    BitReader br = {rbsp, len, 0};

    (void)br_read_bits(&br, 4); /* sps_video_parameter_set_id */
    uint32_t max_sub_layers_minus1 = br_read_bits(&br, 3);
    (void)br_read_bits(&br, 1); /* sps_temporal_id_nesting_flag */

    /* profile_tier_level(1, max_sub_layers_minus1) */
    (void)br_read_bits(&br, 2);  /* general_profile_space */
    (void)br_read_bits(&br, 1);  /* general_tier_flag */
    (void)br_read_bits(&br, 5);  /* general_profile_idc */
    (void)br_read_bits(&br, 32); /* general_profile_compatibility_flag[32] */
    (void)br_read_bits(&br, 32); /* general_constraint_flags high */
    (void)br_read_bits(&br, 16); /* general_constraint_flags low */
    (void)br_read_bits(&br, 8);  /* general_level_idc */

    uint32_t sub_profile_present[8] = {0};
    uint32_t sub_level_present[8] = {0};
    if (max_sub_layers_minus1 > 7) return false;
    for (uint32_t i = 0; i < max_sub_layers_minus1; i++) {
        sub_profile_present[i] = br_read_bits(&br, 1);
        sub_level_present[i] = br_read_bits(&br, 1);
    }
    if (max_sub_layers_minus1 > 0) {
        for (uint32_t i = max_sub_layers_minus1; i < 8; i++) {
            (void)br_read_bits(&br, 2);
        }
    }
    for (uint32_t i = 0; i < max_sub_layers_minus1; i++) {
        if (sub_profile_present[i]) {
            (void)br_read_bits(&br, 32);
            (void)br_read_bits(&br, 32);
            (void)br_read_bits(&br, 24);
        }
        if (sub_level_present[i]) {
            (void)br_read_bits(&br, 8);
        }
    }

    (void)br_read_ue(&br); /* sps_seq_parameter_set_id */
    uint32_t chroma_format_idc = br_read_ue(&br);
    if (chroma_format_idc == 3) {
        (void)br_read_bits(&br, 1); /* separate_colour_plane_flag */
    }
    uint32_t pic_w = br_read_ue(&br);
    uint32_t pic_h = br_read_ue(&br);
    uint32_t conf_win = br_read_bits(&br, 1);
    uint32_t wl = 0, wr = 0, wt = 0, wb = 0;
    if (conf_win) {
        wl = br_read_ue(&br);
        wr = br_read_ue(&br);
        wt = br_read_ue(&br);
        wb = br_read_ue(&br);
    }
    uint32_t sub_w = (chroma_format_idc == 1 || chroma_format_idc == 2) ? 2u : 1u;
    uint32_t sub_h = (chroma_format_idc == 1) ? 2u : 1u;
    int w = (int)pic_w - (int)((wl + wr) * sub_w);
    int h = (int)pic_h - (int)((wt + wb) * sub_h);
    if (w < 16 || h < 16 || w > 8192 || h > 8192) return false;
    *out_w = w;
    *out_h = h;
    return true;
}

static size_t find_start_code(const uint8_t *data, size_t len, size_t start, size_t *out_sc_len) {
    for (size_t i = start; i + 3 < len; i++) {
        if (data[i] == 0x00 && data[i + 1] == 0x00) {
            if (data[i + 2] == 0x01) {
                if (out_sc_len) *out_sc_len = 3;
                return i;
            }
            if (i + 4 < len && data[i + 2] == 0x00 && data[i + 3] == 0x01) {
                if (out_sc_len) *out_sc_len = 4;
                return i;
            }
        }
    }
    return len;
}

bool sx_sps_parse_dims(const uint8_t *data, size_t len, bool is_hevc,
                       int *out_w, int *out_h) {
    if (!data || len < 6 || !out_w || !out_h) return false;
    size_t pos = 0;
    while (pos + 4 < len) {
        size_t sc_len = 0;
        size_t sc = find_start_code(data, len, pos, &sc_len);
        if (sc >= len) break;
        size_t nal_start = sc + sc_len;
        size_t next_sc_len = 0;
        size_t next_sc = find_start_code(data, len, nal_start, &next_sc_len);
        size_t nal_end = next_sc;
        if (nal_end > nal_start) {
            uint8_t hdr = data[nal_start];
            uint8_t rbsp[512];
            if (!is_hevc) {
                uint8_t nal_type = hdr & 0x1Fu;
                if (nal_type == 7) {
                    size_t rlen = strip_emulation_prevention(data + nal_start + 1,
                                                             nal_end - (nal_start + 1),
                                                             rbsp, sizeof(rbsp));
                    if (parse_h264_sps_rbsp(rbsp, rlen, out_w, out_h)) return true;
                }
            } else {
                uint8_t nal_type = (hdr >> 1) & 0x3Fu;
                if (nal_type == 33 && nal_end - nal_start > 2) {
                    size_t rlen = strip_emulation_prevention(data + nal_start + 2,
                                                             nal_end - (nal_start + 2),
                                                             rbsp, sizeof(rbsp));
                    if (parse_hevc_sps_rbsp(rbsp, rlen, out_w, out_h)) return true;
                }
            }
        }
        pos = next_sc;
    }
    return false;
}
