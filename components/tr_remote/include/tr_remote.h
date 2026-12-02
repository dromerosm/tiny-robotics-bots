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
// Replays: ESP-NOW's encryption does not stop someone from recording a frame
// and sending it again. So each message carries (epoch, seq), which only
// grows: the stick stamps it with tr_remote_stamp(), and the robot takes it
// only if tr_remote_fresh() says it is newer than the last one. Both sides
// keep the epoch in NVS, so a reboot does not let old frames back in. One
// small gap: right after the robot reboots, a recorded frame from the
// stick's current boot can pass once, until the stick's next real message.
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
#define TR_REMOTE_VERSION    2      // 2: epoch added, against replays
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
    uint32_t epoch;  // grows at each boot of the stick and when seq wraps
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

// On the stick, before each send: fill magic, version, epoch and seq. Call it
// from one task only.
void tr_remote_stamp(tr_remote_msg_t *m);
// On the robot, after tr_remote_from_peer() and the magic and version checks:
// true if the message is newer than the last one taken (always true when not
// paired). It remembers the message, so call it once per message, and not
// inside a critical section (it may queue a flash write).
bool tr_remote_fresh(const tr_remote_msg_t *m);
