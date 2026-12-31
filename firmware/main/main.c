// Unraid dashboard for the Sunton ESP32-8048S050C.
// One task draws the screen. One task asks the server for its status every 5 seconds.
#include <string.h>
#include "board.h"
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
#include "nvs_flash.h"
#include "portal.h"
#include "settings.h"
#include "ui.h"

#define POLL_MS 5000
#define REPLY_MAX (48 * 1024)
#define LOST_AFTER_US (20 * 1000000LL)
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
        s_retry = true;  // fetch_task tries again at its next turn, so attempts stay 5 s apart
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "Connected, address " IPSTR, IP2STR(&((ip_event_got_ip_t *)data)->ip_info.ip));
        s_online = true;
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

// Reads the whole reply into buf. Returns its length, or -1.
static int fetch(const char *url, char *buf)
{
    const esp_http_client_config_t cfg = {.url = url, .timeout_ms = 4000, .buffer_size = 2048};
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    int n = -1;
    if (h && esp_http_client_open(h, 0) == ESP_OK && esp_http_client_fetch_headers(h) >= 0 &&
        esp_http_client_get_status_code(h) == 200) {
        n = esp_http_client_read_response(h, buf, REPLY_MAX - 1);
        if (n >= 0) buf[n] = 0;
        if (!esp_http_client_is_complete_data_received(h)) n = -1;
    }
    if (h) esp_http_client_cleanup(h);
    return n;
}

static void fetch_task(void *arg)
{
    char url[96];
    snprintf(url, sizeof url, "http://%s%s/status", s_set.server, strchr(s_set.server, ':') ? "" : ":8788");
    char *buf = heap_caps_malloc(REPLY_MAX, MALLOC_CAP_SPIRAM);
    model_t *m = heap_caps_malloc(sizeof *m, MALLOC_CAP_SPIRAM);
    assert(buf && m);
    int64_t last_ok = esp_timer_get_time();
    for (;;) {
        bool ok = false;
        if (s_retry) {
            s_retry = false;
            esp_wifi_connect();
        } else if (s_online) {
            int n = fetch(url, buf);
            ok = n > 0 && model_parse(buf, m);
            if (!ok) ESP_LOGW(TAG, "No usable reply from %s", url);
        }
        if (ok) last_ok = esp_timer_get_time();
        bool lost = esp_timer_get_time() - last_ok > LOST_AFTER_US;
        xSemaphoreTake(s_ui, portMAX_DELAY);
        if (ok) ui_set_model(m);
        else if (lost) ui_set_link(s_online ? LINK_NO_SERVER : LINK_NO_WIFI, s_set.server);
        xSemaphoreGive(s_ui);
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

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

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    settings_load(&s_set);
    s_in_setup = settings_take_setup_request() || !*s_set.ssid || !*s_set.server;

    board_init(s_set.pclk_mhz);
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
    }
    xTaskCreatePinnedToCore(ui_task, "ui", 16384, NULL, 4, NULL, 1);
    if (!s_in_setup) {
        wifi_start();
        xTaskCreatePinnedToCore(fetch_task, "fetch", 8192, NULL, 3, NULL, 0);
    }
}
