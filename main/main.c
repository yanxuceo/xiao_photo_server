#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "config.h"
#include "camera.h"
#include "network.h"
#include "motion.h"

static const char *TAG = "MAIN";

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void photo_task(void *arg)
{
    int64_t last_upload_ms = 0;
    bool first_frame = true;

    for (;;) {
        camera_fb_t *fb = camera_capture();
        if (fb) {
            uint32_t diff = 0;
            bool motion = motion_check(fb, &diff);
            int64_t now = now_ms();
            bool heartbeat = (now - last_upload_ms) >= HEARTBEAT_INTERVAL_MS;

            if (first_frame || motion || heartbeat) {
                const char *trigger = motion ? "motion" : "scheduled";
                ESP_LOGI(TAG, "Upload: trigger=%s, diff=%lu, heartbeat=%d",
                         trigger, (unsigned long)diff, heartbeat);
                esp_err_t err = network_upload_jpeg(fb->buf, fb->len, trigger);
                if (err == ESP_OK) {
                    last_upload_ms = now;
                    first_frame = false;
                } else {
                    ESP_LOGW(TAG, "Upload failed, will retry next tick");
                }
            } else {
                ESP_LOGD(TAG, "No motion (diff=%lu), skipping upload", (unsigned long)diff);
            }

            camera_return_fb(fb);
        }
        vTaskDelay(pdMS_TO_TICKS(MOTION_CHECK_INTERVAL_MS));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== XIAO Photo MVP starting ===");
    ESP_LOGI(TAG, "check=%dms, threshold=%d, heartbeat=%dms",
             MOTION_CHECK_INTERVAL_MS, MOTION_THRESHOLD, HEARTBEAT_INTERVAL_MS);

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(network_init());
    if (network_wifi_connect() != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi not up yet; event handler will keep retrying in background");
    }

    if (camera_init() != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed!");
        return;
    }

    ESP_ERROR_CHECK(motion_init());

    // Discard first 5 frames so AE/AWB can converge before we upload.
    for (int i = 0; i < 5; i++) {
        camera_fb_t *w = camera_capture();
        if (w) camera_return_fb(w);
    }
    ESP_LOGI(TAG, "Camera warmed up");

    xTaskCreate(photo_task, "photo_task", 8192, NULL, 5, NULL);
    ESP_LOGI(TAG, "=== Ready ===");
}
