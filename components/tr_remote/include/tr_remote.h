// tr_remote: the message a remote control (the StickS3, sticks3/02-remote)
// sends to a robot over ESP-NOW.
//
// The remote sends the stick's tilt, not servo positions: each robot maps the
// angles to its own joints and limits. Messages go out on the channel of the
// home Wi-Fi, so the robot gets them without leaving its network (it must be
// on the same channel).
//
// Paired (the four TR_REMOTE_* settings, see Kconfig): the stick sends only to
// the robot's MAC address, encrypted with ESP-NOW's keys, and the robot takes
// messages only from the stick. Not paired: the stick sends to the broadcast
// address, not encrypted, and the robot takes any remote.
//
// Rates: 50 per second while the user holds the "move" button (TR_REMOTE_LIVE
// set), 5 per second while it is up (flag clear: hold still). The robot must
// also stop following when no message comes for TR_REMOTE_TIMEOUT_MS.
//
// Angles, with the stick held like a remote, screen up, the nose pointing at
// the robot:
//   roll:  right side down is positive (turn right)
//   pitch: nose up is positive (look up)
// Both in hundredths of a degree, from -6000 to 6000.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define TR_REMOTE_MAGIC      0x5254 // "TR", low byte first
#define TR_REMOTE_VERSION    1
#define TR_REMOTE_LIVE       0x01
#define TR_REMOTE_TIMEOUT_MS 300
#define TR_REMOTE_MAX_CDEG   6000

typedef struct __attribute__((packed)) {
    uint16_t magic;  // TR_REMOTE_MAGIC
    uint8_t version; // TR_REMOTE_VERSION
    uint8_t flags;   // TR_REMOTE_LIVE
    uint16_t seq;    // +1 per message, to spot lost ones
    int16_t roll_cdeg;
    int16_t pitch_cdeg;
} tr_remote_msg_t;

// True if the build has the keys and both MAC addresses.
bool tr_remote_paired(void);
// After esp_now_init(): set the keys and add the other side as a peer, on the
// channel the Wi-Fi is on. robot = true on the robot (the peer is the stick),
// false on the stick (the peer is the robot). Not paired, the stick's peer is
// the broadcast address and the robot adds none. peer gets the address to
// send to (or all zeros). ESP_ERR_INVALID_ARG if a setting is malformed.
esp_err_t tr_remote_setup(bool robot, uint8_t peer[6]);
// On the robot: true if a message from this address may move it (any address
// when not paired).
bool tr_remote_from_peer(const uint8_t src[6]);
