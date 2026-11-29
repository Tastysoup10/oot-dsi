// SPDX-License-Identifier: CC0-1.0
// Z-targeting (OOT's "attention" system) for the DSi prototype.
//
// An independent reimplementation of the behaviour documented by the
// ZeldaRET decompilation: choosing the actor to target (Attention_FindActor),
// the Z button's lock-on, switching and Parallel rules
// (Player_UpdateZTargeting), the leash that releases a lock-on
// (Attention_ShouldReleaseLockOn), and the lock-on reticle and the arrow over
// the next target (Attention_Update / Attention_Draw). No game code or assets
// are included; the reticle and arrow shapes are drawn here.
//
// Targets are the enemies (enemy.c), the townspeople (npc.c) and the signs
// (text.c) of the current scene. L stands in for Z.
#ifndef OOT_DSI_ATTENTION_H
#define OOT_DSI_ATTENTION_H

#include <nds.h>
#include "player.h"

enum { ATTN_NONE, ATTN_NPC, ATTN_SIGN, ATTN_ENEMY };

typedef struct {
    int kind;           // ATTN_*
    int index;          // within its kind
    float x, y, z;      // world position (feet)
    float focus_y;      // actor.focus height (where the reticle and camera look)
    int range;          // ATTENTION_RANGE_* type
} AttnActor;

typedef struct {
    // Player_UpdateZTargeting
    int z_timer;            // zTargetActiveTimer (20 Hz frames)
    int forced_release;     // PLAYER_STATE1_LOCK_ON_FORCED_TO_RELEASE
    int parallel;           // PLAYER_STATE1_PARALLEL: Z with nothing to target
    AttnActor focus;        // Player::focusActor (kind ATTN_NONE: none)
    AttnActor hover;        // arrowHoverActor: the next actor that Z would target

    // The reticle (Attention::reticle*)
    AttnActor reticle;
    int reticle_color_kind; // the last locked actor's kind (its colour while fading)
    float reticle_radius;
    int reticle_spin;
    int reticle_alpha;
    float reticle_pos[3];
    u32 frames;             // gameplayFrames (spins the arrow)
} Attention;

void attention_reset(Attention *a);

// One 20 Hz game frame. z_held: the L button is held; z_pressed: it was
// pressed since the last game frame. eye/at/fovy: the current view, for the
// on-screen test. enabled: 0 while Z-targeting is not allowed (talking,
// fading between scenes); this clears it.
void attention_update(Attention *a, const Player *p, int scene, int z_held, int z_pressed,
                      s16 stick_world_yaw, int stick_active,
                      const float eye[3], const float at[3], float fovy, int enabled);

// The Z-target mode to give the player: 0 none, 1 Parallel, 2 locked on
// (and the focus point to face).
int attention_player_mode(const Attention *a, float focus[3]);

// The point the lock-on camera looks at (the focus actor's focus), or 0.
int attention_camera_target(const Attention *a, float target[3]);

// Draw the arrow over the hover actor (world space) and the lock-on reticle
// (screen space, in front of the scene). Call after the scene with the
// camera's modelview loaded.
void attention_draw(const Attention *a, const float eye[3], const float at[3], float fovy, float near);

#endif
