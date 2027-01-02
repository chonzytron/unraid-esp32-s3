// Runs the dashboard's real screen and Unraid code on a PC, against a server on 127.0.0.1.
// usage: preview PORT KEY PAGE OUT.raw [ICON_DIR [POLLS [IGNORE]]]
// PAGE: stats drives containers usage alerts lost nowifi start setup, or "text" to print what was understood.
//       box:NAME shows one container, sure:NAME after its Stop button, busy:NAME while it stops, denied:NAME after a refusal.
//       start:NAME stop:NAME restart:NAME send the order to the server and print the result.
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "icons.h"
#include "photos.h"
#include "todos.h"
#include "ui.h"
#include "unraid.h"

static uint16_t fb[800 * 480];
static uint32_t ms;
static char s_reply[1 << 20];
static const char *s_key;

static uint32_t tick(void) { return ms; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) { (void)a; (void)px; lv_display_flush_ready(d); }

static int post(void *ctx, const char *body, const char **reply, int64_t *date)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(*(int *)ctx), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int s = socket(AF_INET, SOCK_STREAM, 0), n = 0, k, code = -1;
    if (connect(s, (struct sockaddr *)&a, sizeof a)) return close(s), -1;
    dprintf(s, "POST /graphql HTTP/1.0\r\nHost: x\r\nx-api-key: %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s", s_key, strlen(body), body);
    while ((k = read(s, s_reply + n, sizeof s_reply - 1 - n)) > 0) n += k;
    close(s);
    s_reply[n] = 0;
    sscanf(s_reply, "HTTP/%*s %d", &code);
    *reply = strstr(s_reply, "\r\n\r\n");
    *reply = *reply ? *reply + 4 : "";
    *date = getenv("FAKE_NOW") ? atoll(getenv("FAKE_NOW")) : time(NULL);
    return code;
}

static void load_icons(const char *dir, const model_t *m)
{
    for (int i = 0; i < m->n_containers; i++) {
        char p[400];
        const char *file = strrchr(m->containers[i].icon, '/');
        snprintf(p, sizeof p, "%s%s", dir, file ? file : "/none");
        FILE *f = fopen(p, "rb");
        if (!f) continue;
        static uint8_t png[1 << 20], px[ICON_BYTES];
        bool dark;
        size_t n = fread(png, 1, sizeof png, f);
        fclose(f);
        if (icon_from_png(png, n, px, &dark)) icons_put(m->containers[i].name, 1, px, dark);
    }
    ui_icons_changed();
}

static void print(const model_t *m, unraid_result_t r, const char *detail)
{
    printf("result %d detail '%s' level %d host '%s' version '%s' array '%s' %.1f/%.1f TB\n", r, detail, m->level, m->host, m->version, m->array_state, m->array_free_tb, m->array_tb);
    for (int i = 0; i < m->n_issues; i++) printf("issue %d %s\n", m->issues[i].level, m->issues[i].text);
    for (int i = 0; i < m->n_drives; i++) {
        const drive_t *d = &m->drives[i];
        printf("drive %s|%s|%s|%s temp %d used %d size %.1f\n", d->name, d->label, d->model, d->state, d->temp, d->used_pct, d->size_tb);
    }
    printf("cpu %d%% %dC ram %d%% net %d %.0f/%.0f ups %d check %d '%s' %.0f%% eta %d last ok %d\n", m->cpu_pct, m->cpu_temp, m->ram_pct, m->have_net, m->net_rx, m->net_tx,
           m->have_ups, m->check_active, m->check_name, m->check_pct, m->check_eta, m->last_check_ok);
    int icons = 0;
    for (int i = 0; i < m->n_containers; i++) icons += *m->containers[i].icon != 0;
    printf("containers %d: %d of %d running, %d icon addresses, first %s (%s)\n", m->have_containers, m->containers_running, m->containers_total, icons, m->containers[0].name, m->containers[0].state);
    for (int i = 0; i < m->n_notes; i++) printf("note %d %s | %s\n", m->notes[i].level, m->notes[i].text, m->notes[i].detail);
}

// Made-up figures in the form Unraid streams them, through the real reader
static void fake_usage(const model_t *m)
{
    static usage_t list[MAX_CONTAINERS];
    int n = 0;
    for (int i = 0; i < m->n_containers; i++) {
        char t[400];
        uint32_t h = 0;
        for (const char *p = m->containers[i].name; *p; p++) h = h * 33 + (uint8_t)*p;
        if (!m->containers[i].running) continue;
        double mb = 60 + h % 97 * (h % 97) * 0.35;
        snprintf(t, sizeof t, "{\"id\":\"1\",\"type\":\"next\",\"payload\":{\"data\":{\"dockerContainerStats\":{\"id\":\"srv:%s\",\"cpuPercent\":%.2f,\"memUsage\":\"%.*f%s / 31.2GiB\"}}}}",
                 m->containers[i].id, h % 53 * (h % 53) / 29.0, mb > 1024 ? 3 : 1, mb > 1024 ? mb / 1024 : mb, mb > 1024 ? "GiB" : "MiB");
        if (unraid_feed(t, &list[n]) == FEED_USAGE) n++;
    }
    ui_set_usage(USAGE_OK, list, n);
}

static int from_file(void *f, uint8_t *b, int n) { return (int)fread(b, 1, n, f); }

static void ignore_order(const char *id, act_t act) { (void)id; (void)act; }
static void ignore_todo(const char *id) { (void)id; }

static void press(lv_obj_t *o, const char *label)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *c = lv_obj_get_child(o, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        if (lv_obj_check_type(c, &lv_label_class) && !strcmp(lv_label_get_text(c), label) && lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) {
            lv_obj_send_event(o, LV_EVENT_SHORT_CLICKED, NULL);
            return;
        }
        press(c, label);
    }
}

static void swipes(void)  // where a trip round the pages, a list and a minute's rest lead
{
    extern void ui_test_step(int by);
    extern int ui_test_page(void);
    static const char *names[] = {"stats", "containers", "usage", "weather", "photos", "todos", "calendar", "drives", "alerts", "box"};
    printf("starts on %s, forward:", names[ui_test_page()]);
    for (int i = 0; i < 9; i++) ui_test_step(1), printf(" %s", names[ui_test_page()]);
    for (int i = 0; i < 9; i++) ui_test_step(-1);
    printf(". back on %s", names[ui_test_page()]);
    ui_test_step(1), ui_test_step(1);
    int at = ui_test_page();
    ui_show_page(PAGE_ALERTS), ui_test_step(-1);
    printf(". alerts return %s", ui_test_page() == at ? "right" : "WRONG");
    ui_show_page(PAGE_CONTAINERS), ms += 70000, ui_tick();
    printf(". rests on %s\n", names[ui_test_page()]);
}

static const container_t *container(const model_t *m, const char *name)
{
    for (int i = 0; i < m->n_containers; i++)
        if (!strcmp(m->containers[i].name, name)) return &m->containers[i];
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc < 5) return 2;
    int port = atoi(argv[1]), polls = argc > 6 ? atoi(argv[6]) : 95;
    const char *page = argv[3];
    s_key = argv[2];
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(800, 480);
    lv_display_set_buffers(d, fb, NULL, sizeof fb, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    ui_init();
    ui_set_order(getenv("ORDER"));
    if (strcmp(page, "noweather")) {
        static char json[8192];
        weather_t w;
        const char *path = getenv("WEATHER");
        FILE *f = path ? fopen(path, "r") : NULL;
        if (f) json[fread(json, 1, sizeof json - 1, f)] = 0, fclose(f);
        if (path) ui_set_weather(getenv("PLACE") ? getenv("PLACE") : "Sydney, New South Wales", weather_read(json, &w) ? &w : NULL, NULL);
    }
    if (strcmp(page, "notodos")) {
        todo_t list[4] = {
            {.id = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", .title = "Buy milk", .due = 0},
            {.id = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", .title = "Pay the electricity bill", .due = 0},
            {.id = "cccccccccccccccccccccccccccccccc", .title = "Book the car service", .due = 0},
            {.id = "dddddddddddddddddddddddddddddddd", .title = "Water the plants", .due = 0},
        };
        int64_t now = (getenv("FAKE_NOW") ? atoll(getenv("FAKE_NOW")) : time(NULL)) * 1000;
        list[0].due = now - 3600000;
        list[1].due = now + 3600000;
        list[2].due = now + 3 * 86400000LL;
        todos_sort(list, 4);
        ui_set_todos(list, 4, NULL);
        if (!strcmp(page, "todos-empty")) ui_set_todos(NULL, 0, NULL);
        if (!strcmp(page, "todos-problem")) ui_set_todos(NULL, 0, "Can't reach Joplin");
    }
    if (getenv("PHOTO")) {
        static uint16_t px[PHOTO_W * PHOTO_H];
        FILE *f = fopen(getenv("PHOTO"), "rb");
        int e = f ? photo_from_jpeg(from_file, f, px) : -1;
        if (f) fclose(f);
        ui_set_photo(e == PHOTO_OK ? px : NULL, e == PHOTO_OK ? NULL : "Can't show that one");
    }
    unraid_t *u = unraid_new(post, &port, argc > 7 ? argv[7] : "");
    unraid_result_t r = UNRAID_OK;
    for (int i = 0; i < polls && strcmp(page, "start"); i++) {
        r = unraid_poll(u, ms += 5000);
        if (r == UNRAID_OK) ui_set_model(unraid_model(u));
        else ui_set_link(r == UNRAID_NO_REPLY ? LINK_NO_SERVER : r == UNRAID_KEY_REFUSED ? LINK_KEY_REFUSED : r == UNRAID_DENIED ? LINK_DENIED : r == UNRAID_HTTPS ? LINK_HTTPS : LINK_NOT_API, "192.168.1.10", "");
        if (unraid_icons_due(u) && argc > 5) load_icons(argv[5], unraid_model(u));
        if (polls > 200 && i % 9 == 0) ui_show_page(i / 9 % 9), fake_usage(unraid_model(u));
        lv_timer_handler();
    }
    if (!strcmp(page, "text")) return print(unraid_model(u), r, unraid_detail(u)), free(u), 0;
    ui_set_connection("Wi-Fi signal good (-58 dBm)", true, "2 drops since the screen started\n9:41 for 48 s: it is on, but its API is not answering\n2:14 for 15 s: the router stopped finding it by name");
    const char *colon = strchr(page, ':');
    const container_t *c = colon ? container(unraid_model(u), colon + 1) : NULL;
    if (colon && !c) return puts("no such container"), 1;
    if (c && (!strncmp(page, "start:", 6) || !strncmp(page, "stop:", 5) || !strncmp(page, "restart:", 8))) {
        r = unraid_control(u, c->id, page[2] == 'a' ? ACT_START : page[2] == 'o' ? ACT_STOP : ACT_RESTART);
        printf("order %d '%s', ", r, unraid_detail(u));
        r = unraid_poll(u, ms += 5000);
        c = container(unraid_model(u), colon + 1);
        return printf("then %d %s\n", r, c ? c->state : "gone"), free(u), 0;
    }
    ui_on_control(ignore_order);
    ui_on_todo(ignore_todo);
    fake_usage(unraid_model(u));
    if (!strcmp(page, "swipes")) return swipes(), free(u), 0;
    ui_show_page(!strcmp(page, "drives") ? PAGE_DRIVES : !strcmp(page, "containers") ? PAGE_CONTAINERS : !strcmp(page, "alerts") ? PAGE_ALERTS : !strcmp(page, "usage") ? PAGE_USAGE : !strcmp(page, "weather") ? PAGE_WEATHER : !strcmp(page, "photos") ? PAGE_PHOTOS : !strcmp(page, "calendar") ? PAGE_CALENDAR : !strcmp(page, "todos") || !strcmp(page, "todos-empty") || !strcmp(page, "todos-problem") || !strcmp(page, "todos-tick") ? PAGE_TODOS : PAGE_STATS);
    if (!strcmp(page, "todos-tick")) press(lv_screen_active(), "Buy milk");
    if (c) ui_show_container(c->name);
    if (c && *page != 'b' && *page) press(lv_screen_active(), "Stop");
    if (c && *page == 'd') press(lv_screen_active(), "Stop"), ui_control_done("This key can only read. The README says how to change it.");
    if (c && !strncmp(page, "busy", 4)) press(lv_screen_active(), "Stop"), press(lv_screen_active(), "Stop");
    if (!strcmp(page, "lost")) ui_set_link(LINK_NO_SERVER, "192.168.1.10", "it is on, but its API is not answering");
    if (!strcmp(page, "nowifi")) ui_set_link(LINK_NO_WIFI, "192.168.1.10", "");
    if (!strcmp(page, "setup")) ui_show_setup("Unraid-Dash-4F2A", "k7mw3xpt", "http://192.168.4.1");
    lv_display_trigger_activity(NULL);
    for (int i = 0; i < 20; i++) ms += 40, ui_tick(), lv_timer_handler();
    FILE *f = fopen(argv[4], "wb");
    fwrite(fb, 1, sizeof fb, f);
    fclose(f);
    free(u);
    return 0;
}
