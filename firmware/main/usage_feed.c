#include "usage_feed.h"
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_transport_ssl.h"
#include "esp_transport_tcp.h"
#include "esp_transport_ws.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "ui.h"
#include "unraid.h"

#define MESSAGE_MAX 4096
#define SHOW_MS 2000
#define QUIET_MS 30000   // with no figures for this long, start again
#define KEEP_MS 15000    // a container that has gone quiet has stopped
#define AGAIN_MS 5000

static const char *TAG = "usage";
static const char *s_server, *s_key;
static SemaphoreHandle_t s_ui;
static usage_t *s_list;
static int s_n;

static uint32_t ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void show(usage_state_t state)
{
    int n = 0;
    for (int i = 0; i < s_n; i++)
        if (ms() - s_list[i].at < KEEP_MS) s_list[n++] = s_list[i];
    s_n = n;
    xSemaphoreTake(s_ui, portMAX_DELAY);
    ui_set_usage(state, s_list, s_n);
    xSemaphoreGive(s_ui);
}

static void keep(const usage_t *u)
{
    int i = 0;
    while (i < s_n && strcmp(s_list[i].id, u->id)) i++;
    if (i == MAX_CONTAINERS) return;
    bool fresh = i == s_n;
    if (fresh) s_n++, s_list[i] = *u;
    else s_list[i].cpu += 0.4f * (u->cpu - s_list[i].cpu), s_list[i].gb = u->gb;  // steadied, so the order doesn't jump about
    s_list[i].at = ms();
}

static bool say(esp_transport_handle_t ws, const char *text)
{
    char *copy = strdup(text);  // it scrambles the text where it stands, as WebSocket requires, so never hand it a constant
    bool ok = copy && esp_transport_ws_send_raw(ws, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN, copy, strlen(copy), 5000) >= 0;
    free(copy);
    return ok;
}

static bool say_hello(esp_transport_handle_t ws)
{
    cJSON *o = cJSON_CreateObject(), *p = cJSON_AddObjectToObject(o, "payload");
    cJSON_AddStringToObject(o, "type", "connection_init");
    cJSON_AddStringToObject(p, "x-api-key", s_key);
    char *t = cJSON_PrintUnformatted(o);
    bool ok = t && say(ws, t);
    cJSON_free(t);
    cJSON_Delete(o);
    return ok;
}

// One whole message into buf. Returns its length, 0 when nothing came in time, or -1 when the connection has ended.
static int hear(esp_transport_handle_t ws, char *buf)
{
    int n = 0;
    for (;;) {
        int k = esp_transport_read(ws, buf + n, MESSAGE_MAX - 1 - n, n ? 5000 : 500);
        if (k < 0 || (n && !k)) return -1;
        if (!k) return 0;
        n += k;
        if (n >= esp_transport_ws_get_read_payload_len(ws) && esp_transport_ws_get_fin_flag(ws)) break;
        if (n >= MESSAGE_MAX - 1) return -1;
    }
    buf[n] = 0;
    return n;
}

// Listens until the page closes. Returns what went wrong, or USAGE_OK.
static usage_state_t follow(esp_transport_handle_t ws, char *buf)
{
    uint32_t heard = ms(), shown = ms();
    if (!say_hello(ws)) return USAGE_FAILED;
    while (ui_usage_wanted()) {
        usage_t u;
        int n = hear(ws, buf);
        if (n < 0 || ms() - heard > QUIET_MS) return USAGE_FAILED;
        feed_t f = n ? unraid_feed(buf, &u) : FEED_OTHER;
        if (f == FEED_TOO_OLD) return USAGE_TOO_OLD;
        if (f == FEED_REFUSED) {
            ESP_LOGW(TAG, "Unraid refused: %.200s", buf);
            return USAGE_FAILED;
        }
        if (f == FEED_READY && !say(ws, "{\"id\":\"1\",\"type\":\"subscribe\",\"payload\":{\"query\":\"" USAGE_QUERY "\"}}")) return USAGE_FAILED;
        if (f == FEED_PING && !say(ws, "{\"type\":\"pong\"}")) return USAGE_FAILED;
        if (f == FEED_USAGE) keep(&u), heard = ms();
        if (s_n && ms() - shown > SHOW_MS) show(USAGE_OK), shown = ms();
    }
    return USAGE_OK;
}

static void usage_task(void *arg)
{
    char host[112], *buf = heap_caps_malloc(MESSAGE_MAX, MALLOC_CAP_SPIRAM);
    bool tls = !strncmp(s_server, "https://", 8);
    strlcpy(host, s_server + (tls ? 8 : 0), sizeof host);
    host[strcspn(host, "/")] = 0;
    char *colon = strrchr(host, ':');
    int port = colon ? atoi(colon + 1) : tls ? 443 : 80;
    if (colon) *colon = 0;
    assert(buf);
    for (;;) {
        while (!ui_usage_wanted()) vTaskDelay(pdMS_TO_TICKS(200));
        show(USAGE_WAITING);
        esp_transport_handle_t wire = tls ? esp_transport_ssl_init() : esp_transport_tcp_init();
        esp_transport_handle_t ws = wire ? esp_transport_ws_init(wire) : NULL;
        usage_state_t end = USAGE_FAILED;
        if (ws) {
            if (tls) esp_transport_ssl_crt_bundle_attach(wire, esp_crt_bundle_attach);
            const esp_transport_ws_config_t c = {.ws_path = "/graphql", .sub_protocol = "graphql-transport-ws"};
            esp_transport_ws_set_config(ws, &c);
            if (esp_transport_connect(ws, host, port, 10000) >= 0 && esp_transport_ws_get_upgrade_request_status(ws) == 101) end = follow(ws, buf);
            else ESP_LOGW(TAG, "No stream, status %d", esp_transport_ws_get_upgrade_request_status(ws));
            esp_transport_close(ws);
        }
        if (ws) esp_transport_destroy(ws);
        if (wire) esp_transport_destroy(wire);
        if (end == USAGE_OK) continue;
        s_n = 0;
        show(end);
        for (int i = 0; i < AGAIN_MS / 200 && ui_usage_wanted(); i++) vTaskDelay(pdMS_TO_TICKS(200));
        while (end == USAGE_TOO_OLD && ui_usage_wanted()) vTaskDelay(pdMS_TO_TICKS(200));
    }
}

void usage_feed_start(const char *server, const char *key, SemaphoreHandle_t ui_lock)
{
    s_server = server, s_key = key, s_ui = ui_lock;
    s_list = heap_caps_calloc(MAX_CONTAINERS, sizeof *s_list, MALLOC_CAP_SPIRAM);
    assert(s_list);
    // Its stack is in the large memory, since the small one is nearly full. This task never writes to flash.
    xTaskCreatePinnedToCoreWithCaps(usage_task, "usage", 10240, NULL, 2, NULL, 0, MALLOC_CAP_SPIRAM);
}
