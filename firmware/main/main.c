// Unraid dashboard for the Sunton ESP32-8048S050C.
// One task draws the screen. One task asks Unraid for its status every 5 seconds.
// One task fetches container icons.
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
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "icon_store.h"
#include "nvs_flash.h"
#include "portal.h"
#include "settings.h"
#include "ui.h"
#include "unraid.h"
#include "usb.h"

#define POLL_MS 5000
#define REPLY_MAX (512 * 1024)
#define LOST_AFTER_US (18 * 1000000LL)
#define WAKE_MS 30000
#define HOLD_FOR_SETUP_S 6
#define SETUP_IDLE_S 600

static const char *TAG = "main";
static settings_t s_set;
static SemaphoreHandle_t s_ui;  // LVGL is not thread-safe: hold this around every ui_ and lv_ call
static volatile bool s_online, s_retry;
static bool s_in_setup;

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_online) ESP_LOGW(TAG, "Wi-Fi lost, reason %d", ((wifi_event_sta_disconnected_t *)data)->reason);
        s_online = false;
        usb_state("nowifi %d", ((wifi_event_sta_disconnected_t *)data)->reason);
        s_retry = true;  // fetch_task tries again at its next turn, so attempts stay 5 s apart
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "Connected, address " IPSTR, IP2STR(&((ip_event_got_ip_t *)data)->ip_info.ip));
        s_online = true;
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

typedef struct { esp_http_client_handle_t http; char *reply; int len; bool too_big; int64_t date; } api_t;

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
        .url = url, .method = HTTP_METHOD_POST, .timeout_ms = 6000, .buffer_size = 4096, .disable_auto_redirect = true,
        .max_authorization_retries = -1, .keep_alive_enable = true, .crt_bundle_attach = esp_crt_bundle_attach, .event_handler = on_http, .user_data = a,
    };
    a->http = esp_http_client_init(&c);
    assert(a->reply && a->http);
    esp_http_client_set_header(a->http, "Content-Type", "application/json");
    esp_http_client_set_header(a->http, "x-api-key", s_set.key);
}

// Sends one query to Unraid. See unraid_post_t.
static int post(void *ctx, const char *body, const char **reply, int64_t *date)
{
    api_t *a = ctx;
    esp_err_t e = ESP_FAIL;
    esp_http_client_set_post_field(a->http, body, strlen(body));
    for (int go = 0; go < 2 && e != ESP_OK; go++) {  // again on a new connection, in case the server had closed the old one
        a->len = 0, a->too_big = false, a->date = 0;
        e = esp_http_client_perform(a->http);
        if (e != ESP_OK) esp_http_client_close(a->http);
    }
    a->reply[a->len] = 0;
    *reply = a->reply;
    *date = a->date;
    if (e != ESP_OK) return -1;
    if (a->too_big) {
        ESP_LOGW(TAG, "Reply too large");
        a->reply[0] = 0;
    }
    return esp_http_client_get_status_code(a->http);
}

static ui_link_t link_for(unraid_result_t r)
{
    return r == UNRAID_KEY_REFUSED ? LINK_KEY_REFUSED : r == UNRAID_DENIED ? LINK_DENIED : r == UNRAID_HTTPS ? LINK_HTTPS
           : r == UNRAID_NOT_API ? LINK_NOT_API : LINK_NO_SERVER;
}

static void fetch_task(void *arg)
{
    static api_t api;
    api_init(&api);
    unraid_t *u = unraid_new(post, &api, s_set.ignore);
    assert(u);
    int64_t last_ok = esp_timer_get_time();
    const char *host = strstr(s_set.server, "://") ? strstr(s_set.server, "://") + 3 : s_set.server;
    for (;;) {
        unraid_result_t r = UNRAID_NO_REPLY;
        if (s_retry) {
            s_retry = false;
            esp_wifi_connect();
        } else if (s_online) {
            r = unraid_poll(u, (uint32_t)(esp_timer_get_time() / 1000));
            if (r != UNRAID_OK) ESP_LOGW(TAG, "Unraid: result %d %s", r, unraid_detail(u));
            if (r == UNRAID_OK) usb_state("ok %s", unraid_model(u)->host);
            else usb_state("unraid %d %s", r, unraid_detail(u));
        }
        if (r == UNRAID_OK) last_ok = esp_timer_get_time();
        bool lost = esp_timer_get_time() - last_ok > LOST_AFTER_US;
        xSemaphoreTake(s_ui, portMAX_DELAY);
        if (r == UNRAID_OK) ui_set_model(unraid_model(u));
        else if (lost) ui_set_link(s_online ? link_for(r) : LINK_NO_WIFI, host);
        xSemaphoreGive(s_ui);
        if (r == UNRAID_OK && unraid_icons_due(u)) icon_store_want(unraid_model(u));
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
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
        xTaskCreatePinnedToCore(fetch_task, "fetch", 10240, NULL, 3, NULL, 0);
    }
}
