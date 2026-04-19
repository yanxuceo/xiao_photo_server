#include "camera.h"
#include "esp_log.h"

static const char *TAG = "CAMERA";

// XIAO ESP32S3 Sense camera pin definitions (OV2640)
#define CAM_PIN_PWDN    (-1)
#define CAM_PIN_RESET   (-1)
#define CAM_PIN_XCLK    10
#define CAM_PIN_SIOD    40
#define CAM_PIN_SIOC    39
#define CAM_PIN_D0      15
#define CAM_PIN_D1      17
#define CAM_PIN_D2      18
#define CAM_PIN_D3      16
#define CAM_PIN_D4      14
#define CAM_PIN_D5      12
#define CAM_PIN_D6      11
#define CAM_PIN_D7      48
#define CAM_PIN_VSYNC   38
#define CAM_PIN_HREF    47
#define CAM_PIN_PCLK    13

esp_err_t camera_init(void)
{
    camera_config_t config = {
        .pin_pwdn     = CAM_PIN_PWDN,
        .pin_reset    = CAM_PIN_RESET,
        .pin_xclk     = CAM_PIN_XCLK,
        .pin_sccb_sda = CAM_PIN_SIOD,
        .pin_sccb_scl = CAM_PIN_SIOC,
        .pin_d7       = CAM_PIN_D7,
        .pin_d6       = CAM_PIN_D6,
        .pin_d5       = CAM_PIN_D5,
        .pin_d4       = CAM_PIN_D4,
        .pin_d3       = CAM_PIN_D3,
        .pin_d2       = CAM_PIN_D2,
        .pin_d1       = CAM_PIN_D1,
        .pin_d0       = CAM_PIN_D0,
        .pin_vsync    = CAM_PIN_VSYNC,
        .pin_href     = CAM_PIN_HREF,
        .pin_pclk     = CAM_PIN_PCLK,

        .xclk_freq_hz = 10000000,          // 10MHz, more stable at high res
        .ledc_timer   = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,

        .pixel_format = PIXFORMAT_JPEG,
        .frame_size   = FRAMESIZE_XGA,     // 1024x768
        .jpeg_quality = 6,                 // lower = better quality (range 0-63)
        .fb_count     = 2,
        .fb_location  = CAMERA_FB_IN_PSRAM,
        .grab_mode    = CAMERA_GRAB_LATEST,
    };

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed: 0x%x", err);
        return err;
    }

    // Improve image quality
    sensor_t *s = esp_camera_sensor_get();
    if (s) {
        s->set_brightness(s, 1);     // slightly brighter
        s->set_saturation(s, 1);     // slightly more vivid
        s->set_contrast(s, 1);       // slightly more contrast
        s->set_sharpness(s, 2);      // sharper edges (-2..2)
        s->set_denoise(s, 8);        // mild denoise (0..255)
        s->set_lenc(s, 1);           // lens shading correction (fixes dark corners)
        s->set_bpc(s, 1);            // bad pixel correction
        s->set_wpc(s, 1);            // white pixel correction
        s->set_raw_gma(s, 1);        // gamma correction
        s->set_aec2(s, 1);           // 2nd-stage auto exposure (better in low light)
        s->set_ae_level(s, 2);       // bias AE target brighter (-2..2)
        s->set_gainceiling(s, GAINCEILING_16X);  // allow more gain for dim scenes
    }

    ESP_LOGI(TAG, "Camera initialized (XGA JPEG, OV2640)");
    return ESP_OK;
}

camera_fb_t *camera_capture(void)
{
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        ESP_LOGE(TAG, "Failed to capture frame");
        return NULL;
    }
    ESP_LOGI(TAG, "Captured: %zu bytes (%dx%d)", fb->len, fb->width, fb->height);
    return fb;
}

void camera_return_fb(camera_fb_t *fb)
{
    if (fb) {
        esp_camera_fb_return(fb);
    }
}
