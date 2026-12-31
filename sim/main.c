// Runs the dashboard's real screen and Unraid code on a PC, against a server on 127.0.0.1.
// usage: preview PORT KEY PAGE OUT.raw [ICON_DIR [POLLS [IGNORE]]]
// PAGE: stats drives containers alerts lost nowifi start setup, or "text" to print what was understood
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "icons.h"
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
    unraid_t *u = unraid_new(post, &port, argc > 7 ? argv[7] : "");
    unraid_result_t r = UNRAID_OK;
    for (int i = 0; i < polls && strcmp(page, "start"); i++) {
        r = unraid_poll(u, ms += 5000);
        if (r == UNRAID_OK) ui_set_model(unraid_model(u));
        else ui_set_link(r == UNRAID_NO_REPLY ? LINK_NO_SERVER : r == UNRAID_KEY_REFUSED ? LINK_KEY_REFUSED : r == UNRAID_DENIED ? LINK_DENIED : r == UNRAID_HTTPS ? LINK_HTTPS : LINK_NOT_API, "192.168.1.10");
        if (unraid_icons_due(u) && argc > 5) load_icons(argv[5], unraid_model(u));
        if (polls > 200 && i % 7 == 0) ui_show_page(i / 7 % 4);
        lv_timer_handler();
    }
    if (!strcmp(page, "text")) return print(unraid_model(u), r, unraid_detail(u)), free(u), 0;
    ui_set_connection("Wi-Fi signal good (-58 dBm)", true, "2 drops since the screen started. Last: 2:14 for 48 s, no answer in 10 s");
    ui_show_page(!strcmp(page, "drives") ? PAGE_DRIVES : !strcmp(page, "containers") ? PAGE_CONTAINERS : !strcmp(page, "alerts") ? PAGE_ALERTS : PAGE_STATS);
    if (!strcmp(page, "lost")) ui_set_link(LINK_NO_SERVER, "192.168.1.10");
    if (!strcmp(page, "nowifi")) ui_set_link(LINK_NO_WIFI, "192.168.1.10");
    if (!strcmp(page, "setup")) ui_show_setup("Unraid-Dash-4F2A", "k7mw3xpt", "http://192.168.4.1");
    lv_display_trigger_activity(NULL);
    for (int i = 0; i < 20; i++) ms += 40, ui_tick(), lv_timer_handler();
    FILE *f = fopen(argv[4], "wb");
    fwrite(fb, 1, sizeof fb, f);
    fclose(f);
    free(u);
    return 0;
}
