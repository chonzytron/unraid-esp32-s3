// The dashboard screens. The panel is only 108 mm wide and is read from across a desk, so the smallest
// text is 26 px and each page says few things. Pages sit side by side and a sideways swipe moves between them:
//   Stats        the drives as bays filled to how full they are, three gauges, and the network
//   Containers   one icon each, 21 to a page
//   Usage        the containers using the most processor and memory
//   Weather      now, and the next days, when a town is set
//   Photos       a picture frame, when Immich is set up. It stays up, and the other pages come back to it
//   To-dos       unfinished Joplin tasks, when Joplin is set up. A tap ticks one off
//   Calendar     the date, the time, and this month
// The pages go round, so the last one is one swipe back from the first. ui_set_order() changes their order.
// Tapping the top bar opens Alerts, tapping the drives lists them, and tapping a container opens its buttons.
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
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
#define C_SUN   lv_color_hex(0xFFC83D)
#define C_CLOUD lv_color_hex(0xD5DFE4)
#define C_STORM lv_color_hex(0x8FA0AA)

#define BAND_H 96
#define MARGIN 24
#define BAY_TOP 114
#define BAY_H 142
#define ROW_Y 278
#define GAUGE 158
#define CHART_POINTS 60
#define PER_PAGE 21
#define PAGE_TIMEOUT_MS 60000
#define SURE_MS 10000      // how long "Stop it?" waits for an answer
#define TOP 4              // rows in each column of the usage page

typedef struct { lv_obj_t *well, *fill, *label, *foot; } bay_t;
typedef struct { lv_obj_t *arc, *val, *cap; } gauge_t;

static BIG model_t s_m;
static bool s_have_model;
static uint32_t s_model_tick;
static ui_link_t s_link = LINK_STARTING;
static char s_server[72], s_signal[60], s_history[400], s_why[90];
static bool s_signal_good;
static ui_page_t s_page;
static int s_sheet;         // which page of container icons

// The container whose buttons are showing
typedef enum { BOX_READY, BOX_SURE, BOX_BUSY } box_state_t;
static char s_box[40], s_box_note[96], s_box_busy[40];  // s_box_busy: the one a button was pressed for
static box_state_t s_box_state;
static act_t s_box_act;
static uint32_t s_box_tick, s_box_shape;
static ui_page_t s_box_from;
static ui_control_t s_control;

static BIG usage_t s_usage[MAX_CONTAINERS];
static int s_n_usage;
static usage_state_t s_usage_state;
static volatile bool s_usage_wanted;

static bool s_have_place, s_have_weather;
static char s_place[60], s_weather_note[64];
static weather_t s_weather;

static bool s_have_photos;
static volatile bool s_photos_wanted;
static void (*s_next_photo)(void);
static lv_image_dsc_t s_photo;
static bool s_have_todos;
static volatile bool s_todos_wanted;
static todo_t s_todos[MAX_TODOS];
static int s_n_todos;
static char s_todo_note[96], s_todo_busy[40];
static ui_todo_t s_todo_cb;
#define N_PAGES 7
static ui_page_t s_order[N_PAGES] = {PAGE_STATS, PAGE_CONTAINERS, PAGE_USAGE, PAGE_TODOS, PAGE_CALENDAR, PAGE_WEATHER, PAGE_PHOTOS};
static int s_cal_year, s_cal_month, s_cal_day;  // month on show. 0 means follow today
static int s_n_order = N_PAGES;
static ui_page_t s_home;       // the page the others go back to: the first, or Photos once that has been opened
static ui_page_t s_list_from;  // where Alerts or Drives was opened

static lv_obj_t *s_main, *s_setup, *s_band, *s_icon, *s_title, *s_subtitle, *s_clock, *s_check;
static lv_obj_t *s_stats, *s_grid, *s_busy, *s_boxp, *s_sky, *s_frame, *s_picture, *s_caption, *s_photo_clock, *s_photo_alert, *s_list, *s_todos_page, *s_todo_list, *s_cal, *s_bay_box, *s_dots;
static bay_t s_bays[MAX_DRIVES];
static int s_n_bays = -1;
static uint32_t s_bay_shape, s_grid_shape, s_dot_shape;
static gauge_t s_g_cpu, s_g_ram, s_g_disk;
static lv_obj_t *s_chart, *s_net_val, *s_net_cap;
static lv_chart_series_t *s_line;
typedef struct { lv_obj_t *row, *tile, *name, *val, *bar; char shown[40]; bool icon; } top_t;
static top_t s_top[2][TOP];
static lv_obj_t *s_busy_note, *s_box_cpu, *s_box_ram;
static void refresh(void);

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
static bool is_open(void) { return is_list() || s_page == PAGE_BOX; }  // opened from a page, with a way back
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

static void link_title(char *dst, size_t cap)
{
    if (s_link == LINK_NO_SERVER) snprintf(dst, cap, "Can't reach %.60s", *s_m.host ? s_m.host : s_server);
    else snprintf(dst, cap, "%s", s_link == LINK_NO_WIFI ? "Wi-Fi is down" : s_link == LINK_KEY_REFUSED ? "API key refused" : s_link == LINK_DENIED ? "API key needs access"
                  : s_link == LINK_NOT_API ? (s_have_model ? "Unraid's API has a problem" : "No Unraid API there") : s_link == LINK_HTTPS ? "Use an https:// address" : "Connecting");
}

static void band_no_link(void)
{
    char title[90], sub[130], last[24] = "";
    const char *hold = "Hold the screen 6 s for setup";
    if (s_have_model) {
        char c[8];
        fmt_clock(c, sizeof c, s_m.now, NULL);
        snprintf(last, sizeof last, "Last heard at %s", c);
    }
    link_title(title, sizeof title);
    if (s_link == LINK_NO_WIFI) {
        band(C_WARN, C_DARK, C_DARK, LV_SYMBOL_WIFI, title, s_have_model ? last : hold);
        return;
    }
    if (s_link == LINK_STARTING) {
        band(C_BG, C_TEXT, C_MUTED, LV_SYMBOL_WIFI, title, "");
        return;
    }
    bool say_why = s_have_model && *s_why && (s_link == LINK_NO_SERVER || s_link == LINK_NOT_API);
    if (say_why) snprintf(sub, sizeof sub, "%s", s_why);
    else snprintf(sub, sizeof sub, "%s", s_link == LINK_DENIED ? "to ARRAY and INFO" : s_link == LINK_NO_SERVER && s_have_model ? last : hold);
    if (sub[0] >= 'a' && sub[0] <= 'z' && say_why) sub[0] -= 32;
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

static int box_index(void)
{
    for (int i = 0; i < s_m.n_containers; i++)
        if (!strcmp(s_m.containers[i].name, s_box)) return i;
    return -1;
}

static void band_box(void)
{
    int i = box_index();
    const container_t *c = i < 0 ? NULL : &s_m.containers[i];
    bool warn = c && c->level;
    band(warn ? C_WARN : C_WELL, warn ? C_DARK : C_TEXT, warn ? C_DARK : C_TEXT, LV_SYMBOL_LEFT, s_box, c ? c->state : "");
}

static void band_usage(void)
{
    char t[48];
    snprintf(t, sizeof t, "CPU %d%%, RAM %d%%", s_m.cpu_pct, s_m.ram_pct);
    band_level(LVL_OK, t, "Busiest containers right now");
}

static void band_weather(void)
{
    // Open-Meteo asks to be named wherever its forecast is shown.
    band(C_BG, C_TEXT, C_BAR, LV_SYMBOL_GPS, *s_place ? s_place : "Weather", "Forecast from Open-Meteo.com");
}

static int todos_late(void)
{
    int n = 0, i;
    int64_t now = clock_now() * 1000;
    for (i = 0; i < s_n_todos; i++) n += s_todos[i].due && s_todos[i].due < now;
    return n;
}

static void band_todos(void)
{
    char t[48], sub[96] = "";
    int late = todos_late();
    if (*s_todo_note) {
        band_level(LVL_WARN, "To-dos", s_todo_note);
        return;
    }
    if (!s_n_todos && !*s_todo_busy) {
        band(C_BG, C_TEXT, C_OK, LV_SYMBOL_OK, "To-dos", s_have_todos ? "Nothing left" : "Getting the to-dos...");
        return;
    }
    snprintf(t, sizeof t, "%d left", s_n_todos);
    if (late == 1) strcpy(sub, "1 overdue");
    else if (late) snprintf(sub, sizeof sub, "%d overdue", late);
    else if (*s_todo_busy) strcpy(sub, "Saving...");
    else strcpy(sub, "Tap one to tick it off");
    band(C_BG, C_TEXT, C_OK, LV_SYMBOL_OK, t, sub);
}

static void local_now(struct tm *t)
{
    time_t x = (time_t)clock_now();
    localtime_r(&x, t);
}

static void band_calendar(void)
{
    static const char *days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    char date[16];
    struct tm t;
    if (!s_have_model || !s_m.now) {
        band(C_BG, C_TEXT, C_MUTED, LV_SYMBOL_OK, "Calendar", "Waiting for the time");
        return;
    }
    local_now(&t);
    snprintf(date, sizeof date, "%02d/%02d/%04d", t.tm_mday % 100, (t.tm_mon + 1) % 100, (t.tm_year + 1900) % 10000);
    band(C_BG, C_TEXT, C_BAR, LV_SYMBOL_OK, date, days[t.tm_wday]);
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

// The picture frame has no top bar: only the time, and a strip along the top when something needs a look.
static void update_frame(void)
{
    char c[8];
    if (s_have_model && s_m.now) {
        fmt_clock(c, sizeof c, clock_now(), NULL);
        set_text(s_photo_clock, c);
    }
    bool lost = s_link != LINK_OK;
    int level = lost ? LVL_BAD : s_m.level;
    set_hidden(s_photo_alert, level == LVL_OK);
    if (level == LVL_OK) return;
    char t[100];
    if (lost) link_title(t, sizeof t);
    else snprintf(t, sizeof t, "%s", s_m.n_issues ? s_m.issues[0].text : "");
    if (t[0] >= 'a' && t[0] <= 'z') t[0] -= 32;
    set_text(s_photo_alert, t);
    set_color(s_photo_alert, level == LVL_BAD ? C_TEXT : C_DARK);
    lv_color_t bg = level == LVL_BAD ? C_BADBG : C_WARN;
    if (!lv_color_eq(lv_obj_get_style_bg_color(s_photo_alert, 0), bg)) lv_obj_set_style_bg_color(s_photo_alert, bg, 0);
}

static void update_band(void)
{
    char c[8];
    if (s_page == PAGE_PHOTOS) {
        update_frame();
        return;
    }
    if (s_link != LINK_OK) band_no_link();
    else if (is_list()) band_list();
    else if (s_page == PAGE_BOX) band_box();
    else if (s_page == PAGE_CONTAINERS) band_containers();
    else if (s_page == PAGE_USAGE) band_usage();
    else if (s_page == PAGE_WEATHER) band_weather();
    else if (s_page == PAGE_TODOS) band_todos();
    else if (s_page == PAGE_CALENDAR) band_calendar();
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

static void refresh(void);

// ---------- containers ----------
static lv_color_t letter_color(const char *name)
{
    static const uint32_t hue[] = {0x3C6E8F, 0x4C6A55, 0x7A5A86, 0x8A5A48, 0x4A5F9A, 0x6B6B3F};
    uint32_t h = 5381;
    while (*name) h = h * 33 + (uint8_t)*name++;
    return lv_color_hex(hue[h % 6]);
}

static void open_box(const char *name)
{
    snprintf(s_box, sizeof s_box, "%s", name);
    s_box_from = s_page == PAGE_USAGE ? PAGE_USAGE : PAGE_CONTAINERS;
    s_box_shape = 0;
    if (s_box_state != BOX_BUSY) s_box_state = BOX_READY, s_box_note[0] = 0;
    ui_show_page(PAGE_BOX);
}

static void on_icon(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < s_m.n_containers) open_box(s_m.containers[i].name);
}

// One icon, or a letter when there is none.
static lv_obj_t *icon_tile(lv_obj_t *parent, int x, int y, int px, const char *name, bool faded)
{
    const ui_icon_t *ic = icons_find(name);
    bool plate = !ic || ic->dark;
    lv_obj_t *t = box(parent, x, y, px, px, ic ? C_TILE : letter_color(name));
    lv_obj_set_style_radius(t, px / 7, 0);
    if (!plate) lv_obj_set_style_bg_opa(t, LV_OPA_TRANSP, 0);
    if (ic) {
        lv_obj_t *im = lv_image_create(t);
        lv_image_set_src(im, &ic->image);
        if (px != ICON_PX) {
            lv_obj_set_size(im, px, px);
            lv_image_set_inner_align(im, LV_IMAGE_ALIGN_STRETCH);
        }
        if (faded) lv_obj_set_style_image_opa(im, LV_OPA_30, 0);
    } else {
        char b[2] = {name[0] >= 'a' && name[0] <= 'z' ? name[0] - 32 : name[0], 0};
        lv_obj_center(text(t, px < ICON_PX ? &font_l : &font_xl, C_TEXT, 0, 0, 0, b));
    }
    if (faded && plate) lv_obj_set_style_opa(t, LV_OPA_30, 0);
    return t;
}

// Trouble gets a ring, and a stopped container fades.
static void grid_tile(int x, int y, int index)
{
    const container_t *c = &s_m.containers[index];
    lv_obj_t *t = icon_tile(s_grid, x, y, ICON_PX, c->name, !c->running && !c->level);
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
    lv_obj_clean(s_grid);
    for (int i = s_sheet * PER_PAGE, n = 0; i < s_m.n_containers && n < PER_PAGE; i++, n++) grid_tile(28 + n % 7 * 108, 116 + n / 7 * 112, i);
}

// ---------- usage ----------
static const usage_t *usage_of(const char *id)
{
    for (int i = 0; i < s_n_usage; i++)
        if (!strcmp(s_usage[i].id, id)) return &s_usage[i];
    return NULL;
}

// Docker counts a busy thread as 100%, so a container can pass that. Here it is a share of the whole processor.
static float cpu_share(const usage_t *u) { return u->cpu / (s_m.cpu_threads > 0 ? s_m.cpu_threads : 1); }

static void fmt_cpu(char *b, size_t n, float pct) { snprintf(b, n, pct < 9.95f ? "%.1f%%" : "%.0f%%", pct); }

static void fmt_gb(char *b, size_t n, float gb)
{
    if (gb < 0.9995f) snprintf(b, n, "%.0f MB", gb * 1024);
    else snprintf(b, n, "%.1f GB", gb);
}

static void on_top(lv_event_t *e)
{
    const top_t *t = lv_event_get_user_data(e);
    if (*t->shown) open_box(t->shown);
}

static void build_usage(void)
{
    for (int col = 0; col < 2; col++) {
        int x = col ? 412 : MARGIN;
        text(s_busy, &font_s, C_TEXT, x, 104, 0, col ? "Memory" : "CPU");
        for (int i = 0; i < TOP; i++) {
            top_t *t = &s_top[col][i];
            t->row = box(s_busy, x, 140 + i * 76, 364, 72, C_BG);
            t->name = text(t->row, &font_s, C_TEXT, 76, 4, 172, "");
            t->val = text(t->row, &font_m, C_TEXT, 234, 0, 130, "");
            lv_obj_set_style_text_align(t->val, LV_TEXT_ALIGN_RIGHT, 0);
            lv_obj_t *track = box(t->row, 76, 46, 288, 14, C_WELL);
            lv_obj_set_style_radius(track, 5, 0);
            t->bar = box(track, 0, 0, 0, 14, C_BAR);
            lv_obj_set_style_radius(t->bar, 5, 0);
            lv_obj_add_flag(t->row, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(t->row, on_top, LV_EVENT_SHORT_CLICKED, t);
        }
    }
    s_busy_note = text(s_busy, &font_m, C_TEXT, 60, 220, 0, "");
    lv_obj_set_width(s_busy_note, 680);
    lv_label_set_long_mode(s_busy_note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_busy_note, LV_TEXT_ALIGN_CENTER, 0);
}

static void update_usage(void)
{
    const char *note = s_usage_state == USAGE_TOO_OLD ? "This needs a newer Unraid API than your server has"
                       : s_usage_state == USAGE_FAILED ? "Unraid isn't sending this right now. Trying again."
                       : s_usage_state == USAGE_WAITING || !s_n_usage ? "Measuring..." : "";
    set_text(s_busy_note, note);
    for (int col = 0; col < 2; col++) {
        bool used[MAX_CONTAINERS] = {false};
        float most = 0;
        for (int i = 0; i < TOP; i++) {
            top_t *t = &s_top[col][i];
            int best = -1;
            float top = -1;
            for (int k = 0; k < s_m.n_containers && !*note; k++) {
                const usage_t *u = used[k] ? NULL : usage_of(s_m.containers[k].id);
                float v = !u ? -1 : col ? u->gb : cpu_share(u);
                if (v > top) top = v, best = k;
            }
            set_hidden(t->row, best < 0);
            if (best < 0) continue;
            used[best] = true;
            if (!i) most = top;
            const char *name = s_m.containers[best].name;
            bool icon = icons_find(name) != NULL;
            if (!t->tile || strcmp(t->shown, name) || t->icon != icon) {
                if (t->tile) lv_obj_delete(t->tile);
                t->tile = icon_tile(t->row, 0, 2, 64, name, false);
                t->icon = icon;
                snprintf(t->shown, sizeof t->shown, "%s", name);
                set_text(t->name, name);
            }
            char b[24];
            if (col) fmt_gb(b, sizeof b, top);
            else fmt_cpu(b, sizeof b, top);
            set_text(t->val, b);
            int w = most > 0 ? (int)(288 * top / most) : 0;
            if (w < 6) w = 6;
            if (lv_obj_get_style_width(t->bar, 0) != w) lv_obj_set_width(t->bar, w);
        }
    }
}

// ---------- one container ----------
static const char *verb(act_t a) { return a == ACT_START ? "Start" : a == ACT_STOP ? "Stop" : "Restart"; }

static void box_go(act_t act)
{
    int i = box_index();
    if (i < 0 || !s_control || !*s_m.containers[i].id) return;
    s_box_state = BOX_BUSY;
    s_box_act = act;
    s_box_tick = lv_tick_get();
    strcpy(s_box_busy, s_box);
    s_control(s_m.containers[i].id, act);
}

static void on_button(lv_event_t *e)
{
    int what = (int)(intptr_t)lv_event_get_user_data(e);  // an act_t, or 10 for "I'm sure", or 11 for Cancel
    if (s_box_state == BOX_BUSY) return;
    s_box_note[0] = 0;
    if (what == 10) box_go(s_box_act);
    else if (what == 11) s_box_state = BOX_READY;
    else if (what == ACT_START) box_go(ACT_START);
    else s_box_state = BOX_SURE, s_box_act = (act_t)what, s_box_tick = lv_tick_get();
    refresh();
}

static void button(int x, int w, lv_color_t c, const char *label, int what)
{
    lv_obj_t *b = box(s_boxp, x, 320, w, 124, c);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_center(text(b, &font_l, C_TEXT, 0, 0, 0, label));
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, on_button, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)what);
}

static void update_box(void)
{
    int i = box_index();
    if (i < 0) {  // removed in Unraid
        ui_show_page(s_box_from);
        return;
    }
    const container_t *c = &s_m.containers[i];
    if (s_box_state == BOX_SURE && lv_tick_elaps(s_box_tick) > SURE_MS) s_box_state = BOX_READY;
    uint32_t h = 3 + s_box_state * 8 + s_box_act + c->running * 64 + (icons_find(c->name) != NULL) * 128;
    for (const char *p = s_box_note; *p; p++) h = h * 31 + (uint8_t)*p;
    if (h != s_box_shape) {
        char b[100] = "";
        s_box_shape = h;
        lv_obj_clean(s_boxp);
        icon_tile(s_boxp, MARGIN, 122, ICON_PX, c->name, !c->running && !c->level);
        s_box_cpu = text(s_boxp, &font_xl, C_TEXT, 160, 112, 230, "");
        s_box_ram = text(s_boxp, &font_xl, C_TEXT, 410, 112, 366, "");
        text(s_boxp, &font_s, C_TEXT, 160, 182, 0, c->running ? "CPU" : "");
        text(s_boxp, &font_s, C_TEXT, 410, 182, 0, c->running ? "Memory" : "");
        if (s_box_state == BOX_BUSY && strcmp(s_box, s_box_busy)) snprintf(b, sizeof b, "Waiting for %s to finish", s_box_busy);
        else if (s_box_state == BOX_BUSY)
            snprintf(b, sizeof b, "%s...", s_box_act == ACT_START ? "Starting" : s_box_act == ACT_STOP ? "Stopping" : "Restarting");
        else if (s_box_state == BOX_SURE) snprintf(b, sizeof b, "%s it?", verb(s_box_act));
        else snprintf(b, sizeof b, "%s", s_box_note);
        lv_obj_t *l = text(s_boxp, &font_m, *s_box_note && s_box_state == BOX_READY ? C_WARN : C_TEXT, MARGIN, 226, 752, b);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_height(l, LV_SIZE_CONTENT);
        // Cancel takes the place of the button just pressed, so pressing twice never stops anything.
        if (s_box_state == BOX_SURE) {
            bool left = s_box_act == ACT_STOP;
            button(left ? MARGIN : 408, 368, C_BADBG, verb(s_box_act), 10);
            button(left ? 408 : MARGIN, 368, C_WELL, "Cancel", 11);
        } else if (s_box_state == BOX_READY && c->running) {
            button(MARGIN, 368, C_FILL, "Restart", ACT_RESTART);
            button(408, 368, C_WELL, "Stop", ACT_STOP);
        } else if (s_box_state == BOX_READY) button(MARGIN, 752, C_FILL, "Start", ACT_START);
    }
    const usage_t *u = c->running ? usage_of(c->id) : NULL;
    char v[24] = "";
    if (u) fmt_cpu(v, sizeof v, cpu_share(u));
    else if (c->running) strcpy(v, "-");
    set_text(s_box_cpu, v);
    if (u) fmt_gb(v, sizeof v, u->gb);
    set_text(s_box_ram, v);
}

// ---------- weather ----------
static lv_obj_t *blob(lv_obj_t *p, int x, int y, int w, int h, lv_color_t c)
{
    lv_obj_t *o = box(p, x, y, w, h, c);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    return o;
}

// Draws a WMO weather code in a square of side n.
static void sky_icon(int x, int y, int n, int code, bool night)
{
    lv_obj_t *p = box(s_sky, x, y, n, n, C_BG);
#define U(v) ((v) * n / 100)
    bool fog = code == 45 || code == 48, snow = (code >= 71 && code <= 77) || code == 85 || code == 86, storm = code >= 95;
    bool rain = !snow && !storm && code >= 51, cloud = code >= 2, sun = code <= 2 || (code >= 80 && code <= 82);
    if (sun && code >= 0) {
        int d = cloud ? U(46) : U(68), sx = cloud ? U(46) : U(16), sy = cloud ? U(4) : U(16);
        blob(p, sx, sy, d, d, night ? C_CLOUD : C_SUN);
        if (night) blob(p, sx + d * 35 / 100, sy - d * 12 / 100, d * 85 / 100, d * 85 / 100, C_BG);  // a bite out of it makes a moon
    }
    if (cloud) {
        lv_color_t c = storm || code == 3 || rain ? C_STORM : C_CLOUD;
        int top = rain || snow || storm || fog ? U(12) : U(26);
        blob(p, U(6), top + U(20), U(38), U(38), c);
        blob(p, U(26), top + U(2), U(46), U(46), c);
        blob(p, U(56), top + U(22), U(36), U(36), c);
        blob(p, U(6), top + U(34), U(86), U(24), c);
    }
    for (int i = 0; i < 3 && rain; i++) blob(p, U(24 + i * 22), U(76 + i % 2 * 4), U(8), U(18), C_BAR);
    for (int i = 0; i < 3 && snow; i++) blob(p, U(22 + i * 22), U(78 + i % 2 * 8), U(12), U(12), C_TEXT);
    for (int i = 0; i < 2 && fog; i++) blob(p, U(10 + i * 8), U(76 + i * 13), U(78 - i * 10), U(7), C_CLOUD);
    if (storm) {
        static const lv_point_precise_t big[] = {{16, 0}, {4, 20}, {18, 20}, {8, 40}}, small[] = {{10, 0}, {2, 12}, {11, 12}, {5, 24}};
        lv_obj_t *l = lv_line_create(p);
        lv_line_set_points(l, n > 100 ? big : small, 4);
        lv_obj_set_style_line_width(l, n > 100 ? 8 : 5, 0);
        lv_obj_set_style_line_color(l, C_SUN, 0);
        lv_obj_set_pos(l, U(42), U(68));
    }
#undef U
}

static void fact(int x, const char *value, const char *what, lv_color_t c)
{
    centered(text(s_sky, &font_xl, c, x, 108, 0, value), 150);
    centered(text(s_sky, &font_s, C_TEXT, x, 178, 0, what), 150);
}

static void build_weather(void)
{
    char b[40];
    lv_obj_clean(s_sky);
    if (!s_have_weather) {
        lv_obj_t *l = text(s_sky, &font_m, C_TEXT, 60, 220, 0, *s_weather_note ? s_weather_note : "Getting the forecast...");
        lv_obj_set_width(l, 680);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    const weather_t *w = &s_weather;
    const weather_day_t *t = &w->days[0];
    sky_icon(MARGIN, 104, 112, w->code, !w->daylight);
    snprintf(b, sizeof b, "%d\u00B0", w->temp);
    text(s_sky, &font_xl, C_TEXT, 156, 108, 0, b);
    text(s_sky, &font_s, C_TEXT, 156, 178, 160, weather_words(w->code, w->daylight));
    // Australia's health advice asks for sun protection from 3, and 8 and up is "very high"
    if (t->rain >= 0) snprintf(b, sizeof b, "%d%%", t->rain), fact(320, b, "Rain today", C_TEXT);
    if (t->uv >= 0) snprintf(b, sizeof b, "%d", t->uv), fact(476, b, "UV today", t->uv >= 8 ? C_BAD : t->uv >= 3 ? C_WARN : C_TEXT);
    if (w->wind >= 0) snprintf(b, sizeof b, "%d", w->wind), fact(632, b, "Wind km/h", C_TEXT);
    box(s_sky, MARGIN, 226, 752, 2, C_WELL);
    for (int i = 0; i < w->n_days; i++) {
        const weather_day_t *d = &w->days[i];
        int x = MARGIN + i * 151;
        centered(text(s_sky, &font_s, C_TEXT, x, 236, 0, i ? d->day : "Today"), 148);
        sky_icon(x + 40, 270, 68, d->code, false);
        lv_obj_t *l = text(s_sky, &font_m, C_TEXT, x, 344, 0, "");
        if (d->max != -99) snprintf(b, sizeof b, "%d\u00B0", d->max), lv_label_set_text(l, b);
        centered(l, 148);
        *b = 0;
        if (d->min != -99) snprintf(b, sizeof b, "%d\u00B0", d->min);
        centered(text(s_sky, &font_s, C_MUTED, x, 382, 0, b), 148);
        if (i && d->rain >= 20) snprintf(b, sizeof b, "%d%%", d->rain), centered(text(s_sky, &font_s, C_BAR, x, 412, 0, b), 148);
    }
}

// ---------- to-dos ----------
static void fmt_due(char *b, size_t n, int64_t due_ms, int *late)
{
    static const char *days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    struct tm d, t;
    time_t due, now;
    *late = 0;
    *b = 0;
    if (!due_ms || !s_have_model || !s_m.now) return;
    due = (time_t)(due_ms / 1000), now = (time_t)clock_now();
    localtime_r(&due, &d);
    localtime_r(&now, &t);
    if (due < now) snprintf(b, n, "Overdue"), *late = 2;
    else if (d.tm_year == t.tm_year && d.tm_yday == t.tm_yday) snprintf(b, n, "Today"), *late = 1;
    else if (due < now + 6 * 86400) snprintf(b, n, "%s", days[d.tm_wday]);
    else snprintf(b, n, "%d %s", d.tm_mday, months[d.tm_mon]);
}

static void on_todo(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (*s_todo_busy || i < 0 || i >= s_n_todos || !s_todo_cb) return;
    strcpy(s_todo_busy, s_todos[i].id);
    s_todo_note[0] = 0;
    s_todo_cb(s_todos[i].id);
    refresh();
}

static void build_todos(void)
{
    const int H = 64;
    int32_t scroll = lv_obj_get_scroll_y(s_todo_list);
    lv_obj_clean(s_todo_list);
    if (!s_n_todos) {
        lv_obj_t *l = text(s_todo_list, &font_m, C_TEXT, 0, 80, 740, *s_todo_note ? s_todo_note : "Nothing to do");
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_height(l, LV_SIZE_CONTENT);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    for (int i = 0; i < s_n_todos; i++) {
        const todo_t *t = &s_todos[i];
        int y = i * H, late = 0;
        char due[16];
        bool busy = !strcmp(t->id, s_todo_busy);
        lv_obj_t *row = box(s_todo_list, 0, y, 740, H - 2, C_BG);
        lv_obj_t *mark = box(row, 0, 16, 32, 32, busy ? C_OK : C_WELL);
        lv_obj_set_style_radius(mark, 6, 0);
        fmt_due(due, sizeof due, t->due, &late);
        text(row, &font_m, busy ? C_MUTED : C_TEXT, 48, 12, *due ? 520 : 680, t->title);
        if (*due) {
            lv_obj_t *l = text(row, &font_s, late == 2 ? C_BAD : late ? C_WARN : C_MUTED, 560, 16, 170, due);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
        }
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_add_event_cb(row, on_todo, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);
        box(s_todo_list, 0, y + H - 2, 740, 2, C_WELL);
    }
    lv_obj_update_layout(s_todo_list);
    lv_obj_scroll_to_y(s_todo_list, scroll, LV_ANIM_OFF);
}

// ---------- calendar ----------
static int month_days(int year, int month)
{
    static const int n[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return n[month - 1] + (month == 2 && leap);
}

// Monday is 0, matching the calendar grid.
static int weekday_mon(int year, int month, int day)
{
    static const int shift[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    int y = year - (month < 3);
    int sun = (y + y / 4 - y / 100 + y / 400 + shift[month - 1] + day) % 7;
    return (sun + 6) % 7;
}

static void cal_shift(int by)
{
    if (!s_cal_month) return;
    s_cal_month += by;
    if (s_cal_month < 1) s_cal_month = 12, s_cal_year--;
    if (s_cal_month > 12) s_cal_month = 1, s_cal_year++;
    refresh();
}

static void on_cal(lv_event_t *e)
{
    int what = (int)(intptr_t)lv_event_get_user_data(e);
    if (what == 0) s_cal_year = s_cal_month = 0;
    else cal_shift(what);
    if (what == 0) refresh();
}

static void cal_button(int x, const char *label, int what)
{
    lv_obj_t *b = box(s_cal, x, 108, what ? 56 : 100, 44, C_WELL);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_center(text(b, &font_s, C_TEXT, 0, 0, 0, label));
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, on_cal, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)what);
}

static void build_calendar(void)
{
    static const char *months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    static const char *wd[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    struct tm now;
    int year, month, today = 0, first, dim, i;
    char b[8];
    lv_obj_clean(s_cal);
    if (!s_have_model || !s_m.now) {
        text(s_cal, &font_m, C_TEXT, 60, 220, 680, "Waiting for the time");
        return;
    }
    local_now(&now);
    if (!s_cal_month) s_cal_year = now.tm_year + 1900, s_cal_month = now.tm_mon + 1;
    year = s_cal_year, month = s_cal_month;
    if (year == now.tm_year + 1900 && month == now.tm_mon + 1) today = now.tm_mday;
    s_cal_day = now.tm_mday + 32 * (now.tm_mon + 1);
    snprintf(b, sizeof b, "%s", months[month - 1]);
    text(s_cal, &font_m, C_TEXT, MARGIN, 112, 280, b);
    {
        char y[8];
        snprintf(y, sizeof y, "%d", year % 10000);
        text(s_cal, &font_s, C_MUTED, MARGIN + 200, 118, 80, y);
    }
    cal_button(520, "<", -1);
    cal_button(584, "Today", 0);
    cal_button(692, ">", 1);
    for (i = 0; i < 7; i++) centered(text(s_cal, &font_s, C_MUTED, 20 + i * 110, 164, 0, wd[i]), 100);
    first = weekday_mon(year, month, 1);
    dim = month == 1 ? month_days(year - 1, 12) : month_days(year, month - 1);
    for (i = 0; i < 42; i++) {
        int day = i - first + 1, col = i % 7, row = i / 7, show = day, other = 0;
        int x = 20 + col * 110, y = 200 + row * 38;
        if (day < 1) show = dim + day, other = 1;
        else if (day > month_days(year, month)) show = day - month_days(year, month), other = 1;
        snprintf(b, sizeof b, "%d", show);
        if (today && !other && day == today) {
            lv_obj_t *mark = box(s_cal, x + 18, y - 4, 64, 40, C_BG);
            lv_obj_set_style_radius(mark, 8, 0);
            lv_obj_set_style_border_width(mark, 3, 0);
            lv_obj_set_style_border_color(mark, C_BAR, 0);
            lv_obj_set_style_border_opa(mark, LV_OPA_COVER, 0);
        }
        centered(text(s_cal, &font_s, other ? C_LINE : C_TEXT, x, y, 0, b), 100);
    }
}

// ---------- the dots ----------
// One mark for each page, the long one being where you are, coloured when that page holds trouble.
// How many swipes a page takes up. A page with nothing to show takes none.
static int width_of(ui_page_t p)
{
    return p == PAGE_CONTAINERS ? sheets() : p == PAGE_USAGE ? s_m.have_containers : p == PAGE_WEATHER ? s_have_place : p == PAGE_PHOTOS ? s_have_photos
           : p == PAGE_TODOS ? s_have_todos : 1;
}

static int spots(void)
{
    int n = 0;
    for (int i = 0; i < s_n_order; i++) n += width_of(s_order[i]);
    return n;
}

// Which page is at a spot, and which sheet of it.
static ui_page_t page_at(int at, int *sheet)
{
    for (int i = 0; i < s_n_order; i++) {
        int w = width_of(s_order[i]);
        *sheet = at;
        if (at < w) return s_order[i];
        at -= w;
    }
    *sheet = 0;
    return PAGE_STATS;
}

static ui_page_t first_page(void)
{
    int sheet;
    return page_at(0, &sheet);
}

static int spot(void)
{
    int at = 0;
    for (int i = 0; i < s_n_order && s_order[i] != s_page; i++) at += width_of(s_order[i]);
    return at + (s_page == PAGE_CONTAINERS ? s_sheet : 0);
}

static void update_dots(void)
{
    int n = spots(), here = spot();
    int stats = LVL_OK, boxes = containers_bad() ? LVL_WARN : LVL_OK;
    for (int i = 0; i < s_m.n_issues; i++)
        if (!s_m.issues[i].container && s_m.issues[i].level > stats) stats = s_m.issues[i].level;
    set_hidden(s_dots, is_open() || !s_have_model || s_page == PAGE_PHOTOS);
    uint32_t shape = 1 + n * 4096 + here * 64 + stats * 8 + boxes;
    if (shape == s_dot_shape) return;
    s_dot_shape = shape;
    lv_obj_clean(s_dots);
    for (int i = 0; i < n; i++) {
        int sheet;
        ui_page_t p = page_at(i, &sheet);
        int level = p == PAGE_STATS ? stats : p == PAGE_CONTAINERS && !sheet ? boxes : LVL_OK;  // trouble is on the first sheet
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
    char b[400];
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
    if (s_page == PAGE_BOX) {
        update_box();
        if (s_page != PAGE_BOX) return;  // it has gone, and another page is already showing
    }
    set_hidden(s_stats, s_page != PAGE_STATS || !s_have_model);
    set_hidden(s_grid, s_page != PAGE_CONTAINERS);
    set_hidden(s_busy, s_page != PAGE_USAGE);
    set_hidden(s_boxp, s_page != PAGE_BOX);
    set_hidden(s_sky, s_page != PAGE_WEATHER);
    set_hidden(s_frame, s_page != PAGE_PHOTOS);
    set_hidden(s_todos_page, s_page != PAGE_TODOS);
    set_hidden(s_cal, s_page != PAGE_CALENDAR);
    set_hidden(s_band, s_page == PAGE_PHOTOS);
    set_hidden(s_list, !is_list());
    if (s_page == PAGE_CONTAINERS) update_grid();
    if (s_page == PAGE_USAGE) update_usage();
    if (s_page == PAGE_TODOS) build_todos();
    if (s_page == PAGE_CALENDAR) build_calendar();
    if (is_list()) build_list();
    s_photos_wanted = s_page == PAGE_PHOTOS;
    s_todos_wanted = s_page == PAGE_TODOS;
    s_usage_wanted = s_page == PAGE_USAGE || s_page == PAGE_BOX;
    update_dots();
    update_band();
}

void ui_show_page(ui_page_t page)
{
    if (page != PAGE_STATS && !s_have_model) return;
    if (page != PAGE_CONTAINERS && page != PAGE_BOX && page != PAGE_ALERTS) s_sheet = 0;
    if ((page == PAGE_ALERTS || page == PAGE_DRIVES) && !is_list()) s_list_from = s_page;
    s_page = page;
    if (page == PAGE_PHOTOS || page == first_page()) s_home = page;
    lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
    lv_obj_scroll_to_y(s_todo_list, 0, LV_ANIM_OFF);
    refresh();
}

void ui_show_container(const char *name) { open_box(name); }

static void back(void) { ui_show_page(s_page == PAGE_BOX ? s_box_from : s_list_from); }

static void step(int by)
{
    if (is_open()) {
        if (by < 0) back();
        return;
    }
    int sheet;
    ui_page_t page = page_at((spot() + by + spots()) % spots(), &sheet);  // round and round
    if (page == PAGE_CONTAINERS) s_sheet = sheet;
    ui_show_page(page);
}

static void on_band(lv_event_t *e)
{
    if (is_open()) back();
    else ui_show_page(PAGE_ALERTS);
}

static void on_bays(lv_event_t *e) { ui_show_page(PAGE_DRIVES); }

static void on_dots(lv_event_t *e) { step(1); }

static void on_picture(lv_event_t *e)
{
    if (s_next_photo) s_next_photo();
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
    s_boxp = layer();
    s_busy = layer();
    s_sky = layer();
    build_usage();
    s_list = box(s_main, MARGIN, BAND_H + 6, 760, 480 - BAND_H - 6, C_BG);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_style_pad_bottom(s_list, 16, 0);
    lv_obj_set_style_bg_color(s_list, C_LINE, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(s_list, 6, LV_PART_SCROLLBAR);

    s_cal = layer();
    s_todos_page = layer();
    s_todo_list = box(s_todos_page, MARGIN, BAND_H + 6, 760, 430 - BAND_H, C_BG);
    lv_obj_add_flag(s_todo_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_set_scroll_dir(s_todo_list, LV_DIR_VER);
    lv_obj_set_style_pad_bottom(s_todo_list, 16, 0);
    lv_obj_set_style_bg_color(s_todo_list, C_LINE, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(s_todo_list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(s_todo_list, 6, LV_PART_SCROLLBAR);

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

    s_frame = layer();
    s_picture = lv_image_create(s_frame);
    tap(s_frame, on_picture);
    s_caption = text(s_frame, &font_m, C_TEXT, 60, 220, 0, "Getting a photo...");
    lv_obj_set_width(s_caption, 680);
    lv_label_set_long_mode(s_caption, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_caption, LV_TEXT_ALIGN_CENTER, 0);
    s_photo_clock = text(s_frame, &font_xl, C_TEXT, 0, 0, 0, "");
    lv_obj_align(s_photo_clock, LV_ALIGN_BOTTOM_RIGHT, -16, -12);
    lv_obj_set_style_bg_color(s_photo_clock, lv_color_black(), 0);  // so it can be read on a bright picture
    lv_obj_set_style_bg_opa(s_photo_clock, LV_OPA_50, 0);
    lv_obj_set_style_radius(s_photo_clock, 12, 0);
    lv_obj_set_style_pad_hor(s_photo_clock, 14, 0);
    s_photo_alert = text(s_frame, &font_m, C_TEXT, 0, 0, 800, "");
    lv_obj_set_style_bg_opa(s_photo_alert, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_photo_alert, MARGIN, 0);
    lv_obj_set_style_pad_ver(s_photo_alert, 6, 0);
    lv_obj_set_height(s_photo_alert, lv_font_get_line_height(&font_m) + 12);
    lv_obj_add_flag(s_photo_alert, LV_OBJ_FLAG_HIDDEN);
    update_band();
}

void ui_set_order(const char *order)
{
    static const char *names[N_PAGES] = {"stats", "containers", "usage", "todos", "calendar", "weather", "photos"};
    static const ui_page_t all[N_PAGES] = {PAGE_STATS, PAGE_CONTAINERS, PAGE_USAGE, PAGE_TODOS, PAGE_CALENDAR, PAGE_WEATHER, PAGE_PHOTOS};
    int n = 0;
    bool stats = false;
    for (const char *p = order ? order : ""; *p; p += strcspn(p, ", "), p += strspn(p, ", ")) {
        char word[16];
        int len = (int)strcspn(p, ", "), i, page_i = -1;
        if (len <= 0 || len >= (int)sizeof word) continue;
        for (i = 0; i < len; i++) word[i] = (char)(p[i] | 32);
        word[len] = 0;
        for (i = 0; i < N_PAGES; i++)
            if (!strcmp(word, names[i]) || (len == 1 && word[0] == names[i][0] && strcmp(names[i], "calendar"))) page_i = i;
        if (page_i < 0) continue;
        ui_page_t page = all[page_i];
        bool twice = false;
        for (int i = 0; i < n; i++) twice = twice || s_order[i] == page;
        if (!twice) s_order[n++] = page, stats = stats || page == PAGE_STATS;
    }
    if (!n) memcpy(s_order, all, sizeof all), n = N_PAGES;
    else if (!stats) s_order[n++] = PAGE_STATS;  // the one page that says what is wrong with the server
    s_n_order = n;
}

void ui_set_model(const model_t *m)
{
    bool first = !s_have_model;
    s_m = *m;
    s_have_model = true;
    s_model_tick = lv_tick_get();
    s_link = LINK_OK;
    lv_obj_set_style_opa(s_stats, LV_OPA_COVER, 0);
    lv_obj_set_style_opa(s_grid, LV_OPA_COVER, 0);
    lv_obj_set_style_opa(s_busy, LV_OPA_COVER, 0);
    update_bays();
    update_gauges();
    push_history();
    if (first) ui_show_page(first_page());
    else refresh();
}

void ui_set_link(ui_link_t link, const char *server, const char *why)
{
    if (server) snprintf(s_server, sizeof s_server, "%s", server);
    bool same = link == s_link && !strcmp(why, s_why);
    snprintf(s_why, sizeof s_why, "%s", why);
    if (same) return;
    s_link = link;
    lv_obj_set_style_opa(s_stats, LV_OPA_30, 0);
    lv_obj_set_style_opa(s_grid, LV_OPA_30, 0);
    lv_obj_set_style_opa(s_busy, LV_OPA_30, 0);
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
    if (s_page == PAGE_CONTAINERS || s_page == PAGE_USAGE || s_page == PAGE_BOX) refresh();
}

void ui_set_usage(usage_state_t state, const usage_t *list, int n)
{
    s_usage_state = state;
    s_n_usage = n > MAX_CONTAINERS ? MAX_CONTAINERS : n;
    memcpy(s_usage, list, s_n_usage * sizeof *list);
    if (s_page == PAGE_USAGE) update_usage();
    else if (s_page == PAGE_BOX) refresh();
}

void ui_set_weather(const char *place, const weather_t *w, const char *problem)
{
    s_have_place = true;
    snprintf(s_place, sizeof s_place, "%s", place ? place : "");
    snprintf(s_weather_note, sizeof s_weather_note, "%s", problem ? problem : "");
    s_have_weather = w != NULL;
    if (w) s_weather = *w;
    build_weather();
    if (s_have_model) update_dots(), update_band();
}

void ui_set_todos(const todo_t *list, int n, const char *problem)
{
    s_have_todos = true;
    s_n_todos = n > MAX_TODOS ? MAX_TODOS : n < 0 ? 0 : n;
    if (list && s_n_todos) memcpy(s_todos, list, s_n_todos * sizeof *list);
    else s_n_todos = 0;
    snprintf(s_todo_note, sizeof s_todo_note, "%s", problem ? problem : "");
    if (*s_todo_busy) {
        bool still = false;
        for (int i = 0; i < s_n_todos; i++) still = still || !strcmp(s_todos[i].id, s_todo_busy);
        if (!still) s_todo_busy[0] = 0;
    }
    if (s_page == PAGE_TODOS) refresh();
    else if (s_have_model) update_dots(), update_band();
}

bool ui_todos_wanted(void) { return s_todos_wanted; }
void ui_on_todo(ui_todo_t cb) { s_todo_cb = cb; }

void ui_todo_done(const char *problem)
{
    if (problem) snprintf(s_todo_note, sizeof s_todo_note, "%s", problem);
    else if (*s_todo_busy) {
        int n = 0;
        for (int i = 0; i < s_n_todos; i++)
            if (strcmp(s_todos[i].id, s_todo_busy)) s_todos[n++] = s_todos[i];
        s_n_todos = n;
        s_todo_note[0] = 0;
    }
    s_todo_busy[0] = 0;
    if (s_page == PAGE_TODOS) refresh();
    else if (s_have_model) update_dots(), update_band();
}

void ui_set_photo(const uint16_t *px, const char *problem)
{
    s_have_photos = true;
    if (px) {
        s_photo = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = 800, .h = 480, .stride = 1600},
                                   .data_size = 800 * 480 * 2, .data = (const uint8_t *)px};
        lv_image_set_src(s_picture, &s_photo);
        lv_obj_invalidate(s_picture);
    }
    set_text(s_caption, s_photo.data ? "" : problem ? problem : "Getting a photo...");
    if (s_have_model) update_dots(), update_band();
}

bool ui_photos_wanted(void) { return s_photos_wanted; }
void ui_on_next_photo(void (*cb)(void)) { s_next_photo = cb; }

bool ui_usage_wanted(void) { return s_usage_wanted; }
void ui_on_control(ui_control_t cb) { s_control = cb; }

void ui_control_done(const char *problem)
{
    s_box_state = BOX_READY;
    snprintf(s_box_note, sizeof s_box_note, "%s", problem && !strcmp(s_box, s_box_busy) ? problem : "");
    refresh();
}

void ui_tick(void)
{
    if (s_setup) return;
    if (s_page != s_home && lv_display_get_inactive_time(NULL) > PAGE_TIMEOUT_MS) ui_show_page(s_home);
    else if (s_page == PAGE_BOX && s_box_state == BOX_SURE) refresh();
    else if (s_page == PAGE_CALENDAR && s_have_model && s_m.now) {
        struct tm t;
        local_now(&t);
        if (s_cal_day != t.tm_mday + 32 * (t.tm_mon + 1)) refresh();
        else update_band();
    } else update_band();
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

#ifdef UI_TEST  // for sim/
void ui_test_step(int by) { step(by); }
int ui_test_page(void) { return s_page; }
#endif
