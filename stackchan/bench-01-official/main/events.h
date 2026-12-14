// events: a record of what face tracking did, to check it later. From
// 17-motion, plus the face the head follows (aim). The finds with a face, the movements the head
// turns to, when a face is found or lost, and every head move, with the
// time. Kept in PSRAM (16384 events, about 10 minutes of following), and
// served as CSV at GET /track.csv. A restart clears it.
#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t events_start(void);
// A find: how many faces, the biggest one's center and width, its score, the
// error (-1 to 1) from the center of the frame, and how old the frame was when
// the find ended (ms since the camera took it).
void events_find(int faces, int cx, int cy, int box_w, float score, float err_x, float err_y,
                 int age_ms);
// The face the head follows at a find (aim.h): its place among the find's
// faces (0 is the biggest), its center and width, where the head aims (-1 to
// 1 from where the head was at the frame; in the CSV, the err_x and err_y
// columns), and the face's angle in the room as this find gives it, before
// the filter (the yaw_deg and pitch_deg columns).
void events_aim(int index, int cx, int cy, int box_w, float aim_x, float aim_y, float yaw,
                float pitch);
// A movement the head turns to: how many cells of the camera's 40 x 30
// changed, the center of the change in frame pixels, and the error (-1 to 1)
// from the center of the frame. In the CSV, cells is in the box_w column.
void events_motion(int cells, int cx, int cy, float err_x, float err_y);
// A head move: axis 'Y' (yaw) or 'P' (pitch), from where the servo was to the goal.
void events_move(char axis, float from, float goal, int ms);
// Where the head really is, read from both servos at a find with a face.
void events_pose(float yaw, float pitch);
// Something else: 'S' a face is seen (following starts), 'L' the face is
// lost, 'B' the battery is too low for head
// moves, 'H' the head goes home (at boot), 'Q' following stops for a talk, a
// recording or sleep, 'T' the torque goes off (the head still follows), 'P'
// the servo power goes off (no face), 'K' a kick of the head (track_kick),
// 'N' something came right in front of the camera, 'I' an idle look
// (bench-01: the factory firmware's random look).
void events_note(char kind);
// bench-01: the settings changed (track_bench). In the CSV: follow in the
// faces column (0 ours, 1 official), search in cx (0 watch, 1 home, 2 idle).
void events_bench(int follow, int search);
// bench-01: a mark from the person who runs the test (POST /face?mark=1).
// In the CSV, its number is in the faces column.
void events_mark(int number);
// GET /track.csv
esp_err_t events_csv(httpd_req_t *req);

#ifdef __cplusplus
}
#endif
