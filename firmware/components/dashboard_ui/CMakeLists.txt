idf_component_register(
    SRCS "model.c" "ui.c" "fonts/font_s.c" "fonts/font_m.c" "fonts/font_l.c" "fonts/font_xl.c"
    INCLUDE_DIRS "."
    REQUIRES lvgl json)
