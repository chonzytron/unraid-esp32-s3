#include "todos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "cJSON.h"

static const cJSON *at(const cJSON *o, const char *k) { return cJSON_GetObjectItemCaseSensitive(o, k); }
static const char *text(const cJSON *v) { return cJSON_IsString(v) ? v->valuestring : ""; }
static int64_t whole(const cJSON *v) { return cJSON_IsNumber(v) ? (int64_t)v->valuedouble : 0; }
static bool flag(const cJSON *v) { return cJSON_IsTrue(v) || (cJSON_IsNumber(v) && v->valuedouble != 0); }

static bool copy_id(char dst[40], const char *id)
{
    size_t n = strlen(id);
    if (n != 32 || strspn(id, "0123456789abcdefABCDEF") != 32) return false;
    memcpy(dst, id, 33);
    return true;
}

static void copy_title(char dst[80], const char *s)
{
    snprintf(dst, 80, "%s", s && *s ? s : "Untitled");
}

int todos_from_search(const char *json, todo_t *out, int max, bool *more)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *items = at(root, "items"), *it;
    int n = 0;
    if (more) *more = flag(at(root, "has_more"));
    if (!cJSON_IsArray(items)) {
        cJSON_Delete(root);
        return -1;
    }
    cJSON_ArrayForEach(it, items) {
        todo_t *t;
        if (n >= max) break;
        if (!copy_id(out[n].id, text(at(it, "id")))) continue;
        if (cJSON_HasObjectItem(it, "is_todo") && !flag(at(it, "is_todo"))) continue;
        if (whole(at(it, "todo_completed"))) continue;
        t = &out[n++];
        copy_title(t->title, text(at(it, "title")));
        t->due = whole(at(it, "todo_due"));
    }
    cJSON_Delete(root);
    return n;
}

bool todo_encrypted(const char *text)
{
    return text && (!strncmp(text, "JED", 3) || strstr(text, "-----BEGIN JOPLIN") || strstr(text, "encryption_applied: 1"));
}

static const char *prop(const char *text, const char *key, char *out, size_t cap)
{
    size_t k = strlen(key);
    const char *p = text;
    if (out && cap) out[0] = 0;
    while (p && *p) {
        if (!strncmp(p, key, k) && p[k] == ':' && p[k + 1] == ' ') {
            const char *v = p + k + 2, *e = strchr(v, '\n');
            size_t n = e ? (size_t)(e - v) : strlen(v);
            if (out && cap) snprintf(out, cap, "%.*s", (int)(n < cap - 1 ? n : cap - 1), v);
            return v;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
    return NULL;
}

bool todo_from_note(const char *raw, todo_t *out)
{
    char v[24], type[8];
    const char *nl;
    if (!raw || todo_encrypted(raw)) return false;
    if (!prop(raw, "type_", type, sizeof type) || strcmp(type, "1")) return false;
    if (!prop(raw, "id", out->id, sizeof out->id) || !copy_id(out->id, out->id)) return false;
    if (!prop(raw, "is_todo", v, sizeof v) || v[0] != '1') return false;
    if (prop(raw, "todo_completed", v, sizeof v) && strcmp(v, "0")) return false;
    if (prop(raw, "deleted_time", v, sizeof v) && strcmp(v, "0")) return false;
    if (prop(raw, "is_conflict", v, sizeof v) && v[0] == '1') return false;
    nl = strchr(raw, '\n');
    if (nl) snprintf(out->title, sizeof out->title, "%.*s", (int)(nl - raw), raw);
    else copy_title(out->title, raw);
    if (!*out->title) copy_title(out->title, "");
    out->due = prop(raw, "todo_due", v, sizeof v) ? atoll(v) : 0;
    return true;
}

static void iso_utc(char out[40], int64_t ms)
{
    time_t s = (time_t)(ms / 1000);
    struct tm t;
    gmtime_r(&s, &t);
    snprintf(out, 40, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", (t.tm_year + 1900) % 10000, (t.tm_mon + 1) % 100, t.tm_mday % 100,
             t.tm_hour % 100, t.tm_min % 100, t.tm_sec % 100, (int)((ms % 1000 + 1000) % 1000));
}

static bool set_prop(char *text, int cap, const char *key, const char *value)
{
    char *p = text;
    size_t k = strlen(key), have, need = strlen(value);
    while (*p) {
        if ((p == text || p[-1] == '\n') && !strncmp(p, key, k) && p[k] == ':' && p[k + 1] == ' ') {
            char *v = p + k + 2, *e = strchr(v, '\n');
            have = e ? (size_t)(e - v) : strlen(v);
            if ((int)(strlen(text) - have + need) >= cap) return false;
            memmove(v + need, v + have, strlen(v + have) + 1);
            memcpy(v, value, need);
            return true;
        }
        p++;
    }
    return false;
}

bool todo_complete_note(const char *raw, int64_t now_ms, char *out, int cap)
{
    char done[24], when[40];
    if (!raw || !out || cap < 8 || (int)strlen(raw) >= cap) return false;
    memcpy(out, raw, strlen(raw) + 1);
    snprintf(done, sizeof done, "%lld", (long long)(now_ms > 0 ? now_ms : 1));
    iso_utc(when, now_ms > 0 ? now_ms : 1);
    return set_prop(out, cap, "todo_completed", done) && set_prop(out, cap, "updated_time", when);
}

int todo_note_names(const char *json, char names[][40], int max, char *cursor, int cursor_cap, bool *more)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *items = at(root, "items"), *it;
    int n = 0;
    if (more) *more = flag(at(root, "has_more"));
    if (cursor && cursor_cap) snprintf(cursor, cursor_cap, "%s", text(at(root, "cursor")));
    if (!cJSON_IsArray(items)) {
        cJSON_Delete(root);
        return -1;
    }
    cJSON_ArrayForEach(it, items) {
        const char *name = text(at(it, "name"));
        if (n < max && strlen(name) == 35 && !strcmp(name + 32, ".md") && strspn(name, "0123456789abcdefABCDEF") == 32)
            snprintf(names[n++], 40, "%s", name);
    }
    cJSON_Delete(root);
    return n;
}

bool todo_session(const char *json, char id[80])
{
    cJSON *root = cJSON_Parse(json);
    const char *s = text(at(root, "id"));
    bool ok = *s && strlen(s) < 80;
    if (ok) snprintf(id, 80, "%s", s);
    cJSON_Delete(root);
    return ok;
}

void todos_sort(todo_t *list, int n)
{
    for (int i = 1; i < n; i++) {
        todo_t t = list[i];
        int j = i;
        while (j && ((list[j - 1].due == 0 && t.due) || (list[j - 1].due && t.due && list[j - 1].due > t.due) ||
                     (list[j - 1].due == t.due && strcasecmp(list[j - 1].title, t.title) > 0)))
            list[j] = list[j - 1], j--;
        list[j] = t;
    }
}
