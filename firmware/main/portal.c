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
static settings_t s_cur, s_form;
static bool s_form_ready;
static wifi_ap_record_t s_found[20];
static uint16_t s_n_found;
static bool s_joined;

static const char PAGE_HEAD[] =
    "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Dashboard setup</title><style>"
    "body{font:17px system-ui,sans-serif;margin:0 auto;max-width:28rem;padding:1.2rem 1.1rem 6.5rem;color:#182126;background:#f4f7f8}"
    "h1{font-size:1.45rem;margin:0 0 .35rem}h2{font-size:1.05rem;margin:0 0 .7rem}"
    "p,small,.hint{color:#52646c}label{display:block;margin:.95rem 0 .28rem;font-weight:600}"
    "input,select{font:inherit;box-sizing:border-box;width:100%;padding:.65rem .7rem;border:1px solid #8a999f;border-radius:6px;background:#fff}"
    "input.bad{border-color:#c42b34;background:#fff6f6}small,.hint{display:block;margin-top:.28rem}"
    ".need{color:#9b2c32;font-weight:600}.err{color:#9b2c32;display:none;margin-top:.28rem}.err.on{display:block}"
    ".card{background:#fff;border:1px solid #d5dee2;border-radius:10px;padding:.9rem 1rem 1rem;margin:0 0 .9rem}"
    ".r{display:flex;gap:.8rem}.r>div{flex:1}.tog{display:flex;gap:.55rem;align-items:center;margin:.4rem 0 0;font-weight:600}"
    ".tog input,.pg input{width:auto;flex:none}.tog{margin:.2rem 0 .9rem}.pg{display:flex;gap:.45rem;align-items:center;padding:.45rem 0;border-top:1px solid #e6ecee}"
    ".pg:first-child{border-top:0}.pg b{flex:1;white-space:nowrap}.pg button,.see{width:auto;flex:none;margin:0;padding:.35rem .55rem;background:#e7eef2;color:#182126}"
    ".save{position:fixed;left:0;right:0;bottom:0;padding:.7rem 1.1rem 1rem;background:#f4f7f8e8}"
    ".save button,button.go{font:inherit;font-weight:600;width:100%;margin:0;padding:.8rem;border:0;border-radius:6px;background:#25597d;color:#fff}"
    ".banner{background:#fff4d6;border:1px solid #e0b84d;border-radius:8px;padding:.7rem .8rem;margin:0 0 .9rem}"
    ".banner.bad{background:#fdecee;border-color:#e3a0a4}summary{margin-top:.4rem;cursor:pointer}</style>"
    "<h1>Dashboard setup</h1><p class=hint>Required fields are marked. Optional pages stay off until you fill them in.</p>"
    "<form id=f method=post action=/save novalidate>";

static const char PAGE_SCRIPT[] =
    "<script>(function(){"
    "function p(n){return(n<10?'0':'')+n}"
    "function z(o){var a=Math.abs(o),h=a/60|0,m=a%60;return'<'+(o>0?'-':'+')+p(h)+(m?p(m):'')+'>'+(o<0?'-':'')+h+(m?':'+p(m):'')}"
    "function r(t,o){var d=new Date(t-o*6e4),n=d.getUTCDate(),l=new Date(Date.UTC(d.getUTCFullYear(),d.getUTCMonth()+1,0)).getUTCDate();"
    "return',M'+(d.getUTCMonth()+1)+'.'+(n+7>l?5:Math.ceil(n/7))+'.'+d.getUTCDay()+'/'+d.getUTCHours()+':'+p(d.getUTCMinutes())}"
    "var y=new Date().getFullYear(),c=[],o=new Date(Date.UTC(y,0,1)).getTimezoneOffset(),t,n;"
    "for(t=Date.UTC(y,0,1);t<Date.UTC(y+1,0,1);t+=18e5){n=new Date(t).getTimezoneOffset();if(n!=o)c.push([t,o,n]);o=n}"
    "var v=z(new Date().getTimezoneOffset());"
    "if(c.length==2){var s=c[0][2]<c[0][1]?c[0]:c[1],e=s==c[0]?c[1]:c[0];v=z(s[1])+z(s[2])+r(s[0],s[1])+r(e[0],e[1])}"
    "document.getElementById('z').value=v;"
    "window.mv=function(b,d){var row=b.parentNode,list=row.parentNode;if(d<0&&row.previousElementSibling)list.insertBefore(row,row.previousElementSibling);"
    "if(d>0&&row.nextElementSibling)list.insertBefore(row.nextElementSibling,row)};"
    "window.see=function(on){document.querySelectorAll('input.sec').forEach(function(i){i.type=on?'text':'password'})};"
    "function mark(id,bad,msg){var el=document.getElementById(id),er=document.getElementById('m'+id);if(!el)return !bad;"
    "el.classList.toggle('bad',bad);if(er){er.textContent=msg;er.classList.toggle('on',bad)}return !bad}"
    "function empty(id){var el=document.getElementById(id);return !el.value.trim()&&!el.dataset.saved}"
    "document.getElementById('f').onsubmit=function(){"
    "var a=[],ok=true;document.querySelectorAll('#pages .pg').forEach(function(row){if(row.querySelector('input').checked)a.push(row.dataset.id)});"
    "document.getElementById('o').value=a.join(', ');"
    "ok=mark('s',empty('s'),'Enter the Wi-Fi name')&&ok;"
    "ok=mark('v',empty('v'),'Enter the Unraid address')&&ok;"
    "ok=mark('a',empty('a'),'Enter the Unraid API key')&&ok;"
    "var im=document.getElementById('m').value.trim(),jo=document.getElementById('q').value.trim();"
    "ok=mark('j',im&&empty('j'),'Enter the Immich API key, or clear the Immich address')&&ok;"
    "ok=mark('y',jo&&empty('y'),'Enter the Joplin password or token, or clear the Joplin address')&&ok;"
    "if(!ok){var bad=document.querySelector('input.bad');if(bad)bad.scrollIntoView({block:'center'});return false}"
    "};"
    "})()</script>";

static void put_escaped(httpd_req_t *r, const char *s)
{
    char b[8];
    for (; *s; s++) {
        if (strchr("<>&\"'", *s)) snprintf(b, sizeof b, "&#%d;", *s);
        else b[0] = *s, b[1] = 0;
        httpd_resp_sendstr_chunk(r, b);
    }
}

static const settings_t *shown(void) { return s_form_ready ? &s_form : &s_cur; }

// Saved secrets stay on the board. The page only says that one is already stored.
static void put_saved(httpd_req_t *r, const char *saved)
{
    if (*saved) httpd_resp_sendstr_chunk(r, " data-saved=1 placeholder=Saved");
}

static void put_pages(httpd_req_t *r)
{
    static const char *id[] = {"stats", "containers", "usage", "todos", "calendar", "weather", "photos"};
    static const char *name[] = {"Stats", "Containers", "Usage", "To-dos", "Calendar", "Weather", "Photos"};
    int order[7], n = 0;
    bool on[7] = {0};
    const char *p = shown()->pages;
    if (!*p) {
        for (int i = 0; i < 7; i++) order[n++] = i, on[i] = true;
    } else {
        for (; *p; p += strcspn(p, ", "), p += strspn(p, ", ")) {
            char word[16];
            int len = (int)strcspn(p, ", "), i, at = -1;
            if (len <= 0 || len >= (int)sizeof word) continue;
            for (i = 0; i < len; i++) word[i] = (char)(p[i] | 32);
            word[len] = 0;
            for (i = 0; i < 7; i++)
                if (!strcmp(word, id[i]) || (len == 1 && word[0] == id[i][0] && strcmp(id[i], "calendar"))) at = i;
            if (at >= 0 && !on[at]) order[n++] = at, on[at] = true;
        }
        on[0] = true;
        {
            bool have = false;
            for (int i = 0; i < n; i++) have = have || order[i] == 0;
            if (!have) order[n++] = 0;
        }
        for (int i = 1; i < 7; i++)
            if (!on[i]) order[n++] = i;
    }
    httpd_resp_sendstr_chunk(r, "<div id=pages>");
    for (int i = 0; i < n; i++) {
        char row[280];
        int at = order[i];
        snprintf(row, sizeof row,
                 "<div class=pg data-id=%s><input type=checkbox %s %s aria-label=\"Show %s\"><b>%s</b>"
                 "<button type=button onclick=\"mv(this,-1)\">Up</button>"
                 "<button type=button onclick=\"mv(this,1)\">Down</button></div>",
                 id[at], on[at] || !at ? "checked" : "", at ? "" : "disabled", name[at], name[at]);
        httpd_resp_sendstr_chunk(r, row);
    }
    httpd_resp_sendstr_chunk(r, "</div><input type=hidden id=o name=pages value=\"");
    put_escaped(r, shown()->pages);
    httpd_resp_sendstr_chunk(r, "\"><small>The first ticked page comes up when the screen starts. Stats always stays on. "
                                "Weather, photos and to-dos still need their settings below. Calendar needs none.</small>");
}

static esp_err_t send_setup(httpd_req_t *r, const char *error)
{
    char b[900];
    httpd_resp_set_type(r, "text/html");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_sendstr_chunk(r, PAGE_HEAD);
    if (error) {
        httpd_resp_sendstr_chunk(r, "<div class=\"banner bad\">");
        put_escaped(r, error);
        httpd_resp_sendstr_chunk(r, "</div>");
    } else if (!*shown()->ssid || !*shown()->server || !*shown()->key) {
        httpd_resp_sendstr_chunk(r, "<div class=banner>Fill the required fields, then Save. The screen restarts after that.</div>");
    } else {
        httpd_resp_sendstr_chunk(r, "<div class=banner>Saved settings are filled in. Passwords and keys stay hidden. Leave those boxes empty to keep them.</div>");
    }
    httpd_resp_sendstr_chunk(r, "<label class=tog><input type=checkbox onchange=\"see(this.checked)\"> Show passwords and API keys</label>"
                                "<div class=card><h2>Wi-Fi</h2><label for=s>Wi-Fi name <span class=need>Required</span></label>"
                                "<input id=s name=ssid list=n maxlength=32 required autocapitalize=none autocorrect=off value=\"");
    put_escaped(r, shown()->ssid);
    httpd_resp_sendstr_chunk(r, "\"><small class=err id=ms></small><datalist id=n>");
    for (int i = 0; i < s_n_found; i++) {
        httpd_resp_sendstr_chunk(r, "<option value=\"");
        put_escaped(r, (const char *)s_found[i].ssid);
        httpd_resp_sendstr_chunk(r, "\">");
    }
    httpd_resp_sendstr_chunk(r, "</datalist><small>2.4 GHz only. The board can't see 5 GHz networks.</small>"
                                "<label for=p>Wi-Fi password</label><input class=sec id=p name=pass type=password maxlength=64 autocomplete=new-password readonly onfocus=\"this.removeAttribute('readonly')\"");
    put_saved(r, shown()->password);
    httpd_resp_sendstr_chunk(r, ">");
    if (*shown()->password) httpd_resp_sendstr_chunk(r, "<small>Saved and hidden. Leave empty to keep it.</small>");

    httpd_resp_sendstr_chunk(r, "</div><div class=card><h2>Unraid</h2><label for=v>Server address <span class=need>Required</span></label>"
                                "<input id=v name=server maxlength=111 required autocapitalize=none autocorrect=off placeholder=192.168.1.10 value=\"");
    put_escaped(r, shown()->server);
    httpd_resp_sendstr_chunk(r, "\"><small class=err id=mv></small><small>The address you open Unraid at. Start it with https:// if yours needs that.</small>"
                                "<label for=a>API key <span class=need>Required</span></label>"
                                "<input class=sec id=a name=key type=password maxlength=128 autocomplete=new-password readonly onfocus=\"this.removeAttribute('readonly')\"");
    put_saved(r, shown()->key);
    httpd_resp_sendstr_chunk(r, "><small class=err id=ma></small>");
    httpd_resp_sendstr_chunk(r, *shown()->key ? "<small>Saved and hidden. Leave empty to keep it.</small>"
                                              : "<small>The README has the one command that makes it.</small>");
    httpd_resp_sendstr_chunk(r, "<label for=i>Never flag</label><input id=i name=ignore maxlength=159 autocapitalize=none autocorrect=off "
                                "placeholder=\"disk3, old-container\" value=\"");
    put_escaped(r, shown()->ignore);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. Drives and containers to ignore, with commas between.</small></div>");

    httpd_resp_sendstr_chunk(r, "<div class=card><h2>Pages</h2><p class=hint>Tick the pages you want, and use Up and Down to set the swipe order.</p>");
    put_pages(r);
    httpd_resp_sendstr_chunk(r, "</div><div class=card><h2>Weather</h2><label for=w>Town</label>"
                                "<input id=w name=town maxlength=47 autocorrect=off placeholder=Sydney value=\"");
    put_escaped(r, shown()->town);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. Add the country if the wrong one shows up, such as Perth, Australia.</small></div>");

    httpd_resp_sendstr_chunk(r, "<div class=card><h2>Picture frame</h2><label for=m>Immich address</label>"
                                "<input id=m name=immich maxlength=111 autocapitalize=none autocorrect=off placeholder=192.168.1.10:2283 value=\"");
    put_escaped(r, shown()->immich);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. In Immich, make a key with only asset.read, asset.view and album.read.</small>"
                                "<label for=j>Immich API key</label><input class=sec id=j name=ikey type=password maxlength=128 autocomplete=new-password readonly onfocus=\"this.removeAttribute('readonly')\"");
    put_saved(r, shown()->immich_key);
    httpd_resp_sendstr_chunk(r, "><small class=err id=mj></small>");
    if (*shown()->immich_key) httpd_resp_sendstr_chunk(r, "<small>Saved and hidden. Leave empty to keep it.</small>");
    httpd_resp_sendstr_chunk(r, "<label for=l>Immich album</label><input id=l name=album maxlength=63 autocorrect=off value=\"");
    put_escaped(r, shown()->album);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. Empty shows photos from everywhere.</small></div>");

    httpd_resp_sendstr_chunk(r, "<div class=card><h2>To-dos</h2><label for=q>Joplin address</label>"
                                "<input id=q name=joplin maxlength=111 autocapitalize=none autocorrect=off placeholder=192.168.1.10:22300 value=\"");
    put_escaped(r, shown()->joplin);
    httpd_resp_sendstr_chunk(r, "\"><small>Optional. Joplin Server is usually port 22300. The Data API is usually port 41184.</small>"
                                "<label for=e>Joplin email</label><input id=e name=juser maxlength=79 autocapitalize=none autocorrect=off value=\"");
    put_escaped(r, shown()->joplin_user);
    httpd_resp_sendstr_chunk(r, "\"><small>Only for Joplin Server. Leave empty for the Data API. Server notes must not be encrypted.</small>"
                                "<label for=y>Joplin password or token</label>"
                                "<input class=sec id=y name=jkey type=password maxlength=128 autocomplete=new-password readonly onfocus=\"this.removeAttribute('readonly')\"");
    put_saved(r, shown()->joplin_key);
    httpd_resp_sendstr_chunk(r, "><small class=err id=my></small>");
    if (*shown()->joplin_key) httpd_resp_sendstr_chunk(r, "<small>Saved and hidden. Leave empty to keep it.</small>");
    httpd_resp_sendstr_chunk(r, "<small>For the Data API, open Tools &gt; Options &gt; Web Clipper in Joplin, turn the service on, and paste the token. "
                                "That port has to be reachable from this screen.</small></div>");

    snprintf(b, sizeof b,
             "<div class=card><h2>Screen</h2>"
             "<div class=r><div><label for=d>Day</label><input id=d name=day type=number min=5 max=100 value=%d></div>"
             "<div><label for=g>Night</label><input id=g name=night type=number min=0 max=100 value=%d></div></div>"
             "<small>Brightness, from 5 to 100 by day. Night can be 0.</small>"
             "<div class=r><div><label for=f>Night starts</label><input id=f name=from type=time value=%02d:%02d></div>"
             "<div><label for=t>Night ends</label><input id=t name=to type=time value=%02d:%02d></div></div>"
             "<small>Night brightness 0 turns the screen off. A touch wakes it for 30 seconds.</small>"
             "<details><summary>Picture shifted or flickering?</summary><label for=k>Pixel clock, MHz</label>"
             "<input id=k name=pclk type=number min=10 max=20 value=%d><small>16 is normal. Try 14 or 15.</small></details></div>"
             "<input type=hidden name=tz id=z><div class=save><button class=go>Save</button></div></form>",
             shown()->day, shown()->night, shown()->night_from / 60, shown()->night_from % 60, shown()->night_to / 60, shown()->night_to % 60, shown()->pclk_mhz);
    httpd_resp_sendstr_chunk(r, b);
    httpd_resp_sendstr_chunk(r, PAGE_SCRIPT);
    return httpd_resp_sendstr_chunk(r, NULL);
}

static esp_err_t on_page(httpd_req_t *r)
{
    // Phones probe their own addresses to look for a sign-in page: send them here.
    if (strcmp(r->uri, "/")) {
        httpd_resp_set_status(r, "302 Found");
        httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/");
        return httpd_resp_send(r, NULL, 0);
    }
    return send_setup(r, NULL);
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

static void fill_form(const char *form, settings_t *n)
{
    char v[200];
    *n = s_cur;
    field(form, "ssid", v, sizeof n->ssid);
    if (*v) strcpy(n->ssid, v);
    field(form, "pass", v, sizeof n->password);
    if (*v || strcmp(n->ssid, s_cur.ssid)) strcpy(n->password, v);  // empty keeps the old one, for the same network
    address(form, "server", n->server);
    secret(form, "key", n->key);
    if (field(form, "town", v, sizeof n->town)) strcpy(n->town, v);
    if (field(form, "immich", v, sizeof v) && !*v) n->immich[0] = n->immich_key[0] = 0;  // emptied, so forget its key too
    address(form, "immich", n->immich);
    secret(form, "ikey", n->immich_key);
    if (field(form, "album", v, sizeof n->album)) strcpy(n->album, v);
    if (field(form, "joplin", v, sizeof v) && !*v) n->joplin[0] = n->joplin_user[0] = n->joplin_key[0] = 0;  // emptied, so forget the login too
    address(form, "joplin", n->joplin);
    if (field(form, "juser", v, sizeof n->joplin_user)) strcpy(n->joplin_user, v);
    secret(form, "jkey", n->joplin_key);
    if (field(form, "pages", v, sizeof n->pages)) strcpy(n->pages, v);
    if (field(form, "ignore", v, sizeof n->ignore)) strcpy(n->ignore, v);
    field(form, "tz", v, sizeof n->tz);
    if (*v) strcpy(n->tz, v);
    n->day = number(form, "day", 5, 100, n->day);
    n->night = number(form, "night", 0, 100, n->night);
    n->night_from = clock_minutes(form, "from", n->night_from);
    n->night_to = clock_minutes(form, "to", n->night_to);
    n->pclk_mhz = number(form, "pclk", 10, 20, n->pclk_mhz);
}

const char *portal_apply(const char *form)
{
    settings_t n;
    fill_form(form, &n);
    s_form = n;
    s_form_ready = true;
    if (!*n.ssid || !*n.key || !*n.server) return "Wi-Fi name, server address and API key are all needed";
    if (*n.immich && !*n.immich_key) return "Immich needs its API key, or clear the Immich address";
    if (*n.joplin && !*n.joplin_key) return "Joplin needs its password or token, or clear the Joplin address";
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
    if (wrong) {
        httpd_resp_set_status(r, "400 Bad Request");
        return send_setup(r, wrong);
    }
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
    s_form_ready = false;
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
