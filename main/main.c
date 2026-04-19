#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_sleep.h"

#include "camera.h"
#include "sdcard.h"
#include "network.h"
#include "battery.h"

static const char *TAG = "MAIN";

// ==================== Configuration ====================
#define CAPTURE_INTERVAL_MIN    10      // Minutes between captures
#define DAYTIME_START_HOUR      7       // Start capturing at 7:00
#define DAYTIME_END_HOUR        19      // Stop capturing at 19:00

// ==================== Helpers ====================

static int get_current_hour(void)
{
    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);
    return timeinfo.tm_hour;
}

static void log_current_time(void)
{
    time_t now;
    struct tm ti;
    time(&now);
    localtime_r(&now, &ti);
    ESP_LOGI(TAG, "Current time: %04d-%02d-%02d %02d:%02d:%02d",
             ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday,
             ti.tm_hour, ti.tm_min, ti.tm_sec);
}

static bool is_daytime(void)
{
    int hour = get_current_hour();
    return (hour >= DAYTIME_START_HOUR && hour < DAYTIME_END_HOUR);
}

// Calculate minutes until next target hour
static int minutes_until_hour(int target_hour)
{
    time_t now;
    struct tm ti;
    time(&now);
    localtime_r(&now, &ti);

    int now_min = ti.tm_hour * 60 + ti.tm_min;
    int target_min = target_hour * 60;

    if (target_min > now_min) {
        return target_min - now_min;
    } else {
        return (24 * 60 - now_min) + target_min; // next day
    }
}

static void light_sleep_minutes(int minutes)
{
    ESP_LOGI(TAG, "Entering light sleep for %d minutes...", minutes);
    esp_sleep_enable_timer_wakeup((uint64_t)minutes * 60 * 1000000ULL);
    esp_light_sleep_start();
    ESP_LOGI(TAG, "Woke up from light sleep");
}

// ==================== Photo Task ====================

static bool s_uploaded_today = false;

static void photo_task(void *arg)
{
    // Discard first frame (sensor warm-up)
    camera_fb_t *dummy = camera_capture();
    if (dummy) {
        camera_return_fb(dummy);
    }
    ESP_LOGI(TAG, "Camera warmed up");

    while (1) {
        log_current_time();
        int hour = get_current_hour();

        if (hour >= DAYTIME_START_HOUR && hour < DAYTIME_END_HOUR) {
            // === Daytime: capture photo ===
            s_uploaded_today = false; // reset upload flag for new day cycle

            ESP_LOGI(TAG, "Daytime — capturing photo...");
            camera_fb_t *fb = camera_capture();
            if (fb) {
                sdcard_save_photo(fb->buf, fb->len);
                camera_return_fb(fb);
            }

            // Log battery if available
            int batt_mv = battery_get_voltage_mv();
            if (batt_mv > 0) {
                ESP_LOGI(TAG, "Battery: %d mV (%d%%)", batt_mv, battery_get_percentage());
            }

            // Sleep until next capture
            light_sleep_minutes(CAPTURE_INTERVAL_MIN);

        } else {
            // === Nighttime ===

            // Upload photos once per evening
            if (!s_uploaded_today) {
                ESP_LOGI(TAG, "Evening — uploading photos to Jetson...");
                int batt_mv = battery_get_voltage_mv();
                int batt_pct = battery_get_percentage();
                int count = network_upload_photos(batt_mv, batt_pct);
                if (count >= 0) {
                    ESP_LOGI(TAG, "Uploaded %d photos to Jetson", count);
                } else {
                    ESP_LOGW(TAG, "Upload failed (Jetson unreachable), will retry tomorrow");
                }
                s_uploaded_today = true;
            }

            // Sleep until morning
            int wait = minutes_until_hour(DAYTIME_START_HOUR);
            ESP_LOGI(TAG, "Nighttime — sleeping %d minutes until %02d:00", wait, DAYTIME_START_HOUR);
            light_sleep_minutes(wait);
        }
    }
}

// ==================== App Main ====================

void app_main(void)
{
    ESP_LOGI(TAG, "=== XIAO Photo Server starting ===");

    // Initialize NVS (required for Wi-Fi)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // Initialize SD card
    if (sdcard_init() != ESP_OK) {
        ESP_LOGE(TAG, "SD card init failed!");
    }

    // Initialize battery monitoring
    battery_init(); // non-fatal if no divider wired

    // Initialize network and sync time from Jetson
    network_init();
    network_sync_time(); // tries Jetson, falls back to default time

    log_current_time();

    // Initialize camera
    if (camera_init() != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed!");
        return;
    }

    // Start photo capture task
    xTaskCreate(photo_task, "photo_task", 8192, NULL, 5, NULL);

    ESP_LOGI(TAG, "=== System ready ===");
    ESP_LOGI(TAG, "Capture interval: %d minutes", CAPTURE_INTERVAL_MIN);
    ESP_LOGI(TAG, "Active hours: %02d:00 - %02d:00", DAYTIME_START_HOUR, DAYTIME_END_HOUR);
    ESP_LOGI(TAG, "Tip: call network_start_gallery() for AP gallery at 192.168.4.1");
}
