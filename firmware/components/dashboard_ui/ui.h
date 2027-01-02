#pragma once
#include "lvgl.h"
#include "model.h"
#include "todos.h"
#include "weather.h"

typedef enum {
    LINK_STARTING, LINK_OK, LINK_NO_WIFI,
    LINK_NO_SERVER, LINK_KEY_REFUSED, LINK_DENIED, LINK_NOT_API, LINK_HTTPS,  // all shown in red
} ui_link_t;
typedef enum { PAGE_STATS, PAGE_CONTAINERS, PAGE_USAGE, PAGE_WEATHER, PAGE_PHOTOS, PAGE_TODOS, PAGE_CALENDAR, PAGE_DRIVES, PAGE_ALERTS, PAGE_BOX } ui_page_t;
typedef void (*ui_control_t)(const char *id, act_t act);
typedef void (*ui_todo_t)(const char *id);

void ui_init(void);
// The order to swipe through, such as "photos, weather, stats". Only the first letters count. Pages left out are
// hidden, except stats, which goes last. NULL or empty: stats, containers, usage, todos, calendar, weather, photos. Call before ui_set_model().
// Full names are matched first, so calendar is not taken for containers.
void ui_set_order(const char *order);
void ui_set_model(const model_t *m);                   // copies *m
void ui_set_link(ui_link_t link, const char *server, const char *why);  // what to show when it can't be reached
void ui_set_connection(const char *signal, bool good, const char *history);  // shown on the Alerts page
void ui_set_usage(usage_state_t state, const usage_t *list, int n);
bool ui_usage_wanted(void);                            // whether anything on show needs ui_set_usage(). Safe without the lock.
void ui_on_control(ui_control_t cb);                   // called when a button asks for a container to start, stop or restart
void ui_control_done(const char *problem);             // when that is over. NULL when it worked.
void ui_show_container(const char *name);
void ui_set_weather(const char *place, const weather_t *w, const char *problem);  // the page shows up after the first call. Either may be NULL.
void ui_set_todos(const todo_t *list, int n, const char *problem);  // the page shows up after the first call. list may be NULL.
bool ui_todos_wanted(void);                            // whether the to-do page is on show. Safe without the lock.
void ui_on_todo(ui_todo_t cb);                         // called when a to-do is tapped to tick it off
void ui_todo_done(const char *problem);                // when that is over. NULL when it worked.
// px: 800 x 480 RGB565, which has to stay as it is until the next call. The page shows up after the first call.
void ui_set_photo(const uint16_t *px, const char *problem);
bool ui_photos_wanted(void);                           // whether the picture frame is on show. Safe without the lock.
void ui_on_next_photo(void (*cb)(void));               // called when the picture is tapped
void ui_icons_changed(void);                           // after icons_put()
void ui_show_setup(const char *ssid, const char *password, const char *url);
void ui_show_page(ui_page_t page);
void ui_tick(void);                                    // call about once a second
bool ui_local_minutes(int *minutes);                   // minutes past local midnight, false until known
