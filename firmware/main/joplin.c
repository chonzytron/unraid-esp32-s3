#include "joplin.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "todos.h"
#include "ui.h"

#define TODO_MS 30000
#define TODO_AGAIN_MS 8000
#define TEXT_MAX (256 * 1024)
#define NOTE_MAX (64 * 1024)
#define NOTE_SCAN 400  // notes looked at on Joplin Server in one go
#define TODO_HOLD 64

static const char *TAG = "joplin";
static const settings_t *s_set;
static SemaphoreHandle_t s_ui;
static volatile bool s_online;
static TaskHandle_t s_task;
static char s_tick[40];  // the to-do a tap asked to finish
typedef enum { JOPLIN_UNKNOWN, JOPLIN_DATA, JOPLIN_SERVER } joplin_kind_t;
static joplin_kind_t s_kind;
static char s_session[80];
static int64_t s_now_ms;

void joplin_online(bool online) { s_online = online; }

static void sleep_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

static void show(const todo_t *list, int n, const char *problem)
{
    xSemaphoreTake(s_ui, portMAX_DELAY);
    ui_set_todos(list, n, problem);
    xSemaphoreGive(s_ui);
}

static void done(const char *problem)
{
    xSemaphoreTake(s_ui, portMAX_DELAY);
    ui_todo_done(problem);
    xSemaphoreGive(s_ui);
}

static void on_tick(const char *id)
{
    strlcpy(s_tick, id, sizeof s_tick);
    if (s_task) xTaskNotifyGive(s_task);
}

// "Thu, 31 Dec 2026 02:40:00 GMT" to UTC milliseconds.
static int64_t parse_date(const char *s)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4];
    int d, y, h, m, sec;
    if (sscanf(s, "%*3s, %d %3s %d %d:%d:%d", &d, mon, &y, &h, &m, &sec) != 6) return 0;
    const char *at = strstr(months, mon);
    if (!at) return 0;
    int mo = (at - months) / 3 + 1;
    y -= mo <= 2;
    int64_t days = 365LL * y + y / 4 - y / 100 + y / 400 + (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1 - 719468;
    return (days * 86400 + h * 3600 + m * 60 + sec) * 1000;
}

static void url_add(char *url, size_t cap, const char *s)
{
    size_t n = strlen(url);
    for (; *s && n + 4 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (isalnum(c) || strchr("-_.~", c)) url[n++] = (char)c, url[n] = 0;
        else n += snprintf(url + n, cap - n, "%%%02X", c);
    }
}

static void json_add(char *out, size_t cap, const char *s)
{
    size_t n = strlen(out);
    for (; *s && n + 2 < cap; s++) {
        if (*s == '"' || *s == '\\') out[n++] = '\\';
        if ((unsigned char)*s >= 32) out[n++] = *s;
        out[n] = 0;
    }
}

typedef struct { int64_t date; } http_t;

static esp_err_t on_http(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "Date"))
        ((http_t *)e->user_data)->date = parse_date(e->header_value);
    return ESP_OK;
}

// method: GET, POST or PUT. body: NULL for none. Returns the status, or -1. *text always needs freeing.
static int request(const char *url, const char *method, const char *auth, const char *ctype, const char *body, int body_len, char **text, int cap)
{
    http_t info = {0};
    esp_http_client_handle_t h;
    char *out = *text = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    int n = 0, k, st = -1;
    if (!out) {
        *text = calloc(1, 1);
        return -1;
    }
    out[0] = 0;
    const esp_http_client_config_t c = {
        .url = url, .timeout_ms = 15000, .buffer_size = 2048, .buffer_size_tx = 2048, .user_agent = "unraid-esp32-dashboard",
        .crt_bundle_attach = esp_crt_bundle_attach, .disable_auto_redirect = true, .max_authorization_retries = -1,
        .event_handler = on_http, .user_data = &info,
    };
    h = esp_http_client_init(&c);
    if (!h) return -1;
    if (!strcmp(method, "POST")) esp_http_client_set_method(h, HTTP_METHOD_POST);
    else if (!strcmp(method, "PUT")) esp_http_client_set_method(h, HTTP_METHOD_PUT);
    if (auth) esp_http_client_set_header(h, "X-API-AUTH", auth);
    if (ctype) esp_http_client_set_header(h, "Content-Type", ctype);
    if (esp_http_client_open(h, body_len) == ESP_OK && (!body_len || esp_http_client_write(h, body, body_len) == body_len) &&
        esp_http_client_fetch_headers(h) >= 0) {
        st = esp_http_client_get_status_code(h);
        while (n < cap - 1 && (k = esp_http_client_read(h, out + n, cap - 1 - n)) > 0) n += k;
        out[n] = 0;
    }
    if (info.date) s_now_ms = info.date;
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    return st;
}

static void base_url(char *base, size_t cap)
{
    snprintf(base, cap, "%s%s", strncmp(s_set->joplin, "https://", 8) ? "http://" : "", s_set->joplin);
}

static const char *data_trouble(int st)
{
    return st == 403 ? "Joplin refused the token" : st < 0 ? "Can't reach Joplin" : "Joplin didn't answer as expected";
}

static const char *server_trouble(int st)
{
    return st == 403 ? "Joplin refused the email or password" : st < 0 ? "Can't reach Joplin" : "Joplin didn't answer as expected";
}

static int detect(char *base)
{
    char url[180], *text;
    int st;
    snprintf(url, sizeof url, "%s/ping", base);
    st = request(url, "GET", NULL, NULL, NULL, 0, &text, 256);
    if (st == 200 && strstr(text, "JoplinClipperServer")) {
        free(text);
        return JOPLIN_DATA;
    }
    free(text);
    snprintf(url, sizeof url, "%s/api/ping", base);
    st = request(url, "GET", NULL, NULL, NULL, 0, &text, 512);
    bool server = st == 200 && strstr(text, "\"status\"");
    free(text);
    return server ? JOPLIN_SERVER : JOPLIN_UNKNOWN;
}

static const char *login(char *base)
{
    char url[180], body[280] = "{\"email\":\"", *text;
    int st;
    json_add(body, sizeof body, s_set->joplin_user);
    strncat(body, "\",\"password\":\"", sizeof body - strlen(body) - 1);
    json_add(body, sizeof body, s_set->joplin_key);
    strncat(body, "\"}", sizeof body - strlen(body) - 1);
    snprintf(url, sizeof url, "%s/api/sessions", base);
    st = request(url, "POST", NULL, "application/json", body, (int)strlen(body), &text, 2048);
    bool ok = st == 200 && todo_session(text, s_session);
    free(text);
    memset(body, 0, sizeof body);
    if (ok) return NULL;
    s_session[0] = 0;
    return server_trouble(st == 200 ? 0 : st);
}

static int keep(todo_t *all, int n, const todo_t *t)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(all[i].id, t->id)) return n;
    if (n < TODO_HOLD) all[n++] = *t;
    return n;
}

static const char *load_data(char *base, todo_t *all, int *n)
{
    char url[400], *text;
    int page = 1;
    *n = 0;
    if (!*s_set->joplin_key) return "Joplin needs its Web Clipper token";
    for (;;) {
        bool more = false;
        todo_t got[TODO_HOLD];
        int k, st;
        snprintf(url, sizeof url, "%s/search?query=", base);
        url_add(url, sizeof url, "type:todo iscompleted:0");
        snprintf(url + strlen(url), sizeof url - strlen(url),
                 "&fields=id,title,is_todo,todo_completed,todo_due&limit=100&page=%d&token=", page);
        url_add(url, sizeof url, s_set->joplin_key);
        st = request(url, "GET", NULL, NULL, NULL, 0, &text, TEXT_MAX);
        k = st == 200 ? todos_from_search(text, got, TODO_HOLD, &more) : -1;
        free(text);
        if (k < 0) return data_trouble(st);
        for (int i = 0; i < k; i++) *n = keep(all, *n, &got[i]);
        if (!more || *n >= TODO_HOLD || page >= 5) break;
        page++;
    }
    todos_sort(all, *n);
    if (*n > MAX_TODOS) *n = MAX_TODOS;
    return NULL;
}

static const char *load_server(char *base, todo_t *all, int *n)
{
    char url[360], cursor[240] = "", *text, names[100][40];
    int seen = 0, pages = 0;
    bool more = true, any_plain = false, any_locked = false;
    *n = 0;
    if (!*s_set->joplin_user || !*s_set->joplin_key) return "Joplin Server needs the account email and password";
    if (!*s_session) {
        const char *problem = login(base);
        if (problem) return problem;
    }
    while (more && pages < 8 && seen < NOTE_SCAN) {
        int k, st;
        snprintf(url, sizeof url, "%s/api/items/root:/:/children?limit=100", base);
        if (*cursor) {
            strncat(url, "&cursor=", sizeof url - strlen(url) - 1);
            url_add(url, sizeof url, cursor);
        }
        st = request(url, "GET", s_session, NULL, NULL, 0, &text, TEXT_MAX);
        if (st == 403) {
            free(text);
            s_session[0] = 0;
            const char *problem = login(base);
            if (problem) return problem;
            continue;
        }
        k = st == 200 ? todo_note_names(text, names, 100, cursor, sizeof cursor, &more) : -1;
        free(text);
        if (k < 0) return server_trouble(st);
        pages++;
        for (int i = 0; i < k && seen < NOTE_SCAN; i++) {
            todo_t t;
            seen++;
            snprintf(url, sizeof url, "%s/api/items/root:/%s:/content", base, names[i]);
            st = request(url, "GET", s_session, NULL, NULL, 0, &text, NOTE_MAX);
            if (st != 200) {
                free(text);
                continue;
            }
            if (todo_encrypted(text)) any_locked = true;
            else {
                any_plain = true;
                if (todo_from_note(text, &t)) *n = keep(all, *n, &t);
            }
            free(text);
        }
    }
    if (!any_plain && any_locked) return "Joplin notes are encrypted. Turn encryption off, or use Joplin's Data API";
    todos_sort(all, *n);
    if (*n > MAX_TODOS) *n = MAX_TODOS;
    return NULL;
}

static const char *finish_data(char *base, const char *id)
{
    char url[280], body[64], *text;
    int st;
    snprintf(body, sizeof body, "{\"todo_completed\":%lld}", (long long)(s_now_ms > 0 ? s_now_ms : 1));
    snprintf(url, sizeof url, "%s/notes/%s?token=", base, id);
    url_add(url, sizeof url, s_set->joplin_key);
    st = request(url, "PUT", NULL, "application/json", body, (int)strlen(body), &text, 2048);
    free(text);
    return st == 200 ? NULL : data_trouble(st);
}

static const char *finish_server(char *base, const char *id)
{
    char url[220], bound[] = "----unraiddash", *text, *note, *body, head[220], tail[40];
    int st, n, head_n, tail_n;
    if (!*s_session) {
        const char *problem = login(base);
        if (problem) return problem;
    }
    snprintf(url, sizeof url, "%s/api/items/root:/%s.md:/content", base, id);
    st = request(url, "GET", s_session, NULL, NULL, 0, &text, NOTE_MAX);
    if (st != 200) {
        free(text);
        return server_trouble(st);
    }
    if (todo_encrypted(text)) {
        free(text);
        return "That to-do is encrypted, so the screen can't change it";
    }
    note = heap_caps_malloc(NOTE_MAX, MALLOC_CAP_SPIRAM);
    if (!note || !todo_complete_note(text, s_now_ms, note, NOTE_MAX)) {
        free(text);
        free(note);
        return "Joplin didn't answer as expected";
    }
    free(text);
    n = (int)strlen(note);
    head_n = snprintf(head, sizeof head, "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"%s.md\"\r\n"
                                         "Content-Type: application/octet-stream\r\n\r\n", bound, id);
    tail_n = snprintf(tail, sizeof tail, "\r\n--%s--\r\n", bound);
    body = heap_caps_malloc(head_n + n + tail_n, MALLOC_CAP_SPIRAM);
    if (!body) {
        free(note);
        return "Not enough memory left for Joplin";
    }
    memcpy(body, head, head_n);
    memcpy(body + head_n, note, n);
    memcpy(body + head_n + n, tail, tail_n);
    free(note);
    {
        char ctype[64];
        snprintf(ctype, sizeof ctype, "multipart/form-data; boundary=%s", bound);
        st = request(url, "PUT", s_session, ctype, body, head_n + n + tail_n, &text, 2048);
    }
    free(body);
    free(text);
    return st == 200 ? NULL : server_trouble(st);
}

static void joplin_task(void *arg)
{
    static todo_t list[TODO_HOLD];
    char base[128];
    int n = 0;
    bool have = false;
    base_url(base, sizeof base);
    show(NULL, 0, NULL);
    for (;;) {
        const char *problem = NULL;
        while (!s_online) sleep_ms(500);
        if (s_kind == JOPLIN_UNKNOWN) {
            s_kind = detect(base);
            if (s_kind == JOPLIN_UNKNOWN) problem = "Can't reach Joplin";
        }
        if (!problem && *s_tick) {
            char id[40];
            strcpy(id, s_tick);
            s_tick[0] = 0;
            problem = s_kind == JOPLIN_DATA ? finish_data(base, id) : s_kind == JOPLIN_SERVER ? finish_server(base, id) : "Can't reach Joplin";
            done(problem);
            problem = NULL;  // the list refresh below says if Joplin is still away
        }
        if (!problem && (ui_todos_wanted() || !have || *s_tick)) {
            problem = s_kind == JOPLIN_DATA ? load_data(base, list, &n) : s_kind == JOPLIN_SERVER ? load_server(base, list, &n) : "Can't reach Joplin";
            if (!problem) have = true, show(list, n, NULL);
        }
        if (problem) {
            ESP_LOGW(TAG, "%s", problem);
            if (s_kind == JOPLIN_UNKNOWN) s_kind = detect(base);
            show(have ? list : NULL, have ? n : 0, problem);
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(TODO_AGAIN_MS));
            continue;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ui_todos_wanted() ? TODO_MS : 1000));
    }
}

void joplin_start(const settings_t *s, SemaphoreHandle_t ui_lock)
{
    s_set = s, s_ui = ui_lock;
    ui_on_todo(on_tick);
    xTaskCreatePinnedToCoreWithCaps(joplin_task, "joplin", 12288, NULL, 2, &s_task, 0, MALLOC_CAP_SPIRAM);
}
