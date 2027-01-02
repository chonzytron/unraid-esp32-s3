idf_component_register(
    SRCS "unraid.c" "ui.c" "icon.c" "icons.c" "weather.c" "photos.c" "todos.c" "fonts/font_s.c" "fonts/font_m.c" "fonts/font_l.c" "fonts/font_xl.c"
    INCLUDE_DIRS "."
    REQUIRES lvgl json esp_rom)
