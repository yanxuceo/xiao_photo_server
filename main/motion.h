#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "esp_camera.h"

// Allocate scratch buffers for motion detection. Call once at boot after
// camera_init(). Uses PSRAM (~48 KB total).
esp_err_t motion_init(void);

// Decode `fb` (JPEG from the camera), downsample to a small grayscale, and
// compare against the previous call.
//
// Returns true if the average per-pixel absolute difference exceeds
// MOTION_THRESHOLD. Returns false on the very first call (no previous frame
// yet) or on decode error.
//
// `out_avg_diff` (optional, may be NULL) receives the computed mean |Δ|
// scaled to 0..255. Useful for tuning the threshold.
bool motion_check(camera_fb_t *fb, uint32_t *out_avg_diff);
