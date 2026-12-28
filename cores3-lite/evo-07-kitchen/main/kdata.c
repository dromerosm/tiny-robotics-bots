// kdata: see kdata.h.
#include "kdata.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// ---- lines and fields ----

// Copies the next line of *text (without its end) into line, and moves *text
// past it. False at the end of the text. A line longer than the buffer is
// cut.
static bool next_line(const char **text, char *line, size_t cap)
{
    const char *p = *text;
    if (!*p) {
        return false;
    }
    size_t n = 0;
    while (*p && *p != '\n') {
        if (*p != '\r' && n + 1 < cap) {
            line[n++] = *p;
        }
        p++;
    }
    line[n] = 0;
    *text = *p ? p + 1 : p;
    return true;
}

// The next field of *p (up to a space), copied into out. False when the line
// has no more fields.
static bool field(const char **p, char *out, size_t cap)
{
    const char *s = *p;
    while (*s == ' ') {
        s++;
    }
    if (!*s) {
        out[0] = 0;
        return false;
    }
    size_t n = 0;
    while (*s && *s != ' ') {
        if (n + 1 < cap) {
            out[n++] = *s;
        }
        s++;
    }
    out[n] = 0;
    *p = s;
    return true;
}

// The next field as a number: KD_NONE for "-", for no field and for text.
static int number(const char **p)
{
    char f[12];
    if (!field(p, f, sizeof(f))) {
        return KD_NONE;
    }
    char *end;
    const long v = strtol(f, &end, 10);
    // Nothing the board is told is over a million (a photo is 153,600
    // bytes): a number out of range is a mistake upstream, and the screens
    // add and scale them.
    return end == f || *end || v < -KD_MAX || v > KD_MAX ? KD_NONE : (int)v;
}

// What is left of the line, without the spaces before it.
static void rest(const char *p, char *out, size_t cap)
{
    while (*p == ' ') {
        p++;
    }
    size_t n = 0;
    while (p[n] && n + 1 < cap) {
        out[n] = p[n];
        n++;
    }
    out[n] = 0;
}

// The first line must be "kitchen 1 <what>".
static bool header(const char **text, const char *what)
{
    char line[40], f[12];
    if (!next_line(text, line, sizeof(line))) {
        return false;
    }
    const char *p = line;
    return field(&p, f, sizeof(f)) && !strcmp(f, "kitchen") && number(&p) == 1 &&
           field(&p, f, sizeof(f)) && !strcmp(f, what);
}

// ---- weather ----

static wx_icon_t icon(const char **p)
{
    static const char *const names[] = {"-",       "clear", "few",  "partly", "cloudy", "overcast",
                                        "drizzle", "rain",  "snow", "storm",  "fog",    "haze"};
    char f[14];
    wx_icon_t i = {WX_UNKNOWN, false};
    if (!field(p, f, sizeof(f))) {
        return i;
    }
    const size_t n = strlen(f);
    if (n > 2 && !strcmp(f + n - 2, "-n")) {
        i.night = true;
        f[n - 2] = 0;
    }
    for (int k = 1; k < (int)(sizeof(names) / sizeof(names[0])); k++) {
        if (!strcmp(f, names[k])) {
            i.sky = (wx_sky_t)k;
        }
    }
    return i;
}

const char *wx_sky_name(wx_sky_t sky)
{
    static const char *const names[] = {"",       "Clear",    "Few clouds", "Some clouds",
                                        "Cloudy", "Overcast", "Light rain", "Rain",
                                        "Snow",   "Storm",    "Fog",        "Haze"};
    return sky <= WX_HAZE ? names[sky] : "";
}

bool weather_parse(const char *text, weather_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!header(&text, "weather")) {
        return false;
    }
    char line[200], f[20];
    bool ended = false;
    while (next_line(&text, line, sizeof(line))) {
        const char *p = line;
        if (!field(&p, f, sizeof(f))) {
            continue;
        }
        if (!strcmp(f, "at")) {
            field(&p, out->at, sizeof(out->at));
        } else if (!strcmp(f, "stale")) {
            out->stale = number(&p) == 1;
        } else if (!strcmp(f, "place")) {
            rest(p, out->place, sizeof(out->place));
        } else if (!strcmp(f, "now")) {
            out->has_now = field(&p, out->now_time, sizeof(out->now_time));
            out->temp10 = number(&p);
            out->humidity = number(&p);
            out->wind = number(&p);
            field(&p, out->dir, sizeof(out->dir));
            out->gust = number(&p);
            out->pressure = number(&p);
            out->rain10 = number(&p);
            rest(p, out->station, sizeof(out->station));
        } else if (!strcmp(f, "sun")) {
            field(&p, out->sunrise, sizeof(out->sunrise));
            field(&p, out->sunset, sizeof(out->sunset));
        } else if (!strcmp(f, "h") && out->n_hours < WX_HOURS) {
            wx_hour_t *h = &out->hours[out->n_hours];
            field(&p, h->date, sizeof(h->date));
            h->hour = number(&p);
            h->icon = icon(&p);
            h->temp = number(&p);
            h->feels = number(&p);
            h->rain10 = number(&p);
            h->prob = number(&p);
            h->wind = number(&p);
            field(&p, h->dir, sizeof(h->dir));
            h->gust = number(&p);
            h->humidity = number(&p);
            if (h->hour >= 0 && h->hour <= 23) {
                out->n_hours++;
            }
        } else if (!strcmp(f, "d") && out->n_days < WX_DAYS) {
            wx_day_t *d = &out->days[out->n_days];
            field(&p, d->date, sizeof(d->date));
            d->icon = icon(&p);
            d->tmin = number(&p);
            d->tmax = number(&p);
            d->prob = number(&p);
            d->wind = number(&p);
            field(&p, d->dir, sizeof(d->dir));
            d->gust = number(&p);
            d->uv = number(&p);
            d->hmin = number(&p);
            d->hmax = number(&p);
            if (strlen(d->date) == 10) {
                out->n_days++;
            }
        } else if (!strcmp(f, "warnings")) {
            out->warns_unknown = field(&p, f, sizeof(f)) && !strcmp(f, "unknown");
        } else if (!strcmp(f, "w") && out->n_warns < WX_WARNS) {
            wx_warn_t *w = &out->warns[out->n_warns];
            field(&p, f, sizeof(f));
            w->level = !strcmp(f, "red")      ? 3
                       : !strcmp(f, "orange") ? 2
                       : !strcmp(f, "yellow") ? 1
                                              : 0;
            field(&p, w->kind, sizeof(w->kind));
            field(&p, w->onset, sizeof(w->onset));
            field(&p, w->expires, sizeof(w->expires));
            rest(p, w->text, sizeof(w->text));
            if (w->level) {
                out->n_warns++;
            }
        } else if (!strcmp(f, "end")) {
            ended = true;
            break;
        }
    }
    return ended; // a cut answer is not shown
}

// ---- tram and bus ----

bool transit_parse(const char *text, transit_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!header(&text, "transit")) {
        return false;
    }
    char line[120], f[12];
    stop_t *stop = NULL;
    bool ended = false;
    while (next_line(&text, line, sizeof(line))) {
        const char *p = line;
        if (!field(&p, f, sizeof(f))) {
            continue;
        }
        if (!strcmp(f, "at")) {
            field(&p, out->at, sizeof(out->at));
        } else if (!strcmp(f, "s")) {
            stop = NULL;
            if (out->n < TRANSIT_STOPS) {
                stop = &out->stops[out->n++];
                field(&p, f, sizeof(f));
                stop->tram = !strcmp(f, "tram");
                field(&p, stop->id, sizeof(stop->id));
                rest(p, stop->title, sizeof(stop->title));
            }
        } else if (!strcmp(f, "a") && stop && stop->n < TRANSIT_ARRIVALS) {
            arrival_t *a = &stop->arrivals[stop->n++];
            field(&p, a->line, sizeof(a->line));
            a->minutes = number(&p);
            rest(p, a->dest, sizeof(a->dest));
        } else if (!strcmp(f, "e") && stop) {
            rest(p, stop->error, sizeof(stop->error));
        } else if (!strcmp(f, "end")) {
            ended = true;
            break;
        }
    }
    return ended;
}

// ---- photos ----

// Only names the Worker can serve: lowercase letters, digits and dashes,
// then ".565". Nothing that could change the path of the request.
static bool photo_name_ok(const char *name)
{
    const size_t n = strlen(name);
    if (n < 5 || n >= PHOTO_NAME || strcmp(name + n - 4, ".565")) {
        return false;
    }
    for (size_t i = 0; i < n - 4; i++) {
        const char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}

bool photos_parse(const char *text, photos_t *out)
{
    out->n = 0;
    if (!header(&text, "photos")) {
        return false;
    }
    char line[80], f[PHOTO_NAME + 4];
    bool ended = false;
    while (next_line(&text, line, sizeof(line))) {
        const char *p = line;
        if (!field(&p, f, sizeof(f))) {
            continue;
        }
        if (!strcmp(f, "p") && out->n < PHOTOS_MAX) {
            if (field(&p, f, sizeof(f)) && photo_name_ok(f) && number(&p) == PHOTO_BYTES) {
                strcpy(out->names[out->n++], f);
            }
        } else if (!strcmp(f, "end")) {
            ended = true;
            break;
        }
    }
    return ended;
}

// ---- the home bridge's outlets: a little JSON ----

static const char *ws(const char *p)
{
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') {
        p++;
    }
    return p;
}

// A letter with an accent, as plain ASCII: the screen's font has no others.
static char fold(unsigned cp)
{
    static const char *const from =
        "\xC1\xC9\xCD\xD3\xDA\xD1\xDC\xE1\xE9\xED\xF3\xFA\xF1\xFC\xC0\xC8"
        "\xCC\xD2\xD9\xE0\xE8\xEC\xF2\xF9\xC7\xE7";
    static const char *const to = "AEIOUNUaeiounuAEIOUaeiouCc";
    for (int i = 0; from[i]; i++) {
        if ((unsigned char)from[i] == cp) {
            return to[i];
        }
    }
    return '?';
}

// A JSON string at p (on its opening quote): copied into out as ASCII when
// out is not NULL. Returns the place after the closing quote, or NULL.
static const char *string(const char *p, char *out, size_t cap)
{
    if (*p != '"') {
        return NULL;
    }
    size_t n = 0;
    p++;
    while (*p && *p != '"') {
        char c = *p;
        if (c == '\\') {
            p++;
            if (!*p) {
                return NULL;
            }
            if (*p == 'u') { // \u00F1
                unsigned cp = 0;
                for (int i = 1; i <= 4; i++) {
                    const char h = p[i];
                    if (!h) {
                        return NULL;
                    }
                    cp = cp * 16 + (h >= 'a' ? h - 'a' + 10 : h >= 'A' ? h - 'A' + 10 : h - '0');
                }
                p += 4;
                c = cp < 128 ? (char)cp : fold(cp);
            } else {
                c = *p == 'n' || *p == 't' ? ' ' : *p;
            }
        } else if ((unsigned char)c >= 0xC0) { // UTF-8: two bytes are the accents
            unsigned cp = (unsigned char)c;
            const int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : 1;
            cp &= 0x3F >> more;
            for (int i = 0; i < more; i++) {
                if (((unsigned char)p[1] & 0xC0) != 0x80) {
                    return NULL;
                }
                cp = cp << 6 | ((unsigned char)*++p & 0x3F);
            }
            c = fold(cp);
        } else if ((unsigned char)c < 32 || (unsigned char)c >= 127) {
            c = '?';
        }
        if (out && n + 1 < cap) {
            out[n++] = c;
        }
        p++;
    }
    if (*p != '"') {
        return NULL;
    }
    if (out && cap) {
        out[n] = 0;
    }
    return p + 1;
}

// Skips any JSON value at p. NULL when it is not well formed, or too deep.
static const char *skip(const char *p, int depth)
{
    p = ws(p);
    if (*p == '"') {
        return string(p, NULL, 0);
    }
    if (*p == '{' || *p == '[') {
        if (depth > 8) {
            return NULL;
        }
        const char close = *p == '{' ? '}' : ']';
        const bool object = *p == '{';
        p = ws(p + 1);
        if (*p == close) {
            return p + 1;
        }
        for (;;) {
            if (object) {
                p = string(ws(p), NULL, 0);
                if (!p) {
                    return NULL;
                }
                p = ws(p);
                if (*p++ != ':') {
                    return NULL;
                }
            }
            p = skip(p, depth + 1);
            if (!p) {
                return NULL;
            }
            p = ws(p);
            if (*p == close) {
                return p + 1;
            }
            if (*p++ != ',') {
                return NULL;
            }
        }
    }
    const char *start = p; // a number, true, false or null
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n') {
        p++;
    }
    return p == start ? NULL : p;
}

// Walks an object at p: calls each(key, value, arg) with the value's start,
// which must return the place after the value (NULL stops with an error).
typedef const char *(*member_fn)(const char *key, const char *value, void *arg);

static const char *object(const char *p, member_fn each, void *arg)
{
    p = ws(p);
    if (*p != '{') {
        return NULL;
    }
    p = ws(p + 1);
    if (*p == '}') {
        return p + 1;
    }
    for (;;) {
        char key[16];
        p = string(ws(p), key, sizeof(key));
        if (!p) {
            return NULL;
        }
        p = ws(p);
        if (*p++ != ':') {
            return NULL;
        }
        p = each(key, ws(p), arg);
        if (!p) {
            return NULL;
        }
        p = ws(p);
        if (*p == '}') {
            return p + 1;
        }
        if (*p++ != ',') {
            return NULL;
        }
    }
}

// Walks an array of objects at p.
static const char *array(const char *p, member_fn each, void *arg)
{
    p = ws(p);
    if (*p != '[') {
        return NULL;
    }
    p = ws(p + 1);
    if (*p == ']') {
        return p + 1;
    }
    for (;;) {
        p = object(p, each, arg);
        if (!p) {
            return NULL;
        }
        p = ws(p);
        if (*p == ']') {
            return p + 1;
        }
        if (*p++ != ',') {
            return NULL;
        }
        each(NULL, NULL, arg); // a key of NULL: the next item starts
    }
}

typedef struct {
    plugs_t *out;
    int dev;                       // the device being read
    int first;                     // its first plug in out->plugs
    int sw;                        // the outlet being read
    char dev_name[24];             // the device's name
    char dev_names[PLUGS_MAX][24]; // for each plug, its device's name
    bool seen_devices;
} walk_t;

// The device is read: its name goes to each of its plugs.
static void device_done(walk_t *w)
{
    for (int i = w->first; i < w->out->n; i++) {
        strcpy(w->dev_names[i], w->dev_name);
    }
}

static const char *outlet_member(const char *key, const char *value, void *arg)
{
    walk_t *w = arg;
    if (!key) { // the next outlet of the device
        w->sw++;
        return value;
    }
    plugs_t *o = w->out;
    const int at = w->first + w->sw;
    if (at >= PLUGS_MAX) {
        return skip(value, 0);
    }
    if (at >= o->n) { // a new outlet
        o->n = at + 1;
        o->plugs[at] = (plug_t){.dev = w->dev, .sw = w->sw, .on = -1};
    }
    plug_t *plug = &o->plugs[at];
    if (!strcmp(key, "name")) {
        return string(value, plug->name, sizeof(plug->name));
    }
    if (!strcmp(key, "on")) {
        plug->on = *value == 't' ? 1 : *value == 'f' ? 0 : -1;
    } else if (!strcmp(key, "ap")) {
        plug->locked = *value == 't';
    }
    return skip(value, 0);
}

static const char *device_member(const char *key, const char *value, void *arg)
{
    walk_t *w = arg;
    if (!key) { // the next device
        device_done(w);
        w->dev++;
        w->first = w->out->n;
        w->dev_name[0] = 0;
        return value;
    }
    if (!strcmp(key, "name")) {
        return string(value, w->dev_name, sizeof(w->dev_name));
    }
    if (!strcmp(key, "outlets")) {
        w->sw = 0;
        return array(value, outlet_member, w);
    }
    return skip(value, 0);
}

static const char *root_member(const char *key, const char *value, void *arg)
{
    walk_t *w = arg;
    if (!strcmp(key, "reads")) {
        w->out->reads = (unsigned)strtoul(value, NULL, 10);
    } else if (!strcmp(key, "devices")) {
        w->seen_devices = true;
        value = array(value, device_member, w);
        device_done(w);
        return value;
    }
    return skip(value, 0);
}

bool plugs_parse(const char *json, plugs_t *out)
{
    memset(out, 0, sizeof(*out));
    walk_t w = {.out = out};
    if (!object(json, root_member, &w) || !w.seen_devices) {
        out->n = 0;
        return false;
    }
    // A device with one outlet is known by the device's name. One with
    // several keeps the outlets' names, or the device's and a number.
    for (int i = 0; i < out->n; i++) {
        plug_t *p = &out->plugs[i];
        int outlets = 0;
        for (int k = 0; k < out->n; k++) {
            outlets += out->plugs[k].dev == p->dev;
        }
        const char *dev = w.dev_names[i];
        if (outlets == 1 && dev[0]) {
            strcpy(p->name, dev);
        } else if (!p->name[0]) {
            // "Strip 2": room for the number in the 24 characters.
            const size_t n = strlen(dev) > 20 ? 20 : strlen(dev);
            memcpy(p->name, dev, n);
            p->name[n] = ' ';
            p->name[n + 1] = (char)('1' + p->sw % 9);
            p->name[n + 2] = 0;
        }
    }
    // Two outlets with the same name (every strip has its "usb"): each takes
    // its device's name in front.
    bool shared[PLUGS_MAX] = {0};
    for (int i = 0; i < out->n; i++) {
        for (int k = 0; k < out->n; k++) {
            shared[i] |= k != i && !strcasecmp(out->plugs[i].name, out->plugs[k].name);
        }
    }
    for (int i = 0; i < out->n; i++) {
        plug_t *p = &out->plugs[i];
        const char *dev = w.dev_names[i];
        const size_t len = strlen(p->name);
        if (!shared[i] || !dev[0] || len + 2 >= sizeof(p->name)) {
            continue;
        }
        size_t room = sizeof(p->name) - 2 - len; // the device's name, cut to fit
        room = strlen(dev) < room ? strlen(dev) : room;
        memmove(p->name + room + 1, p->name, len + 1);
        memcpy(p->name, dev, room);
        p->name[room] = ' ';
    }
    return true;
}
