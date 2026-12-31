#include "icons.h"
#include <stdlib.h>
#include <string.h>
#include "model.h"
#include "src/misc/cache/instance/lv_image_cache.h"

typedef struct { char name[40]; uint64_t url; ui_icon_t icon; } slot_t;
static slot_t *s_slot[MAX_CONTAINERS];

static void describe(lv_image_dsc_t *d, const uint8_t *px)
{
    memset(d, 0, sizeof *d);
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = LV_COLOR_FORMAT_RGB565A8;
    d->header.w = d->header.h = ICON_PX;
    d->header.stride = ICON_PX * 2;
    d->data_size = ICON_BYTES;
    d->data = px;
}

static slot_t *find(const char *container)
{
    for (int i = 0; i < MAX_CONTAINERS && s_slot[i]; i++)
        if (!strcmp(s_slot[i]->name, container)) return s_slot[i];
    return NULL;
}

const ui_icon_t *icons_find(const char *container)
{
    slot_t *s = find(container);
    return s ? &s->icon : NULL;
}

bool icons_current(const char *container, uint64_t url)
{
    slot_t *s = find(container);
    return s && s->url == url;
}

bool icons_put(const char *container, uint64_t url, const uint8_t *px, bool dark)
{
    int i = 0;
    while (i < MAX_CONTAINERS && s_slot[i] && strcmp(s_slot[i]->name, container)) i++;
    if (i == MAX_CONTAINERS) return false;
    if (!s_slot[i]) {
        slot_t *s = calloc(1, sizeof *s + ICON_BYTES);
        if (!s) return false;
        strncpy(s->name, container, sizeof s->name - 1);
        describe(&s->icon.image, (uint8_t *)(s + 1));
        s_slot[i] = s;
    }
    memcpy(s_slot[i] + 1, px, ICON_BYTES);
    s_slot[i]->url = url;
    s_slot[i]->icon.dark = dark;
    lv_image_cache_drop(&s_slot[i]->icon.image);
    return true;
}
