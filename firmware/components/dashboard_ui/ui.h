#pragma once
#include "lvgl.h"
#include "model.h"

typedef enum {
    LINK_STARTING, LINK_OK, LINK_NO_WIFI,
    LINK_NO_SERVER, LINK_KEY_REFUSED, LINK_DENIED, LINK_NOT_API, LINK_HTTPS,  // all shown in red
} ui_link_t;
typedef enum { PAGE_STATS, PAGE_CONTAINERS, PAGE_DRIVES, PAGE_ALERTS } ui_page_t;

void ui_init(void);
void ui_set_model(const model_t *m);                   // copies *m
void ui_set_link(ui_link_t link, const char *server);  // server: address shown when it can't be reached
void ui_set_connection(const char *signal, bool good, const char *history);  // shown on the Alerts page
void ui_icons_changed(void);                           // after icons_put()
void ui_show_setup(const char *ssid, const char *password, const char *url);
void ui_show_page(ui_page_t page);
void ui_tick(void);                                    // call about once a second
bool ui_local_minutes(int *minutes);                   // minutes past local midnight, false until known
