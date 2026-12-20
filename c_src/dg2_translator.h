#ifndef SCRCPY_XESS_DG2_TRANSLATOR_H
#define SCRCPY_XESS_DG2_TRANSLATOR_H

#include "common.h"

/* Probes Linux DRM (/sys/class/drm) for Intel i915/xe DG2 driver and Vulkan device */
void sx_probe_dg2_driver(Dg2DeviceInfo *out);

/* Parses Windows PE32+ (libxess.dll / libxess_fg.dll) exports in C */
bool sx_inspect_pe_dll(const char *dll_path, PeDllInfo *out);

#endif
