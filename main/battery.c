#include "battery.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static const char *TAG = "BATTERY";

// External voltage divider: BAT → 100K → GPIO1 → 100K → GND
// Divider ratio = 2, so actual voltage = measured * 2
#define BATTERY_ADC_CHANNEL     ADC_CHANNEL_0   // GPIO1 on ESP32-S3
#define BATTERY_ADC_UNIT        ADC_UNIT_1
#define BATTERY_ADC_ATTEN       ADC_ATTEN_DB_12
#define VOLTAGE_DIVIDER_RATIO   2
#define ADC_SAMPLES             10

// Li-Po battery voltage range
#define BATT_FULL_MV    4200
#define BATT_EMPTY_MV   3300

static adc_oneshot_unit_handle_t s_adc_handle = NULL;
static adc_cali_handle_t s_cali_handle = NULL;
static bool s_initialized = false;

esp_err_t battery_init(void)
{
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = BATTERY_ADC_UNIT,
    };
    esp_err_t ret = adc_oneshot_new_unit(&unit_cfg, &s_adc_handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "ADC init failed (no battery divider wired?): %s", esp_err_to_name(ret));
        return ret;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = BATTERY_ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ret = adc_oneshot_config_channel(s_adc_handle, BATTERY_ADC_CHANNEL, &chan_cfg);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "ADC channel config failed: %s", esp_err_to_name(ret));
        return ret;
    }

    // Try to create calibration handle
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = BATTERY_ADC_UNIT,
        .chan = BATTERY_ADC_CHANNEL,
        .atten = BATTERY_ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ret = adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali_handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "ADC calibration not available, using raw values");
        s_cali_handle = NULL;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "Battery ADC initialized on channel %d", BATTERY_ADC_CHANNEL);
    return ESP_OK;
}

int battery_get_voltage_mv(void)
{
    if (!s_initialized) return -1;

    int sum = 0;
    for (int i = 0; i < ADC_SAMPLES; i++) {
        int raw;
        if (adc_oneshot_read(s_adc_handle, BATTERY_ADC_CHANNEL, &raw) == ESP_OK) {
            if (s_cali_handle) {
                int mv;
                adc_cali_raw_to_voltage(s_cali_handle, raw, &mv);
                sum += mv;
            } else {
                sum += raw; // raw value as fallback
            }
        }
    }

    int measured_mv = sum / ADC_SAMPLES;
    int actual_mv = measured_mv * VOLTAGE_DIVIDER_RATIO;

    ESP_LOGI(TAG, "Battery: %d mV (measured: %d mV)", actual_mv, measured_mv);
    return actual_mv;
}

int battery_get_percentage(void)
{
    int mv = battery_get_voltage_mv();
    if (mv < 0) return -1;
    if (mv >= BATT_FULL_MV) return 100;
    if (mv <= BATT_EMPTY_MV) return 0;
    return (mv - BATT_EMPTY_MV) * 100 / (BATT_FULL_MV - BATT_EMPTY_MV);
}
