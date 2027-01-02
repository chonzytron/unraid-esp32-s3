#include "settings.h"
#include <string.h>
#include "esp_err.h"
#include "esp_system.h"
#include "nvs.h"

static void get_str(nvs_handle_t h, const char *k, char *dst, size_t cap)
{
    if (nvs_get_str(h, k, dst, &cap) != ESP_OK) dst[0] = 0;
}

void settings_load(settings_t *s)
{
    *s = (settings_t){.day = 80, .night = 8, .night_from = 22 * 60, .night_to = 6 * 60 + 30, .pclk_mhz = 16};
    nvs_handle_t h;
    if (nvs_open("dash", NVS_READONLY, &h) != ESP_OK) return;
    get_str(h, "ssid", s->ssid, sizeof s->ssid);
    get_str(h, "pass", s->password, sizeof s->password);
    get_str(h, "server", s->server, sizeof s->server);
    get_str(h, "key", s->key, sizeof s->key);
    get_str(h, "ignore", s->ignore, sizeof s->ignore);
    get_str(h, "tz", s->tz, sizeof s->tz);
    get_str(h, "town", s->town, sizeof s->town);
    get_str(h, "immich", s->immich, sizeof s->immich);
    get_str(h, "ikey", s->immich_key, sizeof s->immich_key);
    get_str(h, "album", s->album, sizeof s->album);
    get_str(h, "joplin", s->joplin, sizeof s->joplin);
    get_str(h, "juser", s->joplin_user, sizeof s->joplin_user);
    get_str(h, "jkey", s->joplin_key, sizeof s->joplin_key);
    get_str(h, "pages", s->pages, sizeof s->pages);
    nvs_get_u8(h, "day", &s->day);
    nvs_get_u8(h, "night", &s->night);
    nvs_get_u16(h, "from", &s->night_from);
    nvs_get_u16(h, "to", &s->night_to);
    nvs_get_u8(h, "pclk", &s->pclk_mhz);
    nvs_close(h);
    if (s->pclk_mhz < 10 || s->pclk_mhz > 20) s->pclk_mhz = 16;
}

void settings_save(const settings_t *s)
{
    nvs_handle_t h;
    ESP_ERROR_CHECK(nvs_open("dash", NVS_READWRITE, &h));
    ESP_ERROR_CHECK(nvs_set_str(h, "ssid", s->ssid));
    ESP_ERROR_CHECK(nvs_set_str(h, "pass", s->password));
    ESP_ERROR_CHECK(nvs_set_str(h, "server", s->server));
    ESP_ERROR_CHECK(nvs_set_str(h, "key", s->key));
    ESP_ERROR_CHECK(nvs_set_str(h, "ignore", s->ignore));
    ESP_ERROR_CHECK(nvs_set_str(h, "tz", s->tz));
    ESP_ERROR_CHECK(nvs_set_str(h, "town", s->town));
    ESP_ERROR_CHECK(nvs_set_str(h, "immich", s->immich));
    ESP_ERROR_CHECK(nvs_set_str(h, "ikey", s->immich_key));
    ESP_ERROR_CHECK(nvs_set_str(h, "album", s->album));
    ESP_ERROR_CHECK(nvs_set_str(h, "joplin", s->joplin));
    ESP_ERROR_CHECK(nvs_set_str(h, "juser", s->joplin_user));
    ESP_ERROR_CHECK(nvs_set_str(h, "jkey", s->joplin_key));
    ESP_ERROR_CHECK(nvs_set_str(h, "pages", s->pages));
    ESP_ERROR_CHECK(nvs_set_u8(h, "day", s->day));
    ESP_ERROR_CHECK(nvs_set_u8(h, "night", s->night));
    ESP_ERROR_CHECK(nvs_set_u16(h, "from", s->night_from));
    ESP_ERROR_CHECK(nvs_set_u16(h, "to", s->night_to));
    ESP_ERROR_CHECK(nvs_set_u8(h, "pclk", s->pclk_mhz));
    ESP_ERROR_CHECK(nvs_commit(h));
    nvs_close(h);
}

bool settings_take_setup_request(void)
{
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open("dash", NVS_READWRITE, &h) != ESP_OK) return false;
    nvs_get_u8(h, "setup", &v);
    if (v) {
        nvs_erase_key(h, "setup");
        nvs_commit(h);
    }
    nvs_close(h);
    return v != 0;
}

void settings_request_setup(void)
{
    nvs_handle_t h;
    if (nvs_open("dash", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "setup", 1);
        nvs_commit(h);
        nvs_close(h);
    }
    esp_restart();
}
