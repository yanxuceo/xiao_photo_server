#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_log.h"

#include "config.h"
#include "camera.h"
#include "network.h"

static const char *TAG = "MAIN";

static void photo_task(void *arg)
{
    for (;;) {
        camera_fb_t *fb = camera_capture();
        if (fb) {
            esp_err_t err = network_upload_jpeg(fb->buf, fb->len);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "Upload failed, will retry next tick");
            }
            camera_return_fb(fb);
        }
        vTaskDelay(pdMS_TO_TICKS(CAPTURE_INTERVAL_MS));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== XIAO Photo MVP starting (interval=%d ms) ===", CAPTURE_INTERVAL_MS);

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

    // Discard first 5 frames so AE/AWB can converge before we upload.
    for (int i = 0; i < 5; i++) {
        camera_fb_t *w = camera_capture();
        if (w) camera_return_fb(w);
    }
    ESP_LOGI(TAG, "Camera warmed up");

    xTaskCreate(photo_task, "photo_task", 8192, NULL, 5, NULL);
    ESP_LOGI(TAG, "=== Ready ===");
}
