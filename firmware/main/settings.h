#pragma once
#include <stdbool.h>
#include <stdint.h>

// Kept in the board's own flash (NVS). Entered on the setup page, never in a source file.
typedef struct {
    char ssid[33], password[65], server[64];  // server: host or host:port
    uint8_t day, night;                       // backlight, percent. night 0 = screen off
    uint16_t night_from, night_to;            // minutes past midnight
    uint8_t pclk_mhz;                         // panel pixel clock
} settings_t;

void settings_load(settings_t *s);
void settings_save(const settings_t *s);
bool settings_take_setup_request(void);  // true once after settings_request_setup()
void settings_request_setup(void);       // restarts into the setup page
