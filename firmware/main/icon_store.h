#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "model.h"
// Loads container icons in the background: from the board's own flash when it has them, otherwise from
// the address Unraid gives. These requests never carry the API key.
void icon_store_start(SemaphoreHandle_t ui_lock);
void icon_store_want(const model_t *m);  // call when the containers or their icon addresses change
