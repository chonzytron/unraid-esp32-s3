#include "model.h"
#include <string.h>
#include "cJSON.h"

static const cJSON *at(const cJSON *o, const char *k) { return cJSON_GetObjectItemCaseSensitive(o, k); }

static double num(const cJSON *o, const char *k, double def)
{
    const cJSON *v = at(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : def;
}

// Copies a string, never leaving half a UTF-8 character at the end.
static void str(const cJSON *o, const char *k, char *dst, size_t cap)
{
    const cJSON *v = at(o, k);
    const char *s = cJSON_IsString(v) ? v->valuestring : "";
    size_t n = strlen(s);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    }
    memcpy(dst, s, n);
    dst[n] = 0;
}

static uint8_t level(const cJSON *o, const char *k)
{
    int l = (int)num(o, k, 0);
    return l < 0 ? 0 : l > 2 ? 2 : (uint8_t)l;
}

static float pct(double v) { return v < 0 ? 0 : v > 100 ? 100 : (float)v; }

bool model_parse(const char *json, model_t *m)
{
    cJSON *r = cJSON_Parse(json);
    if (!r) return false;
    if ((int)num(r, "v", 0) != 1) {
        cJSON_Delete(r);
        return false;
    }
    memset(m, 0, sizeof *m);
    const cJSON *it, *o;

    m->now = (int64_t)num(r, "now", 0);
    m->tz = (int32_t)num(r, "tz", 0);
    str(r, "host", m->host, sizeof m->host);
    str(r, "ver", m->version, sizeof m->version);
    m->uptime = (uint32_t)num(r, "up", 0);
    m->level = level(r, "lvl");
    m->total_issues = (int)num(r, "ni", 0);
    cJSON_ArrayForEach(it, at(r, "issues")) {
        if (m->n_issues == MAX_ISSUES) break;
        issue_t *i = &m->issues[m->n_issues++];
        str(it, "t", i->text, sizeof i->text);
        i->level = level(it, "l");
    }

    o = at(r, "arr");
    str(o, "st", m->array_state, sizeof m->array_state);
    m->array_tb = (float)num(o, "tb", 0);
    m->array_free_tb = (float)num(o, "fr", 0);
    const cJSON *c = at(o, "chk");
    if (cJSON_IsObject(c)) {
        m->check_active = true;
        str(c, "n", m->check_name, sizeof m->check_name);
        m->check_pct = pct(num(c, "p", 0));
        m->check_paused = num(c, "pause", 0) != 0;
        m->check_eta = (int32_t)num(c, "eta", -1);
    }
    c = at(o, "last");
    if (cJSON_IsObject(c)) {
        m->last_check_at = (int64_t)num(c, "at", 0);
        m->last_check_ok = num(c, "ok", 0) != 0;
        m->last_check_errors = (int)num(c, "e", 0);
    }

    cJSON_ArrayForEach(it, at(r, "drv")) {
        if (m->n_drives == MAX_DRIVES) break;
        drive_t *d = &m->drives[m->n_drives++];
        str(it, "n", d->name, sizeof d->name);
        str(it, "s", d->label, sizeof d->label);
        str(it, "m", d->model, sizeof d->model);
        str(it, "st", d->state, sizeof d->state);
        int k = (int)num(it, "k", KIND_DATA);
        d->kind = k < 0 || k > 2 ? KIND_DATA : (uint8_t)k;
        d->level = level(it, "l");
        d->asleep = num(it, "z", 0) != 0;
        d->temp = (int16_t)num(it, "t", -1);
        double u = num(it, "u", -1);
        d->used_pct = u < 0 ? -1 : (int16_t)pct(u);
        d->size_tb = (float)num(it, "tb", 0);
        d->free_tb = (float)num(it, "fr", -1);
    }

    o = at(r, "cpu");
    m->cpu_pct = (int)pct(num(o, "p", 0));
    m->cpu_temp = (int)num(o, "t", -1);
    o = at(r, "ram");
    m->ram_pct = (int)pct(num(o, "p", 0));
    m->ram_used = (float)num(o, "u", 0);
    m->ram_total = (float)num(o, "tot", 0);
    o = at(r, "net");
    m->net_rx = (float)num(o, "rx", 0);
    m->net_tx = (float)num(o, "tx", 0);

    o = at(r, "ct");
    if (cJSON_IsObject(o)) {
        m->have_containers = true;
        m->containers_running = (int)num(o, "run", 0);
        m->containers_total = (int)num(o, "all", 0);
        cJSON_ArrayForEach(it, at(o, "list")) {
            if (m->n_containers == MAX_CONTAINERS) break;
            container_t *t = &m->containers[m->n_containers++];
            str(it, "n", t->name, sizeof t->name);
            str(it, "st", t->state, sizeof t->state);
            t->level = level(it, "l");
            t->running = num(it, "r", 0) != 0;
        }
    }

    o = at(r, "ups");
    if (cJSON_IsObject(o)) {
        m->have_ups = true;
        m->ups_charge = (int)num(o, "chg", 0);
        m->ups_minutes = (int)num(o, "min", 0);
        m->ups_on_battery = num(o, "bat", 0) != 0;
    }

    o = at(r, "notes");
    m->notes_alert = (int)num(o, "alert", 0);
    m->notes_warn = (int)num(o, "warn", 0);
    m->notes_info = (int)num(o, "info", 0);
    cJSON_ArrayForEach(it, at(o, "list")) {
        if (m->n_notes == MAX_NOTES) break;
        note_t *n = &m->notes[m->n_notes++];
        str(it, "t", n->text, sizeof n->text);
        str(it, "d", n->detail, sizeof n->detail);
        n->level = level(it, "l");
        n->at = (int64_t)num(it, "at", 0);
    }
    cJSON_Delete(r);
    return true;
}
