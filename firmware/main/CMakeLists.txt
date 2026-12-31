idf_component_register(
    SRCS "main.c" "board.c" "settings.c" "portal.c"
    INCLUDE_DIRS "."
    REQUIRES dashboard_ui lvgl esp_lcd esp_driver_i2c esp_driver_gpio esp_driver_ledc
             esp_wifi esp_netif esp_event nvs_flash esp_http_client esp_http_server lwip esp_timer esp_psram)
