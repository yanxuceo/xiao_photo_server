#pragma once

#include "esp_err.h"

// NOTE: The XIAO ESP32S3 Sense does NOT have a built-in battery ADC pin.
// To read battery voltage, you need to add an external voltage divider
// from the battery terminal to an ADC-capable GPIO pin.
// Default: GPIO1 (A0/D0) — wire a 100K+100K divider from BAT to this pin.
// Actual battery voltage = ADC reading * 2 (due to 1:1 divider).

esp_err_t battery_init(void);
int battery_get_voltage_mv(void);
int battery_get_percentage(void);
