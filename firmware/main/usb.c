#include "usb.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "portal.h"
#include "settings.h"

static bool s_in_setup;
static char s_state[120] = "starting";
static SemaphoreHandle_t s_lock;

void usb_state(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    vsnprintf(s_state, sizeof s_state, fmt, ap);
    xSemaphoreGive(s_lock);
    va_end(ap);
}

static void on_line(const char *l)
{
    if (!strcmp(l, "DASH ?")) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        printf("\nDASH state %s\n", s_state);
        xSemaphoreGive(s_lock);
    } else if (!strncmp(l, "DASH set ", 9)) {
        const char *wrong = s_in_setup ? portal_apply(l + 9) : "The board is already set up";
        if (wrong) printf("\nDASH error %s\n", wrong);
        else printf("\nDASH saved\n");
    } else if (!strcmp(l, "DASH setup")) {
        printf("\nDASH restarting\n");
        vTaskDelay(pdMS_TO_TICKS(200));
        settings_request_setup();
    }
}

static void usb_task(void *arg)
{
    static char line[2048];
    size_t n = 0;
    uint8_t c;
    for (;;) {
        if (uart_read_bytes(UART_NUM_0, &c, 1, portMAX_DELAY) != 1) continue;
        if (c == '\n' || c == '\r') {
            line[n] = 0;
            on_line(line);
            memset(line, 0, n);  // it may have held a password
            n = 0;
        } else if (n < sizeof line - 1) line[n++] = c;
    }
}

void usb_start(bool in_setup)
{
    s_in_setup = in_setup;
    s_lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 4096, 0, 0, NULL, 0));
    xTaskCreate(usb_task, "usb", 4096, NULL, 2, NULL);
}
