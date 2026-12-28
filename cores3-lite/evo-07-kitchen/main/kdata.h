// kdata: what the kitchen Worker and the home bridge answer, as C structs.
//
// The Worker (workers/kitchen) sends plain text: one record on each line,
// fields with one space between them, "-" for a value that is missing, and
// free text only at the end of a line. Its README has every field. The
// bridge sends JSON; only the names and states of its outlets are read.
//
// Plain C with no ESP-IDF in it, so tests/host/test_kdata.c runs it on a
// computer.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define KD_NONE (-9999) // a number that was "-"
#define KD_MAX  1000000 // a number further from 0 than this is read as KD_NONE

// ---- weather ----

typedef enum {
    WX_UNKNOWN,
    WX_CLEAR,
    WX_FEW,
    WX_PARTLY,
    WX_CLOUDY,
    WX_OVERCAST,
    WX_DRIZZLE,
    WX_RAIN,
    WX_SNOW,
    WX_STORM,
    WX_FOG,
    WX_HAZE,
} wx_sky_t;

typedef struct {
    wx_sky_t sky;
    bool night; // a moon in place of the sun
} wx_icon_t;

typedef struct {
    char date[11]; // "2026-12-28"
    int hour;      // 0..23
    wx_icon_t icon;
    int temp, feels; // C
    int rain10;      // mm, in tenths
    int prob;        // %
    int wind, gust;  // km/h
    char dir[4];     // "NW", "-" when calm
    int humidity;    // %
} wx_hour_t;

typedef struct {
    char date[11];
    wx_icon_t icon;
    int tmin, tmax;
    int prob;
    int wind, gust;
    char dir[4];
    int uv;
    int hmin, hmax;
} wx_day_t;

typedef struct {
    int level;        // 1 yellow, 2 orange, 3 red
    char kind[12];    // "wind", "rain", "snow", ...
    char onset[17];   // "2026-12-29T06:00"
    char expires[17]; // "2026-12-29T18:00"
    char text[92];
} wx_warn_t;

#define WX_HOURS 48
#define WX_DAYS  7
#define WX_WARNS 8

typedef struct {
    char at[17]; // when the Worker built it
    bool stale;  // the Worker could not ask AEMET again: old data
    char place[24];
    bool has_now;     // the observation of the weather station
    char now_time[6]; // "13:00"
    int temp10;       // C, in tenths
    int humidity, wind, gust, pressure, rain10;
    char dir[4];
    char station[32];
    char sunrise[6], sunset[6];
    wx_hour_t hours[WX_HOURS];
    int n_hours;
    wx_day_t days[WX_DAYS];
    int n_days;
    wx_warn_t warns[WX_WARNS];
    int n_warns;
    bool warns_unknown; // the Worker could not read the warnings: not "none"
} weather_t;

// False if the text is not a whole "kitchen 1 weather" answer.
bool weather_parse(const char *text, weather_t *out);

// The words for a sky, for the screen: "Clear", "Few clouds", ...
const char *wx_sky_name(wx_sky_t sky);

// ---- tram and bus ----

#define TRANSIT_STOPS    8
#define TRANSIT_ARRIVALS 4

typedef struct {
    char line[8];
    int minutes; // KD_NONE: no estimate
    char dest[28];
} arrival_t;

typedef struct {
    bool tram;
    char id[10];
    char title[32];
    arrival_t arrivals[TRANSIT_ARRIVALS];
    int n;
    char error[28]; // "" when the stop answered
} stop_t;

typedef struct {
    char at[6]; // "14:05"
    stop_t stops[TRANSIT_STOPS];
    int n;
} transit_t;

bool transit_parse(const char *text, transit_t *out);

// ---- photos ----

#define PHOTOS_MAX  100
#define PHOTO_NAME  46     // "name.565" and its end
#define PHOTO_BYTES 153600 // 320 x 240, RGB565

typedef struct {
    char names[PHOTOS_MAX][PHOTO_NAME];
    int n;
} photos_t;

bool photos_parse(const char *text, photos_t *out);

// ---- the home bridge's outlets ----

#define PLUGS_MAX 8

typedef struct {
    int dev, sw;   // what POST /api/plugs?dev=&sw= takes
    char name[24]; // the outlet's name, or the device's when it has one outlet
    int on;        // 1, 0, or -1 not known
    bool locked;   // the bridge refuses to switch it (the access point's)
} plug_t;

typedef struct {
    plug_t plugs[PLUGS_MAX];
    int n;
    unsigned reads; // grows when the bridge has read the plugs again
} plugs_t;

// The JSON of GET /api/plugs. False if it has no "devices".
bool plugs_parse(const char *json, plugs_t *out);
