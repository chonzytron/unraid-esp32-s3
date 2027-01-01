// Reads Open-Meteo's answers. Plain C with no board code, so it is tested on a PC.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define WEATHER_DAYS 5

typedef struct { char name[60]; float lat, lon; } place_t;  // name: "Sydney, New South Wales"
typedef struct { char day[4]; int code, max, min, rain, uv; } weather_day_t;  // -1 or -99 when unknown
typedef struct {
    int temp, wind, code;  // now. wind is in km/h
    bool daylight;
    int n_days;
    weather_day_t days[WEATHER_DAYS];  // the first is today
} weather_t;

void weather_place_url(char *url, size_t cap, const char *town);
bool weather_place(const char *json, place_t *out);  // false when there is no such town
void weather_url(char *url, size_t cap, const place_t *p);
bool weather_read(const char *json, weather_t *out);
const char *weather_words(int code, bool daylight);  // what a WMO weather code means
