#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "settings.h"

// The weather page, the picture frame and Joplin to-dos, each only when it is set up. s must stay valid.
void extras_start(const settings_t *s, SemaphoreHandle_t ui_lock);
void extras_online(bool online);  // tells them when the Wi-Fi comes and goes
