idf_component_register(
    SRCS "main.c" "camera.c" "sdcard.c" "network.c" "battery.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_wifi esp_http_server esp_http_client fatfs esp_netif esp32-camera esp_adc esp_event
)
