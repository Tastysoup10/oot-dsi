// SPDX-License-Identifier: CC0-1.0
// OOT-style follow camera for the DSi player prototype.
//
// An independent reimplementation of the behaviour of OOT's normal field
// camera (Camera_Normal1 with the NORMAL0 setting, as documented by the
// ZeldaRET decompilation), without camera collision. It runs on OOT's 20 Hz
// game-frame clock; oot_camera_view() interpolates between updates.
#ifndef OOT_DSI_OOT_CAMERA_H
#define OOT_DSI_OOT_CAMERA_H

#include <nds.h>

typedef struct {
    float at[3], eye[3];            // current state (world units)
    float prev_at[3], prev_eye[3];  // state before the last update
    float to_at[3];                 // playerToAtOffset
    float dist;
    float yaw_rate_inv, pitch_rate_inv, r_rate_inv;
    float xz_offset_rate, y_offset_rate, at_lerp_scale;
    float swing_update_rate;
    float prev_xz_speed;
    float last_player_x, last_player_z;
    int start_swing_timer;
    s16 swing_yaw_target;
    int centering;                  // frames of L-button recentring left

    // Lock-on (Camera_KeepOn1)
    int lock_active;                // the last update was a lock-on update
    int lock_anim;                  // frames of the swing behind Link left
    int lock_target;                // id of the target (a new one restarts the at blend)
    float lock_r0;                  // at->eye when the lock-on began
    s16 lock_yaw0, lock_pitch0;
    float lock_ypos;                // the player height the look-at follows
} OotCamera;

// Place the camera behind a player at (x, y, z) facing yaw (binary angle).
void oot_camera_init(OotCamera *c, float x, float y, float z, s16 yaw);

// Advance one 20 Hz game frame. y is the player's feet; shape_yaw their
// facing. recenter: the L button was pressed (swing behind Link, as
// Z-targeting with nothing to target does).
void oot_camera_update(OotCamera *c, float x, float y, float z, s16 shape_yaw, int recenter);

// Advance one 20 Hz game frame locked onto a friendly actor
// (CAM_MODE_Z_TARGET_FRIENDLY: Camera_KeepOn1 with the NORMAL0 setting).
// target: the actor's focus point; target_id identifies it; grounded: the
// player is on the floor. The camera looks between Link and the target and
// swings round to keep both in view.
void oot_camera_update_lockon(OotCamera *c, float x, float y, float z, int grounded,
                              const float target[3], int target_id);

// Eye and look-at point interpolated between the last two updates (t 0..1).
void oot_camera_view(const OotCamera *c, float t, float eye[3], float at[3]);

// Camera facing (eye to look-at) as a binary angle, for camera-relative input.
s16 oot_camera_input_yaw(const OotCamera *c);

#endif
