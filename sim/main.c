// Draws the real dashboard screens on a PC and saves them as raw RGB565, no window needed.
// usage: preview PAGE STATUS.json OUT.raw     PAGE: overview drives containers alerts lost nowifi start setup
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"

static uint16_t fb[800 * 480];
static uint32_t ms;
static uint32_t tick(void) { return ms; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) { (void)a; (void)px; lv_display_flush_ready(d); }

int main(int argc, char **argv)
{
    if (argc < 4) return 2;
    int soak = argc > 4 ? atoi(argv[4]) : 0;  // optional: this many extra updates, to look for leaks
    static char json[65536];
    static model_t m;
    FILE *f = fopen(argv[2], "rb");
    if (!f || !fread(json, 1, sizeof json - 1, f)) return 3;
    fclose(f);
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(800, 480);
    lv_display_set_buffers(d, fb, NULL, sizeof fb, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    ui_init();
    const char *p = argv[1];
    if (strcmp(p, "start")) {
        if (!model_parse(json, &m)) { fprintf(stderr, "status not understood\n"); return 4; }
        ui_set_model(&m);
        ui_set_model(&m);  // a second update must change nothing
    }
    if (!strcmp(p, "drives")) ui_show_page(PAGE_DRIVES);
    if (!strcmp(p, "containers")) ui_show_page(PAGE_CONTAINERS);
    if (!strcmp(p, "alerts")) ui_show_page(PAGE_ALERTS);
    if (!strcmp(p, "lost")) ui_set_link(LINK_NO_SERVER, "192.168.1.10:8788");
    if (!strcmp(p, "nowifi")) ui_set_link(LINK_NO_WIFI, "192.168.1.10:8788");
    if (!strcmp(p, "setup")) ui_show_setup("Unraid-Dash-4F2A", "k7mw3xpt", "http://192.168.4.1");
    for (int i = 0; i < 20; i++) { ms += 40; ui_tick(); lv_timer_handler(); }
    for (int i = 0; i < soak; i++) {
        m.drives[i % m.n_drives].temp = 30 + i % 20;
        ui_set_model(&m);
        if (i % 7 == 0) ui_show_page(i / 7 % 4);
        ms += 40;
        lv_timer_handler();
    }
    f = fopen(argv[3], "wb");
    fwrite(fb, 1, sizeof fb, f);
    fclose(f);
    return 0;
}
