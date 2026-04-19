#include "motion.h"
#include "config.h"

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "img_converters.h"

#include <string.h>

static const char *TAG = "MOTION";

// OV2640 @ XGA (1024x768) decoded with JPG_SCALE_8X → 128x96.
// If the camera frame_size changes, update these too.
#define DS_W  128
#define DS_H  96
#define DS_N  (DS_W * DS_H)

static uint8_t  *s_prev = NULL;   // previous frame, 8-bit luma, DS_N bytes
static uint8_t  *s_cur  = NULL;   // current  frame, 8-bit luma, DS_N bytes
static uint16_t *s_rgb  = NULL;   // RGB565 decode scratch, DS_N * 2 bytes
static bool s_has_prev = false;

esp_err_t motion_init(void)
{
    s_prev = heap_caps_malloc(DS_N,          MALLOC_CAP_SPIRAM);
    s_cur  = heap_caps_malloc(DS_N,          MALLOC_CAP_SPIRAM);
    s_rgb  = heap_caps_malloc(DS_N * 2,      MALLOC_CAP_SPIRAM);
    if (!s_prev || !s_cur || !s_rgb) {
        ESP_LOGE(TAG, "PSRAM alloc failed");
        return ESP_ERR_NO_MEM;
    }
    s_has_prev = false;
    ESP_LOGI(TAG, "Motion detector ready (%dx%d luma)", DS_W, DS_H);
    return ESP_OK;
}

bool motion_check(camera_fb_t *fb, uint32_t *out_avg_diff)
{
    if (out_avg_diff) *out_avg_diff = 0;
    if (!fb || fb->format != PIXFORMAT_JPEG) return false;
    if (!s_prev) return false;

    // Decode the JPEG at 1/8 scale → RGB565 at DS_W x DS_H.
    if (!jpg2rgb565(fb->buf, fb->len, (uint8_t *)s_rgb, JPG_SCALE_8X)) {
        ESP_LOGW(TAG, "jpg2rgb565 failed");
        return false;
    }

    // Extract luma: use the 6-bit green channel of RGB565 as a fast luma proxy.
    // Green carries most of the perceived brightness; scaled <<2 to 8-bit.
    for (int i = 0; i < DS_N; i++) {
        uint16_t px = s_rgb[i];
        uint8_t g = (uint8_t)((px >> 5) & 0x3F);
        s_cur[i] = (uint8_t)(g << 2);
    }

    if (!s_has_prev) {
        memcpy(s_prev, s_cur, DS_N);
        s_has_prev = true;
        return false;
    }

    // Sum of absolute differences across all pixels.
    uint32_t sad = 0;
    for (int i = 0; i < DS_N; i++) {
        int d = (int)s_cur[i] - (int)s_prev[i];
        sad += (d < 0) ? -d : d;
    }
    uint32_t avg = sad / DS_N;

    memcpy(s_prev, s_cur, DS_N);

    if (out_avg_diff) *out_avg_diff = avg;
    return avg > MOTION_THRESHOLD;
}
