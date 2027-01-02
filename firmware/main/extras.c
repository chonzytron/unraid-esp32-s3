#include "extras.h"
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "joplin.h"
#include "photos.h"
#include "ui.h"
#include "weather.h"

#define WEATHER_MS (15 * 60 * 1000)
#define WEATHER_AGAIN_MS (60 * 1000)
#define WEATHER_OLD_S (3 * 3600)  // after this long without news, say so instead
#define PHOTO_MS 30000
#define PHOTO_AGAIN_MS 10000
#define PHOTOS 20                 // how many to ask Immich for at once
#define TEXT_MAX (256 * 1024)     // only held while it is needed

static const char *TAG = "extras";
static const settings_t *s_set;
static SemaphoreHandle_t s_ui;
static volatile bool s_online;
static TaskHandle_t s_photo_task;

void extras_online(bool online)
{
    s_online = online;
    joplin_online(online);
}

static void sleep_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

// Opens a request and sends it. body: NULL for a GET. key: NULL for none. Returns the status, or -1 with nothing to close.
static int begin(esp_http_client_handle_t *h, const char *url, const char *key, const char *body)
{
    // Redirects are not followed, so a key only ever goes to the address on the setup page.
    const esp_http_client_config_t c = {
        .url = url, .method = body ? HTTP_METHOD_POST : HTTP_METHOD_GET, .timeout_ms = 15000, .buffer_size = 2048, .buffer_size_tx = 1024,
        .user_agent = "unraid-esp32-dashboard", .crt_bundle_attach = esp_crt_bundle_attach, .disable_auto_redirect = true, .max_authorization_retries = -1,
    };
    *h = esp_http_client_init(&c);
    if (!*h) return -1;
    if (key) esp_http_client_set_header(*h, "x-api-key", key);
    if (body) esp_http_client_set_header(*h, "Content-Type", "application/json");
    int n = body ? strlen(body) : 0;
    if (esp_http_client_open(*h, n) == ESP_OK && (!n || esp_http_client_write(*h, body, n) == n) && esp_http_client_fetch_headers(*h) >= 0)
        return esp_http_client_get_status_code(*h);
    esp_http_client_cleanup(*h);
    return -1;
}

static void end(esp_http_client_handle_t h)
{
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
}

// Fetches a whole text answer. Returns the status, or -1. *text always needs freeing.
static int fetch(const char *url, const char *key, const char *body, char **text)
{
    esp_http_client_handle_t h;
    char *out = *text = heap_caps_malloc(TEXT_MAX, MALLOC_CAP_SPIRAM);
    if (!out) {
        *text = calloc(1, 1);
        return -1;
    }
    int st = begin(&h, url, key, body), n = 0, k;
    out[0] = 0;
    if (st < 0) return st;
    while (n < TEXT_MAX - 1 && (k = esp_http_client_read(h, out + n, TEXT_MAX - 1 - n)) > 0) n += k;
    out[n] = 0;
    end(h);
    return st;
}

// ---------- weather ----------
static void show_weather(const char *place, const weather_t *w, const char *problem)
{
    xSemaphoreTake(s_ui, portMAX_DELAY);
    ui_set_weather(place, w, problem);
    xSemaphoreGive(s_ui);
}

static void weather_task(void *arg)
{
    char *text, url[400];
    place_t place = {0};
    weather_t now;
    int64_t last = -1;
    show_weather(NULL, NULL, NULL);
    for (;;) {
        while (!s_online) sleep_ms(500);
        if (!*place.name) {
            weather_place_url(url, sizeof url, s_set->town);
            int st = fetch(url, NULL, NULL, &text);
            bool found = st == 200 && weather_place(text, &place);
            free(text);
            if (st == 200 && !found) {
                snprintf(url, sizeof url, "Open-Meteo knows no town called %.47s", s_set->town);
                show_weather(NULL, NULL, url);
                vTaskDelete(NULL);  // until someone changes the setting, which restarts the board
            }
            if (st != 200) ESP_LOGW(TAG, "Town: status %d", st);
        }
        bool ok = false;
        if (*place.name) {
            weather_url(url, sizeof url, &place);
            int st = fetch(url, NULL, NULL, &text);
            ok = st == 200 && weather_read(text, &now);
            free(text);
            if (!ok) ESP_LOGW(TAG, "Weather: status %d", st);
        }
        if (ok) {
            last = esp_timer_get_time();
            show_weather(place.name, &now, NULL);
        } else if (last < 0 || esp_timer_get_time() - last > WEATHER_OLD_S * 1000000LL)
            show_weather(place.name, NULL, "Can't get the forecast right now. Trying again.");
        sleep_ms(ok ? WEATHER_MS : WEATHER_AGAIN_MS);
    }
}

// ---------- picture frame ----------
static void show_photo(const uint16_t *px, const char *problem)
{
    xSemaphoreTake(s_ui, portMAX_DELAY);
    ui_set_photo(px, problem);
    xSemaphoreGive(s_ui);
}

static void next_photo(void) { xTaskNotifyGive(s_photo_task); }

static int read_photo(void *h, uint8_t *buf, int n)
{
    static int since;
    int k = esp_http_client_read(h, (char *)buf, n);
    if ((since += k) > 16384) since = 0, vTaskDelay(1);  // a large picture takes seconds, so let others have a turn
    return k;
}

static const char *trouble(int st)
{
    return st == 401 ? "Immich refused the API key" : st == 403 ? "The Immich key needs asset.read, asset.view and album.read"
           : st < 0 ? "Can't reach Immich" : "Immich didn't answer as expected";
}

// Asks for a new batch. Returns NULL when there is one, or what is wrong.
static const char *ask_for_photos(const char *base, char album[40], photo_id_t *list, int *n)
{
    char url[180], body[160], *text;
    if (*s_set->album && !*album) {
        snprintf(url, sizeof url, "%s/api/albums", base);
        int st = fetch(url, s_set->immich_key, NULL, &text);
        bool found = st == 200 && photo_album(text, s_set->album, album);
        free(text);
        if (st != 200) return trouble(st);
        if (!found) return "Immich has no album with that name";
    }
    int len = snprintf(body, sizeof body, "{\"size\":%d,\"type\":\"IMAGE\",\"visibility\":\"timeline\"", PHOTOS);
    if (*album) len += snprintf(body + len, sizeof body - len, ",\"albumIds\":[\"%s\"]", album);
    snprintf(body + len, sizeof body - len, "}");
    snprintf(url, sizeof url, "%s/api/search/random", base);
    int st = fetch(url, s_set->immich_key, body, &text);
    if (st == 200) *n = photo_list(text, list, PHOTOS);
    free(text);
    if (st != 200) return trouble(st);
    return *n < 0 ? trouble(0) : *n ? NULL : "Immich found no photos to show";
}

static void photo_task(void *arg)
{
    static photo_id_t list[PHOTOS];
    char base[128], album[40] = "", url[260];
    uint16_t *px[2] = {heap_caps_malloc(PHOTO_BYTES, MALLOC_CAP_SPIRAM), heap_caps_malloc(PHOTO_BYTES, MALLOC_CAP_SPIRAM)};
    int n = 0, at = 0, back = 0, bad = 0;
    bool ready = false;     // px[back] holds the next one
    int64_t shown = 0;
    if (!px[0] || !px[1]) {
        show_photo(NULL, "Not enough memory left for photos");
        vTaskSuspend(NULL);  // not deleted, since a tap still looks for this task
    }
    snprintf(base, sizeof base, "%s%s", strncmp(s_set->immich, "https://", 8) ? "http://" : "", s_set->immich);
    show_photo(NULL, NULL);
    for (;;) {
        while (!ui_photos_wanted() || !s_online) sleep_ms(200);
        // The next picture is made while this one is showing, so a change is instant.
        const char *problem = NULL;
        if (!ready) {
            if (at >= n) at = n = 0, problem = ask_for_photos(base, album, list, &n);
            if (!problem) {
                esp_http_client_handle_t h;
                snprintf(url, sizeof url, "%s/api/assets/%s/thumbnail?size=preview", base, list[at++].id);
                int st = begin(&h, url, s_set->immich_key, NULL);
                photo_result_t r = PHOTO_CUT_SHORT;
                if (st >= 0) {
                    int64_t began = esp_timer_get_time();
                    if (st == 200) r = photo_from_jpeg(read_photo, h, px[back]);
                    end(h);
                    ESP_LOGI(TAG, "Photo: status %d, result %d, %d ms", st, r, (int)((esp_timer_get_time() - began) / 1000));
                }
                ready = r == PHOTO_OK;
                bad = ready ? 0 : bad + 1;
                if (!ready && bad < 5) continue;  // one odd picture isn't worth a word
                if (!ready) problem = st == 200 && r == PHOTO_NOT_PLAIN_JPEG ? "Set Immich's preview images to JPEG, not progressive" : trouble(st);
            }
        }
        if (problem) {
            ESP_LOGW(TAG, "%s", problem);
            show_photo(NULL, problem);
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(PHOTO_AGAIN_MS));
            continue;
        }
        int left = shown ? PHOTO_MS - (int)((esp_timer_get_time() - shown) / 1000) : 0;
        if (left > 0) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(left));  // a tap ends the wait
        show_photo(px[back], NULL);
        shown = esp_timer_get_time();
        back = !back, ready = false;
    }
}

void extras_start(const settings_t *s, SemaphoreHandle_t ui_lock)
{
    s_set = s, s_ui = ui_lock;
    // Neither writes to flash, so their stacks can be in the large memory.
    if (*s->town) xTaskCreatePinnedToCoreWithCaps(weather_task, "weather", 10240, NULL, 2, NULL, 0, MALLOC_CAP_SPIRAM);
    if (*s->immich && *s->immich_key) {
        xTaskCreatePinnedToCoreWithCaps(photo_task, "photos", 10240, NULL, 1, &s_photo_task, 0, MALLOC_CAP_SPIRAM);
        ui_on_next_photo(next_photo);
    }
    if (*s->joplin) joplin_start(s, ui_lock);
}
