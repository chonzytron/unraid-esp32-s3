#include "unraid.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"

// Fields that not every Unraid 7.2 or later has. Each is dropped for good the first time the server refuses it.
enum { OPT_NETWORK = 1, OPT_CPU_TEMP = 2, OPT_ICON_URL = 4, OPT_UPS = 8, OPT_LIMITS = 16, OPT_HISTORY = 32, OPT_RESTART = 64, OPT_THREADS = 128 };

struct unraid {
    unraid_post_t post;
    void *ctx;
    char ignore[256], detail[80];
    unsigned opts;
    model_t m;
    uint32_t t_array, t_docker, t_notes, t_slow, t_ups, t_icons, docker_ok;
    bool started, icons_wanted, icons_due;
    uint32_t names;
    int hot, max, ups_misses;
    issue_t note_issues[3];
    int n_note_issues;
};

#define HDD_HOT 45
#define HDD_MAX 55
#define SSD_HOT 60
#define SSD_MAX 70

// ---------- reading JSON ----------
static const cJSON *at(const cJSON *o, const char *k) { return cJSON_GetObjectItemCaseSensitive(o, k); }

// Large numbers arrive as numbers or as text, depending on the version.
static double num(const cJSON *o, const char *k, double def)
{
    const cJSON *v = at(o, k);
    if (cJSON_IsNumber(v)) return v->valuedouble;
    if (cJSON_IsString(v) && *v->valuestring) return atof(v->valuestring);
    return def;
}

static const char *str(const cJSON *o, const char *k)
{
    const cJSON *v = at(o, k);
    return cJSON_IsString(v) ? v->valuestring : "";
}

// Plain text the screen's font can draw: no tags or entities, only Latin letters.
static void clean(char *dst, size_t cap, const char *s)
{
    size_t n = 0;
    while (*s && n + 3 < cap) {
        unsigned c = (unsigned char)*s;
        if (c == '<' && (isalpha((unsigned char)s[1]) || s[1] == '/')) {
            bool br = !strncasecmp(s, "<br", 3);
            const char *e = strchr(s, '>');
            if (!e) break;
            s = e + 1;
            if (br && n && dst[n - 1] != ' ' && dst[n - 1] != ',') dst[n++] = ',', dst[n++] = ' ';
            continue;
        }
        int used = 1;
        if (c == '&') {
            static const struct { const char *e; unsigned c; } ent[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'},
                {"&quot;", '"'}, {"&apos;", '\''}, {"&nbsp;", ' '}, {"&deg;", 0xB0}, {"&thinsp;", ' '}};
            if (s[1] == '#') {
                char *e;
                long v = s[2] == 'x' ? strtol(s + 3, &e, 16) : strtol(s + 2, &e, 10);
                if (*e == ';') c = (unsigned)v, used = (int)(e - s) + 1;
            } else
                for (size_t i = 0; i < sizeof ent / sizeof *ent; i++)
                    if (!strncmp(s, ent[i].e, strlen(ent[i].e))) c = ent[i].c, used = (int)strlen(ent[i].e);
        } else if (c >= 0x80) {
            int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
            c &= 0xFF >> (len + 1);
            for (int i = 1; i < len; i++, used++) {
                if (((unsigned char)s[i] & 0xC0) != 0x80) { c = 0xFFFF; break; }
                c = c << 6 | ((unsigned char)s[i] & 0x3F);
            }
        }
        s += used;
        if (c <= ' ' || c == 0xA0 || (c >= 0x2000 && c <= 0x200A) || c == 0x202F) c = ' ';
        if (c == ' ' && (!n || dst[n - 1] == ' ')) continue;
        if (c < 0x7F) dst[n++] = (char)c;
        else if (c > 0xA0 && c <= 0xFF) dst[n++] = (char)(0xC0 | c >> 6), dst[n++] = (char)(0x80 | (c & 0x3F));
    }
    while (n && (dst[n - 1] == ' ' || dst[n - 1] == ',')) n--;
    dst[n] = 0;
    if (*s && n > 6) {  // cut short: end on a whole character
        n = n > cap - 4 ? cap - 4 : n;
        while (n && ((unsigned char)dst[n] & 0xC0) == 0x80) n--;
        strcpy(dst + n, "...");
    }
}

// "2026-12-31T02:05:00.000Z" to UTC seconds, 0 when it is something else
static int64_t iso_time(const char *s)
{
    int y, mo, d, h, mi;
    float sec;
    if (sscanf(s, "%d-%d-%dT%d:%d:%f", &y, &mo, &d, &h, &mi, &sec) != 6) return 0;
    y -= mo <= 2;
    int64_t era = y / 400, yoe = y % 400, doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return (era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468) * 86400 + h * 3600 + mi * 60 + (int)sec;
}

// ---------- asking ----------
static bool has(const char *s, const char *word)
{
    for (size_t n = strlen(word); *s; s++)
        if (!strncasecmp(s, word, n)) return true;
    return false;
}

// Returns the reply's "data" object to free with cJSON_Delete on *root, or NULL with *why set.
// *unknown is set when the server doesn't know a field we asked for.
static const cJSON *ask(unraid_t *u, const char *query, cJSON **root, unraid_result_t *why, bool *unknown)
{
    const char *reply = NULL;
    int64_t date = 0;
    char *body = malloc(strlen(query) + 16);
    *root = NULL, *unknown = false, *why = UNRAID_NO_REPLY;
    if (!body) return NULL;
    sprintf(body, "{\"query\":\"%s\"}", query);
    int st = u->post(u->ctx, body, &reply, &date);
    free(body);
    if (st < 0) return NULL;
    if (date) u->m.now = date;
    *why = UNRAID_NOT_API;
    if (st >= 300 && st < 400) {
        *why = UNRAID_HTTPS;
        return NULL;
    }
    if (st == 401) *why = UNRAID_KEY_REFUSED;
    if (st == 403) *why = UNRAID_DENIED;
    if (st >= 500 && st != 500) *why = UNRAID_NO_REPLY;  // the API is restarting behind Unraid's web server
    if (!reply || !(*root = cJSON_Parse(reply))) return NULL;
    const cJSON *e = cJSON_GetArrayItem(at(*root, "errors"), 0), *data = at(*root, "data");
    if (e) {
        const char *msg = str(e, "message");
        const char *code = str(at(e, "extensions"), "code");
        if (has(msg, "Cannot query field") || has(msg, "Unknown type")) *unknown = true;
        else if (has(msg, "API key") || has(msg, "CSRF") || !strcmp(code, "UNAUTHENTICATED") || has(msg, "Unauthorized")) *why = UNRAID_KEY_REFUSED;
        else if (has(msg, "Forbidden") || !strcmp(code, "FORBIDDEN")) *why = UNRAID_DENIED;
        clean(u->detail, sizeof u->detail, msg);
    }
    if (e || !cJSON_IsObject(data)) {
        cJSON_Delete(*root);
        *root = NULL;
        return NULL;
    }
    *why = UNRAID_OK;
    return data;
}

// For a part the screen can do without: any refusal turns it off, a silent moment does not.
static const cJSON *ask_optional(unraid_t *u, unsigned opt, const char *query, cJSON **root)
{
    unraid_result_t why;
    bool unknown;
    *root = NULL;
    if (!(u->opts & opt)) return NULL;
    const cJSON *d = ask(u, query, root, &why, &unknown);
    if (!d && (unknown || why == UNRAID_DENIED || why == UNRAID_KEY_REFUSED)) u->opts &= ~opt;
    return d;
}

// Ids look like "server:container". The first half is optional, so only the second is kept.
static void short_id(char *dst, size_t cap, const char *id)
{
    const char *colon = strrchr(id, ':');
    size_t n = 0;
    for (id = colon ? colon + 1 : id; isalnum((unsigned char)*id) && n + 1 < cap; id++) dst[n++] = *id;
    dst[n] = 0;
}

// ---------- drives ----------
static void title_case(char *s) { if (*s >= 'a' && *s <= 'z') *s -= 32; }

static void drive_names(drive_t *d, const char *raw, bool two_parity)
{
    char base[16];
    int no = 0;
    size_t n = strcspn(raw, "0123456789");
    if (raw[n + strspn(raw + n, "0123456789")]) n = strlen(raw);  // digits in the middle are part of the name
    snprintf(base, sizeof base, "%.*s", (int)(n > 13 ? 13 : n), raw);
    if (raw[n]) no = atoi(raw + n);
    if (d->kind == KIND_PARITY) {
        if (two_parity || no) snprintf(d->name, sizeof d->name, "Parity %d", no ? no : 1), snprintf(d->label, sizeof d->label, "P%d", no ? no : 1);
        else strcpy(d->name, "Parity"), strcpy(d->label, "P");
        return;
    }
    if (!strcmp(base, "disk") && no) {
        snprintf(d->name, sizeof d->name, "Disk %d", no);
        snprintf(d->label, sizeof d->label, "%d", no);
        return;
    }
    title_case(base);
    if (no) snprintf(d->name, sizeof d->name, "%s %d", base, no);
    else snprintf(d->name, sizeof d->name, "%s", base);
    snprintf(d->label, sizeof d->label, no ? "%.5s%d" : "%.7s", base, no % 100);
}

static void add_drives(model_t *m, const cJSON *list, kind_t kind, const int limit[2], float *biggest)
{
    const cJSON *it;
    int pool_pct = -1;
    bool two = kind == KIND_PARITY && cJSON_GetArraySize(list) > 1;
    cJSON_ArrayForEach(it, list) {
        const char *status = str(it, "status"), *color = str(it, "color");
        if (m->n_drives == MAX_DRIVES || !strcmp(status, "DISK_NP")) continue;
        drive_t *d = &m->drives[m->n_drives++];
        memset(d, 0, sizeof *d);
        d->kind = kind;
        drive_names(d, str(it, "name"), two);

        char id[64];
        const char *raw = strchr(str(it, "id"), ':');
        snprintf(id, sizeof id, "%s", raw ? raw + 1 : str(it, "id"));
        char *serial = strrchr(id, '_');
        if (serial) *serial = 0;
        for (char *p = id; *p; p++)
            if (*p == '_') *p = ' ';
        clean(d->model, sizeof d->model, id);

        double temp = num(it, "temp", -1);
        d->temp = temp > 0 && temp < 200 ? (int16_t)temp : -1;
        const cJSON *spin = at(it, "isSpinning");
        d->asleep = has(color, "BLINK") || cJSON_IsFalse(spin);
        if (d->asleep) d->temp = -1;
        double size = num(it, "fsSize", 0), used = num(it, "fsUsed", 0);
        d->size_tb = (float)(num(it, "size", 0) * 1024 / 1e12);
        if (kind == KIND_PARITY && d->size_tb > *biggest) *biggest = d->size_tb;
        d->used_pct = size > 0 && kind != KIND_PARITY ? (int16_t)(100 * used / size + 0.5) : -1;
        d->free_tb = d->used_pct >= 0 ? (float)(num(it, "fsFree", 0) * 1024 / 1e12) : -1;
        if (kind == KIND_POOL) {  // further members of a pool carry no numbers of their own
            if (d->used_pct >= 0) pool_pct = d->used_pct;
            else d->used_pct = (int16_t)pool_pct;
        }

        bool ssd = cJSON_IsFalse(at(it, "rotational"));
        int hot = ssd ? SSD_HOT : limit[0], max = ssd ? SSD_MAX : limit[1];
        int errors = (int)num(it, "numErrors", 0);
        d->level = LVL_OK;
        strcpy(d->state, d->asleep ? "Asleep" : "OK");
        if (has(status, "DSBL")) d->level = LVL_BAD, strcpy(d->state, !strcmp(status, "DISK_NP_DSBL") ? "Missing" : "Disabled");
        else if (!strcmp(status, "DISK_INVALID") && m->check_active) d->level = LVL_WARN, strcpy(d->state, "Rebuilding");
        else if (*status && strcmp(status, "DISK_OK")) {
            d->level = LVL_BAD;
            strcpy(d->state, !strcmp(status, "DISK_NP_MISSING") ? "Missing" : !strcmp(status, "DISK_WRONG") ? "Wrong drive"
                             : !strcmp(status, "DISK_NEW") ? "New" : "Invalid");
        } else if (has(color, "RED")) d->level = LVL_BAD, strcpy(d->state, "Fault");
        else if (d->temp >= max) d->level = LVL_BAD, strcpy(d->state, "Too hot");
        else if (errors > 0) d->level = LVL_WARN, snprintf(d->state, sizeof d->state, "%d error%s", errors, errors == 1 ? "" : "s");
        else if (d->temp >= hot) d->level = LVL_WARN, strcpy(d->state, "Hot");
    }
}

#define DRIVE "{id name size status rotational temp numErrors fsSize fsFree fsUsed color isSpinning}"

static unraid_result_t read_array(unraid_t *u)
{
    cJSON *root;
    unraid_result_t why;
    bool unknown;
    const cJSON *a = at(ask(u, "{array{state capacity{kilobytes{free total}} parityCheckStatus{status progress speed date duration}"
                               " parities" DRIVE " disks" DRIVE " caches" DRIVE "}}", &root, &why, &unknown), "array");
    if (!a) {
        cJSON_Delete(root);
        return why == UNRAID_OK ? UNRAID_NOT_API : why;
    }
    model_t *m = &u->m;
    const char *st = str(a, "state");
    snprintf(m->array_state, sizeof m->array_state, "%s", !strcmp(st, "STARTED") ? "Started" : !strcmp(st, "STOPPED") ? "Stopped" : "Not ready");
    const cJSON *kb = at(at(a, "capacity"), "kilobytes");
    m->array_tb = (float)(num(kb, "total", 0) * 1024 / 1e12);
    m->array_free_tb = (float)(num(kb, "free", 0) * 1024 / 1e12);

    const cJSON *c = at(a, "parityCheckStatus");
    st = str(c, "status");
    m->check_paused = !strcmp(st, "PAUSED");
    m->check_active = m->check_paused || !strcmp(st, "RUNNING");
    m->check_pct = (float)num(c, "progress", 0);
    if (!strcmp(st, "COMPLETED")) m->last_check_at = iso_time(str(c, "date")) + (int64_t)num(c, "duration", 0);

    const int limit[2] = {u->hot, u->max};
    float biggest = 0;
    m->n_drives = 0;
    add_drives(m, at(a, "parities"), KIND_PARITY, limit, &biggest);
    add_drives(m, at(a, "disks"), KIND_DATA, limit, &biggest);
    add_drives(m, at(a, "caches"), KIND_POOL, limit, &biggest);

    bool rebuild = false;
    for (int i = 0; i < m->n_drives; i++) rebuild = rebuild || !strcmp(m->drives[i].state, "Rebuilding");
    strcpy(m->check_name, rebuild ? "Rebuild" : "Parity check");
    double speed = num(c, "speed", 0) * 1048576;
    m->check_eta = speed > 0 && biggest > 0 ? (int32_t)(biggest * 1e12 * (1 - m->check_pct / 100) / speed) : -1;
    cJSON_Delete(root);
    return UNRAID_OK;
}

// ---------- processor, memory, network ----------
static bool physical_nic(const char *n, bool bond)
{
    return bond ? !strncmp(n, "bond", 4) && !strchr(n, '.') : (!strncmp(n, "eth", 3) || !strncmp(n, "en", 2)) && !strchr(n, '.');
}

static unraid_result_t read_metrics(unraid_t *u)
{
    cJSON *root;
    unraid_result_t why;
    bool unknown;
    for (;;) {
        bool net = u->opts & OPT_NETWORK;
        const cJSON *d = at(ask(u, net ? "{metrics{cpu{percentTotal} memory{total available} network{name rxSec txSec}}}"
                                       : "{metrics{cpu{percentTotal} memory{total available}}}", &root, &why, &unknown), "metrics");
        if (!d) {
            cJSON_Delete(root);
            if (net && (unknown || why == UNRAID_NOT_API)) {
                u->opts &= ~OPT_NETWORK;
                continue;
            }
            return why;
        }
        model_t *m = &u->m;
        m->cpu_pct = (int)(num(at(d, "cpu"), "percentTotal", 0) + 0.5);
        double total = num(at(d, "memory"), "total", 0), avail = num(at(d, "memory"), "available", 0), gb = 1073741824.0;
        m->ram_total = (float)(total / gb), m->ram_used = (float)((total - avail) / gb);
        m->ram_pct = total > 0 ? (int)(100 * (total - avail) / total + 0.5) : 0;
        // A bond already counts its ports. Bridges and container links would count traffic twice.
        double sum[2][2] = {{0}};  // [bond][down, up]
        bool seen[2] = {false};
        const cJSON *it;
        cJSON_ArrayForEach(it, at(d, "network"))
            for (int b = 0; b < 2; b++)
                if (physical_nic(str(it, "name"), b)) seen[b] = true, sum[b][0] += num(it, "rxSec", 0), sum[b][1] += num(it, "txSec", 0);
        int b = seen[1];
        m->have_net = seen[0] || seen[1];
        m->net_rx = (float)(sum[b][0] * 8 / 1e6), m->net_tx = (float)(sum[b][1] * 8 / 1e6);
        cJSON_Delete(root);
        return UNRAID_OK;
    }
}

// ---------- containers ----------
static void container_state(container_t *c, const char *state, const char *status)
{
    int code = 0;
    bool exited = sscanf(status, "Exited (%d)", &code) == 1;
    bool old = has(status, "day") || has(status, "week") || has(status, "month") || has(status, "year");
    c->running = !strcmp(state, "RUNNING") || !strcmp(state, "PAUSED");
    c->level = LVL_OK;
    strcpy(c->state, c->running ? "Running" : "Stopped");
    if (!strncmp(status, "Restarting", 10)) c->level = LVL_WARN, c->running = false, strcpy(c->state, "Restarting");
    else if (!strcmp(state, "PAUSED") || has(status, "(Paused)")) strcpy(c->state, "Paused");
    else if (c->running && has(status, "(unhealthy)")) c->level = LVL_WARN, strcpy(c->state, "Unhealthy");
    else if (!strncmp(status, "Dead", 4)) c->level = LVL_WARN, strcpy(c->state, "Dead");
    // 130, 137 and 143 are what a normal stop looks like
    else if (exited && !old && code && code != 130 && code != 137 && code != 143)
        c->level = LVL_WARN, snprintf(c->state, sizeof c->state, "Crashed (%d)", code);
}

// Whether the "never flag" list holds this name. Capitals and spaces don't matter, so "disk2" is Disk 2.
static bool ignored(const unraid_t *u, const char *name)
{
    for (const char *p = u->ignore; *p; p += *p == ',') {
        const char *n = name;
        bool same = true, any = false;
        for (; *p && *p != ','; p++) {
            if (*p == ' ') continue;
            while (*n == ' ') n++;
            any = true;
            same = same && *n && !strncasecmp(p, n, 1);
            if (*n) n++;
        }
        if (same && any && !*n) return true;
    }
    return false;
}

static int by_need(const void *a, const void *b)
{
    const container_t *x = a, *y = b;
    if (x->level != y->level) return y->level - x->level;
    if (x->running != y->running) return y->running - x->running;
    return strcasecmp(x->name, y->name);
}

static const char *container_name(const cJSON *c)
{
    const cJSON *n = cJSON_GetArrayItem(at(c, "names"), 0);
    const char *s = cJSON_IsString(n) ? n->valuestring : "";
    return *s == '/' ? s + 1 : s;
}

static void read_containers(unraid_t *u, uint32_t now)
{
    cJSON *root;
    unraid_result_t why;
    bool unknown;
    model_t *m = &u->m;
    const cJSON *list = at(at(ask(u, "{docker{containers{id names state status}}}", &root, &why, &unknown), "docker"), "containers"), *it;
    if (!list) {
        cJSON_Delete(root);
        if (now - u->docker_ok > 90000) m->have_containers = false;
        return;
    }
    static container_t old[MAX_CONTAINERS];  // to carry the icon addresses over
    int n_old = m->n_containers;
    memcpy(old, m->containers, sizeof old);
    u->docker_ok = now;
    m->have_containers = true;
    m->n_containers = m->containers_running = 0;
    m->containers_total = cJSON_GetArraySize(list);
    uint32_t names = 0;
    cJSON_ArrayForEach(it, list) {
        const char *name = container_name(it);
        uint32_t h = 5381;
        for (const char *p = name; *p; p++) h = h * 33 + (uint8_t)*p;
        names += h;
        container_t tmp = {0}, *c = m->n_containers < MAX_CONTAINERS ? &m->containers[m->n_containers++] : &tmp;
        memset(c, 0, sizeof *c);
        clean(c->name, sizeof c->name, name);
        short_id(c->id, sizeof c->id, str(it, "id"));
        container_state(c, str(it, "state"), str(it, "status"));
        if (ignored(u, c->name)) c->level = LVL_OK;
        m->containers_running += c->running;
        for (int i = 0; i < n_old; i++)
            if (!strcmp(old[i].name, c->name)) strcpy(c->icon, old[i].icon);
    }
    qsort(m->containers, m->n_containers, sizeof *m->containers, by_need);
    if (names != u->names) u->names = names, u->icons_wanted = true;
    cJSON_Delete(root);
}

static void read_icon_addresses(unraid_t *u)
{
    cJSON *root = NULL;
    const cJSON *list = at(at(ask_optional(u, OPT_ICON_URL, "{docker{containers{names iconUrl}}}", &root), "docker"), "containers"), *it;
    if (!list && !(u->opts & OPT_ICON_URL)) {  // API 4.25 to 4.29: the same address sits in a label
        cJSON_Delete(root);
        unraid_result_t why;
        bool unknown;
        list = at(at(ask(u, "{docker{containers{names labels}}}", &root, &why, &unknown), "docker"), "containers");
    }
    if (list) {
        cJSON_ArrayForEach(it, list) {
            char name[40];
            clean(name, sizeof name, container_name(it));
            const char *url = str(it, "iconUrl");
            if (!*url) url = str(at(it, "labels"), "net.unraid.docker.icon");
            for (int i = 0; i < u->m.n_containers; i++) {
                container_t *c = &u->m.containers[i];
                if (!strcmp(c->name, name) && strlen(url) < sizeof c->icon) strcpy(c->icon, strncmp(url, "http", 4) ? "" : url);
            }
        }
        u->icons_wanted = false;
        u->icons_due = true;
    }
    cJSON_Delete(root);
}

static unraid_result_t change(unraid_t *u, const char *id, const char *verb, bool *unknown)
{
    char q[160];
    cJSON *root;
    unraid_result_t why;
    snprintf(q, sizeof q, "mutation{docker{%s(id:\\\"%s\\\"){id}}}", verb, id);
    u->detail[0] = 0;
    ask(u, q, &root, &why, unknown);
    cJSON_Delete(root);
    // Docker answers 304 when the container is already as asked
    return strstr(u->detail, "code 304") ? UNRAID_OK : why;
}

unraid_result_t unraid_control(unraid_t *u, const char *id, act_t act)
{
    bool unknown = false;
    unraid_result_t r;
    u->t_docker = 0;  // whatever comes of it, the next poll looks again
    if (act == ACT_RESTART && (u->opts & OPT_RESTART)) {
        r = change(u, id, "restart", &unknown);
        if (!unknown) return r;
        u->opts &= ~OPT_RESTART;
    }
    if (act == ACT_START) return change(u, id, "start", &unknown);
    r = change(u, id, "stop", &unknown);
    if (act == ACT_STOP || r == UNRAID_DENIED || r == UNRAID_KEY_REFUSED) return r;
    return change(u, id, "start", &unknown);  // older versions have no restart. Even if the stop failed, don't leave it off.
}

feed_t unraid_feed(const char *message, usage_t *out)
{
    cJSON *root = cJSON_Parse(message);
    const char *type = str(root, "type");
    feed_t f = !strcmp(type, "connection_ack") ? FEED_READY : !strcmp(type, "ping") ? FEED_PING : FEED_OTHER;
    const cJSON *p = at(root, "payload"), *errors = cJSON_IsArray(p) ? p : at(p, "errors");
    const cJSON *s = at(at(p, "data"), "dockerContainerStats");
    if (cJSON_GetArraySize(errors)) {
        const char *msg = str(cJSON_GetArrayItem(errors, 0), "message");
        f = has(msg, "Cannot query field") || has(msg, "not configured") ? FEED_TOO_OLD : FEED_REFUSED;
    } else if (!strcmp(type, "next") && cJSON_IsObject(s)) {
        static const struct { const char *unit; float gb; } units[] = {{"TiB", 1024}, {"GiB", 1}, {"MiB", 1 / 1024.f}, {"KiB", 1 / 1048576.f}, {"kiB", 1 / 1048576.f}};
        char *unit;
        float v = strtof(str(s, "memUsage"), &unit), k = 0;  // "512.3MiB / 31.1GiB"
        for (size_t i = 0; i < sizeof units / sizeof *units; i++)
            if (!strncmp(unit, units[i].unit, 3)) k = units[i].gb;
        short_id(out->id, sizeof out->id, str(s, "id"));
        out->cpu = (float)num(s, "cpuPercent", 0);
        out->gb = v * k;
        if (*out->id) f = FEED_USAGE;
    }
    cJSON_Delete(root);
    return f;
}

// ---------- notifications, UPS, and things that rarely change ----------
static void read_notes(unraid_t *u)
{
    cJSON *root;
    unraid_result_t why;
    bool unknown;
    model_t *m = &u->m;
    const cJSON *n = at(ask(u, "{notifications{overview{unread{info warning alert}} list(filter:{type:UNREAD,offset:0,limit:30})"
                               "{title subject description importance timestamp}}}", &root, &why, &unknown), "notifications"), *it;
    if (n) {
        const cJSON *c = at(at(n, "overview"), "unread");
        m->notes_alert = (int)num(c, "alert", 0), m->notes_warn = (int)num(c, "warning", 0), m->notes_info = (int)num(c, "info", 0);
        m->n_notes = u->n_note_issues = 0;
        for (int level = LVL_BAD; level >= LVL_OK; level--)
            cJSON_ArrayForEach(it, at(n, "list")) {
                const char *imp = str(it, "importance"), *sub = str(it, "subject");
                if ((!strcmp(imp, "ALERT") ? LVL_BAD : !strcmp(imp, "WARNING") ? LVL_WARN : LVL_OK) != level || m->n_notes == MAX_NOTES) continue;
                note_t *o = &m->notes[m->n_notes++];
                const char *skip = strstr(sub, "] - ");  // drop "Warning [TOWER] - "
                clean(o->text, sizeof o->text, skip ? skip + 4 : *sub ? sub : str(it, "title"));
                clean(o->detail, sizeof o->detail, str(it, "description"));
                o->level = level;
                o->at = iso_time(str(it, "timestamp"));
                // Bad-sector news reaches us only this way: asking the drives themselves would wake them.
                bool smart = has(str(it, "title"), "SMART health");
                if ((level == LVL_BAD || smart) && u->n_note_issues < 3) {
                    issue_t *i = &u->note_issues[u->n_note_issues++];
                    i->level = LVL_WARN;
                    if (smart) {
                        char who[40];
                        const char *t = strstr(str(it, "title"), "Unraid ");
                        snprintf(who, sizeof who, "%s", t ? t + 7 : "Drive");
                        char *end = strstr(who, " SMART");
                        if (end) *end = 0;
                        title_case(who);
                        snprintf(i->text, sizeof i->text, "%.20s: %.48s", who, o->text);
                    } else snprintf(i->text, sizeof i->text, "%.73s", o->text);
                }
            }
    }
    cJSON_Delete(root);
}

static void read_ups(unraid_t *u)
{
    cJSON *root;
    const cJSON *list = at(ask_optional(u, OPT_UPS, "{upsDevices{status battery{chargeLevel}}}", &root), "upsDevices"), *d = cJSON_GetArrayItem(list, 0);
    u->m.have_ups = d != NULL;
    if (d) {
        u->ups_misses = 0;
        u->m.ups_charge = (int)num(at(d, "battery"), "chargeLevel", 0);
        u->m.ups_on_battery = has(str(d, "status"), "ONBATT") || has(str(d, "status"), "On Battery");
    } else if (++u->ups_misses >= 3) u->opts &= ~OPT_UPS;  // none connected: stop asking until the next restart
    cJSON_Delete(root);
}

static void read_slow(unraid_t *u)
{
    cJSON *root;
    model_t *m = &u->m;
    if (!u->started) {
        unraid_result_t why;
        bool unknown;
        const cJSON *i = at(ask(u, "{info{os{hostname uptime} versions{core{unraid api}}}}", &root, &why, &unknown), "info");
        if (i) {
            clean(m->host, sizeof m->host, str(at(i, "os"), "hostname"));
            clean(m->version, sizeof m->version, str(at(at(i, "versions"), "core"), "unraid"));
            m->booted_at = iso_time(str(at(i, "os"), "uptime"));
            u->started = true;
        }
        cJSON_Delete(root);
        const cJSON *lim = at(at(ask_optional(u, OPT_LIMITS, "{info{display{hot max}}}", &root), "info"), "display");
        if (num(lim, "hot", 0) > 0) u->hot = (int)num(lim, "hot", 0);
        if (num(lim, "max", 0) > 0) u->max = (int)num(lim, "max", 0);
        cJSON_Delete(root);
        m->cpu_threads = (int)num(at(at(ask_optional(u, OPT_THREADS, "{info{cpu{threads}}}", &root), "info"), "cpu"), "threads", 0);
        cJSON_Delete(root);
    }
    const cJSON *t = at(at(at(ask_optional(u, OPT_CPU_TEMP, "{info{cpu{packages{temp}}}}", &root), "info"), "cpu"), "packages");
    const cJSON *first = cJSON_GetArrayItem(at(t, "temp"), 0);
    m->cpu_temp = cJSON_IsNumber(first) && first->valuedouble > 0 ? (int)(first->valuedouble + 0.5) : -1;
    cJSON_Delete(root);

    const cJSON *h = cJSON_GetArrayItem(at(ask_optional(u, OPT_HISTORY, "{parityHistory{date duration status errors}}", &root), "parityHistory"), 0);
    if (h) {
        m->last_check_errors = (int)num(h, "errors", 0);
        m->last_check_ok = !strcmp(str(h, "status"), "COMPLETED");
        if (!m->last_check_at && m->last_check_ok) m->last_check_at = iso_time(str(h, "date"));
    } else m->last_check_ok = m->last_check_at != 0;
    cJSON_Delete(root);
}

// ---------- the verdict ----------
static void flag_as(model_t *m, int level, const char *text, bool container)
{
    int at_ = m->n_issues;
    m->total_issues++;
    while (at_ && m->issues[at_ - 1].level < level) at_--;
    if (at_ >= MAX_ISSUES) return;
    if (m->n_issues < MAX_ISSUES) m->n_issues++;
    memmove(&m->issues[at_ + 1], &m->issues[at_], sizeof(issue_t) * (m->n_issues - 1 - at_));
    m->issues[at_].level = level;
    m->issues[at_].container = container;
    snprintf(m->issues[at_].text, sizeof m->issues[at_].text, "%s", text);
    if (level > m->level) m->level = level;
}

static void flag(model_t *m, int level, const char *text) { flag_as(m, level, text, false); }

static void judge(unraid_t *u)
{
    model_t *m = &u->m;
    char b[96];
    m->level = LVL_OK;
    m->n_issues = m->total_issues = 0;
    if (strcmp(m->array_state, "Started")) {
        snprintf(b, sizeof b, "Array is %s", !strcmp(m->array_state, "Stopped") ? "stopped" : "not ready");
        flag(m, LVL_BAD, b);
    }
    if (m->have_ups && m->ups_on_battery) {
        snprintf(b, sizeof b, "On battery power, %d%% left", m->ups_charge);
        flag(m, LVL_BAD, b);
    }
    for (int i = 0; i < m->n_drives; i++) {
        drive_t *d = &m->drives[i];
        if (ignored(u, d->name)) d->level = LVL_OK;
        if (d->level) {
            if (!strcmp(d->state, "Hot") || !strcmp(d->state, "Too hot"))
                snprintf(b, sizeof b, "%s is %s, %d\u00B0C", d->name, d->level == LVL_BAD ? "too hot" : "hot", d->temp);
            else if (has(d->state, "error")) snprintf(b, sizeof b, "%s has %s", d->name, d->state);
            else if (!strcmp(d->state, "Fault") || !strcmp(d->state, "Wrong drive")) snprintf(b, sizeof b, "%s: %s", d->name, d->state);
            else snprintf(b, sizeof b, "%s is %c%s", d->name, d->state[0] + 32, d->state + 1);
            flag(m, d->level, b);
        }
        if (d->kind == KIND_POOL && d->free_tb >= 0 && d->used_pct >= 90 && !ignored(u, d->name)) {
            snprintf(b, sizeof b, "%s pool is %d%% full", d->name, d->used_pct);
            flag(m, LVL_WARN, b);
        }
    }
    if (m->array_tb > 0 && m->array_free_tb / m->array_tb <= 0.05f) {
        snprintf(b, sizeof b, "Array is %d%% full", (int)(100 * (1 - m->array_free_tb / m->array_tb) + 0.5f));
        flag(m, LVL_WARN, b);
    }
    if (m->last_check_errors > 0 && !m->check_active) {
        snprintf(b, sizeof b, "Last parity check found %d error%s", m->last_check_errors, m->last_check_errors == 1 ? "" : "s");
        flag(m, LVL_WARN, b);
    }
    for (int i = 0; m->have_containers && i < m->n_containers; i++) {
        const container_t *c = &m->containers[i];
        if (!c->level) continue;
        if (has(c->state, "Crashed")) snprintf(b, sizeof b, "%s stopped with an error", c->name);
        else snprintf(b, sizeof b, "%s is %c%s", c->name, c->state[0] + 32, c->state + 1);
        flag_as(m, c->level, b, true);
    }
    for (int i = 0; i < u->n_note_issues; i++) flag(m, u->note_issues[i].level, u->note_issues[i].text);
}

// ---------- public ----------
unraid_t *unraid_new(unraid_post_t post, void *ctx, const char *ignore)
{
    unraid_t *u = calloc(1, sizeof *u);
    if (!u) return NULL;
    u->post = post, u->ctx = ctx;
    snprintf(u->ignore, sizeof u->ignore, "%s", ignore ? ignore : "");
    u->opts = ~0u;
    u->hot = HDD_HOT, u->max = HDD_MAX;
    u->m.cpu_temp = -1;
    return u;
}

static bool due(uint32_t *last, uint32_t now, uint32_t every)
{
    if (*last && now - *last < every) return false;
    *last = now ? now : 1;
    return true;
}

unraid_result_t unraid_poll(unraid_t *u, uint32_t now)
{
    unraid_result_t r = due(&u->t_array, now, 15000) ? read_array(u) : UNRAID_OK;
    if (r != UNRAID_OK) u->t_array = 0;  // so the next poll asks again
    if (r == UNRAID_OK) r = read_metrics(u);
    if (r != UNRAID_OK) return r;
    if (due(&u->t_docker, now, 30000)) read_containers(u, now);
    if (u->icons_wanted && due(&u->t_icons, now, 60000)) read_icon_addresses(u);
    if (due(&u->t_notes, now, 60000)) read_notes(u);
    if (due(&u->t_ups, now, 60000)) read_ups(u);
    if (due(&u->t_slow, now, 60000)) read_slow(u);
    judge(u);
    u->m.uptime = u->m.booted_at && u->m.now > u->m.booted_at ? (uint32_t)(u->m.now - u->m.booted_at) : 0;
    return UNRAID_OK;
}

const model_t *unraid_model(const unraid_t *u) { return &u->m; }
const char *unraid_detail(const unraid_t *u) { return u->detail; }

bool unraid_icons_due(unraid_t *u)
{
    bool d = u->icons_due;
    u->icons_due = false;
    return d;
}
