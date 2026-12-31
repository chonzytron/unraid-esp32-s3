#include "photos.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "lvgl.h"
#include "src/libs/tjpgd/tjpgd.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define big_alloc(n) heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM)
#else
#define big_alloc(n) calloc(1, n)
#endif

#define POOL 4096    // what the decoder needs for its tables
#define BAND 32      // rows of the screen being averaged at once
#define GW 27        // the blurred copy, in cells of 32 pixels and one spare
#define GH 17

typedef struct { uint32_t r, g, b, n; } sum_t;

typedef struct {
    photo_read_t read;
    void *ctx;
    uint16_t *out;
    int w, h;            // the picture
    int dw, dh, ox, oy;  // the size it is drawn at, and where its corner falls on the screen
    int done;            // rows of the screen finished
    bool blur;
    sum_t (*band)[PHOTO_W];
    sum_t (*cell)[GW];
} job_t;

static size_t take(JDEC *jd, uint8_t *buf, size_t n)
{
    job_t *j = jd->device;
    uint8_t skip[128];
    size_t got = 0;
    while (got < n) {
        size_t want = n - got;
        if (!buf && want > sizeof skip) want = sizeof skip;
        int k = j->read(j->ctx, buf ? buf + got : skip, (int)want);
        if (k <= 0) break;
        got += k;
    }
    return got;
}

// The panel has 16-bit colour, which shows as bands across a sky. Scattering the rounding hides them.
static uint16_t rgb565(int x, int y, uint32_t r, uint32_t g, uint32_t b)
{
    static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    uint32_t d = bayer[y & 3][x & 3];
    r = (r + d / 2) >> 3, g = (g + d / 4) >> 2, b = (b + d / 2) >> 3;
    return (uint16_t)((r > 31 ? 31 : r) << 11 | (g > 63 ? 63 : g) << 5 | (b > 31 ? 31 : b));
}

// Writes out the rows above y, which no more of the picture can reach.
static void finish_rows(job_t *j, int y)
{
    if (y > PHOTO_H) y = PHOTO_H;
    int left = j->ox > 0 ? j->ox : 0, right = j->ox + j->dw < PHOTO_W ? j->ox + j->dw : PHOTO_W;
    for (; j->done < y; j->done++) {
        sum_t *row = j->band[j->done % BAND];
        uint16_t *o = j->out + j->done * PHOTO_W;
        for (int x = left; x < right; x++) {
            const sum_t *s = &row[x];
            if (s->n) o[x] = rgb565(x, j->done, s->r / s->n, s->g / s->n, s->b / s->n);
            else if (x > left) o[x] = o[x - 1];  // only when a small picture is being enlarged
            else if (j->done) o[x] = o[x - PHOTO_W];
        }
        // An enlarged picture also skips whole rows. Those repeat the one above.
        bool empty = true;
        for (int x = left; x < right && empty; x++) empty = !row[x].n;
        if (empty && j->done) memcpy(o + left, o + left - PHOTO_W, (right - left) * 2);
        memset(row, 0, sizeof *j->band);
    }
}

static int give(JDEC *jd, void *bitmap, JRECT *r)
{
    job_t *j = jd->device;
    const uint8_t *p = bitmap;  // blue, green, red
    if (!r->left) finish_rows(j, j->oy + r->top * j->dh / j->h);
    for (int y = r->top; y <= r->bottom; y++) {
        int dy = j->oy + y * j->dh / j->h;
        sum_t *row = dy >= j->done && dy < PHOTO_H && dy < j->done + BAND ? j->band[dy % BAND] : NULL;
        for (int x = r->left; x <= r->right; x++, p += 3) {
            int dx = j->ox + x * j->dw / j->w;
            if (row && dx >= 0 && dx < PHOTO_W) row[dx].b += p[0], row[dx].g += p[1], row[dx].r += p[2], row[dx].n++;
            if (j->blur && !(x & 3) && !(y & 3)) {  // the copy behind: as wide as the screen, and cropped above and below
                int cx = x * (GW - 1) / j->w, over = j->h * PHOTO_W / j->w, cy = (y * over / j->h - (over - PHOTO_H) / 2) / 32;
                if (cy >= 0 && cy < GH) {
                    sum_t *c = &j->cell[cy][cx];
                    c->b += p[0], c->g += p[1], c->r += p[2], c->n++;
                }
            }
        }
    }
    return 1;
}

static const sum_t *cell(const job_t *j, int x, int y)
{
    x = x < 0 ? 0 : x > GW - 2 ? GW - 2 : x, y = y < 0 ? 0 : y > 14 ? 14 : y;
    return &j->cell[y][x];
}

// Fills one side beside a tall picture with the blurred copy, at 40% brightness.
static void behind(const job_t *j, int from, int to)
{
    for (int y = 0; y < PHOTO_H; y++) {
        int gy = y - 16, cy = gy >= 0 ? gy / 32 : -1, fy = gy - cy * 32;
        for (int x = from; x < to; x++) {
            int gx = x - 16, cx = gx >= 0 ? gx / 32 : -1, fx = gx - cx * 32;
            uint32_t v[3] = {0};
            for (int k = 0; k < 4; k++) {
                const sum_t *c = cell(j, cx + (k & 1), cy + (k >> 1));
                uint32_t w = (k & 1 ? fx : 32 - fx) * (k >> 1 ? fy : 32 - fy);
                if (c->n) v[0] += c->r / c->n * w, v[1] += c->g / c->n * w, v[2] += c->b / c->n * w;
            }
            j->out[y * PHOTO_W + x] = rgb565(x, y, v[0] * 2 / 5120, v[1] * 2 / 5120, v[2] * 2 / 5120);
        }
    }
}

photo_result_t photo_from_jpeg(photo_read_t read, void *ctx, uint16_t *out)
{
    JDEC jd;
    job_t j = {.read = read, .ctx = ctx, .out = out};
    void *pool = malloc(POOL);  // small and busy, so it goes in the fast memory
    j.band = big_alloc(BAND * sizeof *j.band);
    j.cell = big_alloc(GH * sizeof *j.cell);
    photo_result_t result = PHOTO_NO_MEMORY;
    if (pool && j.band && j.cell) {
        JRESULT e = jd_prepare(&jd, take, pool, POOL, &j);
        if (e == JDR_OK) {
            j.w = jd.width, j.h = jd.height;
            // From a bit narrower than 4:3 to very wide, fill the screen and lose the edges. Otherwise show all of it.
            bool fill = j.w * 10 >= j.h * 13 && j.w <= j.h * 5 / 2;
            bool by_width = fill == (j.w * PHOTO_H <= j.h * PHOTO_W);
            j.dw = by_width ? PHOTO_W : j.w * PHOTO_H / j.h;
            j.dh = by_width ? j.h * PHOTO_W / j.w : PHOTO_H;
            j.ox = (PHOTO_W - j.dw) / 2;
            j.oy = fill ? (PHOTO_H - j.dh) * 2 / 5 : (PHOTO_H - j.dh) / 2;  // faces are more often in the upper half
            j.blur = j.ox > 0;
            memset(out, 0, PHOTO_BYTES);
            if (j.oy > 0) j.done = j.oy;
            e = jd_decomp(&jd, give, 0);
            if (e == JDR_OK) {
                finish_rows(&j, j.oy + j.dh);
                if (j.blur) behind(&j, 0, j.ox), behind(&j, j.ox + j.dw, PHOTO_W);
            }
        }
        result = e == JDR_OK ? PHOTO_OK : e == JDR_MEM1 || e == JDR_MEM2 ? PHOTO_NO_MEMORY : e == JDR_INP || e == JDR_INTR ? PHOTO_CUT_SHORT : PHOTO_NOT_PLAIN_JPEG;
    }
    free(pool);
    free(j.band);
    free(j.cell);
    return result;
}

static bool copy_id(char dst[40], const cJSON *o)
{
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(o, "id");
    if (!cJSON_IsString(id) || strlen(id->valuestring) != 36 || strspn(id->valuestring, "0123456789abcdefABCDEF-") != 36) return false;
    strcpy(dst, id->valuestring);
    return true;
}

int photo_list(const char *json, photo_id_t *out, int max)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *it;
    int n = cJSON_IsArray(root) ? 0 : -1;
    if (!n) cJSON_ArrayForEach(it, root) if (n < max && copy_id(out[n].id, it)) n++;
    cJSON_Delete(root);
    return n;
}

bool photo_album(const char *json, const char *name, char id[40])
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *it;
    bool found = false;
    cJSON_ArrayForEach(it, root) {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(it, "albumName");
        if (!found && cJSON_IsString(n) && !strcasecmp(n->valuestring, name)) found = copy_id(id, it);
    }
    cJSON_Delete(root);
    return found;
}
