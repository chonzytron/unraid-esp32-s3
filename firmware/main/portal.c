#include "portal.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char *TAG = "setup";
static settings_t s_cur;
static wifi_ap_record_t s_found[20];
static uint16_t s_n_found;
static bool s_joined;

static const char PAGE_HEAD[] =
    "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Dashboard setup</title><style>"
    "body{font:17px system-ui,sans-serif;margin:0 auto;max-width:26rem;padding:1.5rem 1.25rem 3rem;color:#182126;background:#fff}"
    "h1{font-size:1.5rem;margin:0 0 1.25rem}label{display:block;margin:1.1rem 0 .3rem;font-weight:600}"
    "input{font:inherit;box-sizing:border-box;width:100%;padding:.65rem .7rem;border:1px solid #8a999f;border-radius:6px}"
    "small{color:#52646c;display:block;margin-top:.3rem}.r{display:flex;gap:1rem}.r>div{flex:1}"
    "button{font:inherit;font-weight:600;width:100%;margin-top:1.75rem;padding:.8rem;border:0;border-radius:6px;background:#25597d;color:#fff}"
    "summary{margin-top:1.4rem;cursor:pointer}</style>"
    "<h1>Dashboard setup</h1><form method=post action=/save>"
    "<label for=s>Wi-Fi name</label><input id=s name=ssid list=n maxlength=32 required autocapitalize=none autocorrect=off value=\"";

// Works out the phone's time zone, daylight saving included, in the form the board's clock takes.
// Perth gives <+08>-8 and Sydney gives <+10>-10<+11>-11,M10.1.0/2:00,M4.1.0/3:00
static const char TZ_SCRIPT[] =
    "<script>(function(){"
    "function p(n){return(n<10?'0':'')+n}"
    "function z(o){var a=Math.abs(o),h=a/60|0,m=a%60;return'<'+(o>0?'-':'+')+p(h)+(m?p(m):'')+'>'+(o<0?'-':'')+h+(m?':'+p(m):'')}"
    "function r(t,o){var d=new Date(t-o*6e4),n=d.getUTCDate(),l=new Date(Date.UTC(d.getUTCFullYear(),d.getUTCMonth()+1,0)).getUTCDate();"
    "return',M'+(d.getUTCMonth()+1)+'.'+(n+7>l?5:Math.ceil(n/7))+'.'+d.getUTCDay()+'/'+d.getUTCHours()+':'+p(d.getUTCMinutes())}"
    "var y=new Date().getFullYear(),c=[],o=new Date(Date.UTC(y,0,1)).getTimezoneOffset(),t,n;"
    "for(t=Date.UTC(y,0,1);t<Date.UTC(y+1,0,1);t+=18e5){n=new Date(t).getTimezoneOffset();if(n!=o)c.push([t,o,n]);o=n}"
    "var v=z(new Date().getTimezoneOffset());"
    "if(c.length==2){var s=c[0][2]<c[0][1]?c[0]:c[1],e=s==c[0]?c[1]:c[0];v=z(s[1])+z(s[2])+r(s[0],s[1])+r(e[0],e[1])}"
    "document.getElementById('z').value=v})()</script>";

static void put_escaped(httpd_req_t *r, const char *s)
{
    char b[8];
    for (; *s; s++) {
        if (strchr("<>&\"'", *s)) snprintf(b, sizeof b, "&#%d;", *s);
        else b[0] = *s, b[1] = 0;
        httpd_resp_sendstr_chunk(r, b);
    }
}

static esp_err_t on_page(httpd_req_t *r)
{
    char b[1400];
    // Phones probe their own addresses to look for a sign-in page: send them here.
    if (strcmp(r->uri, "/")) {
        httpd_resp_set_status(r, "302 Found");
        httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/");
        return httpd_resp_send(r, NULL, 0);
    }
    httpd_resp_set_type(r, "text/html");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_sendstr_chunk(r, PAGE_HEAD);
    put_escaped(r, s_cur.ssid);
    httpd_resp_sendstr_chunk(r, "\"><datalist id=n>");
    for (int i = 0; i < s_n_found; i++) {
        httpd_resp_sendstr_chunk(r, "<option value=\"");
        put_escaped(r, (const char *)s_found[i].ssid);
        httpd_resp_sendstr_chunk(r, "\">");
    }
    httpd_resp_sendstr_chunk(r, "</datalist><small>2.4 GHz only. The board can't see 5 GHz networks.</small>"
                                "<label for=p>Wi-Fi password</label><input id=p name=pass type=password maxlength=64 autocomplete=off>");
    if (*s_cur.password) httpd_resp_sendstr_chunk(r, "<small>Leave empty to keep the saved one.</small>");
    httpd_resp_sendstr_chunk(r, "<label for=v>Server address</label><input id=v name=server maxlength=111 required "
                                "autocapitalize=none autocorrect=off placeholder=192.168.1.10 value=\"");
    put_escaped(r, s_cur.server);
    httpd_resp_sendstr_chunk(r, "\"><small>The address you open Unraid at. Start it with https:// if yours needs that.</small>"
                                "<label for=a>Unraid API key</label><input id=a name=key type=password maxlength=128 autocomplete=off>");
    httpd_resp_sendstr_chunk(r, *s_cur.key ? "<small>Leave empty to keep the saved one.</small>"
                                           : "<small>The README has the one command that makes it.</small>");
    httpd_resp_sendstr_chunk(r, "<label for=i>Never flag</label><input id=i name=ignore maxlength=159 autocapitalize=none autocorrect=off "
                                "placeholder=\"disk3, old-container\" value=\"");
    put_escaped(r, s_cur.ignore);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. Drives and containers to ignore, with commas between.</small>"
                                "<label for=w>Town for the weather</label><input id=w name=town maxlength=47 autocorrect=off placeholder=Sydney value=\"");
    put_escaped(r, s_cur.town);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. Add the country if the wrong one shows up, such as Perth, Australia.</small>"
                                "<label for=m>Immich address, for the picture frame</label><input id=m name=immich maxlength=111 "
                                "autocapitalize=none autocorrect=off placeholder=192.168.1.10:2283 value=\"");
    put_escaped(r, s_cur.immich);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. The README says how to make its key.</small>"
                                "<label for=j>Immich API key</label><input id=j name=ikey type=password maxlength=128 autocomplete=off>");
    if (*s_cur.immich_key) httpd_resp_sendstr_chunk(r, "<small>Leave empty to keep the saved one.</small>");
    httpd_resp_sendstr_chunk(r, "<label for=l>Immich album</label><input id=l name=album maxlength=63 autocorrect=off value=\"");
    put_escaped(r, s_cur.album);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. Empty shows photos from everywhere.</small>"
                                "<label for=q>Joplin address, for the to-do list</label><input id=q name=joplin maxlength=111 "
                                "autocapitalize=none autocorrect=off placeholder=192.168.1.10:22300 value=\"");
    put_escaped(r, s_cur.joplin);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. Joplin Server, or Joplin's Data API. The README says which.</small>"
                                "<label for=e>Joplin email</label><input id=e name=juser maxlength=79 autocapitalize=none autocorrect=off value=\"");
    put_escaped(r, s_cur.joplin_user);
    httpd_resp_sendstr_chunk(r, "\"><small>Only for Joplin Server. Leave empty for the Data API.</small>"
                                "<label for=y>Joplin password or token</label><input id=y name=jkey type=password maxlength=128 autocomplete=off>");
    if (*s_cur.joplin_key) httpd_resp_sendstr_chunk(r, "<small>Leave empty to keep the saved one.</small>");
    httpd_resp_sendstr_chunk(r, "<label for=o>Page order</label><input id=o name=pages maxlength=63 autocapitalize=none autocorrect=off "
                                "placeholder=\"stats, containers, usage, todos, weather, photos\" value=\"");
    put_escaped(r, s_cur.pages);
    snprintf(b, sizeof b,
             "\"><small>Optional. The first one comes up when the screen starts. Pages you leave out are hidden, except stats.</small>"
             "<div class=r><div><label for=d>Day brightness %%</label><input id=d name=day type=number min=5 max=100 value=%d></div>"
             "<div><label for=g>Night brightness %%</label><input id=g name=night type=number min=0 max=100 value=%d></div></div>"
             "<div class=r><div><label for=f>Night starts</label><input id=f name=from type=time value=%02d:%02d></div>"
             "<div><label for=t>Night ends</label><input id=t name=to type=time value=%02d:%02d></div></div>"
             "<small>Night brightness 0 turns the screen off. A touch wakes it for 30 seconds.</small>"
             "<details><summary>Picture shifted or flickering?</summary><label for=k>Pixel clock, MHz</label>"
             "<input id=k name=pclk type=number min=10 max=20 value=%d><small>16 is normal. Try 14 or 15.</small></details>"
             "<input type=hidden name=tz id=z><button>Save</button></form>",
             s_cur.day, s_cur.night, s_cur.night_from / 60, s_cur.night_from % 60, s_cur.night_to / 60, s_cur.night_to % 60, s_cur.pclk_mhz);
    httpd_resp_sendstr_chunk(r, b);
    httpd_resp_sendstr_chunk(r, TZ_SCRIPT);
    return httpd_resp_sendstr_chunk(r, NULL);
}

// Finds "key=" in a form body and decodes its value.
static bool field(const char *body, const char *key, char *out, size_t cap)
{
    size_t kl = strlen(key), n = 0;
    for (const char *p = body; p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL) {
        if (strncmp(p, key, kl) || p[kl] != '=') continue;
        for (p += kl + 1; *p && *p != '&' && n + 1 < cap; p++) {
            char c = *p == '+' ? ' ' : *p;
            if (c == '%' && isxdigit((int)p[1]) && isxdigit((int)p[2])) {
                char hex[3] = {p[1], p[2], 0};
                c = (char)strtol(hex, NULL, 16);
                p += 2;
            }
            out[n++] = c;
        }
        out[n] = 0;
        return true;
    }
    out[0] = 0;
    return false;
}

static int number(const char *body, const char *key, int lo, int hi, int def)
{
    char b[8];
    if (!field(body, key, b, sizeof b) || !*b) return def;
    int v = atoi(b);
    return v < lo ? lo : v > hi ? hi : v;
}

static int clock_minutes(const char *body, const char *key, int def)
{
    char b[8];
    int h, m;
    if (!field(body, key, b, sizeof b) || sscanf(b, "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59) return def;
    return h * 60 + m;
}

static void restart_later(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

// Accepts a pasted address: keeps https://, and drops http://, spaces and anything after a slash. Empty changes nothing.
static void address(const char *form, const char *key, char out[112])
{
    char v[200];
    field(form, key, v, sizeof v);
    char *a = v + strspn(v, " "), *p = strstr(a, "://");
    p = p ? p + 3 : a;
    p[strcspn(p, "/ ")] = 0;
    if (*p) snprintf(out, 112, "%s%.103s", strncasecmp(a, "https://", 8) ? "" : "https://", p);
}

// Empty keeps the old one.
static void secret(const char *form, const char *key, char out[129])
{
    char v[129];
    field(form, key, v, sizeof v);
    char *a = v + strspn(v, " ");
    a[strcspn(a, " \r\n")] = 0;
    if (*a) memmove(out, a, strlen(a) + 1);
}

const char *portal_apply(const char *form)
{
    char v[200];
    settings_t n = s_cur;
    field(form, "ssid", v, sizeof n.ssid);
    if (*v) strcpy(n.ssid, v);
    field(form, "pass", v, sizeof n.password);
    if (*v || strcmp(n.ssid, s_cur.ssid)) strcpy(n.password, v);  // empty keeps the old one, for the same network
    address(form, "server", n.server);
    secret(form, "key", n.key);
    if (field(form, "town", v, sizeof n.town)) strcpy(n.town, v);
    if (field(form, "immich", v, sizeof v) && !*v) n.immich[0] = n.immich_key[0] = 0;  // emptied, so forget its key too
    address(form, "immich", n.immich);
    secret(form, "ikey", n.immich_key);
    if (field(form, "album", v, sizeof n.album)) strcpy(n.album, v);
    if (field(form, "joplin", v, sizeof v) && !*v) n.joplin[0] = n.joplin_user[0] = n.joplin_key[0] = 0;  // emptied, so forget the login too
    address(form, "joplin", n.joplin);
    if (field(form, "juser", v, sizeof n.joplin_user)) strcpy(n.joplin_user, v);
    secret(form, "jkey", n.joplin_key);
    if (field(form, "pages", v, sizeof n.pages)) strcpy(n.pages, v);
    if (field(form, "ignore", v, sizeof n.ignore)) strcpy(n.ignore, v);
    field(form, "tz", v, sizeof n.tz);
    if (*v) strcpy(n.tz, v);
    n.day = number(form, "day", 5, 100, n.day);
    n.night = number(form, "night", 0, 100, n.night);
    n.night_from = clock_minutes(form, "from", n.night_from);
    n.night_to = clock_minutes(form, "to", n.night_to);
    n.pclk_mhz = number(form, "pclk", 10, 20, n.pclk_mhz);
    if (!*n.ssid || !*n.key || !*n.server) return "Wi-Fi name, server address and API key are all needed";
    settings_save(&n);
    xTaskCreate(restart_later, "restart", 2048, NULL, 5, NULL);
    return NULL;
}

static esp_err_t on_save(httpd_req_t *r)
{
    static char body[2560];  // one request at a time
    if (r->content_len >= sizeof body) return httpd_resp_send_err(r, HTTPD_413_CONTENT_TOO_LARGE, "Too long");
    int got = 0;
    while (got < r->content_len) {
        int n = httpd_req_recv(r, body + got, r->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return ESP_FAIL;
        got += n;
    }
    body[got] = 0;
    const char *wrong = portal_apply(body);
    if (wrong) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, wrong);
    httpd_resp_set_type(r, "text/html");
    return httpd_resp_sendstr(r, "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
                                 "<body style='font:18px system-ui;padding:2rem'><h1>Saved</h1><p>The screen is restarting. You can close this page.");
}

// Answers every DNS question with our own address, so the setup page opens by itself.
static void dns_task(void *arg)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = INADDR_ANY}, from;
    bind(s, (struct sockaddr *)&a, sizeof a);
    uint8_t q[512];
    for (;;) {
        socklen_t fl = sizeof from;
        int n = recvfrom(s, q, sizeof q - 16, 0, (struct sockaddr *)&from, &fl);
        if (n < 17 || (q[2] & 0x80)) continue;
        int e = 12;
        while (e < n && q[e]) e += q[e] + 1;
        e += 5;
        if (e > n) continue;
        bool is_a = q[e - 4] == 0 && q[e - 3] == 1;
        q[2] = 0x81, q[3] = 0x80, q[6] = 0, q[7] = is_a;
        memset(q + 8, 0, 4);
        if (is_a) {
            const uint8_t ans[16] = {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4, 192, 168, 4, 1};
            memcpy(q + e, ans, 16);
            e += 16;
        }
        sendto(s, q, e, 0, (struct sockaddr *)&from, fl);
    }
}

static void on_join(void *arg, esp_event_base_t base, int32_t id, void *data) { s_joined = true; }
bool portal_in_use(void) { return s_joined; }

void portal_start(const settings_t *current, char ssid[32], char password[12])
{
    s_cur = *current;
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(ssid, 32, "Unraid-Dash-%02X%02X", mac[4], mac[5]);
    static const char abc[] = "abcdefghjkmnpqrstuvwxyz23456789";  // no look-alikes
    for (int i = 0; i < 8; i++) password[i] = abc[esp_random() % (sizeof abc - 1)];
    password[8] = 0;

    esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED, on_join, NULL);
    wifi_config_t ap = {.ap = {.channel = 6, .max_connection = 2, .authmode = WIFI_AUTH_WPA2_PSK}};
    strcpy((char *)ap.ap.ssid, ssid);
    strcpy((char *)ap.ap.password, password);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_ERROR_CHECK(esp_wifi_start());
    if (esp_wifi_scan_start(NULL, true) == ESP_OK) {
        s_n_found = sizeof s_found / sizeof s_found[0];
        esp_wifi_scan_get_ap_records(&s_n_found, s_found);
    }

    httpd_handle_t h;
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.stack_size = 8192;
    c.uri_match_fn = httpd_uri_match_wildcard;
    c.lru_purge_enable = true;
    ESP_ERROR_CHECK(httpd_start(&h, &c));
    const httpd_uri_t save = {.uri = "/save", .method = HTTP_POST, .handler = on_save};
    const httpd_uri_t page = {.uri = "/*", .method = HTTP_GET, .handler = on_page};
    httpd_register_uri_handler(h, &save);
    httpd_register_uri_handler(h, &page);
    xTaskCreate(dns_task, "dns", 4096, NULL, 4, NULL);
    // Also printed over USB, so set-up works even when the panel shows nothing.
    ESP_LOGI(TAG, "Join Wi-Fi %s with password %s, then open http://192.168.4.1", ssid, password);
}
