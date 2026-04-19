#include "network.h"
#include "sdcard.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "esp_http_client.h"
#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#include <dirent.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <sys/time.h>

static const char *TAG = "NETWORK";

// Wi-Fi connection event bits
#define WIFI_CONNECTED_BIT  BIT0
#define WIFI_FAIL_BIT       BIT1

static EventGroupHandle_t s_wifi_event_group = NULL;
static esp_netif_t *s_sta_netif = NULL;
static esp_netif_t *s_ap_netif = NULL;
static httpd_handle_t s_http_server = NULL;
static bool s_wifi_initialized = false;
static int s_retry_count = 0;
#define MAX_RETRY 5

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

// ==================== Network Init ====================

esp_err_t network_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_wifi_event_group = xEventGroupCreate();
    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        &wifi_event_handler, NULL, NULL));

    s_wifi_initialized = true;
    ESP_LOGI(TAG, "Network subsystem initialized");
    return ESP_OK;
}

// ==================== STA Connect/Disconnect ====================

static esp_err_t wifi_sta_connect(const char *ssid, const char *pass)
{
    s_retry_count = 0;
    xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);

    wifi_config_t wifi_config = {
        .sta = {
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    strncpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid));
    strncpy((char *)wifi_config.sta.password, pass, sizeof(wifi_config.sta.password));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Connecting to Wi-Fi '%s'...", ssid);

    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
                                           WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE, pdFALSE, pdMS_TO_TICKS(15000));

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "Connected to '%s'", ssid);
        return ESP_OK;
    }

    ESP_LOGW(TAG, "Failed to connect to '%s'", ssid);
    esp_wifi_stop();
    return ESP_FAIL;
}

// ==================== Time Sync ====================

// Default time: 2026-01-01 00:00:00
static void set_default_time(void)
{
    struct tm default_tm = {
        .tm_year = 2026 - 1900,
        .tm_mon  = 0,
        .tm_mday = 1,
        .tm_hour = 0,
        .tm_min  = 0,
        .tm_sec  = 0,
    };
    time_t t = mktime(&default_tm);
    struct timeval tv = { .tv_sec = t, .tv_usec = 0 };
    settimeofday(&tv, NULL);
    ESP_LOGW(TAG, "Using default time: 2026-01-01 00:00:00");
}

// HTTP response buffer for time sync
static char s_time_buf[128];
static int s_time_buf_len = 0;

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_DATA) {
        int copy_len = evt->data_len;
        if (s_time_buf_len + copy_len < (int)sizeof(s_time_buf) - 1) {
            memcpy(s_time_buf + s_time_buf_len, evt->data, copy_len);
            s_time_buf_len += copy_len;
        }
    }
    return ESP_OK;
}

esp_err_t network_sync_time(void)
{
    ESP_LOGI(TAG, "Attempting time sync with Jetson...");

    // Try connecting to Jetson's Wi-Fi
    if (wifi_sta_connect(JETSON_WIFI_SSID, JETSON_WIFI_PASS) != ESP_OK) {
        ESP_LOGW(TAG, "Cannot reach Jetson, using local time");
        // Check if time is already set (year > 2025 means it was set before)
        time_t now;
        time(&now);
        struct tm timeinfo;
        localtime_r(&now, &timeinfo);
        if (timeinfo.tm_year < (2025 - 1900)) {
            set_default_time();
        }
        return ESP_FAIL;
    }

    // HTTP GET time from Jetson
    // Expected response: plain text unix timestamp, e.g., "1712966400"
    s_time_buf_len = 0;
    memset(s_time_buf, 0, sizeof(s_time_buf));

    esp_http_client_config_t http_cfg = {
        .url = JETSON_TIME_URL,
        .timeout_ms = 5000,
        .event_handler = http_event_handler,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    // Disconnect Wi-Fi after request
    esp_wifi_stop();

    if (err != ESP_OK || status != 200 || s_time_buf_len == 0) {
        ESP_LOGW(TAG, "Time sync HTTP request failed (err=%s, status=%d)", esp_err_to_name(err), status);
        time_t now;
        time(&now);
        struct tm timeinfo;
        localtime_r(&now, &timeinfo);
        if (timeinfo.tm_year < (2025 - 1900)) {
            set_default_time();
        }
        return ESP_FAIL;
    }

    s_time_buf[s_time_buf_len] = '\0';

    // Parse unix timestamp
    time_t remote_time = (time_t)atol(s_time_buf);
    if (remote_time < 1700000000) { // sanity check: must be after ~2023
        ESP_LOGW(TAG, "Invalid timestamp from Jetson: '%s'", s_time_buf);
        set_default_time();
        return ESP_FAIL;
    }

    // Compare with local time
    time_t local_time;
    time(&local_time);
    int diff = abs((int)(remote_time - local_time));

    if (diff > 5) { // more than 5 seconds difference
        struct timeval tv = { .tv_sec = remote_time, .tv_usec = 0 };
        settimeofday(&tv, NULL);
        struct tm ti;
        localtime_r(&remote_time, &ti);
        ESP_LOGI(TAG, "Time synced from Jetson: %04d-%02d-%02d %02d:%02d:%02d (diff was %ds)",
                 ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday,
                 ti.tm_hour, ti.tm_min, ti.tm_sec, diff);
    } else {
        ESP_LOGI(TAG, "Local time is already accurate (diff=%ds)", diff);
    }

    return ESP_OK;
}

// ==================== Photo Upload ====================

static esp_err_t upload_one_photo(const char *filepath, const char *filename,
                                  int battery_mv, int battery_pct)
{
    FILE *f = fopen(filepath, "rb");
    if (!f) {
        ESP_LOGE(TAG, "Cannot open %s", filepath);
        return ESP_FAIL;
    }

    // Get file size
    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    // Build URL with query params
    char url[256];
    snprintf(url, sizeof(url), JETSON_UPLOAD_URL "?filename=%s&battery_mv=%d&battery_pct=%d",
             filename, battery_mv, battery_pct);

    esp_http_client_config_t http_cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 30000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    esp_http_client_set_header(client, "Content-Type", "image/jpeg");

    // Open connection and set content length
    esp_err_t err = esp_http_client_open(client, file_size);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP open failed for %s: %s", filename, esp_err_to_name(err));
        fclose(f);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    // Send file in chunks
    char buf[1024];
    size_t total_sent = 0;
    size_t read_bytes;
    while ((read_bytes = fread(buf, 1, sizeof(buf), f)) > 0) {
        int wlen = esp_http_client_write(client, buf, read_bytes);
        if (wlen < 0) {
            ESP_LOGE(TAG, "HTTP write failed for %s", filename);
            fclose(f);
            esp_http_client_cleanup(client);
            return ESP_FAIL;
        }
        total_sent += wlen;
    }
    fclose(f);

    // Fetch response
    int content_length = esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    (void)content_length;
    esp_http_client_cleanup(client);

    if (status == 200) {
        ESP_LOGI(TAG, "Uploaded %s (%zu bytes)", filename, total_sent);
        return ESP_OK;
    } else {
        ESP_LOGW(TAG, "Upload %s failed, server returned %d", filename, status);
        return ESP_FAIL;
    }
}

int network_upload_photos(int battery_mv, int battery_pct)
{
    ESP_LOGI(TAG, "Starting photo upload to Jetson...");

    // Connect to Jetson Wi-Fi
    if (wifi_sta_connect(JETSON_WIFI_SSID, JETSON_WIFI_PASS) != ESP_OK) {
        ESP_LOGW(TAG, "Cannot connect to Jetson for upload");
        return -1;
    }

    DIR *dir = opendir(PHOTO_DIR);
    if (!dir) {
        ESP_LOGW(TAG, "Cannot open photo directory");
        esp_wifi_stop();
        return -1;
    }

    int uploaded = 0;
    int failed = 0;
    struct dirent *entry;

    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_type != DT_REG) continue;
        size_t nlen = strlen(entry->d_name);
        if (nlen < 4 || strcasecmp(entry->d_name + nlen - 4, ".jpg") != 0) continue;

        char filepath[288];
        snprintf(filepath, sizeof(filepath), PHOTO_DIR "/%s", entry->d_name);

        if (upload_one_photo(filepath, entry->d_name, battery_mv, battery_pct) == ESP_OK) {
            // Delete file after successful upload
            if (remove(filepath) == 0) {
                ESP_LOGI(TAG, "Deleted %s after upload", entry->d_name);
            }
            uploaded++;
        } else {
            failed++;
            if (failed >= 3) {
                ESP_LOGW(TAG, "Too many failures, aborting upload");
                break;
            }
        }
    }
    closedir(dir);

    // Disconnect
    esp_wifi_stop();

    ESP_LOGI(TAG, "Upload complete: %d uploaded, %d failed", uploaded, failed);
    return uploaded;
}

// ==================== AP Gallery Server ====================

// Gallery HTML
static const char GALLERY_HTML[] =
    "<!DOCTYPE html><html><head>"
    "<meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>XIAO Camera</title>"
    "<style>"
    "body{font-family:sans-serif;margin:20px;background:#111;color:#eee}"
    "h1{text-align:center}"
    ".grid{display:flex;flex-wrap:wrap;gap:10px;justify-content:center}"
    ".grid img{width:300px;height:auto;border-radius:6px;cursor:pointer}"
    ".grid img:hover{opacity:0.8}"
    "#status{text-align:center;color:#888;margin:10px}"
    "</style></head><body>"
    "<h1>XIAO Photo Gallery</h1>"
    "<div id='status'>Loading...</div>"
    "<div class='grid' id='gallery'></div>"
    "<script>"
    "function load(){"
    "fetch('/list').then(r=>r.json()).then(files=>{"
    "let g=document.getElementById('gallery');"
    "let s=document.getElementById('status');"
    "g.innerHTML='';"
    "if(files.length===0){s.textContent='No photos yet.';return;}"
    "s.textContent=files.length+' photo(s)';"
    "files.sort().reverse().forEach(f=>{"
    "let img=document.createElement('img');"
    "img.src='/photo/'+f;"
    "img.onclick=()=>window.open('/photo/'+f);"
    "g.appendChild(img);"
    "});"
    "});"
    "}"
    "load(); setInterval(load,15000);"
    "</script></body></html>";

static esp_err_t root_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, GALLERY_HTML, sizeof(GALLERY_HTML) - 1);
    return ESP_OK;
}

static esp_err_t list_handler(httpd_req_t *req)
{
    DIR *dir = opendir(PHOTO_DIR);
    if (!dir) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "[]", 2);
        return ESP_OK;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");

    struct dirent *entry;
    bool first = true;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_type != DT_REG) continue;
        size_t nlen = strlen(entry->d_name);
        if (nlen < 4 || strcasecmp(entry->d_name + nlen - 4, ".jpg") != 0) continue;

        if (!first) httpd_resp_sendstr_chunk(req, ",");
        httpd_resp_sendstr_chunk(req, "\"");
        httpd_resp_sendstr_chunk(req, entry->d_name);
        httpd_resp_sendstr_chunk(req, "\"");
        first = false;
    }
    closedir(dir);

    httpd_resp_sendstr_chunk(req, "]");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static esp_err_t photo_handler(httpd_req_t *req)
{
    const char *filename = req->uri + 7;
    if (strlen(filename) == 0) {
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    char filepath[288];
    snprintf(filepath, sizeof(filepath), PHOTO_DIR "/%.270s", filename);

    FILE *f = fopen(filepath, "rb");
    if (!f) {
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "image/jpeg");

    char buf[1024];
    size_t read_bytes;
    while ((read_bytes = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (httpd_resp_send_chunk(req, buf, read_bytes) != ESP_OK) {
            fclose(f);
            httpd_resp_sendstr_chunk(req, NULL);
            return ESP_FAIL;
        }
    }
    fclose(f);

    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

static const httpd_uri_t uri_root  = { .uri = "/",        .method = HTTP_GET, .handler = root_handler };
static const httpd_uri_t uri_list  = { .uri = "/list",     .method = HTTP_GET, .handler = list_handler };
static const httpd_uri_t uri_photo = { .uri = "/photo/*",  .method = HTTP_GET, .handler = photo_handler };

esp_err_t network_start_gallery(void)
{
    ESP_LOGI(TAG, "Starting AP gallery...");

    wifi_config_t wifi_config = {
        .ap = {
            .ssid = "XIAO_CAM",
            .ssid_len = 8,
            .password = "12345678",
            .max_connection = 4,
            .authmode = WIFI_AUTH_WPA2_PSK,
        },
    };

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Wi-Fi AP 'XIAO_CAM' started (192.168.4.1)");

    // Start HTTP server
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;

    if (httpd_start(&s_http_server, &config) == ESP_OK) {
        httpd_register_uri_handler(s_http_server, &uri_root);
        httpd_register_uri_handler(s_http_server, &uri_list);
        httpd_register_uri_handler(s_http_server, &uri_photo);
        ESP_LOGI(TAG, "Gallery HTTP server started");
    }

    return ESP_OK;
}

void network_wifi_stop(void)
{
    if (s_http_server) {
        httpd_stop(s_http_server);
        s_http_server = NULL;
    }
    esp_wifi_stop();
    ESP_LOGI(TAG, "Wi-Fi stopped");
}
