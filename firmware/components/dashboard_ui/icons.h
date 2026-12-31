// The container icons held in memory, ready to draw. Call with the UI lock held.
#pragma once
#include "icon.h"
#include "lvgl.h"

typedef struct {
    lv_image_dsc_t image;
    bool dark;  // needs a light tile behind it
} ui_icon_t;

const ui_icon_t *icons_find(const char *container);
// url: any number that stands for the picture's address, so a changed address can be told apart
bool icons_put(const char *container, uint64_t url, const uint8_t *px, bool dark);  // copies ICON_BYTES
bool icons_current(const char *container, uint64_t url);
