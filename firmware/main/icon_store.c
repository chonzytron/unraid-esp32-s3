#include "icon_store.h"
#include <string.h>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/task.h"
#include "icons.h"
#include "ui.h"

// One icon per 32 KB slot: the pixels, then a header written last, so a half-written slot is never used.
#define SLOT 0x8000
#define HEADER_AT 0x7000
#define MAX_SLOTS 128
#define MAGIC 0x314E4349
#define PNG_MAX (1024 * 1024)
#define KEEP_FREE (512 * 1024)      // PSRAM left alone for everything else
#define RETRY_MS (60 * 60 * 1000)   // for icons that couldn't be fetched

typedef struct { uint32_t magic, dark; uint64_t url; } header_t;
typedef struct { char name[40], url[200]; } want_t;
typedef struct { uint8_t *data; int len; bool too_big; } reply_t;

static const char *TAG = "icons";
static const esp_partition_t *s_part;
static uint64_t s_slot_url[MAX_SLOTS];
static int s_slots;
static SemaphoreHandle_t s_ui, s_lock;
static TaskHandle_t s_task;
static want_t *s_want, *s_work;
static int s_n_want;

static uint64_t hash(const char *s)  // FNV-1a
{
    uint64_t h = 14695981039346656037ULL;
    while (*s) h = (h ^ (uint8_t)*s++) * 1099511628211ULL;
    return h ? h : 1;
}

static bool load(uint64_t url, uint8_t *px, bool *dark)
{
    header_t h;
    for (int i = 0; i < s_slots; i++) {
        if (s_slot_url[i] != url) continue;
        if (esp_partition_read(s_part, i * SLOT + HEADER_AT, &h, sizeof h) || esp_partition_read(s_part, i * SLOT, px, ICON_BYTES)) return false;
        *dark = h.dark;
        return true;
    }
    return false;
}

static void save(uint64_t url, const uint8_t *px, bool dark, int n)
{
    // A free slot, or else one whose icon no container uses any more.
    int at = -1;
    for (int i = 0; i < s_slots && at < 0; i++) if (!s_slot_url[i]) at = i;
    for (int i = 0; i < s_slots && at < 0; i++) {
        bool used = false;
        for (int k = 0; k < n && !used; k++) used = hash(s_work[k].url) == s_slot_url[i];
        if (!used) at = i;
    }
    if (at < 0) return;
    const header_t h = {.magic = MAGIC, .dark = dark, .url = url};
    s_slot_url[at] = 0;
    if (esp_partition_erase_range(s_part, at * SLOT, SLOT) || esp_partition_write(s_part, at * SLOT, px, ICON_BYTES) ||
        esp_partition_write(s_part, at * SLOT + HEADER_AT, &h, sizeof h)) return;
    s_slot_url[at] = url;
}

static esp_err_t on_http(esp_http_client_event_t *e)
{
    reply_t *r = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_HEADER) r->len = 0, r->too_big = false;  // also drops the body of a redirect
    else if (e->event_id == HTTP_EVENT_ON_DATA) {
        if (r->len + e->data_len > PNG_MAX) r->too_big = true;
        else memcpy(r->data + r->len, e->data, e->data_len), r->len += e->data_len;
    }
    return ESP_OK;
}

static bool download(const char *url, uint8_t *px, bool *dark)
{
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return false;
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < PNG_MAX + KEEP_FREE) return false;
    reply_t r = {.data = heap_caps_malloc(PNG_MAX, MALLOC_CAP_SPIRAM)};
    if (!r.data) return false;
    const esp_http_client_config_t c = {
        .url = url, .timeout_ms = 10000, .buffer_size = 4096, .buffer_size_tx = 4096, .max_redirection_count = 5,
        .user_agent = "unraid-esp32-dashboard", .crt_bundle_attach = esp_crt_bundle_attach, .event_handler = on_http, .user_data = &r,
    };
    esp_http_client_handle_t h = esp_http_client_init(&c);
    esp_err_t e = h ? esp_http_client_perform(h) : ESP_FAIL;
    int code = h ? esp_http_client_get_status_code(h) : 0;
    if (h) esp_http_client_cleanup(h);
    bool ok = e == ESP_OK && code == 200 && !r.too_big && icon_from_png(r.data, r.len, px, dark);
    heap_caps_free(r.data);
    return ok;
}

static void icon_task(void *arg)
{
    uint8_t *px = heap_caps_malloc(ICON_BYTES, MALLOC_CAP_SPIRAM);
    TickType_t wait = portMAX_DELAY;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, wait);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        int n = s_n_want, missing = 0;
        memcpy(s_work, s_want, n * sizeof *s_work);
        xSemaphoreGive(s_lock);
        // Twice through: everything already on the board first, then the downloads.
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < n; i++) {
                bool dark, got;
                if (!*s_work[i].url) continue;
                uint64_t u = hash(s_work[i].url);
                xSemaphoreTake(s_ui, portMAX_DELAY);
                bool have = icons_current(s_work[i].name, u);
                xSemaphoreGive(s_ui);
                if (have) continue;
                got = load(u, px, &dark);  // on the second time through, another container may have fetched the same picture
                if (!got && pass) {
                    got = download(s_work[i].url, px, &dark);
                    if (got) save(u, px, dark, n);
                    else {
                        missing++;
                        ESP_LOGW(TAG, "No usable PNG for %s", s_work[i].name);
                    }
                }
                if (!got) continue;
                xSemaphoreTake(s_ui, portMAX_DELAY);
                if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > KEEP_FREE && icons_put(s_work[i].name, u, px, dark)) ui_icons_changed();
                xSemaphoreGive(s_ui);
            }
        }
        wait = missing ? pdMS_TO_TICKS(RETRY_MS) : portMAX_DELAY;
    }
}

void icon_store_start(SemaphoreHandle_t ui_lock)
{
    s_ui = ui_lock;
    s_lock = xSemaphoreCreateMutex();
    s_want = heap_caps_calloc(MAX_CONTAINERS, sizeof *s_want, MALLOC_CAP_SPIRAM);
    s_work = heap_caps_calloc(MAX_CONTAINERS, sizeof *s_work, MALLOC_CAP_SPIRAM);
    assert(s_lock && s_want && s_work);
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "icons");
    s_slots = s_part ? s_part->size / SLOT : 0;
    if (s_slots > MAX_SLOTS) s_slots = MAX_SLOTS;
    for (int i = 0; i < s_slots; i++) {
        header_t h;
        if (esp_partition_read(s_part, i * SLOT + HEADER_AT, &h, sizeof h) == ESP_OK && h.magic == MAGIC) s_slot_url[i] = h.url;
    }
    xTaskCreatePinnedToCore(icon_task, "icons", 10240, NULL, 2, &s_task, 0);
}

void icon_store_want(const model_t *m)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_n_want = m->n_containers;
    for (int i = 0; i < s_n_want; i++) {
        strlcpy(s_want[i].name, m->containers[i].name, sizeof s_want[i].name);
        strlcpy(s_want[i].url, m->containers[i].icon, sizeof s_want[i].url);
    }
    xSemaphoreGive(s_lock);
    xTaskNotifyGive(s_task);
}
