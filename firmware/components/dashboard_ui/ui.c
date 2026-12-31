// The dashboard screens. The panel is only 108 mm wide and is read from across a desk, so the smallest
// text is 26 px and each page says few things. Pages sit side by side and a sideways swipe moves between them:
//   Stats        the drives as bays filled to how full they are, three gauges, and the network
//   Containers   one icon each, 21 to a page
// Tapping the top bar opens Alerts, and tapping the drives lists them.
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "icons.h"

LV_FONT_DECLARE(font_s)   // 26 px
LV_FONT_DECLARE(font_m)   // 34 px
LV_FONT_DECLARE(font_l)   // 42 px
LV_FONT_DECLARE(font_xl)  // 60 px condensed: letters, digits, % and the degree sign

#define C_BG    lv_color_hex(0x0D1316)
#define C_WELL  lv_color_hex(0x27343C)
#define C_LINE  lv_color_hex(0x71848F)
#define C_TEXT  lv_color_hex(0xFFFFFF)
#define C_MUTED lv_color_hex(0xC3D0D6)
#define C_FILL  lv_color_hex(0x2C6FA3)
#define C_BAR   lv_color_hex(0x5DB0EE)
#define C_OK    lv_color_hex(0x4CC38A)
#define C_WARN  lv_color_hex(0xFFB020)
#define C_BAD   lv_color_hex(0xFF5A5F)
#define C_BADBG lv_color_hex(0xC42B34)
#define C_DARK  lv_color_hex(0x1C1403)
#define C_TILE  lv_color_hex(0xE4E9EA)

#define BAND_H 96
#define MARGIN 24
#define BAY_TOP 114
#define BAY_H 142
#define ROW_Y 278
#define GAUGE 158
#define CHART_POINTS 60
#define PER_PAGE 21
#define PAGE_TIMEOUT_MS 60000

typedef struct { lv_obj_t *well, *fill, *label, *foot; } bay_t;
typedef struct { lv_obj_t *arc, *val, *cap; } gauge_t;

static BIG model_t s_m;
static bool s_have_model;
static uint32_t s_model_tick;
static ui_link_t s_link = LINK_STARTING;
static char s_server[72], s_signal[60], s_history[120];
static bool s_signal_good;
static ui_page_t s_page;
static int s_sheet;         // which page of container icons
static int s_picked = -1;   // the container whose name is showing

static lv_obj_t *s_main, *s_setup, *s_band, *s_icon, *s_title, *s_subtitle, *s_clock, *s_check;
static lv_obj_t *s_stats, *s_grid, *s_list, *s_bay_box, *s_dots;
static bay_t s_bays[MAX_DRIVES];
static int s_n_bays = -1;
static uint32_t s_bay_shape, s_grid_shape, s_dot_shape;
static gauge_t s_g_cpu, s_g_ram, s_g_disk;
static lv_obj_t *s_chart, *s_net_val, *s_net_cap;
static lv_chart_series_t *s_line;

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

static void set_hidden(lv_obj_t *o, bool hide)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) != hide) lv_obj_set_flag(o, LV_OBJ_FLAG_HIDDEN, hide);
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

static lv_obj_t *centered(lv_obj_t *l, int w)
{
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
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
    else if (h) snprintf(b, n, "%lu h", (unsigned long)h);
    else snprintf(b, n, "%lu min", (unsigned long)m);
}

static void fmt_clock(char *b, size_t n, int64_t utc, int *minutes)
{
    struct tm t;
    time_t x = (time_t)utc;
    localtime_r(&x, &t);  // follows the TZ variable set at start
    if (b) snprintf(b, n, "%d:%02d", t.tm_hour, t.tm_min);
    if (minutes) *minutes = t.tm_hour * 60 + t.tm_min;
}

static int64_t clock_now(void) { return s_m.now + lv_tick_elaps(s_model_tick) / 1000; }

bool ui_local_minutes(int *minutes)
{
    if (!s_have_model || !s_m.now) return false;
    fmt_clock(NULL, 0, clock_now(), minutes);
    return true;
}

static bool is_list(void) { return s_page == PAGE_DRIVES || s_page == PAGE_ALERTS; }
static int sheets(void) { return s_m.n_containers > PER_PAGE ? (s_m.n_containers + PER_PAGE - 1) / PER_PAGE : 1; }

static int containers_bad(void)
{
    int n = 0;
    for (int i = 0; i < s_m.n_containers; i++) n += s_m.containers[i].level > 0;
    return n;
}

// ---------- top bar ----------
static void band(lv_color_t bg, lv_color_t fg, lv_color_t icon, const char *sym, const char *title, const char *sub)
{
    char t[100];
    snprintf(t, sizeof t, "%s", title);
    if (t[0] >= 'a' && t[0] <= 'z') t[0] -= 32;
    if (!lv_color_eq(lv_obj_get_style_bg_color(s_band, 0), bg)) lv_obj_set_style_bg_color(s_band, bg, 0);
    set_color(s_title, fg);
    set_color(s_clock, fg);
    set_color(s_subtitle, fg);
    set_color(s_icon, icon);
    set_text(s_icon, sym);
    set_text(s_title, t);
    set_text(s_subtitle, sub);
    int y = *sub ? 5 : 22;  // alone, the title sits in the middle
    if (lv_obj_get_style_y(s_title, 0) != y) lv_obj_set_y(s_title, y);
}

static void band_level(int level, const char *title, const char *sub)
{
    if (level == LVL_BAD) band(C_BADBG, C_TEXT, C_TEXT, LV_SYMBOL_WARNING, title, sub);
    else if (level == LVL_WARN) band(C_WARN, C_DARK, C_DARK, LV_SYMBOL_WARNING, title, sub);
    else band(C_BG, C_TEXT, C_OK, LV_SYMBOL_OK, title, sub);
}

static void band_no_link(void)
{
    char title[90], sub[120], last[24] = "";
    const char *hold = "Hold the screen 6 s for setup";
    if (s_have_model) {
        char c[8];
        fmt_clock(c, sizeof c, s_m.now, NULL);
        snprintf(last, sizeof last, "Last heard at %s", c);
    }
    switch (s_link) {
    case LINK_NO_WIFI:
        band(C_WARN, C_DARK, C_DARK, LV_SYMBOL_WIFI, "Wi-Fi is down", s_have_model ? last : hold);
        return;
    case LINK_NO_SERVER:
        snprintf(title, sizeof title, "Can't reach %s", *s_m.host ? s_m.host : s_server);
        snprintf(sub, sizeof sub, "%s", s_have_model ? last : hold);
        break;
    case LINK_KEY_REFUSED: strcpy(title, "API key refused"), strcpy(sub, hold); break;
    case LINK_DENIED: strcpy(title, "API key needs access"), strcpy(sub, "to ARRAY and INFO"); break;
    case LINK_NOT_API: strcpy(title, "No Unraid API there"), strcpy(sub, hold); break;
    case LINK_HTTPS: strcpy(title, "Use an https:// address"), strcpy(sub, hold); break;
    default: band(C_BG, C_TEXT, C_MUTED, LV_SYMBOL_WIFI, "Connecting", ""); return;
    }
    band_level(LVL_BAD, title, sub);
}

static void band_stats(void)
{
    char sub[160] = "";
    size_t n = 0;
    if (s_m.total_issues >= 2) {
        // Containers are always counted here, since their page is out of sight.
        int boxes = 0, first = 0, rest = s_m.total_issues - s_m.n_issues;
        for (int i = 1; i < s_m.n_issues; i++) {
            if (s_m.issues[i].container) boxes++;
            else if (!first) first = i;
            else rest++;
        }
        if (boxes) n += snprintf(sub, sizeof sub, "%d container%s", boxes, boxes == 1 ? "" : "s");
        if (first && !boxes && !rest) snprintf(sub, sizeof sub, "%s", s_m.issues[first].text);
        else if (first) snprintf(sub + n, sizeof sub - n, "%s%d more", n ? " and " : "And ", rest + 1);
        if (sub[0] >= '0' && sub[0] <= '9') memmove(sub + 4, sub, strlen(sub) + 1), memcpy(sub, "And ", 4);
    } else if (s_m.check_active) {
        char left[24] = "";
        if (s_m.check_paused) snprintf(sub, sizeof sub, "%s paused at %.0f%%", s_m.check_name, s_m.check_pct);
        else {
            if (s_m.check_eta >= 0) fmt_span(left, sizeof left, (uint32_t)s_m.check_eta);
            snprintf(sub, sizeof sub, "%s %.0f%%%s%s%s", s_m.check_name, s_m.check_pct, *left ? ", " : "", left, *left ? " left" : "");
        }
    }
    band_level(s_m.level, s_m.n_issues ? s_m.issues[0].text : "All good", sub);
}

static void band_containers(void)
{
    char t[64], sub[120] = "";
    int bad = containers_bad();
    if (s_picked >= 0 && s_picked < s_m.n_containers) {
        const container_t *c = &s_m.containers[s_picked];
        band_level(c->level, c->name, c->state);
        return;
    }
    if (!s_m.have_containers) {
        band(C_BG, C_TEXT, C_MUTED, LV_SYMBOL_WARNING, "No container data", strcmp(s_m.array_state, "Started") ? "The array is stopped" : "Does the key allow DOCKER?");
        return;
    }
    snprintf(t, sizeof t, "%d of %d running", s_m.containers_running, s_m.containers_total);
    if (bad == 1) snprintf(sub, sizeof sub, "%s needs a look", s_m.containers[0].name);
    else if (bad == 2) snprintf(sub, sizeof sub, "%s and %s need a look", s_m.containers[0].name, s_m.containers[1].name);
    else if (bad) snprintf(sub, sizeof sub, "%d need a look", bad);
    band_level(bad ? LVL_WARN : LVL_OK, t, sub);
}

static void band_list(void)
{
    char t[64], sub[80] = "", a[16], b[16];
    if (s_page == PAGE_DRIVES) {
        fmt_tb(a, sizeof a, s_m.array_free_tb), fmt_tb(b, sizeof b, s_m.array_tb);
        if (s_m.array_tb > 0) snprintf(t, sizeof t, "%s free of %s", a, b);
        else snprintf(t, sizeof t, "Drives");
    } else {
        snprintf(t, sizeof t, "%s", *s_m.host ? s_m.host : "Alerts");
        fmt_span(a, sizeof a, s_m.uptime);
        if (s_m.uptime) snprintf(sub, sizeof sub, "Up %s, Unraid %s", a, s_m.version);
    }
    band(C_WELL, C_TEXT, C_TEXT, LV_SYMBOL_LEFT, t, sub);
}

static void update_band(void)
{
    char c[8];
    if (s_link != LINK_OK) band_no_link();
    else if (is_list()) band_list();
    else if (s_page == PAGE_CONTAINERS) band_containers();
    else band_stats();
    if (s_have_model && s_m.now) {
        fmt_clock(c, sizeof c, clock_now(), NULL);
        set_text(s_clock, c);
    }
    bool show = s_have_model && s_m.check_active && s_page == PAGE_STATS && s_link == LINK_OK;
    set_hidden(s_check, !show);
    if (show && lv_obj_get_style_width(s_check, 0) != (int)(8 * s_m.check_pct)) lv_obj_set_width(s_check, (int)(8 * s_m.check_pct));
}

// ---------- stats: drive bays ----------
static void build_bays(void)
{
    lv_obj_clean(s_bay_box);
    s_n_bays = s_m.n_drives;
    if (!s_n_bays) return;
    int groups = 1;
    for (int i = 1; i < s_n_bays; i++) groups += s_m.drives[i].kind != s_m.drives[i - 1].kind;
    int gap = s_n_bays > 12 ? 5 : 10, group_gap = s_n_bays > 12 ? 14 : 28;
    int w = (800 - 2 * MARGIN - (s_n_bays - groups) * gap - (groups - 1) * group_gap) / s_n_bays;
    if (w > 130) w = 130;
    int x = (800 - s_n_bays * w - (s_n_bays - groups) * gap - (groups - 1) * group_gap) / 2;
    for (int i = 0; i < s_n_bays; i++) {
        const drive_t *d = &s_m.drives[i];
        if (i) x += d->kind != s_m.drives[i - 1].kind ? group_gap : gap;
        bay_t *b = &s_bays[i];
        b->well = box(s_bay_box, x, BAY_TOP, w, BAY_H, C_WELL);
        lv_obj_set_style_radius(b->well, 8, 0);
        b->fill = box(b->well, 0, BAY_H, w, 0, C_FILL);
        lv_obj_set_style_radius(b->fill, 8, 0);
        char lab[8];
        snprintf(lab, sizeof lab, "%s", d->label);
        const lv_font_t *f = w >= 110 || (w >= 52 && strlen(lab) < 3) ? &font_m : &font_s;
        if ((d->kind == KIND_POOL && w < 78) || (d->kind == KIND_PARITY && w < 30)) lab[1] = 0;  // room for one letter
        lv_obj_add_flag(b->well, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
        b->label = centered(text(b->well, f, C_TEXT, -6, f == &font_m ? 10 : 14, 0, lab), w + 12);
        b->foot = centered(text(b->well, w >= 60 ? &font_m : &font_s, C_TEXT, 0, BAY_H - (w >= 60 ? 50 : 42), 0, ""), w);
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
        int w = lv_obj_get_style_width(b->well, 0), h = d->used_pct > 0 ? BAY_H * d->used_pct / 100 : 0;
        if (lv_obj_get_style_height(b->fill, 0) != h) {
            lv_obj_set_height(b->fill, h);
            lv_obj_set_y(b->fill, BAY_H - h);
        }
        bool rest = d->asleep && !d->level;
        lv_opa_t opa = rest ? LV_OPA_50 : LV_OPA_COVER;
        if (lv_obj_get_style_bg_opa(b->fill, 0) != opa) lv_obj_set_style_bg_opa(b->fill, opa, 0);
        set_color(b->label, rest ? C_MUTED : C_TEXT);

        int border = d->level ? 6 : 0;
        if (lv_obj_get_style_outline_width(b->well, 0) != border) lv_obj_set_style_outline_width(b->well, border, 0);
        if (border && !lv_color_eq(lv_obj_get_style_outline_color(b->well, 0), level_color(d->level)))
            lv_obj_set_style_outline_color(b->well, level_color(d->level), 0);

        // The temperature, unless something other than heat is wrong. The top bar says what.
        char t[12] = "";
        bool heat = !strcmp(d->state, "Hot") || !strcmp(d->state, "Too hot");
        if (d->level && !heat) strcpy(t, "!");
        else if (d->temp >= 0 && w >= 40) snprintf(t, sizeof t, w >= 60 ? "%d\u00B0" : "%d", d->temp);
        else if (d->asleep && w >= 40) strcpy(t, "zz");
        set_text(b->foot, t);
        set_color(b->foot, d->level ? level_color(d->level) : rest ? C_MUTED : C_TEXT);
    }
}

// ---------- stats: gauges and network ----------
static gauge_t gauge(int x, const char *cap)
{
    gauge_t g;
    g.arc = lv_arc_create(s_stats);
    lv_obj_remove_style(g.arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(g.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(g.arc, x, ROW_Y);
    lv_obj_set_size(g.arc, GAUGE, GAUGE);
    lv_arc_set_rotation(g.arc, 150);
    lv_arc_set_bg_angles(g.arc, 0, 240);
    lv_arc_set_range(g.arc, 0, 100);
    lv_arc_set_value(g.arc, 0);
    lv_obj_set_style_pad_all(g.arc, 0, 0);
    lv_obj_set_style_arc_width(g.arc, 16, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g.arc, 16, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g.arc, C_WELL, LV_PART_MAIN);
    lv_obj_set_style_arc_color(g.arc, C_BAR, LV_PART_INDICATOR);
    g.val = centered(text(s_stats, &font_xl, C_TEXT, x, ROW_Y + 40, 0, ""), GAUGE);
    g.cap = centered(text(s_stats, &font_s, C_TEXT, x, ROW_Y + 126, 0, cap), GAUGE);
    return g;
}

static void set_gauge(gauge_t *g, int pct, bool high)
{
    char b[12];
    if (lv_arc_get_value(g->arc) != pct) lv_arc_set_value(g->arc, pct);
    lv_color_t c = high ? C_WARN : C_BAR;
    if (!lv_color_eq(lv_obj_get_style_arc_color(g->arc, LV_PART_INDICATOR), c)) lv_obj_set_style_arc_color(g->arc, c, LV_PART_INDICATOR);
    snprintf(b, sizeof b, "%d%%", pct);
    set_text(g->val, b);
}

static void update_gauges(void)
{
    char b[24] = "CPU";
    if (s_m.cpu_temp >= 0) snprintf(b, sizeof b, "CPU %d\u00B0", s_m.cpu_temp);
    set_text(s_g_cpu.cap, b);
    set_gauge(&s_g_cpu, s_m.cpu_pct, false);
    set_gauge(&s_g_ram, s_m.ram_pct, s_m.ram_pct >= 95);
    int used = s_m.array_tb > 0 ? (int)(100 * (1 - s_m.array_free_tb / s_m.array_tb) + 0.5f) : 0;
    set_gauge(&s_g_disk, used, used >= 95);
}

// Download speed when the server reports it, otherwise the processor over the same minutes.
static void push_history(void)
{
    char b[32];
    static bool was_net = true;
    if (s_m.have_net != was_net) {
        was_net = s_m.have_net;
        lv_chart_set_all_value(s_chart, s_line, LV_CHART_POINT_NONE);
    }
    int top = 100, v = s_m.have_net ? (int)(s_m.net_rx * 10) : s_m.cpu_pct;
    lv_chart_set_next_value(s_chart, s_line, v);
    if (s_m.have_net) {
        snprintf(b, sizeof b, "%.0f", s_m.net_rx);
        set_text(s_net_val, b);
        const int32_t *y = lv_chart_get_series_y_array(s_chart, s_line);
        for (int i = 0; i < CHART_POINTS; i++)  // never zoom in past 10 Mb/s, so an idle line looks idle
            if (y[i] != LV_CHART_POINT_NONE && y[i] > top) top = y[i];
    } else set_text(s_net_val, "");
    set_text(s_net_cap, s_m.have_net ? "Mb/s down" : "CPU, 5 min");
    lv_chart_set_axis_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, 0, top);
}

// ---------- containers ----------
static lv_color_t letter_color(const char *name)
{
    static const uint32_t hue[] = {0x3C6E8F, 0x4C6A55, 0x7A5A86, 0x8A5A48, 0x4A5F9A, 0x6B6B3F};
    uint32_t h = 5381;
    while (*name) h = h * 33 + (uint8_t)*name++;
    return lv_color_hex(hue[h % 6]);
}

static void on_icon(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    s_picked = s_picked == i ? -1 : i;
    update_band();
}

// One icon, or a letter when there is none. Trouble gets a ring, and a stopped container fades.
static void icon_tile(int x, int y, int index)
{
    const container_t *c = &s_m.containers[index];
    const ui_icon_t *ic = icons_find(c->name);
    bool plate = !ic || ic->dark, off = !c->running && !c->level;
    lv_obj_t *t = box(s_grid, x, y, ICON_PX, ICON_PX, ic ? C_TILE : letter_color(c->name));
    lv_obj_set_style_radius(t, 14, 0);
    if (!plate) lv_obj_set_style_bg_opa(t, LV_OPA_TRANSP, 0);
    if (ic) {
        lv_obj_t *im = lv_image_create(t);
        lv_image_set_src(im, &ic->image);
        if (off) lv_obj_set_style_image_opa(im, LV_OPA_30, 0);
    } else {
        char b[2] = {c->name[0] >= 'a' && c->name[0] <= 'z' ? c->name[0] - 32 : c->name[0], 0};
        lv_obj_center(text(t, &font_xl, C_TEXT, 0, 0, 0, b));
    }
    if (off && plate) lv_obj_set_style_opa(t, LV_OPA_30, 0);
    if (c->level) {
        lv_obj_set_style_outline_width(t, 5, 0);
        lv_obj_set_style_outline_color(t, level_color(c->level), 0);
    }
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(t, 6);
    lv_obj_add_event_cb(t, on_icon, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)index);
}

static void update_grid(void)
{
    if (s_sheet >= sheets()) s_sheet = sheets() - 1;
    uint32_t h = 7 + s_sheet;
    for (int i = 0; i < s_m.n_containers; i++) {
        const container_t *c = &s_m.containers[i];
        for (const char *p = c->name; *p; p++) h = h * 31 + (uint8_t)*p;
        h = h * 31 + c->level * 4 + c->running * 2 + (icons_find(c->name) != NULL);
    }
    if (h == s_grid_shape) return;
    s_grid_shape = h;
    s_picked = -1;
    lv_obj_clean(s_grid);
    for (int i = s_sheet * PER_PAGE, n = 0; i < s_m.n_containers && n < PER_PAGE; i++, n++) icon_tile(28 + n % 7 * 108, 116 + n / 7 * 112, i);
}

// One mark for each page, the long one being where you are, coloured when that page holds trouble.
static void update_dots(void)
{
    int n = 1 + sheets(), here = s_page == PAGE_CONTAINERS ? 1 + s_sheet : 0;
    int stats = LVL_OK, boxes = containers_bad() ? LVL_WARN : LVL_OK;
    for (int i = 0; i < s_m.n_issues; i++)
        if (!s_m.issues[i].container && s_m.issues[i].level > stats) stats = s_m.issues[i].level;
    set_hidden(s_dots, is_list() || !s_have_model);
    uint32_t shape = 1 + n * 64 + here * 8 + stats * 2 + (boxes ? 1 : 0) + stats * 1024;
    if (shape == s_dot_shape) return;
    s_dot_shape = shape;
    lv_obj_clean(s_dots);
    for (int i = 0; i < n; i++) {
        int level = i == 0 ? stats : i == 1 ? boxes : LVL_OK;
        lv_obj_t *d = box(s_dots, 0, 0, i == here ? 44 : 14, 14, level && i != here ? level_color(level) : i == here ? C_TEXT : C_LINE);
        lv_obj_set_style_radius(d, 7, 0);
    }
}

// ---------- lists ----------
static void led(int y, lv_color_t c) { lv_obj_set_style_radius(box(s_list, 0, y, 20, 20, c), 10, 0); }
static void rule(int y) { box(s_list, 0, y, 740, 2, C_WELL); }

static void build_drives(void)
{
    const int H = 64;
    for (int i = 0; i < s_m.n_drives; i++) {
        const drive_t *d = &s_m.drives[i];
        int y = i * H;
        char b[32], f[16];
        led(y + 21, d->asleep && !d->level ? C_LINE : level_color(d->level));
        text(s_list, &font_m, C_TEXT, 36, y + 10, 170, d->name);
        if (d->used_pct >= 0) {
            lv_obj_t *track = box(s_list, 212, y + 20, 200, 22, C_WELL);
            lv_obj_set_style_radius(track, 5, 0);
            lv_obj_set_style_radius(box(track, 0, 0, 2 * d->used_pct, 22, C_BAR), 5, 0);
        }
        fmt_tb(f, sizeof f, d->free_tb >= 0 ? d->free_tb : d->size_tb);
        snprintf(b, sizeof b, d->free_tb >= 0 ? "%s free" : "%s", f);
        if (d->size_tb > 0) text(s_list, &font_s, C_TEXT, 430, y + 15, 170, b);
        bool heat = !strcmp(d->state, "Hot") || !strcmp(d->state, "Too hot");
        if (d->level && !heat) snprintf(b, sizeof b, "%s", d->state);
        else if (d->temp >= 0) snprintf(b, sizeof b, "%d\u00B0C", d->temp);
        else snprintf(b, sizeof b, "%s", d->asleep ? "Asleep" : "");
        lv_obj_t *l = text(s_list, &font_s, d->level ? level_color(d->level) : C_TEXT, 590, y + 15, 150, b);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
        rule(y + H - 2);
    }
}

static int alert_row(int y, int level, const char *t)
{
    char b[130];
    snprintf(b, sizeof b, "%s", t);
    if (b[0] >= 'a' && b[0] <= 'z') b[0] -= 32;
    lv_obj_t *l = lv_label_create(s_list);
    lv_obj_set_style_text_font(l, &font_m, 0);
    lv_obj_set_style_text_color(l, C_TEXT, 0);
    lv_obj_set_pos(l, 40, y + 8);
    lv_obj_set_width(l, 700);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, b);
    lv_obj_update_layout(l);
    led(y + 21, level_color(level));
    y += lv_obj_get_height(l) + 20;
    rule(y - 4);
    return y;
}

static void build_alerts(void)
{
    int y = 0;
    for (int i = 0; i < s_m.n_issues; i++) y = alert_row(y, s_m.issues[i].level, s_m.issues[i].text);
    if (!s_m.n_issues) y = alert_row(y, LVL_OK, "Nothing needs you right now");
    if (s_m.n_notes) text(s_list, &font_s, C_MUTED, 0, y + 14, 740, "Unread in Unraid"), y += 54;
    for (int i = 0; i < s_m.n_notes; i++) y = alert_row(y, s_m.notes[i].level, s_m.notes[i].text);
    if (!*s_signal) return;
    text(s_list, &font_s, C_MUTED, 0, y + 14, 740, "This screen's connection");
    y = alert_row(y + 54, s_signal_good ? LVL_OK : LVL_WARN, s_signal);
    alert_row(y, LVL_OK, s_history);
}

static void build_list(void)
{
    int32_t scroll = lv_obj_get_scroll_y(s_list);
    lv_obj_clean(s_list);
    if (s_page == PAGE_DRIVES) build_drives();
    else if (s_page == PAGE_ALERTS) build_alerts();
    lv_obj_update_layout(s_list);
    lv_obj_scroll_to_y(s_list, scroll, LV_ANIM_OFF);
}

// ---------- moving around ----------
static void refresh(void)
{
    set_hidden(s_stats, s_page != PAGE_STATS || !s_have_model);
    set_hidden(s_grid, s_page != PAGE_CONTAINERS);
    set_hidden(s_list, !is_list());
    if (s_page == PAGE_CONTAINERS) update_grid();
    if (is_list()) build_list();
    update_dots();
    update_band();
}

void ui_show_page(ui_page_t page)
{
    if (page != PAGE_STATS && !s_have_model) return;
    if (page != s_page) s_sheet = 0;
    s_page = page;
    s_picked = -1;
    lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
    refresh();
}

static void step(int by)
{
    if (is_list()) {
        if (by < 0) ui_show_page(PAGE_STATS);
        return;
    }
    int at = (s_page == PAGE_CONTAINERS ? 1 + s_sheet : 0) + by;
    if (at < 0 || at > sheets()) return;
    ui_show_page(at ? PAGE_CONTAINERS : PAGE_STATS);
    s_sheet = at ? at - 1 : 0;
    refresh();
}

static void on_band(lv_event_t *e) { ui_show_page(is_list() ? PAGE_STATS : PAGE_ALERTS); }
static void on_bays(lv_event_t *e) { ui_show_page(PAGE_DRIVES); }

static void on_dots(lv_event_t *e)
{
    int at = s_page == PAGE_CONTAINERS ? 1 + s_sheet : 0;
    step(at == sheets() ? -at : 1);
}

static void on_swipe(lv_event_t *e)
{
    lv_indev_t *in = lv_indev_active();
    lv_dir_t dir = in ? lv_indev_get_gesture_dir(in) : LV_DIR_NONE;
    if (dir != LV_DIR_LEFT && dir != LV_DIR_RIGHT) return;
    lv_indev_wait_release(in);  // so the same touch doesn't also press something
    step(dir == LV_DIR_LEFT ? 1 : -1);
}

static void tap(lv_obj_t *o, lv_event_cb_t cb)
{
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, cb, LV_EVENT_SHORT_CLICKED, NULL);
}

static lv_obj_t *layer(void)
{
    lv_obj_t *l = box(s_main, 0, 0, 800, 480, C_BG);
    lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    return l;
}

void ui_init(void)
{
    s_main = lv_screen_active();
    lv_obj_set_style_bg_color(s_main, C_BG, 0);
    lv_obj_remove_flag(s_main, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_main, on_swipe, LV_EVENT_GESTURE, NULL);

    s_stats = layer();
    s_bay_box = box(s_stats, 0, 0, 800, ROW_Y - 8, C_BG);
    tap(s_bay_box, on_bays);
    s_g_cpu = gauge(MARGIN, "CPU");
    s_g_ram = gauge(MARGIN + 182, "RAM");
    s_g_disk = gauge(MARGIN + 364, "Array");
    s_net_val = text(s_stats, &font_xl, C_TEXT, 588, ROW_Y - 10, 0, "");
    s_net_cap = text(s_stats, &font_s, C_TEXT, 588, ROW_Y + 126, 0, "");
    s_chart = lv_chart_create(s_stats);
    lv_obj_remove_style_all(s_chart);
    lv_obj_remove_flag(s_chart, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(s_chart, 588, ROW_Y + 58);
    lv_obj_set_size(s_chart, 188, 58);
    lv_obj_set_style_line_width(s_chart, 4, LV_PART_ITEMS);
    lv_obj_set_style_line_rounded(s_chart, true, LV_PART_ITEMS);
    lv_obj_set_style_size(s_chart, 0, 0, LV_PART_INDICATOR);
    lv_chart_set_type(s_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_div_line_count(s_chart, 0, 0);
    lv_chart_set_update_mode(s_chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_point_count(s_chart, CHART_POINTS);
    s_line = lv_chart_add_series(s_chart, C_BAR, LV_CHART_AXIS_PRIMARY_Y);

    s_grid = layer();
    s_list = box(s_main, MARGIN, BAND_H + 6, 760, 480 - BAND_H - 6, C_BG);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_style_pad_bottom(s_list, 16, 0);
    lv_obj_set_style_bg_color(s_list, C_LINE, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(s_list, 6, LV_PART_SCROLLBAR);

    s_dots = box(s_main, 250, 446, 300, 34, C_BG);
    lv_obj_add_flag(s_dots, LV_OBJ_FLAG_HIDDEN);
    tap(s_dots, on_dots);
    lv_obj_set_flex_flow(s_dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_dots, 14, 0);

    s_band = box(s_main, 0, 0, 800, BAND_H, C_BG);
    tap(s_band, on_band);
    s_icon = text(s_band, &lv_font_montserrat_40, C_MUTED, MARGIN, 24, 0, LV_SYMBOL_WIFI);
    s_title = text(s_band, &font_l, C_TEXT, 88, 5, 530, "");
    s_subtitle = text(s_band, &font_s, C_MUTED, 88, 55, 540, "");
    s_clock = text(s_band, &font_xl, C_TEXT, 636, 18, 0, "");
    lv_obj_set_width(s_clock, 140);
    lv_obj_set_style_text_align(s_clock, LV_TEXT_ALIGN_RIGHT, 0);
    s_check = box(s_band, 0, BAND_H - 8, 0, 8, C_BAR);
    update_band();
}

void ui_set_model(const model_t *m)
{
    s_m = *m;
    s_have_model = true;
    s_model_tick = lv_tick_get();
    s_link = LINK_OK;
    lv_obj_set_style_opa(s_stats, LV_OPA_COVER, 0);
    lv_obj_set_style_opa(s_grid, LV_OPA_COVER, 0);
    update_bays();
    update_gauges();
    push_history();
    refresh();
}

void ui_set_link(ui_link_t link, const char *server)
{
    if (server) snprintf(s_server, sizeof s_server, "%s", server);
    if (link == s_link) return;
    s_link = link;
    lv_obj_set_style_opa(s_stats, LV_OPA_30, 0);
    lv_obj_set_style_opa(s_grid, LV_OPA_30, 0);
    update_band();
}

void ui_set_connection(const char *signal, bool good, const char *history)
{
    snprintf(s_signal, sizeof s_signal, "%s", signal);
    snprintf(s_history, sizeof s_history, "%s", history);
    s_signal_good = good;
}

void ui_icons_changed(void)
{
    if (s_page == PAGE_CONTAINERS) update_grid();
}

void ui_tick(void)
{
    if (s_setup) return;
    if (s_page != PAGE_STATS && lv_display_get_inactive_time(NULL) > PAGE_TIMEOUT_MS) ui_show_page(PAGE_STATS);
    else update_band();
}

void ui_show_setup(const char *ssid, const char *password, const char *url)
{
    char b[160];
    if (s_setup) return;
    s_setup = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_setup, C_BG, 0);
    lv_obj_remove_flag(s_setup, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *card = box(s_setup, 28, 90, 300, 300, lv_color_white());
    lv_obj_set_style_radius(card, 8, 0);
    lv_obj_t *qr = lv_qrcode_create(card);
    lv_qrcode_set_size(qr, 264);
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    snprintf(b, sizeof b, "WIFI:T:WPA;S:%s;P:%s;;", ssid, password);
    lv_qrcode_update(qr, b, strlen(b));
    lv_obj_center(qr);

    text(s_setup, &font_m, C_TEXT, 360, 62, 0, "1. Scan with your phone");
    text(s_setup, &font_s, C_MUTED, 398, 108, 0, ssid);
    snprintf(b, sizeof b, "Password %s", password);
    text(s_setup, &font_s, C_MUTED, 398, 142, 0, b);
    text(s_setup, &font_m, C_TEXT, 360, 206, 0, "2. Open the setup page");
    text(s_setup, &font_s, C_MUTED, 398, 252, 0, url);
    text(s_setup, &font_m, C_TEXT, 360, 316, 0, "3. Fill it in and Save");
    text(s_setup, &font_s, C_MUTED, 398, 362, 0, "The screen then restarts");
    lv_screen_load(s_setup);
}
