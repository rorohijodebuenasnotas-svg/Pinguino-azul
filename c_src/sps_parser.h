#ifndef SCRCPY_XESS_SPS_PARSER_H
#define SCRCPY_XESS_SPS_PARSER_H

#include "common.h"

/*
 * Extracts coded/cropped video dimensions (width, height) from an Annex-B
 * H.264 (is_hevc=false) or H.265/HEVC (is_hevc=true) config/IDR packet.
 * Returns true if a valid SPS NAL was found and parsed.
 */
bool sx_sps_parse_dims(const uint8_t *data, size_t len, bool is_hevc,
                       int *out_w, int *out_h);

#endif
