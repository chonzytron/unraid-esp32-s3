#pragma once
#include <stdbool.h>
#include <stdint.h>

// Kept in the board's own flash (NVS). Entered on the setup page, never in a source file.
typedef struct {
    char ssid[33], password[65];
    char server[112];                         // host, host:port or https://host
    char key[129];                            // Unraid API key, read-only
    char ignore[160];                         // drives and containers never to flag, separated by commas
    char town[48];                            // for the weather. Empty for no weather page
    char immich[112], immich_key[129];        // the picture frame. Empty for none
    char album[64];                           // empty for photos from everywhere
    char joplin[112], joplin_user[80], joplin_key[129];  // to-dos. Empty address for none. Email only for Joplin Server
    char pages[64];                           // their order, for ui_set_order()
    char tz[56];                              // time zone in the form setenv("TZ") takes
    uint8_t day, night;                       // backlight, percent. night 0 = screen off
    uint16_t night_from, night_to;            // minutes past midnight
    uint8_t pclk_mhz;                         // panel pixel clock
} settings_t;

void settings_load(settings_t *s);
void settings_save(const settings_t *s);
bool settings_take_setup_request(void);  // true once after settings_request_setup()
void settings_request_setup(void);       // restarts into the setup page
