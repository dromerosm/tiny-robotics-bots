// Host tests for cores3-lite/evo-07-kitchen's kdata.c: the Worker's text
// answers and the bridge's JSON.
#include <stdio.h>
#include <string.h>
#include "../../cores3-lite/evo-07-kitchen/main/kdata.h"

static int failures;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                    \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static void test_weather(void)
{
    static weather_t w;
    const char *text = "kitchen 1 weather\n"
                       "at 2026-12-28T14:05\n"
                       "place Sampletown\n"
                       "now 13:00 155 67 33 NW 57 1027 0 SAMPLETOWN AIRPORT\n"
                       "sun 08:29 17:40\n"
                       "h 2026-12-28 14 few 15 15 0 0 19 NW 29 63\n"
                       "h 2026-12-28 15 partly-n -2 -5 12 40 - - - 70\n"
                       "h 2026-12-28 99 rain 1 1 0 0 1 N 1 1\n"
                       "d 2026-12-28 few 10 16 0 30 NW 50 1 65 80\n"
                       "d 2026-12-29 - 8 14 100 20 SW 40 - 50 90\n"
                       "w yellow wind 2026-12-29T06:00 2026-12-29T18:00 Maximum gusts of 80 km/h\n"
                       "w green rain 2026-12-29T06:00 2026-12-29T18:00 Not shown\n"
                       "w red snow 2026-12-30T00:00 2026-12-30T12:00 Snow 20 cm\n"
                       "something new from a later Worker\n"
                       "end\n";
    CHECK(weather_parse(text, &w));
    CHECK(!w.warns_unknown);
    CHECK(weather_parse("kitchen 1 weather\nwarnings unknown\nend\n", &w) && w.warns_unknown);
    CHECK(weather_parse("kitchen 1 weather\nwarnings\nend\n", &w) && !w.warns_unknown);
    CHECK(weather_parse(text, &w));
    CHECK(!strcmp(w.at, "2026-12-28T14:05") && !w.stale && !strcmp(w.place, "Sampletown"));
    CHECK(w.has_now && !strcmp(w.now_time, "13:00") && w.temp10 == 155 && w.humidity == 67);
    CHECK(w.wind == 33 && !strcmp(w.dir, "NW") && w.gust == 57 && w.pressure == 1027);
    CHECK(w.rain10 == 0 && !strcmp(w.station, "SAMPLETOWN AIRPORT"));
    CHECK(!strcmp(w.sunrise, "08:29") && !strcmp(w.sunset, "17:40"));
    CHECK(w.n_hours == 2); // hour 99 is dropped
    CHECK(w.hours[0].hour == 14 && w.hours[0].icon.sky == WX_FEW && !w.hours[0].icon.night);
    CHECK(w.hours[0].temp == 15 && w.hours[0].gust == 29 && w.hours[0].humidity == 63);
    CHECK(w.hours[1].icon.sky == WX_PARTLY && w.hours[1].icon.night);
    CHECK(w.hours[1].temp == -2 && w.hours[1].feels == -5 && w.hours[1].rain10 == 12);
    CHECK(w.hours[1].wind == KD_NONE && !strcmp(w.hours[1].dir, "-") && w.hours[1].gust == KD_NONE);
    CHECK(w.n_days == 2 && w.days[0].tmin == 10 && w.days[0].tmax == 16 && w.days[0].uv == 1);
    CHECK(w.days[1].icon.sky == WX_UNKNOWN && w.days[1].uv == KD_NONE && w.days[1].hmax == 90);
    CHECK(w.n_warns == 2 && w.warns[0].level == 1 && !strcmp(w.warns[0].kind, "wind"));
    CHECK(!strcmp(w.warns[0].onset, "2026-12-29T06:00"));
    CHECK(!strcmp(w.warns[0].text, "Maximum gusts of 80 km/h"));
    CHECK(w.warns[1].level == 3 && !strcmp(w.warns[1].text, "Snow 20 cm"));

    // With no observation and old data.
    CHECK(weather_parse("kitchen 1 weather\nat 2026-12-28T14:05\nstale 1\nend\n", &w));
    CHECK(w.stale && !w.has_now && w.n_hours == 0 && w.n_warns == 0);
    // Not ours, another version, another kind, cut before its end.
    CHECK(!weather_parse("", &w));
    CHECK(!weather_parse("<html>502 Bad Gateway</html>", &w));
    CHECK(!weather_parse("kitchen 2 weather\nend\n", &w));
    CHECK(!weather_parse("kitchen 1 transit\nend\n", &w));
    CHECK(!weather_parse("kitchen 1 weather\nat 2026-12-28T14:05\nh 2026-12-28 14 few 15", &w));
    // More lines than fit: the rest is dropped, with no overflow.
    static char many[8000];
    int at = snprintf(many, sizeof(many), "kitchen 1 weather\n");
    for (int i = 0; i < 80 && at < (int)sizeof(many); i++) {
        at += snprintf(many + at, sizeof(many) - at, "h 2026-12-28 %d rain 1 1 1 1 1 N 1 1\n",
                       i % 24);
        if (at < (int)sizeof(many)) {
            at += snprintf(many + at, sizeof(many) - at, "w red wind a b a very long text %d\n", i);
        }
    }
    CHECK(at < (int)sizeof(many)); // the test text itself fits
    snprintf(many + at, sizeof(many) - (size_t)at, "end\n");
    CHECK(weather_parse(many, &w) && w.n_hours == WX_HOURS && w.n_warns == WX_WARNS);
    // Numbers no thermometer gives: read as "not known", so the Days tab
    // never scales its bars with them.
    CHECK(weather_parse("kitchen 1 weather\n"
                        "d 2026-12-28 few -2147483648 2147483647 0 30 NW 50 1 65 80\n"
                        "d 2026-12-29 few -1000001 1000001 0 30 NW 50 1 65 80\n"
                        "d 2026-12-30 few -1000000 1000000 0 30 NW 50 1 65 80\n"
                        "end\n",
                        &w));
    CHECK(w.n_days == 3 && w.days[0].tmin == KD_NONE && w.days[0].tmax == KD_NONE);
    CHECK(w.days[1].tmin == KD_NONE && w.days[1].tmax == KD_NONE);
    CHECK(w.days[2].tmin == -1000000 && w.days[2].tmax == 1000000);
    CHECK(!strcmp(wx_sky_name(WX_RAIN), "Rain") && !wx_sky_name(WX_UNKNOWN)[0]);
}

static void test_transit(void)
{
    static transit_t t;
    const char *text = "kitchen 1 transit\n"
                       "at 14:05\n"
                       "a L9 1 NO STOP YET\n"
                       "s tram 1001 MAIN SQUARE\n"
                       "a L1 3 NORTH END\n"
                       "a L1 9 NORTH END\n"
                       "s bus 2002 HIGH STREET 36\n"
                       "a 25 4 OLD TOWN\n"
                       "a 51 - RIVERSIDE\n"
                       "a 51 20 RIVERSIDE\n"
                       "a 51 30 RIVERSIDE\n"
                       "a 51 40 TOO MANY\n"
                       "s bus 2003 CLOSED STREET\n"
                       "e no data\n"
                       "end\n";
    CHECK(transit_parse(text, &t));
    CHECK(!strcmp(t.at, "14:05") && t.n == 3);
    CHECK(t.stops[0].tram && !strcmp(t.stops[0].id, "1001"));
    CHECK(!strcmp(t.stops[0].title, "MAIN SQUARE") && t.stops[0].n == 2);
    CHECK(!strcmp(t.stops[0].arrivals[1].line, "L1") && t.stops[0].arrivals[1].minutes == 9);
    CHECK(!strcmp(t.stops[0].arrivals[1].dest, "NORTH END"));
    CHECK(!t.stops[1].tram && !strcmp(t.stops[1].title, "HIGH STREET 36"));
    CHECK(t.stops[1].n == TRANSIT_ARRIVALS && t.stops[1].arrivals[1].minutes == KD_NONE);
    CHECK(t.stops[2].n == 0 && !strcmp(t.stops[2].error, "no data"));
    CHECK(!transit_parse("kitchen 1 transit\nat 14:05\n", &t));
    CHECK(!transit_parse("kitchen 1 weather\nend\n", &t));
}

static void test_photos(void)
{
    static photos_t p;
    const char *text = "kitchen 1 photos\n"
                       "p beach-01.565 153600\n"
                       "p too-small.565 1000\n"
                       "p ../secret.565 153600\n"
                       "p Capital.565 153600\n"
                       "p no-extension 153600\n"
                       "p a.565 153600\n"
                       "end\n";
    CHECK(photos_parse(text, &p));
    CHECK(p.n == 2 && !strcmp(p.names[0], "beach-01.565") && !strcmp(p.names[1], "a.565"));
    CHECK(photos_parse("kitchen 1 photos\nend\n", &p) && p.n == 0);
    CHECK(!photos_parse("kitchen 1 photos\np a.565 153600\n", &p));
}

static void test_plugs(void)
{
    static plugs_t p;
    const char *json =
        "{\"reads\":42,\"devices\":["
        "{\"name\":\"Lamp\",\"ip\":\"10.0.0.2\",\"error\":\"\",\"watts\":12.5,\"volts\":230.1,"
        "\"milliamps\":54,\"outlets\":[{\"name\":\"Socket\",\"on\":true,\"ap\":false}]},"
        "{\"name\":\"Strip \\\"A\\\"\",\"ip\":\"10.0.0.3\",\"error\":\"timeout\",\"watts\":0.0,"
        "\"volts\":0.0,\"milliamps\":null,\"outlets\":["
        "{\"name\":\"Caf\xC3\xA9\",\"on\":false,\"ap\":false},"
        "{\"name\":\"\",\"on\":null,\"ap\":true},"
        "{\"name\":\"Ni\\u00f1os\",\"on\":true,\"ap\":false}]},"
        "{\"name\":\"Empty\",\"outlets\":[]}"
        "]}\n";
    CHECK(plugs_parse(json, &p));
    CHECK(p.reads == 42 && p.n == 4);
    CHECK(p.plugs[0].dev == 0 && p.plugs[0].sw == 0 && p.plugs[0].on == 1);
    CHECK(!strcmp(p.plugs[0].name, "Lamp")); // one outlet: the device's name
    CHECK(p.plugs[1].dev == 1 && p.plugs[1].sw == 0 && p.plugs[1].on == 0);
    CHECK(!strcmp(p.plugs[1].name, "Cafe"));
    CHECK(p.plugs[2].sw == 1 && p.plugs[2].on == -1 && p.plugs[2].locked);
    CHECK(!strcmp(p.plugs[2].name, "Strip \"A\" 2"));
    CHECK(p.plugs[3].sw == 2 && !strcmp(p.plugs[3].name, "Ninos") && !p.plugs[3].locked);

    // The same outlet name on two devices: each takes its device's name.
    CHECK(
        plugs_parse("{\"devices\":[{\"name\":\"Desk\",\"outlets\":[{\"name\":\"main\",\"on\":true},"
                    "{\"name\":\"USB\",\"on\":false}]},{\"name\":\"A very long strip name\","
                    "\"outlets\":[{\"name\":\"usb\",\"on\":true},{\"name\":\"TV\",\"on\":true}]}]}",
                    &p));
    CHECK(p.n == 4 && !strcmp(p.plugs[0].name, "main") && !strcmp(p.plugs[1].name, "Desk USB"));
    CHECK(!strcmp(p.plugs[2].name, "A very long strip n usb") && !strcmp(p.plugs[3].name, "TV"));
    CHECK(!plugs_parse("", &p) && p.n == 0);
    CHECK(!plugs_parse("{\"error\":\"403\"}", &p));
    CHECK(!plugs_parse("{\"devices\":[{\"name\":\"cut", &p) && p.n == 0);
    CHECK(!plugs_parse("[1,2,3]", &p));
    CHECK(plugs_parse("{\"devices\":[]}", &p) && p.n == 0);
    // More outlets than fit.
    static char many[2000];
    int at = snprintf(many, sizeof(many), "{\"devices\":[{\"name\":\"Big\",\"outlets\":[");
    for (int i = 0; i < 20 && at < (int)sizeof(many); i++) {
        at += snprintf(many + at, sizeof(many) - at, "%s{\"name\":\"o%d\",\"on\":true}",
                       i ? "," : "", i);
    }
    snprintf(many + at, sizeof(many) - at, "]}]}");
    CHECK(plugs_parse(many, &p) && p.n == PLUGS_MAX && !strcmp(p.plugs[7].name, "o7"));
    // Nested far too deep: refused, no crash.
    static char deep[200];
    memset(deep, '[', 100);
    deep[100] = 0;
    char wrap[260];
    snprintf(wrap, sizeof(wrap), "{\"x\":%s,\"devices\":[]}", deep);
    CHECK(!plugs_parse(wrap, &p));
}

int main(void)
{
    test_weather();
    test_transit();
    test_photos();
    test_plugs();
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}
