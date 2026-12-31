#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

// Listens to what each container is using and hands it to the screen, but only while a page that shows it is
// open, because Unraid runs "docker stats" for as long as someone listens. server and key must stay valid.
void usage_feed_start(const char *server, const char *key, SemaphoreHandle_t ui_lock);
