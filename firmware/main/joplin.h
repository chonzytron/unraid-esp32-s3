#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "settings.h"

// The to-do page, only when Joplin is set up. s must stay valid.
void joplin_start(const settings_t *s, SemaphoreHandle_t ui_lock);
void joplin_online(bool online);
