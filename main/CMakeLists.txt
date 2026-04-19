idf_component_register(
    SRCS "main.c" "camera.c" "network.c" "motion.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_wifi esp_http_client esp_netif esp32-camera esp_event esp_timer
)
