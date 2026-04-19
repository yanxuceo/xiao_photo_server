#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Initialize netif, event loop, and Wi-Fi driver. Call once at boot.
esp_err_t network_init(void);

// Connect to the Wi-Fi configured in config.h. Blocks until connected
// or the retry budget is exhausted.
esp_err_t network_wifi_connect(void);

// POST a JPEG to the Jetson as multipart/form-data.
// Fields sent: image (the JPEG), trigger (caller-supplied, e.g. "scheduled"
// or "motion"), device_id (from config.h).
// Returns ESP_OK on HTTP 2xx, ESP_FAIL otherwise.
esp_err_t network_upload_jpeg(const uint8_t *jpeg, size_t len, const char *trigger);
