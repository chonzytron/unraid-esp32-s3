#pragma once
#include <stdbool.h>
#include "lvgl.h"

// Sunton ESP32-8048S050C: 5 inch 800 x 480 IPS (ST7262, 16-bit RGB), GT911 capacitive touch.
void board_init(int pclk_mhz);         // panel, touch and LVGL; backlight stays off
void board_backlight(int percent);     // 0 to 100
bool board_touch_held(int seconds);    // finger resting in one place this long
void board_swallow_touch(bool on);     // when on, the next touch only wakes the screen
