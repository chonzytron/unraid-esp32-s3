#include "icon.h"
#include <stdlib.h>
#include <string.h>
#include "miniz.h"  // on the board this is the copy in the chip's ROM

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#define MAX_SIDE 2048

typedef struct {
    int w, h, depth, type, channels, bpp;  // bpp: whole bytes per pixel, at least 1
    size_t stride;
    uint8_t *row, *prev;
    size_t fill;  // bytes of the current row received so far, filter byte included
    int y, ow, oh, ox, oy;
    uint8_t pal[256][4];
    bool has_key;
    uint16_t key[3];
    uint32_t (*sum)[4];
} png_t;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static uint8_t paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static void pixel(const png_t *g, int x, uint8_t c[4])
{
    const uint8_t *r = g->row + 1;
    if (g->type == 3 || (g->type == 0 && g->depth < 8)) {
        int v = g->depth == 8 ? r[x] : r[x * g->depth / 8] >> (8 - g->depth - x * g->depth % 8) & ((1 << g->depth) - 1);
        if (g->type == 3) memcpy(c, g->pal[v], 4);
        else {
            c[0] = c[1] = c[2] = v * 255 / ((1 << g->depth) - 1);
            c[3] = g->has_key && v == g->key[0] ? 0 : 255;
        }
        return;
    }
    int step = g->depth / 8;  // for 16-bit samples the high byte is enough
    const uint8_t *p = r + (size_t)x * g->channels * step;
    bool grey = g->channels < 3;
    c[0] = p[0];
    c[1] = grey ? p[0] : p[step];
    c[2] = grey ? p[0] : p[2 * step];
    c[3] = g->channels == 2 ? p[step] : g->channels == 4 ? p[3 * step] : 255;
    if (g->has_key) {
        bool hit = true;
        for (int i = 0; i < g->channels; i++) {
            uint16_t v = step == 2 ? p[i * 2] << 8 | p[i * 2 + 1] : p[i];
            hit = hit && v == g->key[i];
        }
        if (hit) c[3] = 0;
    }
}

// Adds one finished row to the small picture, each source pixel weighted by the area it covers.
static void add_row(png_t *g)
{
    int y0 = (int64_t)g->y * g->oh * 256 / g->h, y1 = (int64_t)(g->y + 1) * g->oh * 256 / g->h;
    for (int x = 0; x < g->w; x++) {
        uint8_t c[4];
        pixel(g, x, c);
        if (!c[3]) continue;
        uint32_t pr = c[0] * c[3] / 255, pg = c[1] * c[3] / 255, pb = c[2] * c[3] / 255;
        int x0 = (int64_t)x * g->ow * 256 / g->w, x1 = (int64_t)(x + 1) * g->ow * 256 / g->w;
        for (int oy = y0 >> 8; oy << 8 < y1; oy++) {
            uint32_t wy = MIN(y1, (oy + 1) << 8) - (y0 > oy << 8 ? y0 : oy << 8);
            for (int ox = x0 >> 8; ox << 8 < x1; ox++) {
                uint32_t w = wy * (MIN(x1, (ox + 1) << 8) - (x0 > ox << 8 ? x0 : ox << 8));
                uint32_t *s = g->sum[(oy + g->oy) * ICON_PX + ox + g->ox];
                s[0] += pr * w, s[1] += pg * w, s[2] += pb * w, s[3] += c[3] * w;
            }
        }
    }
}

static bool take(png_t *g, const uint8_t *d, size_t n)
{
    while (n && g->y < g->h) {
        size_t k = MIN(n, g->stride + 1 - g->fill);
        memcpy(g->row + g->fill, d, k);
        g->fill += k, d += k, n -= k;
        if (g->fill <= g->stride) break;
        uint8_t *r = g->row + 1, *p = g->prev + 1;
        if (g->row[0] > 4) return false;
        for (size_t i = 0; g->row[0] && i < g->stride; i++) {
            int a = i >= (size_t)g->bpp ? r[i - g->bpp] : 0, b = p[i], c = i >= (size_t)g->bpp ? p[i - g->bpp] : 0;
            r[i] += g->row[0] == 1 ? a : g->row[0] == 2 ? b : g->row[0] == 3 ? (a + b) / 2 : paeth(a, b, c);
        }
        add_row(g);
        uint8_t *t = g->row;
        g->row = g->prev, g->prev = t;
        g->fill = 0;
        g->y++;
    }
    return true;
}

static bool header(png_t *g, const uint8_t *p)
{
    uint32_t w = be32(p), h = be32(p + 4);
    g->depth = p[8], g->type = p[9];
    if (!w || !h || w > MAX_SIDE || h > MAX_SIDE || p[10] || p[11] || p[12]) return false;  // p[12]: interlaced
    static const uint8_t ch[7] = {1, 0, 3, 1, 2, 0, 4};
    if (g->type > 6 || !ch[g->type]) return false;
    int d = g->depth;
    bool ok = g->type == 0 ? d == 1 || d == 2 || d == 4 || d == 8 || d == 16
            : g->type == 3 ? d == 1 || d == 2 || d == 4 || d == 8 : d == 8 || d == 16;
    if (!ok) return false;
    g->w = w, g->h = h, g->channels = ch[g->type];
    g->stride = ((size_t)w * g->channels * d + 7) / 8;
    g->bpp = g->channels * d / 8 ? g->channels * d / 8 : 1;
    int side = w > h ? w : h;
    g->ow = w * ICON_PX / side ? w * ICON_PX / side : 1;
    g->oh = h * ICON_PX / side ? h * ICON_PX / side : 1;
    g->ox = (ICON_PX - g->ow) / 2, g->oy = (ICON_PX - g->oh) / 2;
    g->row = calloc(1, g->stride + 1), g->prev = calloc(1, g->stride + 1);
    g->sum = calloc(ICON_PX * ICON_PX, sizeof *g->sum);
    for (int i = 0; i < 256; i++) g->pal[i][3] = 255;
    return g->row && g->prev && g->sum;
}

static void finish(const png_t *g, uint8_t *out, bool *dark)
{
    uint8_t *alpha = out + ICON_PX * ICON_PX * 2;
    uint64_t light = 0, cover = 0;
    for (int i = 0; i < ICON_PX * ICON_PX; i++) {
        const uint32_t *s = g->sum[i];
        uint32_t c[3] = {0}, a = s[3] >> 16;
        if (s[3])
            for (int k = 0; k < 3; k++) c[k] = MIN(255, (uint32_t)((uint64_t)s[k] * 255 / s[3]));
        uint16_t v = (c[0] >> 3) << 11 | (c[1] >> 2) << 5 | c[2] >> 3;
        out[i * 2] = v & 0xFF, out[i * 2 + 1] = v >> 8;
        alpha[i] = a > 250 ? 255 : a;
        light += (uint64_t)(c[0] * 3 + c[1] * 6 + c[2]) / 10 * a;
        cover += a;
    }
    *dark = cover && light / cover < 60 && cover < 255u * ICON_PX * ICON_PX * 8 / 10;
}

bool icon_from_png(const uint8_t *png, size_t len, uint8_t *out, bool *dark)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (len < 33 || memcmp(png, sig, 8)) return false;
    png_t *g = calloc(1, sizeof *g);
    tinfl_decompressor *z = malloc(sizeof *z);
    uint8_t *dict = malloc(TINFL_LZ_DICT_SIZE);
    bool ok = g && z && dict, started = false, done = false;
    size_t at = 0;
    if (ok) tinfl_init(z);
    for (size_t p = 8; ok && !done && p + 12 <= len;) {
        size_t n = be32(png + p);
        const uint8_t *type = png + p + 4, *d = png + p + 8;
        if (n > len - p - 12) n = len - p - 12;  // cut short: use what arrived
        if (!memcmp(type, "IHDR", 4)) {
            ok = !started && n >= 13 && header(g, d);
            started = true;
        } else if (!started) ok = false;
        else if (!memcmp(type, "PLTE", 4)) {
            for (size_t i = 0; i < n / 3 && i < 256; i++) memcpy(g->pal[i], d + i * 3, 3);
        } else if (!memcmp(type, "tRNS", 4)) {
            if (g->type == 3)
                for (size_t i = 0; i < n && i < 256; i++) g->pal[i][3] = d[i];
            else if (n >= 2u * g->channels && g->channels != 2 && g->channels != 4) {
                g->has_key = true;
                for (int i = 0; i < g->channels; i++) g->key[i] = d[i * 2] << 8 | d[i * 2 + 1];
            }
        } else if (!memcmp(type, "IDAT", 4)) {
            while (ok && !done) {
                size_t in = n, room = TINFL_LZ_DICT_SIZE - at;
                tinfl_status st = tinfl_decompress(z, d, &in, dict, dict + at, &room,
                                                   TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT);
                d += in, n -= in;
                ok = st >= TINFL_STATUS_DONE && take(g, dict + at, room);
                at = (at + room) & (TINFL_LZ_DICT_SIZE - 1);
                done = st == TINFL_STATUS_DONE || (ok && g->y >= g->h);
                if (st == TINFL_STATUS_NEEDS_MORE_INPUT) break;
            }
            n = be32(png + p);
        } else if (!memcmp(type, "IEND", 4)) break;
        if (n > len - p - 12) break;
        p += 12 + n;
    }
    ok = ok && started && g->y >= g->h;
    if (ok) finish(g, out, dark);
    if (g) free(g->row), free(g->prev), free(g->sum);
    free(g), free(z), free(dict);
    return ok;
}
