#include "weather.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"

static const cJSON *at(const cJSON *o, const char *k) { return cJSON_GetObjectItemCaseSensitive(o, k); }
static const char *text(const cJSON *v) { return cJSON_IsString(v) ? v->valuestring : ""; }
static int whole(const cJSON *v, int unknown) { return cJSON_IsNumber(v) ? (int)lround(v->valuedouble) : unknown; }

void weather_place_url(char *url, size_t cap, const char *town)
{
    size_t n = snprintf(url, cap, "https://geocoding-api.open-meteo.com/v1/search?count=1&name=");
    for (; *town && n + 4 < cap; town++) {
        if (isalnum((unsigned char)*town)) url[n++] = *town, url[n] = 0;
        else n += snprintf(url + n, cap - n, "%%%02X", (unsigned char)*town);
    }
}

bool weather_place(const char *json, place_t *out)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *p = cJSON_GetArrayItem(at(root, "results"), 0), *lat = at(p, "latitude"), *lon = at(p, "longitude");
    bool ok = cJSON_IsNumber(lat) && cJSON_IsNumber(lon);
    if (ok) {
        const char *area = text(at(p, "admin1"));
        if (!*area) area = text(at(p, "country"));
        snprintf(out->name, sizeof out->name, "%.28s%s%.28s", text(at(p, "name")), *area ? ", " : "", area);
        out->lat = (float)lat->valuedouble, out->lon = (float)lon->valuedouble;
    }
    cJSON_Delete(root);
    return ok;
}

// Two decimals is about a kilometre, which is as fine as the forecast gets.
void weather_url(char *url, size_t cap, const place_t *p)
{
    snprintf(url, cap, "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f&timezone=auto&forecast_days=%d"
             "&current=temperature_2m,weather_code,is_day,wind_speed_10m,cloud_cover_low,cloud_cover_mid"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,uv_index_max,precipitation_sum,sunshine_duration,daylight_duration", p->lat, p->lon, WEATHER_DAYS);
}

// "2027-01-01" to "Fri"
static void day_name(char out[4], const char *date)
{
    static const int shift[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    int y, m, d;
    strcpy(out, "");
    if (sscanf(date, "%d-%d-%d", &y, &m, &d) != 3 || m < 1 || m > 12) return;
    y -= m < 3;
    memcpy(out, &"SunMonTueWedThuFriSat"[3 * ((y + y / 4 - y / 100 + y / 400 + shift[m - 1] + d) % 7)], 3);
    out[3] = 0;
}

static double real(const cJSON *v, double unknown) { return cJSON_IsNumber(v) ? v->valuedouble : unknown; }

// Open-Meteo's code for now counts thin, high cloud like any other, so a blue sky with a veil reads as cloudy.
// Goes by the cloud that hides the sun instead.
static int sky_now(int code, double low, double mid)
{
    if (code < 0 || code > 3 || low < 0 || mid < 0) return code;
    double cover = 100 - (100 - low) * (100 - mid) / 100;
    return cover < 15 ? code > 0 : cover < 40 ? 1 : cover < 75 ? 2 : 3;
}

// Its code for a day is the worst moment of that day, so one grey hour makes a sunny day cloudy.
// Goes by how much of the day has sun instead, unless real rain, snow or a storm is due.
static int sky_of_day(int code, double sun, double daylight, double rain_mm)
{
    if (code < 0 || code >= 95 || sun < 0 || daylight <= 0) return code;
    double share = sun / daylight;
    if (code >= 51 && rain_mm >= 0.5) return share >= 0.5 && code <= 65 ? 80 : code;  // sun and rain
    if ((code == 45 || code == 48) && share < 0.35) return code;
    return share >= 0.8 ? 0 : share >= 0.6 ? 1 : share >= 0.35 ? 2 : 3;  // dawn and dusk never count as sun
}

bool weather_read(const char *json, weather_t *out)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *now = at(root, "current"), *d = at(root, "daily"), *dates = at(d, "time");
    bool ok = cJSON_IsNumber(at(now, "temperature_2m")) && cJSON_GetArraySize(dates) > 0;
    if (ok) {
        memset(out, 0, sizeof *out);
        out->temp = whole(at(now, "temperature_2m"), 0);
        out->wind = whole(at(now, "wind_speed_10m"), -1);
        out->code = sky_now(whole(at(now, "weather_code"), -1), real(at(now, "cloud_cover_low"), -1), real(at(now, "cloud_cover_mid"), -1));
        out->daylight = whole(at(now, "is_day"), 1) != 0;
        for (int i = 0; i < WEATHER_DAYS && i < cJSON_GetArraySize(dates); i++) {
            weather_day_t *w = &out->days[out->n_days++];
            day_name(w->day, text(cJSON_GetArrayItem(dates, i)));
            w->code = sky_of_day(whole(cJSON_GetArrayItem(at(d, "weather_code"), i), -1), real(cJSON_GetArrayItem(at(d, "sunshine_duration"), i), -1),
                                 real(cJSON_GetArrayItem(at(d, "daylight_duration"), i), -1), real(cJSON_GetArrayItem(at(d, "precipitation_sum"), i), 99));
            w->max = whole(cJSON_GetArrayItem(at(d, "temperature_2m_max"), i), -99);
            w->min = whole(cJSON_GetArrayItem(at(d, "temperature_2m_min"), i), -99);
            w->rain = whole(cJSON_GetArrayItem(at(d, "precipitation_probability_max"), i), -1);
            w->uv = whole(cJSON_GetArrayItem(at(d, "uv_index_max"), i), -1);
        }
    }
    cJSON_Delete(root);
    return ok;
}

const char *weather_words(int c, bool daylight)
{
    return c == 0 ? (daylight ? "Sunny" : "Clear") : c == 1 ? (daylight ? "Mostly sunny" : "Mostly clear") : c == 2 ? "Partly cloudy" : c == 3 ? "Cloudy" : c == 45 || c == 48 ? "Fog"
           : c >= 51 && c <= 57 ? "Drizzle" : c >= 61 && c <= 67 ? "Rain" : (c >= 71 && c <= 77) || c == 85 || c == 86 ? "Snow"
           : c >= 80 && c <= 82 ? "Showers" : c >= 95 ? "Thunderstorm" : "";
}
