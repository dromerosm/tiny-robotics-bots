// net: what the board asks other machines for, by a task of its own, so the
// screen never waits for the network.
//
//   weather   the kitchen Worker, GET /weather: kept fresh while the screen is on
//   transit   the kitchen Worker, GET /transit: only while its card is open
//   photos    the kitchen Worker, GET /photos and /photos/<name>
//   plugs     the home bridge on the home network, GET and POST /api/plugs
//
// The addresses and tokens come from the build (Kconfig.projbuild), never
// from git. A build with no Worker address (the emulator, CI) shows made-up
// data (demo.c), so every screen can still be seen and tested.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "kdata.h"

typedef enum { NET_WEATHER, NET_TRANSIT, NET_PHOTOS, NET_PLUGS, NET_KINDS } net_kind_t;

typedef struct {
    unsigned version; // grows with each new answer; 0: none yet
    bool set_up;      // this build knows where to ask
    bool loading;     // a request is on its way
    bool failed;      // the last try failed: what is kept is older
    int age_s;        // since the last good answer; -1: none
    char error[20];   // "no Wi-Fi", "HTTP 502", ...
} net_info_t;

void net_start(void);
bool net_demo(void); // made-up data: this build has no Worker address
void net_info(net_kind_t kind, net_info_t *out);

// The screen is on: the weather is asked again when it is 15 minutes old.
void net_awake(bool on);
// A card is open and shows this: asked now, and again while it is watched
// (tram and bus every 30 s, plugs every 4 s, the list of photos every 10
// minutes).
void net_watch(net_kind_t kind, bool on);

// Copies of the last answers. Empty (all zeros) before the first one.
void net_weather(weather_t *out);
void net_transit(transit_t *out);
void net_plugs(plugs_t *out);

// The weather in short, for the rest screen: false before the first answer.
bool net_weather_now(int *temp, wx_icon_t *icon, int *warn_level);

// Photos: how many there are, and one of them at a time. net_photo_want()
// asks for photo `index` (0 to count - 1); net_photo_get() copies it to a
// canvas of 320 x 240 pixels once it is here. The photos around it come to
// memory too, so the next and the one before are there at once.
int net_photo_count(void);
void net_photo_want(int index);
bool net_photo_get(int index, uint16_t *canvas);

// Switch an outlet. The answer shows in net_plugs() a few seconds later.
void net_plug_set(int dev, int sw, bool on);
