#ifndef SCRCPY_XESS_VIDEO_PIPELINE_H
#define SCRCPY_XESS_VIDEO_PIPELINE_H

#include "common.h"
#include "keymapper.h"
#include "scrcpy_proto.h"
#include "xess_bridge.h"

/* Checks if ffmpeg binary and libSDL2-2.0.so.0 are available for native window pipeline */
bool sx_video_pipeline_available(char *out_reason, size_t reason_size);

#define SX_PIPELINE_RETRY_NO_OPTS 42

/* Runs native H264/H265/AV1 -> FFmpeg NV12 -> DG2 Upscale + FG -> SDL2 window + Keymapper loop */
int sx_video_pipeline_run(ScrcpySession *sess, XessContext *xess,
                          KeymapState *km, const LauncherConfig *cfg);

#endif
