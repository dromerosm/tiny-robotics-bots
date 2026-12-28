// demo: see demo.h.
#include "demo.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// The day after "YYYY-MM-DD", well enough for a demo: months of 30 days.
static void next_day(char *date)
{
    int y, m, d;
    if (sscanf(date, "%d-%d-%d", &y, &m, &d) != 3) {
        return;
    }
    if (++d > 30) {
        d = 1;
        if (++m > 12) {
            m = 1;
            y++;
        }
    }
    char out[40];
    snprintf(out, sizeof(out), "%04d-%02d-%02d", y, m, d);
    memcpy(date, out, 10);
    date[10] = 0;
}

void demo_weather_text(char *text, size_t size, const char *date, int hour)
{
    static const char *const sky[] = {"clear", "few",   "partly", "cloudy", "overcast", "drizzle",
                                      "rain",  "storm", "snow",   "fog",    "haze",     "partly"};
    static const char *const dirs[] = {"NW", "W", "SW", "N", "-", "NE"};
    char day[11];
    snprintf(day, sizeof(day), "%.10s", date);
    int at = snprintf(text, size,
                      "kitchen 1 weather\nat %sT%02d:05\nplace Sampletown\n"
                      "now %02d:00 124 67 33 NW 57 1021 0 SAMPLETOWN AIRPORT\nsun 08:29 17:40\n",
                      day, hour, hour);
    for (int i = 0; i < 30 && at < (int)size; i++) {
        const int h = (hour + i) % 24;
        if (i && h == 0) {
            next_day(day);
        }
        const int k = i % 12;
        const int temp = 9 + (int)lroundf(5.0f * sinf((float)(h - 9) * 0.26f));
        const int wet = k >= 5 && k <= 8;
        at += snprintf(text + at, size - at, "h %s %02d %s%s %d %d %d %d %d %s %d %d\n", day, h,
                       sky[k], k < 3 && (h < 8 || h > 17) ? "-n" : "", temp, temp - 2,
                       wet ? 4 + 3 * k : 0, wet ? 20 * (k - 4) : 5, 8 + 2 * k, dirs[i % 6],
                       18 + 3 * k, 55 + 2 * k);
    }
    snprintf(day, sizeof(day), "%.10s", date);
    for (int i = 0; i < 7 && at < (int)size; i++) {
        at += snprintf(text + at, size - at, "d %s %s %d %d %d %d %s %d %d %d %d\n", day,
                       sky[(i * 2 + 1) % 9], 3 + i % 4, 11 + (i * 3) % 7, (i * 35) % 105,
                       15 + 5 * i, dirs[i % 6], 30 + 6 * i, 1 + i % 3, 45 + i, 80 + i);
        next_day(day);
    }
    if (at < (int)size) {
        snprintf(day, sizeof(day), "%.10s", date);
        next_day(day);
        snprintf(text + at, size - at,
                 "w yellow wind %sT06:00 %sT18:00 Moderate wind warning: Maximum gust 80 km/h\n"
                 "w orange snow %sT12:00 %sT23:59 Important snow warning: 10 cm in 24 hours "
                 "above 800 m\nend\n",
                 day, day, day, day);
    }
}

void demo_transit_text(char *text, size_t size, int hour, int minute)
{
    const int m = minute % 7;
    snprintf(text, size,
             "kitchen 1 transit\nat %02d:%02d\n"
             "s tram 1001 MAIN SQUARE\na L1 %d NORTH END\na L1 %d NORTH END\n"
             "s tram 1002 MAIN SQUARE\na L1 %d SOUTH PARK\na L1 %d SOUTH PARK\n"
             "s bus 2002 HIGH STREET 36\na 25 %d OLD TOWN\na 51 %d RIVERSIDE GARDENS AND ZOO\n"
             "s bus 2003 HIGH STREET 27\na 25 - HILL\n"
             "s bus 2004 MARKET ROAD 24\ne no data\nend\n",
             hour, minute, m, m + 8, 1 + (m + 3) % 7, 9 + (m + 3) % 7, 2 + m, 11 + m);
}

void demo_plugs_json(char *json, size_t size, unsigned on, unsigned reads)
{
    static const char *const names[] = {"Coffee", "Kettle", "Light", "Radio"};
    int at = snprintf(json, size, "{\"reads\":%u,\"devices\":[", reads);
    for (int i = 0; i < 4 && at < (int)size; i++) {
        at += snprintf(json + at, size - at,
                       "%s{\"name\":\"%s\",\"outlets\":[{\"name\":\"\",\"on\":%s,\"ap\":%s}]}",
                       i ? "," : "", names[i], on >> i & 1 ? "true" : "false",
                       i == 3 ? "true" : "false");
    }
    if (at < (int)size) {
        snprintf(json + at, size - at, "]}");
    }
}

static uint16_t rgb(float r, float g, float b)
{
    const int R = r < 0     ? 0
                  : r > 255 ? 255
                            : (int)r,
              G = g < 0     ? 0
                  : g > 255 ? 255
                            : (int)g,
              B = b < 0     ? 0
                  : b > 255 ? 255
                            : (int)b;
    const uint16_t v = (uint16_t)((R & 0xF8) << 8 | (G & 0xFC) << 3 | B >> 3);
    return (uint16_t)(v >> 8 | v << 8);
}

// A sky, a sun or a moon, and two rows of hills, in three sets of colors.
void demo_photo(int index, uint16_t *canvas)
{
    static const float sky[DEMO_PHOTOS][6] = {
        {255, 150, 80, 60, 40, 110},  // sunset: orange down to violet
        {120, 190, 255, 20, 90, 200}, // midday
        {30, 40, 90, 5, 8, 25},       // night
    };
    static const float hill[DEMO_PHOTOS][3] = {{70, 30, 60}, {40, 130, 70}, {12, 20, 40}};
    const int k = ((index % DEMO_PHOTOS) + DEMO_PHOTOS) % DEMO_PHOTOS;
    const float sx = k == 1 ? 240 : 96, sy = k == 0 ? 120 : 62, sr = k == 2 ? 22 : 30;
    for (int y = 0; y < 240; y++) {
        for (int x = 0; x < 320; x++) {
            const float t = (float)y / 239.0f;
            // The sky: from its top color to its low one, with a little
            // noise so the bands of a 16-bit screen do not show.
            const float n = (float)((x * 7 + y * 13) % 5) - 2.0f;
            float r = sky[k][3] + (sky[k][0] - sky[k][3]) * t + n,
                  g = sky[k][4] + (sky[k][1] - sky[k][4]) * t + n,
                  b = sky[k][5] + (sky[k][2] - sky[k][5]) * t + n;
            const float d =
                sqrtf(((float)x - sx) * ((float)x - sx) + ((float)y - sy) * ((float)y - sy));
            if (d < sr) {
                r = 255;
                g = k == 2 ? 250 : 235;
                b = k == 2 ? 225 : 170;
            } else if (d < sr * 3) { // its glow
                const float glow = (1.0f - (d - sr) / (sr * 2)) * 60.0f;
                r += glow;
                g += glow * 0.8f;
                b += glow * 0.4f;
            }
            const float far =
                150.0f + 18.0f * sinf((float)x * 0.021f) + 9.0f * sinf((float)x * 0.057f + 1.0f);
            const float near =
                190.0f + 22.0f * sinf((float)x * 0.013f + 2.0f) + 6.0f * sinf((float)x * 0.083f);
            if ((float)y > near) {
                r = hill[k][0] * 0.6f;
                g = hill[k][1] * 0.6f;
                b = hill[k][2] * 0.6f;
            } else if ((float)y > far) {
                r = hill[k][0];
                g = hill[k][1];
                b = hill[k][2];
            }
            canvas[y * 320 + x] = rgb(r, g, b);
        }
    }
}
