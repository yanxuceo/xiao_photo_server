#pragma once

#include "esp_err.h"

// Home Wi-Fi credentials (ESP32 and Jetson both connect to same router)
#define JETSON_WIFI_SSID    "YOUR_WIFI_SSID"    // ← 改成你家Wi-Fi名
#define JETSON_WIFI_PASS    "YOUR_WIFI_PASS"    // ← 改成你家Wi-Fi密码
// Jetson Nano's IP on home network
#define JETSON_IP           "192.168.0.10"
#define JETSON_PORT         "5000"
#define JETSON_TIME_URL     "http://" JETSON_IP ":" JETSON_PORT "/api/time"
#define JETSON_UPLOAD_URL   "http://" JETSON_IP ":" JETSON_PORT "/api/upload"

// Initialize network subsystem (netif + event loop). Call once.
esp_err_t network_init(void);

// Connect to Jetson's Wi-Fi as STA, sync time, then disconnect.
// Falls back to default local time if Jetson is unreachable.
esp_err_t network_sync_time(void);

// Start Wi-Fi AP + HTTP gallery server (for debug/local viewing)
esp_err_t network_start_gallery(void);

// Connect to Jetson, upload all photos from SD card, report battery, disconnect.
// Returns number of photos uploaded, or -1 on connection failure.
int network_upload_photos(int battery_mv, int battery_pct);

// Stop Wi-Fi completely (AP or STA)
void network_wifi_stop(void);
