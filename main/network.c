#include "network.h"
#include "config.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_http_client.h"
#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#include <string.h>
#include <stdio.h>

static const char *TAG = "NETWORK";

#define WIFI_CONNECTED_BIT  BIT0
#define WIFI_FAIL_BIT       BIT1
#define MAX_RETRY           20

static EventGroupHandle_t s_wifi_event_group = NULL;
static esp_netif_t *s_sta_netif = NULL;
static int s_retry_count = 0;

// Multipart boundary — must match what we write in the body.
#define MP_BOUNDARY  "----esp32camboundary7A29"

// ==================== Wi-Fi Event Handler ====================

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_retry_count < MAX_RETRY) {
            esp_wifi_connect();
            s_retry_count++;
            ESP_LOGI(TAG, "Retrying Wi-Fi connection (%d/%d)", s_retry_count, MAX_RETRY);
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_count = 0;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

// ==================== Init + Connect ====================

esp_err_t network_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_wifi_event_group = xEventGroupCreate();
    s_sta_netif = esp_netif_create_default_wifi_sta();
    (void)s_sta_netif;

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        &wifi_event_handler, NULL, NULL));

    ESP_LOGI(TAG, "Network subsystem initialized");
    return ESP_OK;
}

esp_err_t network_wifi_connect(void)
{
    s_retry_count = 0;
    xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);

    wifi_config_t wifi_config = {
        .sta = {
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    strncpy((char *)wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid));
    strncpy((char *)wifi_config.sta.password, WIFI_PASSWORD, sizeof(wifi_config.sta.password));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Connecting to Wi-Fi '%s'...", WIFI_SSID);

    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
                                           WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE, pdFALSE, pdMS_TO_TICKS(30000));

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "Connected to '%s'", WIFI_SSID);
        return ESP_OK;
    }

    ESP_LOGW(TAG, "Initial connect to '%s' timed out — event handler will keep retrying", WIFI_SSID);
    return ESP_FAIL;
}

// ==================== Multipart Upload ====================

esp_err_t network_upload_jpeg(const uint8_t *jpeg, size_t len, const char *trigger)
{
    if (!jpeg || len == 0) return ESP_ERR_INVALID_ARG;
    if (!trigger) trigger = "scheduled";

    char prologue[512];
    int p_len = snprintf(prologue, sizeof(prologue),
        "--" MP_BOUNDARY "\r\n"
        "Content-Disposition: form-data; name=\"trigger\"\r\n\r\n"
        "%s\r\n"
        "--" MP_BOUNDARY "\r\n"
        "Content-Disposition: form-data; name=\"device_id\"\r\n\r\n"
        "%s\r\n"
        "--" MP_BOUNDARY "\r\n"
        "Content-Disposition: form-data; name=\"image\"; filename=\"capture.jpg\"\r\n"
        "Content-Type: image/jpeg\r\n\r\n",
        trigger, DEVICE_ID);

    static const char epilogue[] = "\r\n--" MP_BOUNDARY "--\r\n";
    const size_t e_len = sizeof(epilogue) - 1;

    if (p_len < 0 || p_len >= (int)sizeof(prologue)) {
        ESP_LOGE(TAG, "Prologue buffer too small");
        return ESP_FAIL;
    }

    const int total_len = p_len + (int)len + (int)e_len;

    char url[128];
    snprintf(url, sizeof(url), "http://%s:%d%s", JETSON_HOST, JETSON_PORT, UPLOAD_PATH);

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 10000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        ESP_LOGE(TAG, "http_client_init failed");
        return ESP_FAIL;
    }

    esp_http_client_set_header(client, "Content-Type",
                               "multipart/form-data; boundary=" MP_BOUNDARY);

    esp_err_t err = esp_http_client_open(client, total_len);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "http open failed: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    int written = esp_http_client_write(client, prologue, p_len);
    if (written == p_len) {
        // Stream the JPEG in chunks to avoid long blocking writes.
        const size_t CHUNK = 2048;
        size_t sent = 0;
        while (sent < len) {
            size_t n = (len - sent > CHUNK) ? CHUNK : (len - sent);
            int w = esp_http_client_write(client, (const char *)(jpeg + sent), n);
            if (w <= 0) { written = -1; break; }
            sent += w;
        }
        if (written >= 0) {
            int w = esp_http_client_write(client, epilogue, e_len);
            if (w != (int)e_len) written = -1;
        }
    } else {
        written = -1;
    }

    esp_err_t ret = ESP_FAIL;
    if (written >= 0) {
        int content_length = esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        char body[128];
        int r = esp_http_client_read_response(client, body, sizeof(body) - 1);
        if (r < 0) r = 0;
        body[r] = '\0';
        ESP_LOGI(TAG, "Upload status=%d, body_len=%d, body=%s", status, content_length, body);
        if (status >= 200 && status < 300) ret = ESP_OK;
    } else {
        ESP_LOGW(TAG, "http write failed");
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return ret;
}
