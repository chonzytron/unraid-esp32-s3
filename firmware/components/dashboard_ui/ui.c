// The dashboard screens, 800 x 480. The centrepiece is the row of drive bays:
// each drive is drawn as a bay in the chassis, filled to how full it is.
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

LV_FONT_DECLARE(font_s)   // 19 px
LV_FONT_DECLARE(font_m)   // 24 px
LV_FONT_DECLARE(font_l)   // 32 px
LV_FONT_DECLARE(font_xl)  // 46 px condensed: letters and digits, no punctuation past ':'

#define C_BG    lv_color_hex(0x11181C)
#define C_WELL  lv_color_hex(0x212C33)
#define C_LINE  lv_color_hex(0x35434C)
#define C_TEXT  lv_color_hex(0xEEF2EE)
#define C_MUTED lv_color_hex(0x9FB0B8)
#define C_FILL  lv_color_hex(0x33688F)
#define C_BAR   lv_color_hex(0x6FA9D2)
#define C_OK    lv_color_hex(0x4FB58A)
#define C_WARN  lv_color_hex(0xF2A93B)
#define C_BAD   lv_color_hex(0xE5484D)
#define C_BADBG lv_color_hex(0xC4323A)
#define C_DARK  lv_color_hex(0x1C1403)

#define BAND_H 76
#define MARGIN 24
#define BAY_TOP 116
#define BAY_H 172
#define ROW_Y 338
#define PAGE_TIMEOUT_MS 60000

typedef struct { lv_obj_t *well, *fill, *label, *pct, *foot; } bay_t;
typedef struct { lv_obj_t *cap, *val, *sub, *bar; } tile_t;

static model_t s_m;
static bool s_have_model;
static uint32_t s_model_tick;
static ui_link_t s_link = LINK_STARTING;
static char s_server[72];
static ui_page_t s_page;

static lv_obj_t *s_main, *s_setup, *s_band, *s_icon, *s_title, *s_subtitle, *s_clock, *s_host, *s_check;
static lv_obj_t *s_overview, *s_detail, *s_bay_box;
static bay_t s_bays[MAX_DRIVES];
static int s_n_bays = -1;
static uint32_t s_bay_shape;
static tile_t s_t_disk, s_t_cpu, s_t_ram, s_t_net, s_t_ct;

// ---------- helpers ----------
static lv_color_t level_color(int l) { return l == LVL_BAD ? C_BAD : l == LVL_WARN ? C_WARN : C_OK; }

// Only touches the label when the text changes, so an idle screen redraws nothing.
static void set_text(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
}

static void set_color(lv_obj_t *l, lv_color_t c)
{
    if (!lv_color_eq(lv_obj_get_style_text_color(l, 0), c)) lv_obj_set_style_text_color(l, c, 0);
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t c)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *f, lv_color_t c, int x, int y, int w, const char *t)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    lv_obj_set_pos(l, x, y);
    if (w) {
        lv_obj_set_width(l, w);
        lv_obj_set_height(l, lv_font_get_line_height(f));
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    }
    lv_label_set_text(l, t);
    return l;
}

static void fmt_tb(char *b, size_t n, float tb)
{
    if (tb < 1) snprintf(b, n, "%d GB", (int)(tb * 1000 + 0.5f));
    else if (tb < 9.95f && (int)(tb * 10 + 0.5f) % 10) snprintf(b, n, "%.1f TB", tb);
    else snprintf(b, n, "%.0f TB", tb);
}

static void fmt_span(char *b, size_t n, uint32_t s)
{
    uint32_t d = s / 86400, h = s / 3600 % 24, m = s / 60 % 60;
    if (d) snprintf(b, n, "%lu day%s", (unsigned long)d, d == 1 ? "" : "s");
    else if (h) snprintf(b, n, "%lu h %lu min", (unsigned long)h, (unsigned long)m);
    else snprintf(b, n, "%lu min", (unsigned long)m);
}

static int64_t local_now(void) { return s_m.now + s_m.tz + lv_tick_elaps(s_model_tick) / 1000; }

static void local_tm(int64_t t, struct tm *out)
{
    time_t x = (time_t)t;
    gmtime_r(&x, out);
}

static void fmt_date(char *b, size_t n, int64_t utc)
{
    static const char *mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    struct tm t;
    local_tm(utc + s_m.tz, &t);
    snprintf(b, n, "%d %s", t.tm_mday, mon[t.tm_mon % 12]);
}

bool ui_local_minutes(int *minutes)
{
    if (!s_have_model) return false;
    struct tm t;
    local_tm(local_now(), &t);
    *minutes = t.tm_hour * 60 + t.tm_min;
    return true;
}

// ---------- top band ----------
static void band_style(lv_color_t bg, lv_color_t fg, lv_color_t sub, lv_color_t icon, const char *sym)
{
    if (!lv_color_eq(lv_obj_get_style_bg_color(s_band, 0), bg)) lv_obj_set_style_bg_color(s_band, bg, 0);
    set_color(s_title, fg);
    set_color(s_clock, fg);
    set_color(s_subtitle, sub);
    set_color(s_host, sub);
    set_color(s_icon, icon);
    set_text(s_icon, sym);
}

static void fmt_check(char *b, size_t n)
{
    char left[32] = "";
    if (s_m.check_paused) snprintf(b, n, "%s paused at %.0f%%", s_m.check_name, s_m.check_pct);
    else {
        if (s_m.check_eta >= 0) fmt_span(left, sizeof left, (uint32_t)s_m.check_eta);
        snprintf(b, n, "%s %.0f%%%s%s%s", s_m.check_name, s_m.check_pct, *left ? ", " : "", left, *left ? " left" : "");
    }
}

static void update_band(void)
{
    char sub[200] = "", title[90], tmp[100];
    const char *host = *s_m.host ? s_m.host : "the server";
    bool stale = s_link != LINK_OK;

    if (s_page != PAGE_OVERVIEW) {
        static const char *names[] = {"", "Drives", "Containers", "Alerts"};
        band_style(C_WELL, C_TEXT, C_MUTED, C_TEXT, LV_SYMBOL_LEFT);
        set_text(s_title, names[s_page]);
        if (stale) snprintf(sub, sizeof sub, "Not updating. Tap to go back.");
        else if (s_page == PAGE_CONTAINERS && s_m.have_containers)
            snprintf(sub, sizeof sub, "%d of %d running. Tap here to go back.", s_m.containers_running, s_m.containers_total);
        else snprintf(sub, sizeof sub, "Tap here to go back.");
        set_text(s_subtitle, sub);
    } else if (stale) {
        if (s_have_model) {
            struct tm t;
            local_tm(s_m.now + s_m.tz, &t);
            snprintf(tmp, sizeof tmp, "Last update at %d:%02d.", t.tm_hour, t.tm_min);
        } else tmp[0] = 0;
        if (s_link == LINK_NO_SERVER) {
            snprintf(title, sizeof title, "Can't reach %s", host);
            if (s_have_model) snprintf(sub, sizeof sub, "%s Server off, or array stopped?", tmp);
            else snprintf(sub, sizeof sub, "No reply from %s. Hold the screen for 6 s to change it.", s_server);
            band_style(C_BADBG, C_TEXT, C_TEXT, C_TEXT, LV_SYMBOL_WARNING);
        } else if (s_link == LINK_NO_WIFI) {
            snprintf(title, sizeof title, "Wi-Fi is disconnected");
            if (s_have_model) snprintf(sub, sizeof sub, "%s Reconnecting.", tmp);
            else snprintf(sub, sizeof sub, "Reconnecting. Hold the screen for 6 s to change it.");
            band_style(C_WARN, C_DARK, C_DARK, C_DARK, LV_SYMBOL_WIFI);
        } else {
            snprintf(title, sizeof title, "Starting up");
            snprintf(sub, sizeof sub, "Connecting to Wi-Fi and your server");
            band_style(C_BG, C_TEXT, C_MUTED, C_MUTED, LV_SYMBOL_WIFI);
        }
        set_text(s_title, title);
        set_text(s_subtitle, sub);
    } else {
        if (s_m.n_issues) snprintf(title, sizeof title, "%s", s_m.issues[0].text);
        else snprintf(title, sizeof title, "All good");
        title[0] = title[0] >= 'a' && title[0] <= 'z' ? title[0] - 32 : title[0];
        set_text(s_title, title);

        if (s_m.total_issues >= 2) {
            if (s_m.total_issues == 2) snprintf(sub, sizeof sub, "Also: %s", s_m.issues[1].text);
            else snprintf(sub, sizeof sub, "Also: %s, and %d more", s_m.issues[1].text, s_m.total_issues - 2);
        }
        if (s_m.check_active) {
            fmt_check(tmp, sizeof tmp);
            size_t n = strlen(sub);
            snprintf(sub + n, sizeof sub - n, "%s%s", n ? ". " : "", tmp);
        } else if (!s_m.total_issues) {
            fmt_span(tmp, sizeof tmp, s_m.uptime);
            size_t n = (size_t)snprintf(sub, sizeof sub, "Up %s", tmp);
            if (s_m.last_check_at && s_m.last_check_ok) {
                fmt_date(tmp, sizeof tmp, s_m.last_check_at);
                snprintf(sub + n, sizeof sub - n, ". Parity checked %s, no errors", tmp);
            }
        } else if (!*sub) snprintf(sub, sizeof sub, "Tap for details");
        set_text(s_subtitle, sub);
        if (s_m.level == LVL_BAD) band_style(C_BADBG, C_TEXT, C_TEXT, C_TEXT, LV_SYMBOL_WARNING);
        else if (s_m.level == LVL_WARN) band_style(C_WARN, C_DARK, C_DARK, C_DARK, LV_SYMBOL_WARNING);
        else band_style(C_BG, C_TEXT, C_MUTED, C_OK, LV_SYMBOL_OK);
    }

    if (s_have_model) {
        struct tm t;
        local_tm(local_now(), &t);
        snprintf(tmp, sizeof tmp, "%d:%02d", t.tm_hour, t.tm_min);
        set_text(s_clock, tmp);
        if (s_m.have_ups) snprintf(tmp, sizeof tmp, "UPS %d%%", s_m.ups_charge);
        else snprintf(tmp, sizeof tmp, "%s", s_m.host);
        set_text(s_host, tmp);
    }
    bool show_check = s_have_model && s_m.check_active && s_page == PAGE_OVERVIEW && !stale;
    lv_obj_set_flag(s_check, LV_OBJ_FLAG_HIDDEN, !show_check);
    if (show_check && lv_obj_get_width(s_check) != (int)(8 * s_m.check_pct)) lv_obj_set_width(s_check, (int)(8 * s_m.check_pct));
}

// ---------- overview: drive bays ----------
static void build_bays(void)
{
    lv_obj_clean(s_bay_box);
    s_n_bays = s_m.n_drives;
    if (!s_n_bays) return;
    int groups = 1;
    for (int i = 1; i < s_n_bays; i++) groups += s_m.drives[i].kind != s_m.drives[i - 1].kind;
    int gap = s_n_bays > 14 ? 5 : 10, group_gap = s_n_bays > 14 ? 16 : 30;
    int w = (800 - 2 * MARGIN - (s_n_bays - groups) * gap - (groups - 1) * group_gap) / s_n_bays;
    if (w > 116) w = 116;
    static const char *caps[] = {"Parity", "Array", "Pools"};
    int x = MARGIN;
    for (int i = 0; i < s_n_bays; i++) {
        const drive_t *d = &s_m.drives[i];
        if (i) x += d->kind != s_m.drives[i - 1].kind ? group_gap : gap;
        if (!i || d->kind != s_m.drives[i - 1].kind) text(s_bay_box, &font_s, C_MUTED, x, BAY_TOP - 28, 0, caps[d->kind]);
        bay_t *b = &s_bays[i];
        b->well = box(s_bay_box, x, BAY_TOP, w, BAY_H, C_WELL);
        lv_obj_set_style_radius(b->well, 5, 0);
        lv_obj_set_style_clip_corner(b->well, false, 0);
        b->fill = box(b->well, 0, BAY_H, w, 0, C_FILL);
        lv_obj_set_style_radius(b->fill, 5, 0);
        const lv_font_t *f = w >= 60 ? &font_m : &font_s;
        char lab[8];
        snprintf(lab, sizeof lab, "%s", d->label);
        if (d->kind == KIND_POOL && w < 48) lab[1] = 0;  // no room for a pool's name, so its first letter
        b->label = text(b->well, f, C_TEXT, 0, 8, 0, lab);
        lv_obj_set_size(b->label, w, lv_font_get_line_height(f));
        lv_label_set_long_mode(b->label, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_style_text_align(b->label, LV_TEXT_ALIGN_CENTER, 0);
        b->pct = text(b->well, &font_s, C_TEXT, 0, BAY_H - 32, 0, "");
        lv_obj_set_width(b->pct, w);
        lv_obj_set_style_text_align(b->pct, LV_TEXT_ALIGN_CENTER, 0);
        b->foot = text(s_bay_box, &font_s, C_TEXT, x - 8, BAY_TOP + BAY_H + 9, 0, "");
        lv_obj_set_width(b->foot, w + 16);
        lv_obj_set_style_text_align(b->foot, LV_TEXT_ALIGN_CENTER, 0);
        x += w;
    }
}

static void update_bays(void)
{
    uint32_t shape = 17;
    for (int i = 0; i < s_m.n_drives; i++)
        for (const char *p = s_m.drives[i].name; *p; p++) shape = shape * 31 + (uint8_t)*p + s_m.drives[i].kind;
    if (s_n_bays != s_m.n_drives || shape != s_bay_shape) {
        s_bay_shape = shape;
        build_bays();
    }
    for (int i = 0; i < s_n_bays; i++) {
        const drive_t *d = &s_m.drives[i];
        bay_t *b = &s_bays[i];
        int w = lv_obj_get_style_width(b->well, 0);
        bool narrow = w < 48;
        char t[24];

        int h = d->used_pct > 0 ? BAY_H * d->used_pct / 100 : 0;
        if (lv_obj_get_style_height(b->fill, 0) != h) {
            lv_obj_set_height(b->fill, h);
            lv_obj_set_y(b->fill, BAY_H - h);
        }
        lv_opa_t opa = d->asleep ? LV_OPA_50 : LV_OPA_COVER;
        if (lv_obj_get_style_bg_opa(b->fill, 0) != opa) lv_obj_set_style_bg_opa(b->fill, opa, 0);

        if (d->used_pct >= 0) snprintf(t, sizeof t, narrow ? "%d" : "%d%%", d->used_pct);
        else if (d->size_tb > 0 && !narrow) fmt_tb(t, sizeof t, d->size_tb);
        else t[0] = 0;
        set_text(b->pct, t);
        set_color(b->label, d->asleep && !d->level ? C_MUTED : C_TEXT);
        set_color(b->pct, d->asleep && !d->level ? C_MUTED : C_TEXT);

        int border = d->level ? 4 : 0;
        if (lv_obj_get_style_outline_width(b->well, 0) != border) lv_obj_set_style_outline_width(b->well, border, 0);
        if (border && !lv_color_eq(lv_obj_get_style_outline_color(b->well, 0), level_color(d->level)))
            lv_obj_set_style_outline_color(b->well, level_color(d->level), 0);

        // Under the bay: the temperature normally, the trouble in words when there is some.
        bool hot = d->level && d->temp >= 0 && (!strcmp(d->state, "Hot") || !strcmp(d->state, "Too hot"));
        if (d->level && !hot && !narrow) snprintf(t, sizeof t, "%s", d->state);
        else if (d->level && !hot) snprintf(t, sizeof t, "!");
        else if (d->temp >= 0) snprintf(t, sizeof t, narrow ? "%d" : "%d\u00B0C", d->temp);
        else snprintf(t, sizeof t, "%s", d->asleep ? (narrow ? "z" : "Asleep") : "");
        set_text(b->foot, t);
        set_color(b->foot, d->level ? level_color(d->level) : d->temp < 0 ? C_MUTED : C_TEXT);
    }
}

// ---------- overview: bottom row ----------
static tile_t tile(int x, int w, const char *cap, bool bar)
{
    tile_t t = {0};
    t.cap = text(s_overview, &font_s, C_MUTED, x, ROW_Y, w, cap);
    t.val = text(s_overview, &font_xl, C_TEXT, x, ROW_Y + 25, w, "");
    t.sub = text(s_overview, &font_s, C_MUTED, x, ROW_Y + 79, w, "");
    if (bar) {
        lv_obj_t *track = box(s_overview, x, ROW_Y + 111, w, 8, C_WELL);
        lv_obj_set_style_radius(track, 4, 0);
        t.bar = box(track, 0, 0, 0, 8, C_BAR);
        lv_obj_set_style_radius(t.bar, 4, 0);
    }
    return t;
}

static void set_bar(tile_t *t, int w, float p)
{
    int px = (int)(w * p / 100);
    if (lv_obj_get_style_width(t->bar, 0) != px) lv_obj_set_width(t->bar, px);
}

static void update_tiles(void)
{
    char b[48], c[16];
    fmt_tb(b, sizeof b, s_m.array_free_tb);
    set_text(s_t_disk.val, s_m.array_tb > 0 ? b : "");
    fmt_tb(c, sizeof c, s_m.array_tb);
    if (s_m.array_tb > 0) snprintf(b, sizeof b, "of %s", c);
    else snprintf(b, sizeof b, "Array %s", s_m.array_state);
    set_text(s_t_disk.sub, b);
    set_bar(&s_t_disk, 152, s_m.array_tb > 0 ? 100 * (1 - s_m.array_free_tb / s_m.array_tb) : 0);

    snprintf(b, sizeof b, "%d%%", s_m.cpu_pct);
    set_text(s_t_cpu.val, b);
    if (s_m.cpu_temp >= 0) snprintf(b, sizeof b, "%d\u00B0C", s_m.cpu_temp);
    else b[0] = 0;
    set_text(s_t_cpu.sub, b);
    set_bar(&s_t_cpu, 112, s_m.cpu_pct);

    snprintf(b, sizeof b, "%d%%", s_m.ram_pct);
    set_text(s_t_ram.val, b);
    snprintf(b, sizeof b, "%.0f of %.0f GB", s_m.ram_used, s_m.ram_total);
    set_text(s_t_ram.sub, b);
    set_bar(&s_t_ram, 112, s_m.ram_pct);

    snprintf(b, sizeof b, s_m.net_rx < 10 ? "%.1f" : "%.0f", s_m.net_rx);
    set_text(s_t_net.val, b);
    snprintf(b, sizeof b, s_m.net_tx < 10 ? "Upload %.1f" : "Upload %.0f", s_m.net_tx);
    set_text(s_t_net.sub, b);

    int bad = 0;
    for (int i = 0; i < s_m.n_containers; i++) bad += s_m.containers[i].level > 0;
    if (s_m.have_containers) {
        snprintf(b, sizeof b, "%d", s_m.containers_running);
        set_text(s_t_ct.val, b);
        if (bad) snprintf(b, sizeof b, "%d need%s a look", bad, bad == 1 ? "s" : "");
        else if (s_m.containers_total > s_m.containers_running)
            snprintf(b, sizeof b, "%d stopped", s_m.containers_total - s_m.containers_running);
        else snprintf(b, sizeof b, "None stopped");
        set_text(s_t_ct.sub, b);
    } else {
        set_text(s_t_ct.val, "");
        set_text(s_t_ct.sub, "No data");
    }
    set_color(s_t_ct.sub, bad ? C_WARN : C_MUTED);
}

// ---------- detail pages ----------
static void row_line(int y) { box(s_detail, 0, y, 752, 1, C_LINE); }

static void led(lv_obj_t *p, int x, int y, lv_color_t c)
{
    lv_obj_set_style_radius(box(p, x, y, 12, 12, c), 6, 0);
}

static void build_drives(void)
{
    char b[48], f[16], s[16];
    const int H = 48;
    for (int i = 0; i < s_m.n_drives; i++) {
        const drive_t *d = &s_m.drives[i];
        int y = i * H;
        led(s_detail, 0, y + 18, d->asleep && !d->level ? C_LINE : level_color(d->level));
        text(s_detail, &font_m, C_TEXT, 26, y + 10, 110, d->name);
        text(s_detail, &font_s, C_MUTED, 146, y + 13, 226, d->model);
        if (d->used_pct >= 0) {
            lv_obj_t *track = box(s_detail, 384, y + 20, 90, 8, C_WELL);
            box(track, 0, 0, 90 * d->used_pct / 100, 8, C_BAR);
        }
        fmt_tb(s, sizeof s, d->size_tb);
        if (d->free_tb >= 0) {
            fmt_tb(f, sizeof f, d->free_tb);
            snprintf(b, sizeof b, "%s free", f);
        } else snprintf(b, sizeof b, "%s", d->size_tb > 0 ? s : "");
        text(s_detail, &font_s, C_TEXT, 486, y + 13, 118, b);
        if (d->temp >= 0) {
            snprintf(b, sizeof b, "%d\u00B0C", d->temp);
            text(s_detail, &font_s, C_TEXT, 606, y + 13, 52, b);
        }
        text(s_detail, &font_s, d->level ? level_color(d->level) : C_MUTED, 662, y + 13, 90, d->state);
        row_line(y + H - 1);
    }
}

static void build_containers(void)
{
    if (!s_m.have_containers) {
        text(s_detail, &font_m, C_MUTED, 0, 20, 740, "The helper has no container data.");
        return;
    }
    for (int i = 0; i < s_m.n_containers; i++) {
        const container_t *c = &s_m.containers[i];
        int x = i % 3 * 254, y = i / 3 * 46;
        char b[56];
        led(s_detail, x, y + 14, c->level ? level_color(c->level) : c->running ? C_OK : C_LINE);
        if (c->level) snprintf(b, sizeof b, "%s: %s", c->name, c->state);
        else snprintf(b, sizeof b, "%s", c->name);
        text(s_detail, &font_s, c->level ? level_color(c->level) : c->running ? C_TEXT : C_MUTED, x + 22, y + 9, 220, b);
    }
}

static void build_alerts(void)
{
    int y = 4;
    for (int i = 0; i < s_m.n_issues; i++, y += 42) {
        char b[80];
        snprintf(b, sizeof b, "%s", s_m.issues[i].text);
        if (b[0] >= 'a' && b[0] <= 'z') b[0] -= 32;
        led(s_detail, 0, y + 12, level_color(s_m.issues[i].level));
        text(s_detail, &font_m, C_TEXT, 26, y + 3, 720, b);
    }
    if (!s_m.n_issues) {
        led(s_detail, 0, y + 12, C_OK);
        text(s_detail, &font_m, C_TEXT, 26, y + 3, 720, "Nothing needs you right now");
        y += 42;
    }
    y += 14;
    text(s_detail, &font_s, C_MUTED, 0, y, 740, s_m.n_notes ? "Unread notifications in Unraid" : "No unread notifications in Unraid");
    y += 32;
    for (int i = 0; i < s_m.n_notes; i++, y += 66) {
        const note_t *n = &s_m.notes[i];
        char d[16];
        fmt_date(d, sizeof d, n->at);
        row_line(y);
        led(s_detail, 0, y + 17, n->level ? level_color(n->level) : C_LINE);
        text(s_detail, &font_s, C_TEXT, 26, y + 10, 630, n->text);
        text(s_detail, &font_s, C_MUTED, 26, y + 34, 720, n->detail);
        lv_obj_set_style_text_align(text(s_detail, &font_s, C_MUTED, 662, y + 10, 88, n->at ? d : ""), LV_TEXT_ALIGN_RIGHT, 0);
    }
}

static void build_detail(void)
{
    int32_t scroll = lv_obj_get_scroll_y(s_detail);
    lv_obj_clean(s_detail);
    if (s_page == PAGE_DRIVES) build_drives();
    else if (s_page == PAGE_CONTAINERS) build_containers();
    else if (s_page == PAGE_ALERTS) build_alerts();
    lv_obj_update_layout(s_detail);
    lv_obj_scroll_to_y(s_detail, scroll, LV_ANIM_OFF);
}

void ui_show_page(ui_page_t page)
{
    if (page != PAGE_OVERVIEW && !s_have_model) return;
    s_page = page;
    lv_obj_set_flag(s_overview, LV_OBJ_FLAG_HIDDEN, page != PAGE_OVERVIEW);
    lv_obj_set_flag(s_detail, LV_OBJ_FLAG_HIDDEN, page == PAGE_OVERVIEW);
    lv_obj_scroll_to_y(s_detail, 0, LV_ANIM_OFF);
    build_detail();
    update_band();
}

// ---------- events and set-up ----------
static void on_band(lv_event_t *e) { ui_show_page(s_page == PAGE_OVERVIEW ? PAGE_ALERTS : PAGE_OVERVIEW); }
static void on_zone(lv_event_t *e) { ui_show_page((ui_page_t)(intptr_t)lv_event_get_user_data(e)); }

static void zone(int x, int y, int w, int h, ui_page_t page)
{
    lv_obj_t *z = box(s_overview, x, y, w, h, C_BG);
    lv_obj_set_style_bg_opa(z, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(z, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(z, on_zone, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)page);
}

void ui_init(void)
{
    s_main = lv_screen_active();
    lv_obj_set_style_bg_color(s_main, C_BG, 0);
    lv_obj_remove_flag(s_main, LV_OBJ_FLAG_SCROLLABLE);

    s_band = box(s_main, 0, 0, 800, BAND_H, C_BG);
    lv_obj_add_flag(s_band, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_band, on_band, LV_EVENT_SHORT_CLICKED, NULL);
    s_icon = text(s_band, &lv_font_montserrat_28, C_MUTED, MARGIN, 22, 0, LV_SYMBOL_WIFI);
    s_title = text(s_band, &font_l, C_TEXT, 72, 7, 560, "");
    s_subtitle = text(s_band, &font_s, C_MUTED, 72, 45, 590, "");
    s_clock = text(s_band, &font_xl, C_TEXT, 646, 3, 0, "");
    lv_obj_set_width(s_clock, 130);
    lv_obj_set_style_text_align(s_clock, LV_TEXT_ALIGN_RIGHT, 0);
    s_host = text(s_band, &font_s, C_MUTED, 666, 48, 0, "");
    lv_obj_set_width(s_host, 110);
    lv_label_set_long_mode(s_host, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_align(s_host, LV_TEXT_ALIGN_RIGHT, 0);
    s_check = box(s_band, 0, BAND_H - 5, 0, 5, C_BAR);

    s_overview = box(s_main, 0, 0, 800, 480, C_BG);
    lv_obj_set_style_bg_opa(s_overview, LV_OPA_TRANSP, 0);
    lv_obj_move_background(s_overview);
    lv_obj_add_flag(s_overview, LV_OBJ_FLAG_HIDDEN);  // until there is something to show
    s_bay_box = box(s_overview, 0, 0, 800, ROW_Y - 8, C_BG);
    box(s_overview, MARGIN, ROW_Y - 10, 752, 1, C_LINE);
    s_t_disk = tile(24, 152, "Free on array", true);
    s_t_cpu = tile(208, 112, "CPU", true);
    s_t_ram = tile(352, 112, "Memory", true);
    s_t_net = tile(496, 136, "Download Mb/s", false);
    s_t_ct = tile(648, 128, "Containers up", false);
    zone(0, BAND_H, 800, ROW_Y - BAND_H - 10, PAGE_DRIVES);
    zone(0, ROW_Y - 8, 200, 150, PAGE_DRIVES);
    zone(632, ROW_Y - 8, 168, 150, PAGE_CONTAINERS);

    s_detail = box(s_main, MARGIN, BAND_H + 4, 760, 400, C_BG);
    lv_obj_add_flag(s_detail, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_scroll_dir(s_detail, LV_DIR_VER);
    lv_obj_set_style_pad_bottom(s_detail, 16, 0);
    lv_obj_set_style_bg_color(s_detail, C_LINE, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(s_detail, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(s_detail, 4, LV_PART_SCROLLBAR);
    update_band();
}

void ui_set_model(const model_t *m)
{
    s_m = *m;
    s_have_model = true;
    s_model_tick = lv_tick_get();
    s_link = LINK_OK;
    lv_obj_set_style_opa(s_overview, LV_OPA_COVER, 0);
    if (s_page == PAGE_OVERVIEW) lv_obj_remove_flag(s_overview, LV_OBJ_FLAG_HIDDEN);
    update_bays();
    update_tiles();
    if (s_page != PAGE_OVERVIEW) build_detail();
    update_band();
}

void ui_set_link(ui_link_t link, const char *server)
{
    if (server) snprintf(s_server, sizeof s_server, "%s", server);
    if (link == s_link) return;
    s_link = link;
    lv_obj_set_style_opa(s_overview, link == LINK_OK ? LV_OPA_COVER : LV_OPA_40, 0);
    update_band();
}

void ui_tick(void)
{
    if (s_setup) return;
    if (s_page != PAGE_OVERVIEW && lv_display_get_inactive_time(NULL) > PAGE_TIMEOUT_MS) ui_show_page(PAGE_OVERVIEW);
    else update_band();
}

void ui_show_setup(const char *ssid, const char *password, const char *url)
{
    char b[160];
    if (s_setup) return;
    s_setup = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_setup, C_BG, 0);
    lv_obj_remove_flag(s_setup, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *card = box(s_setup, 40, 110, 280, 280, lv_color_white());
    lv_obj_set_style_radius(card, 8, 0);
    lv_obj_t *qr = lv_qrcode_create(card);
    lv_qrcode_set_size(qr, 248);
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    snprintf(b, sizeof b, "WIFI:T:WPA;S:%s;P:%s;;", ssid, password);
    lv_qrcode_update(qr, b, strlen(b));
    lv_obj_center(qr);

    text(s_setup, &font_l, C_TEXT, 40, 40, 0, "Set up the dashboard");
    text(s_setup, &font_m, C_TEXT, 368, 116, 0, "1. Scan the code with your phone");
    text(s_setup, &font_s, C_MUTED, 394, 150, 0, "Or join this Wi-Fi by hand:");
    snprintf(b, sizeof b, "%s   password: %s", ssid, password);
    text(s_setup, &font_s, C_TEXT, 394, 176, 0, b);
    text(s_setup, &font_m, C_TEXT, 368, 236, 0, "2. Open the setup page");
    snprintf(b, sizeof b, "It may open by itself. If not: %s", url);
    text(s_setup, &font_s, C_MUTED, 394, 270, 0, b);
    text(s_setup, &font_m, C_TEXT, 368, 330, 0, "3. Fill it in and press Save");
    text(s_setup, &font_s, C_MUTED, 394, 364, 0, "The screen restarts and connects.");
    lv_screen_load(s_setup);
}
