#pragma once

#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>

#define SD_MOUNT_POINT  "/sd"
#define PHOTO_DIR       "/sd/photos"

esp_err_t sdcard_init(void);
esp_err_t sdcard_save_photo(const uint8_t *buf, size_t len);
void sdcard_deinit(void);
