idf_component_register(
    SRCS "main.c" "board.c" "settings.c" "portal.c" "icon_store.c" "usage_feed.c" "extras.c" "joplin.c" "usb.c" "reach.c"
    INCLUDE_DIRS "."
    REQUIRES dashboard_ui lvgl esp_lcd esp_driver_i2c esp_driver_gpio esp_driver_ledc esp_driver_uart
             esp_wifi esp_netif esp_event nvs_flash esp_http_client esp_http_server esp_partition mbedtls json lwip tcp_transport esp_timer esp_psram)
