// Unraid dashboard for the Sunton ESP32-8048S050C.
// One task draws the screen. One task asks Unraid for its status every 5 seconds.
// One task fetches container icons. One listens to what each container is using, while that is on show.
// extras.c has one each for the weather, the picture frame and Joplin to-dos, when they are set up.
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "board.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "extras.h"
#include "icon_store.h"
#include "nvs_flash.h"
#include "portal.h"
#include "reach.h"
#include "settings.h"
#include "ui.h"
#include "unraid.h"
#include "usage_feed.h"
#include "usb.h"

#define POLL_MS 5000
#define CONTROL_MS 45000  // Unraid gives a container 10 s to stop, then checks on it
#define REPLY_MAX (512 * 1024)
#define LOST_S 45   // a shorter gap is ridden out with the last figures still showing
#define FIRST_S 18  // the same, before the first answer
#define ANSWER_MS 10000
#define DROP_S 12   // gaps this long are noted on the Alerts page
#define REVIVE_S 120  // the least time between two fresh starts of a Wi-Fi link that carries nothing
#define WAKE_MS 30000
#define HOLD_FOR_SETUP_S 6
#define SETUP_IDLE_S 600

static const char *TAG = "main";
static settings_t s_set;
static SemaphoreHandle_t s_ui;  // LVGL is not thread-safe: hold this around every ui_ and lv_ call
static volatile bool s_online, s_fresh;
static volatile int s_wifi_why;
static bool s_in_setup;

typedef struct { char id[72]; act_t act; } order_t;
static QueueHandle_t s_orders;
static TaskHandle_t s_fetch;

// Wi-Fi reconnects on its own clock, so a request that is still waiting for an answer can't hold it up.
static void reconnect(void *arg) { esp_wifi_connect(); }

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    static esp_timer_handle_t again;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        const esp_timer_create_args_t t = {.callback = reconnect, .name = "reconnect"};
        ESP_ERROR_CHECK(esp_timer_create(&t, &again));
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        int why = ((wifi_event_sta_disconnected_t *)data)->reason;
        if (s_online) {
            ESP_LOGW(TAG, "Wi-Fi lost, reason %d", why);
            s_wifi_why = why;
        }
        usb_state("nowifi %d", why);
        esp_timer_start_once(again, s_online ? 100000 : 4000000);  // at once after a drop, then every 4 s
        s_online = false;
        extras_online(false);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "Connected, address " IPSTR, IP2STR(&((ip_event_got_ip_t *)data)->ip_info.ip));
        s_fresh = true;
        s_online = true;
        extras_online(true);
        usb_state("wifi");
    }
}

static void wifi_start(void)
{
    esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL));
    wifi_config_t c = {.sta = {.scan_method = WIFI_ALL_CHANNEL_SCAN, .sort_method = WIFI_CONNECT_AP_BY_SIGNAL}};
    memcpy(c.sta.ssid, s_set.ssid, strnlen(s_set.ssid, sizeof c.sta.ssid));
    memcpy(c.sta.password, s_set.password, strnlen(s_set.password, sizeof c.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &c));
    ESP_ERROR_CHECK(esp_wifi_start());
    // The board is never on a battery. Dozing between beacons is what makes many routers drop it.
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
}

// "Thu, 31 Dec 2026 02:40:00 GMT" to UTC seconds. The board has no clock of its own, so it uses the server's.
static int64_t parse_date(const char *s)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4];
    int d, y, h, m, sec;
    if (sscanf(s, "%*3s, %d %3s %d %d:%d:%d", &d, mon, &y, &h, &m, &sec) != 6) return 0;
    const char *at = strstr(months, mon);
    if (!at) return 0;
    int mo = (at - months) / 3 + 1;
    y -= mo <= 2;  // days since 1970, counting years from March
    int64_t days = 365LL * y + y / 4 - y / 100 + y / 400 + (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1 - 719468;
    return days * 86400 + h * 3600 + m * 60 + sec;
}

typedef struct { esp_http_client_handle_t http; char *reply; int len; bool too_big; int64_t date; char why[64]; bool once; } api_t;

static esp_err_t on_http(esp_http_client_event_t *e)
{
    api_t *a = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "Date")) a->date = parse_date(e->header_value);
    else if (e->event_id == HTTP_EVENT_ON_DATA) {
        if (a->len + e->data_len >= REPLY_MAX) a->too_big = true;
        else memcpy(a->reply + a->len, e->data, e->data_len), a->len += e->data_len;
    }
    return ESP_OK;
}

static void api_init(api_t *a)
{
    char url[140];
    snprintf(url, sizeof url, "%s%s/graphql", strncmp(s_set.server, "https://", 8) ? "http://" : "", s_set.server);
    a->reply = heap_caps_malloc(REPLY_MAX, MALLOC_CAP_SPIRAM);
    // Redirects are off, so the key only ever goes to the address on the setup page.
    const esp_http_client_config_t c = {
        .url = url, .method = HTTP_METHOD_POST, .timeout_ms = ANSWER_MS, .buffer_size = 4096, .disable_auto_redirect = true,
        .max_authorization_retries = -1, .keep_alive_enable = true, .crt_bundle_attach = esp_crt_bundle_attach, .event_handler = on_http, .user_data = a,
    };
    a->http = esp_http_client_init(&c);
    assert(a->reply && a->http);
    esp_http_client_set_header(a->http, "Content-Type", "application/json");
    esp_http_client_set_header(a->http, "x-api-key", s_set.key);
}

// Says why there was no answer, and mends what it can. True when it is worth asking again at once.
static bool look_into(api_t *a, int took)
{
    static int64_t revived;
    reach_t r = reach_check();
    if (r == REACH_BY_ADDRESS) strcpy(a->why, "the router stopped finding it by name");
    else if (r == REACH_NO_NAME) strcpy(a->why, "the router can't find it by name");
    else if (r == REACH_REFUSED) strcpy(a->why, "its web server is not running");
    else if (r == REACH_SILENT && took < 9000) strcpy(a->why, "its web server cut the answer short");
    else if (r == REACH_SILENT) strcpy(a->why, "it is on, but its API is not answering");
    else if (r == REACH_NO_SERVER) strcpy(a->why, "no sign of it on the network");
    else {
        strcpy(a->why, "the Wi-Fi link carried no data");
        int64_t now = esp_timer_get_time();
        if (s_online && (!revived || now - revived > REVIVE_S * 1000000LL)) {
            ESP_LOGW(TAG, "Starting the Wi-Fi link afresh");
            revived = now;
            esp_wifi_disconnect();  // on_wifi() connects again
        }
    }
    return r == REACH_BY_ADDRESS;
}

// Sends one query to Unraid. See unraid_post_t.
static int post(void *ctx, const char *body, const char **reply, int64_t *date)
{
    api_t *a = ctx;
    esp_err_t e = ESP_FAIL;
    esp_http_client_set_post_field(a->http, body, strlen(body));
    // A quick failure usually means the server had closed the old connection, so that gets one more go on a new one.
    // After a slow one the server is busy, and asking again at once would only add to it.
    int64_t began = esp_timer_get_time();
    int took = 0;
    bool again = true;
    for (int go = 0; again; go++) {
        a->len = 0, a->too_big = false, a->date = 0;
        e = esp_http_client_perform(a->http);
        if (e != ESP_OK) esp_http_client_close(a->http);
        took = (int)((esp_timer_get_time() - began) / 1000);
        again = e != ESP_OK && !a->once && ((!go && took < 1500) || (go < 3 && look_into(a, took)));
    }
    int code = e == ESP_OK ? esp_http_client_get_status_code(a->http) : -1;
    if (code >= 502 && code <= 504) snprintf(a->why, sizeof a->why, "its API is off or restarting (%d)", code);
    else if (code >= 0 && code != 200) snprintf(a->why, sizeof a->why, "it answered with error %d", code);
    else if (code == 200) *a->why = 0;
    a->reply[a->len] = 0;
    *reply = a->reply;
    *date = a->date;
    if (e != ESP_OK) return -1;
    if (a->too_big) {
        ESP_LOGW(TAG, "Reply too large");
        a->reply[0] = 0;
    }
    return code;
}

static ui_link_t link_for(unraid_result_t r)
{
    return r == UNRAID_KEY_REFUSED ? LINK_KEY_REFUSED : r == UNRAID_DENIED ? LINK_DENIED : r == UNRAID_HTTPS ? LINK_HTTPS
           : r == UNRAID_NOT_API ? LINK_NOT_API : LINK_NO_SERVER;
}

// What the Alerts page says about the connection, so a drop overnight leaves a trace.
#define KEPT 3
typedef struct { int64_t at; int s; char why[90]; } drop_t;

static void show_connection(int drops, const drop_t last[KEPT])
{
    char signal[60], history[400];
    wifi_ap_record_t ap;
    int dbm = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
    snprintf(signal, sizeof signal, "Wi-Fi signal %s (%d dBm)", !dbm ? "unknown" : dbm > -67 ? "good" : dbm > -75 ? "fair" : "weak", dbm);
    if (!drops) strcpy(history, "No drops since the screen started");
    else {
        int n = snprintf(history, sizeof history, "%d drop%s since the screen started", drops, drops == 1 ? "" : "s");
        for (int i = 0; i < KEPT && i < drops; i++) {
            time_t t = (time_t)last[i].at;
            struct tm l;
            localtime_r(&t, &l);
            n += snprintf(history + n, sizeof history - n, "\n%d:%02d for %d s: %s", l.tm_hour, l.tm_min, last[i].s, last[i].why);
        }
    }
    ui_set_connection(signal, !dbm || dbm > -75, history);
}

// A button was pressed. Runs in the screen's task, so it only passes the order on.
static void on_control(const char *id, act_t act)
{
    order_t o = {.act = act};
    strlcpy(o.id, id, sizeof o.id);
    if (xQueueSend(s_orders, &o, 0) == pdTRUE) xTaskNotifyGive(s_fetch);
}

// Returns what to tell the person, or NULL when it worked.
static const char *carry_out(unraid_t *u, api_t *a, const order_t *o)
{
    static char text[96];
    if (!s_online) return "Not done: the Wi-Fi is down";
    esp_http_client_close(a->http);  // a fresh connection, so the order is never sent twice
    esp_http_client_set_timeout_ms(a->http, CONTROL_MS);
    a->once = true;
    unraid_result_t r = unraid_control(u, o->id, o->act);
    a->once = false;
    esp_http_client_set_timeout_ms(a->http, ANSWER_MS);
    if (r == UNRAID_OK) return NULL;
    ESP_LOGW(TAG, "Container order %d: result %d %s", o->act, r, unraid_detail(u));
    if (r == UNRAID_DENIED) return "This key can only read. The README says how to change it.";
    if (r == UNRAID_NO_REPLY) return "Unraid didn't confirm it. Check the state above.";
    snprintf(text, sizeof text, "Unraid said: %.75s", *unraid_detail(u) ? unraid_detail(u) : "no");
    return text;
}

static void fetch_task(void *arg)
{
    static api_t api;
    api_init(&api);
    reach_init(s_set.server);
    unraid_t *u = unraid_new(post, &api, s_set.ignore);
    assert(u);
    int64_t last_ok = esp_timer_get_time();
    int drops = 0;
    static drop_t last[KEPT];  // the newest first
    bool started = false;
    char why[90] = "";
    const char *host = strstr(s_set.server, "://") ? strstr(s_set.server, "://") + 3 : s_set.server;
    for (;;) {
        order_t order;
        const char *problem = NULL;
        bool ordered = xQueueReceive(s_orders, &order, 0) == pdTRUE;
        if (ordered) {
            int64_t began = esp_timer_get_time();
            problem = carry_out(u, &api, &order);
            last_ok += esp_timer_get_time() - began;  // waiting for a container to stop isn't Unraid being silent
        }
        unraid_result_t r = UNRAID_NO_REPLY;
        if (s_online) {
            if (s_fresh) esp_http_client_close(api.http);  // the old connection died with the old Wi-Fi link
            s_fresh = false;
            r = unraid_poll(u, (uint32_t)(esp_timer_get_time() / 1000));
            if (r != UNRAID_OK) ESP_LOGW(TAG, "Unraid: result %d %s", r, unraid_detail(u));
            if (r == UNRAID_OK) usb_state("ok %s", unraid_model(u)->host);
            else if (s_online) usb_state("unraid %d %s", r, unraid_detail(u));
        }
        int64_t now = esp_timer_get_time();
        if (r != UNRAID_OK && !*why) {
            if (s_wifi_why || !s_online) snprintf(why, sizeof why, "the Wi-Fi was lost (%d)", s_wifi_why);
            else if (*api.why) strcpy(why, api.why);
            else snprintf(why, sizeof why, "it said \"%.70s\"", *unraid_detail(u) ? unraid_detail(u) : "nothing the screen could read");
        }
        int gap = (int)((now - last_ok) / 1000000);
        if (r == UNRAID_OK) {
            if (started && *why && gap >= DROP_S) {
                memmove(last + 1, last, (KEPT - 1) * sizeof *last);
                last[0] = (drop_t){.at = unraid_model(u)->now - gap, .s = gap};
                strcpy(last[0].why, why);
                drops++;
            }
            *why = 0, s_wifi_why = 0, started = true;
            last_ok = now;
        }
        xSemaphoreTake(s_ui, portMAX_DELAY);
        if (r == UNRAID_OK) {
            show_connection(drops, last);
            ui_set_model(unraid_model(u));
        } else if (gap >= (started ? LOST_S : FIRST_S)) ui_set_link(s_online ? link_for(r) : LINK_NO_WIFI, host, why);
        if (ordered) ui_control_done(problem);  // together with the new state
        xSemaphoreGive(s_ui);
        if (r == UNRAID_OK) reach_worked();
        if (r == UNRAID_OK && unraid_icons_due(u)) icon_store_want(unraid_model(u));
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(r == UNRAID_OK ? POLL_MS : 2000));
    }
}

static void *big_malloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }

static void update_backlight(void)
{
    int now;
    bool night = false;
    if (!s_in_setup && ui_local_minutes(&now)) {
        int a = s_set.night_from, b = s_set.night_to;
        night = a < b ? now >= a && now < b : a > b && (now >= a || now < b);
    }
    bool dim = night && lv_display_get_inactive_time(NULL) > WAKE_MS;
    board_backlight(dim ? s_set.night : s_set.day);
    board_swallow_touch(dim);  // the touch that wakes the screen doesn't also press something
}

static void ui_task(void *arg)
{
    int64_t next = 0;
    for (;;) {
        xSemaphoreTake(s_ui, portMAX_DELAY);
        uint32_t wait = lv_timer_handler();
        if (esp_timer_get_time() > next) {
            next = esp_timer_get_time() + 1000000;
            ui_tick();
            if (s_in_setup && *s_set.ssid && !portal_in_use() && esp_timer_get_time() > SETUP_IDLE_S * 1000000LL) esp_restart();
            if (!s_in_setup && board_touch_held(HOLD_FOR_SETUP_S)) settings_request_setup();
        }
        update_backlight();
        xSemaphoreGive(s_ui);
        vTaskDelay(pdMS_TO_TICKS(LV_CLAMP(5, wait, 50)));
    }
}

static void board_task(void *main_task)
{
    board_init(s_set.pclk_mhz);
    xTaskNotifyGive(main_task);
    vTaskDelete(NULL);
}

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    settings_load(&s_set);
    s_in_setup = settings_take_setup_request() || !*s_set.ssid || !*s_set.server || !*s_set.key;
    setenv("TZ", *s_set.tz ? s_set.tz : "UTC0", 1);
    tzset();
    const cJSON_Hooks big = {.malloc_fn = big_malloc, .free_fn = heap_caps_free};
    cJSON_InitHooks((cJSON_Hooks *)&big);  // replies can be large, so they are taken apart in the large memory

    usb_start(s_in_setup);
    // The panel needs its interrupt served within a millisecond. Interrupts stay on the core that sets
    // them up, so this runs on core 1, away from Wi-Fi.
    xTaskCreatePinnedToCore(board_task, "board", 8192, xTaskGetCurrentTaskHandle(), 5, NULL, 1);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    ui_init();
    ui_set_order(s_set.pages);
    s_ui = xSemaphoreCreateMutex();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    const wifi_init_config_t w = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&w));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    if (s_in_setup) {
        char ssid[32], pass[12];
        portal_start(&s_set, ssid, pass);
        ui_show_setup(ssid, pass, "http://192.168.4.1");
        usb_state("setup");
    }
    xTaskCreatePinnedToCore(ui_task, "ui", 16384, NULL, 4, NULL, 1);
    if (!s_in_setup) {
        wifi_start();
        icon_store_start(s_ui);
        s_orders = xQueueCreate(1, sizeof(order_t));
        assert(s_orders);
        xTaskCreatePinnedToCore(fetch_task, "fetch", 10240, NULL, 3, &s_fetch, 0);
        ui_on_control(on_control);
        usage_feed_start(s_set.server, s_set.key, s_ui);
        extras_start(&s_set, s_ui);
    }
}
