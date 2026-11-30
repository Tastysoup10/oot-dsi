// SPDX-License-Identifier: CC0-1.0
// Child Link's player controls. See player.h.
//
// Values are taken from the decompilation's documentation of z_player.c,
// z_player_lib.c and child Link's sAgeProperties, converted from OOT's 20 Hz
// game frame to this prototype's 60 Hz steps (per-frame steps x 1/3).
#include <math.h>
#include "player.h"
#include "sfx.h"
#include "fx.h"
#include "scene.h"

#define PI 3.14159265358979323846f
#define DT (1.0f / 3.0f)
#define ANGLE_STEP_SCALE 1.5f   // Math_ScaledStepToS: R_UPDATE_RATE * 0.5

// ---- Ground movement (child Link, Kokiri boots) -----------------------------
#define RUN_SPEED_LIMIT  5.5f   // R_RUN_SPEED_LIMIT 550
#define MOVE_ACCEL       2.0f   // REG(19)
#define MOVE_DECEL       1.5f   // func_8083DF68
#define STOP_DECEL       8.0f   // R_DECELERATE_RATE
#define TURN_STEP        2000   // REG(27)
#define SHARP_TURN       0x6000 // func_8083C484
#define WALK_RUN_SPEED   3.7f   // REG(48)
#define RUN_BLEND_RATE   0.8f   // REG(37)
#define PHASE_BASE       0.5f   // REG(35)
#define PHASE_PER_SPEED  0.4f   // REG(36) / REG(38)
#define ROLL_ANIM_SPEED  1.25f  // Player_SetupRoll
#define ROLL_END_FRAME   20.0f
#define ROLL_MIN_SPEED   3.0f
#define WALK_ANIM_FRAMES 29.0f
#define RUN_ANIM_FRAMES  20.0f
#define STICK_FULL 60.0f        // the D-pad acts as a full stick tilt
#define STICK_WALK 45.0f        // Y + D-pad: partial tilt
#define STICK_Z_WALK 30.0f      // Y + D-pad while Z-targeting: a smaller tilt, so the
                                // side walk is reachable (full tilt side-runs)
// LinkAnimation_Update advances Link's animations by playSpeed *
// R_UPDATE_RATE * 0.5 = 1.5 frames per 20 Hz game frame.
#define LINK_ANIM_RATE 1.5f

// ---- Air ---------------------------------------------------------------------
#define GRAVITY          -1.0f  // REG(68)
#define MAX_FALL_SPEED  -20.0f
#define AUTO_JUMP_DROP   20.0f  // func_8083AA10: sYDistToFloor > 20
#define AUTO_JUMP_SPEED   3.0f  //   ... and speedXZ > 3
#define JUMP_FULL_SPEED   5.4f  // IREG(66): above this the jump speed is IREG(67)
#define JUMP_VEL_FULL     7.5f  // IREG(67)
#define JUMP_VEL_BASE     1.25f // IREG(68)
#define JUMP_VEL_PER_SPEED 0.4f // IREG(69) / 1000
#define HARD_LANDING     80.0f  // fall distance that plays the full landing
#define ROLL_LANDING_MAX 800.0f // below this, landing with the stick forward rolls
#define FALL_STUN        400.0f // func_80843E64: falls this long cut the landing short...
#define FALL_STUN_LONG   800.0f // ...and this long stun for twice as long
#define STUN_LANDING_FRAME 8.0f // the landing's endFrame while stunned
#define STUN_SHAKE       40     // root y offset while stunned (model units)
#define VOID_OUT_FALL  1000.0f  // falling this far with no floor below voids out

// ---- Collision and ledges (child sAgeProperties) -------------------------------
#define WALL_RADIUS      15.0f
#define WALL_HEIGHT      22.0f
#define STEP_UP          18.0f  // ledges lower than 18 are simply walked up
#define LEDGE_CHECK      71.0f  // unk_0C: ledge raycast height
#define LEDGE_HOP_MAX    27.0f  // unk_1C: below this, a hop (PLAYER_LEDGE_CLIMB_1)
#define LEDGE_STEP_150   39.0f  // unk_18: 150step_up from here
#define LEDGE_JUMP_GRAB  47.0f  // unk_14: jump and grab from here
#define CLIMB_WALL_MIN   79.0f  // func_8083EC18: ladders/vines need a tall wall
#define LADDER_RUNG      15.0f
#define EDGE_HANG_DROP   (70.0f * (11.0f / 17.0f))  // unk_34: stepping off a drop deeper than this, Link holds on
#define CLIMB_DROP_SPEED -0.4f  // func_8083FB7C: letting go of a ladder or vines, he drifts back
#define CHILD_ROOT_SCALE 0.64f
#define CHILD_UNK_08     (11.0f / 17.0f)
#define LEDGE_PULL_RATE  1.5f   // Math_StepToF(&shape.yOffset, 0, 150) per frame
#define LEDGE_CLIMB_SPEED 1.3f
#define GRAB_JUMP_FRAME  8.0f   // 250jump_start: the jump leaves the ground here
#define GRAB_JUMP_VEL    0.072f // ...at yDistToLedge * this + 1 (child)
#define GRAB_MAX_YD      150.0f // Player_Action_8084411C: catch ledges lower than this
#define GRAB_MIN_HEIGHT  (70.0f * CHILD_UNK_08) // ...and higher than this above the floor
#define LINK_STAND_ROOT_Y 3377  // root height of the standing pose (model units)
#define HANG_DROP_SPEED  -0.8f  // func_80837B9C: letting go pushes Link off the wall
#define JUMP_ANIM_SPEED  (2.0f / 3.0f)  // PLAYER_ANIM_ADJUSTED_SPEED (func_80838940)

// ---- Z-targeting ---------------------------------------------------------------
#define LOCK_ON_TURN     4000   // Player_UpdateShapeYaw: face the focus actor
#define HOP_SPEED_SIDE   8.5f   // func_8083BCD0: side hops
#define HOP_SPEED_BACK   6.0f   //   ... and the backflip
#define HOP_VEL_SIDE     3.5f
#define HOP_VEL_BACK     5.8f
#define HOP_ANIM_SPEED   (2.0f / 3.0f)  // Player_AnimPlayOnceAdjusted
#define Z_SIDE_RUN_SPEED  4.9f  // above this target speed: side run instead of side walk
#define Z_SIDE_WALK_SPEED 4.0f  // side run drops back to a side walk below this...
#define Z_SIDE_WALK_MIN   3.6f  // ...once slower than this
#define Z_BACK_BRAKE_SPEED 6.0f // running backwards faster than this brakes on release
#define SIDE_WALK_FRAMES 29.0f
#define SIDE_WALK_RATE    2.0f  // MREG(95) for child Link
#define SIDE_RUN_BASE     1.0f  // REG(30)
#define SIDE_RUN_PER_SPEED 0.3f // REG(32)
#define BACK_RUN_FRAMES  16.0f

// ---- Sword --------------------------------------------------------------------
#define PUTAWAY_COOLDOWN 20     // putAwayCooldownTimer: A puts the sword away after this

// ---- Deku Shield (Player_Action_80843188) ---------------------------------------
#define SHIELD_AIM_PITCH  100   // focus.rot.x target per unit of stick y
#define SHIELD_AIM_YAW   -120   // upperLimbRot.y target per unit of stick x
#define SHIELD_PITCH_MAX 3500
#define SHIELD_PITCH_STEP_MIN 100
#define SHIELD_YAW_STEP_MIN    50
#define SHIELD_RECOIL_SPEED -18.0f  // func_808382DC: a bounce pushes Link back

// ---- Health and damage (func_80837C0C, func_808382DC) -----------------------------
#define START_HEALTH      48    // three hearts
#define HIT_INTANGIBLE    20    // invincibility after a hit
#define HIT_LARGE_DAMAGE   5    // this much or more is a large hit...
#define HIT_LARGE_SPEED  23.0f  // ...which throws Link back this fast
#define HIT_RUN_SPEED     4.0f  // running faster than this, a hit does not stop Link
#define HIT_SPEED         4.0f  // in the air: knocked down at this speed...
#define HIT_VEL_Y         5.0f  // ...and this upward velocity
#define HIT_SMALL_KB_SPEED 3.0f // PLAYER_HIT_RESPONSE_KNOCKBACK_SMALL
#define HIT_SMALL_KB_VEL   6.0f
#define INTERRUPT_FRAMES 16.0f  // Player_TryActionInterrupt(16): input ends these early
#define DEATH_END_FRAME  84.0f  // func_80836448: the death animation stops here
#define FALL_DAMAGE_SMALL  8    // D_80854600: falls of 400 or more
#define FALL_DAMAGE_LARGE 16    //   ... of 800 or more
#define FALL_INTANGIBLE   40
#define ANIM_ADJUSTED   (2.0f / 3.0f)   // PLAYER_ANIM_ADJUSTED_SPEED

// ---- Jump attack (func_8083BA90) ----------------------------------------------------
#define JUMP_SLASH_SPEED  5.0f  // A while Z-targeting
#define JUMP_SLASH_VEL    5.0f
#define AIR_SLASH_SPEED   3.0f  // B in the air (func_8083BBA0)
#define AIR_SLASH_VEL     4.5f
#define JUMP_SLASH_GRAVITY -1.2f

// ---- Swimming (child sAgeProperties) ----------------------------------------------
#define SWIM_DEPTH       32.0f  // unk_2C: deeper than this, Link swims
#define LEAVE_WATER_DEPTH 22.0f // unk_24: shallower than this, he stands up
#define FLOAT_DEPTH      29.6f  // unk_28: buoyancy keeps him about this deep
#define SURFACE_DEPTH    48.0f  // unk_30: a rising dive breaks the surface here
#define DIVE_MAX_DEPTH  120.0f  // D_80854784: without a scale
#define SWIM_CLIMB_DEPTH 50.0f  // Player_ActionHandler_12: climbing out needs to be shallower...
#define SWIM_CLIMB_MAX   50.0f  // unk_10: ...and the ledge lower than this
#define SWIM_CLIMB_RISE  (60.0f * CHILD_UNK_08)
#define SWIM_TURN        1600   // func_8084AEEC
#define DIVE_PITCH      16000   // unk_6C2 diving down
#define RISE_PITCH     -10000   //   ... and coming back up

// ---- Items -------------------------------------------------------------------------
#define STICK_MAX        10     // child capacities
#define NUT_MAX          20
#define NUT_RELEASE_FRAME 3.0f  // Player_Action_8084E604
#define STICK_REACH      28.0f  // the stick's tip, for breaking on walls

// ---- Melee weapon (Player_CalcMeleeWeaponTipPositions) --------------------------
#define KOKIRI_SWORD_LENGTH 3000.0f // sMeleeWeaponLengths (model units from the left hand)
#define DEKU_STICK_LENGTH   5000.0f
#define BODY_HEAD_MARGIN      10.0f // the body cylinder reaches 10 above the head

#define MORPH_VBLANKS 12

// ---- Helpers ------------------------------------------------------------------

static float step_to(float v, float target, float step)
{
    if (v < target) return (v + step > target) ? target : v + step;
    return (v - step < target) ? target : v - step;
}
static float asym_step_to(float v, float target, float incr, float decr)
{
    return step_to(v, target, target >= v ? incr : decr);
}
static s16 step_angle(s16 v, s16 target, int step)
{
    const s16 diff = (s16)(target - v);
    if (diff > step) return v + step;
    if (diff < -step) return v - step;
    return target;
}
static float angle_to_rad(s16 a) { return a * (2.0f * PI / 65536.0f); }
static s16 atan2_angle(float x, float z) { return (s16)(atan2f(x, z) * (65536.0f / (2.0f * PI))); }
static int abs_s16(s16 v) { return v < 0 ? -v : v; }

// Player_CalcSpeedAndYawFromControlStick, SPEED_MODE_CURVED.
static float speed_from_stick(float magnitude)
{
    float m = magnitude - 20.0f;
    if (m < 0.0f) return 0.0f;
    const float t = 1.0f - cosf(angle_to_rad((s16)(m * 450.0f)));
    float speed = (t * t * 30.0f + 7.0f) * 0.14f;
    return speed > RUN_SPEED_LIMIT ? RUN_SPEED_LIMIT : speed;
}

static int game_frame(const Player *p) { return p->frame_tick % 3 == 0; }
static float linear_speed(float magnitude);
static int slide_on_ground(Player *p, int has_scene, float limit);
static void update_weapon(Player *p);
static void model_to_world(const Player *p, const float m[3], float out[3]);
static void update_body_cylinder(Player *p);

// ---- Poses and clips --------------------------------------------------------

static void set_pose(Player *p, PoseKind kind, int clip, int morph)
{
    if (kind == p->pose_kind && (kind != POSE_CLIP && kind != POSE_PARALLEL ? 1 : clip == p->pose_clip))
        return;
    if (morph) {
        for (int i = 0; i < LINK_ANIM_STRIDE; i++) p->morph_from[i] = p->pose[i];
        p->morph = MORPH_VBLANKS;
    } else {
        p->morph = 0;
    }
    p->pose_kind = kind;
    p->pose_clip = clip;
}

static void play_clip(Player *p, int anim, float speed, int loop, int root_motion)
{
    const int frames = link_model_anim_frames(anim);
    p->clip = anim;
    p->clip_speed = speed;
    p->clip_loop = loop;
    p->clip_root_motion = root_motion;
    p->root_committed = 0;
    p->clip_ended = 0;
    p->clip_frame = speed < 0.0f ? (float)(frames - 1) : 0.0f;
    // Root-motion clips continue seamlessly from each other: no crossfade.
    set_pose(p, POSE_CLIP, anim, !root_motion);
    if (root_motion) p->morph = 0;
}

// Advance the clip by one 60 Hz step; returns 1 when a one-shot clip ends.
static int advance_clip(Player *p)
{
    const float last = (float)(link_model_anim_frames(p->clip) - 1);
    p->clip_frame += p->clip_speed * LINK_ANIM_RATE * DT;
    if (p->clip_loop) {
        while (p->clip_frame > last) p->clip_frame -= last;
        while (p->clip_frame < 0.0f) p->clip_frame += last;
        return 0;
    }
    // Report the end of a one-shot clip only once: callers commit root motion
    // or change state on it, and a clip held on its last frame (hanging still
    // on a ladder) must not repeat that every frame.
    int ended = 0;
    if (p->clip_frame >= last) { p->clip_frame = last; ended = p->clip_speed > 0.0f; }
    if (p->clip_frame <= 0.0f) { p->clip_frame = 0.0f; ended = ended || p->clip_speed < 0.0f; }
    if (!ended || p->clip_ended) return 0;
    p->clip_ended = 1;
    return 1;
}

// Apply a finished root-motion clip's movement to the world position
// (ANIM_FLAG_UPDATE_XZ / UPDATE_Y), rotated by the facing.
static void commit_root_motion(Player *p)
{
    const int last = link_model_anim_frames(p->clip) - 1;
    s16 a[3], b[3];
    link_model_anim_root(p->clip, p->clip_speed < 0.0f ? last : 0, a);
    link_model_anim_root(p->clip, p->clip_speed < 0.0f ? 0 : last, b);
    const float dx = (b[0] - a[0]) * 0.01f, dy = (b[1] - a[1]) * 0.01f, dz = (b[2] - a[2]) * 0.01f;
    const float s = sinf(angle_to_rad(p->shape_yaw)), c = cosf(angle_to_rad(p->shape_yaw));
    p->x += dx * c + dz * s;
    p->y += dy;
    p->z += -dx * s + dz * c;
    p->root_committed = 1;   // the held last frame must not show the movement again
}

static int frame_fx(float frame) { return (int)(frame * 256.0f); }

// PLAYER_ANIMTYPE_3: holding a Deku Stick swaps the standing, walking and
// side-stepping animations for the "long" weapon ones (same frame counts).
static int anim_type(const Player *p, int anim)
{
    if (!p->stick_held) return anim;
    switch (anim) {
    case LINK_ANIM_WAIT: return LINK_ANIM_WAIT_LONG;
    case LINK_ANIM_WALK: return LINK_ANIM_WALK_LONG;
    case LINK_ANIM_RUN: return LINK_ANIM_RUN_LONG;
    case LINK_ANIM_SIDE_WALK: case LINK_ANIM_SIDE_WALK_FREE: return LINK_ANIM_SIDE_WALK_LONG;
    case LINK_ANIM_SIDE_RUN_L: case LINK_ANIM_SIDE_RUN_L_SWORD: return LINK_ANIM_SIDE_RUN_L_LONG;
    case LINK_ANIM_SIDE_RUN_R: case LINK_ANIM_SIDE_RUN_R_SWORD: return LINK_ANIM_SIDE_RUN_R_LONG;
    }
    return anim;
}

static void update_pose(Player *p)
{
    s16 target[LINK_ANIM_STRIDE];
    if (p->pose_kind == POSE_CLIP) {
        link_model_sample(p->clip, frame_fx(p->clip_frame), target);
        // Player_Action_Idle: held on the cut-short landing, the model shakes
        // up and down by the stun timer's parity.
        if (p->state == PS_LAND && p->land_stun && p->clip_frame >= STUN_LANDING_FRAME)
            target[1] += (p->land_stun & 1) ? STUN_SHAKE : -STUN_SHAKE;
        if (p->clip_root_motion) {
            // Draw the root relative to where this clip started (the world
            // position carries the movement already committed).
            s16 start[3];
            if (p->root_committed)
                link_model_anim_root(p->clip, (int)p->clip_frame, start);
            else
                link_model_anim_root(p->clip, p->clip_speed < 0.0f ? link_model_anim_frames(p->clip) - 1 : 0, start);
            for (int i = 0; i < 3; i++) target[i] = target[i] - start[i] + p->climb_base[i];
        }
    } else if (p->pose_kind == POSE_PARALLEL) {
        const float frames = (float)link_model_anim_frames(p->pose_clip);
        float f = p->phase * (frames / WALK_ANIM_FRAMES);
        if (p->pose_clip == LINK_ANIM_SIDE_WALK) {
            // Walking to Link's left plays the side step backwards.
            const s16 rel = (s16)(p->yaw - p->shape_yaw);
            if (rel > 0) f = frames - f;
        }
        link_model_sample(p->pose_clip, frame_fx(f), target);
    } else if (p->pose_kind == POSE_SIDE_WALK) {
        // PLAYER_ANIMTYPE_DEFAULT unless the sword or shield is in hand.
        const int anim = p->sword_out || p->zshield == 1 ? LINK_ANIM_SIDE_WALK : LINK_ANIM_SIDE_WALK_FREE;
        link_model_sample(anim_type(p, anim), frame_fx(p->zframe), target);
    } else if (p->pose_kind == POSE_SIDE_RUN) {
        // func_80841860: the right and left side runs at phase * 16/29,
        // blended by side_blend.
        // With the sword or shield in hand, the anchor pair (PLAYER_ANIMTYPE_1/2).
        s16 left[LINK_ANIM_STRIDE];
        const float f = p->phase * (16.0f / WALK_ANIM_FRAMES);
        const int armed = p->sword_out || p->zshield == 1;
        link_model_sample(anim_type(p, armed ? LINK_ANIM_SIDE_RUN_R_SWORD : LINK_ANIM_SIDE_RUN_R), frame_fx(f), target);
        link_model_sample(anim_type(p, armed ? LINK_ANIM_SIDE_RUN_L_SWORD : LINK_ANIM_SIDE_RUN_L), frame_fx(f), left);
        link_model_blend(target, left, (int)(p->side_blend * 256.0f), target);
    } else if (p->pose_kind == POSE_BACK) {
        // func_80841138: back walk, with the back run weighted in above
        // WALK_RUN_SPEED (read at phase * 16/29).
        link_model_sample(LINK_ANIM_BACK_WALK, frame_fx(p->phase), target);
        const float w = RUN_BLEND_RATE * (p->speed - WALK_RUN_SPEED);
        if (w > 0.0f) {
            s16 run[LINK_ANIM_STRIDE];
            link_model_sample(LINK_ANIM_BACK_RUN, frame_fx(p->phase * (BACK_RUN_FRAMES / WALK_ANIM_FRAMES)), run);
            link_model_blend(target, run, w >= 1.0f ? 256 : (int)(w * 256.0f), target);
        }
    } else if (p->pose_kind == POSE_MOVE) {
        // func_80841EE4: walk and run share one phase; run is read at
        // phase * 20/29 and weighted in above WALK_RUN_SPEED.
        s16 run[LINK_ANIM_STRIDE];
        link_model_sample(anim_type(p, LINK_ANIM_WALK), frame_fx(p->phase), target);
        link_model_sample(anim_type(p, LINK_ANIM_RUN), frame_fx(p->phase * (RUN_ANIM_FRAMES / WALK_ANIM_FRAMES)), run);
        const float w = RUN_BLEND_RATE * (p->speed - WALK_RUN_SPEED);
        if (w > 0.0f) link_model_blend(target, run, w >= 1.0f ? 256 : (int)(w * 256.0f), target);
    } else {
        link_model_sample(anim_type(p, LINK_ANIM_WAIT), frame_fx(p->idle_frame), target);
    }

    if (p->morph > 0) {
        p->morph--;
        link_model_blend(target, p->morph_from, (p->morph * 256) / MORPH_VBLANKS, p->pose);
    } else {
        for (int i = 0; i < LINK_ANIM_STRIDE; i++) p->pose[i] = target[i];
    }
    p->child_root_adjust = !(p->pose_kind == POSE_CLIP && p->clip_root_motion);

    if (p->zshield) {
        // Player_UpdateUpperBody: the upper-body guard replaces the upper
        // limbs (sUpperBodyLimbCopyMap) while moving; standing still in the
        // wait animation it replaces the whole body (not the face).
        s16 guard[LINK_ANIM_STRIDE];
        link_model_sample(p->zshield_anim, frame_fx(p->zshield_frame), guard);
        const int whole = p->speed == 0.0f && p->pose_kind == POSE_WAIT;
        for (int i = whole ? 0 : 3 + LINK_LIMB_UPPER * 3; i < LINK_ANIM_STRIDE - 1; i++)
            p->pose[i] = guard[i];
    }
}

// ---- State changes ------------------------------------------------------------

// Player_Action_8084411C: the falling pose is the landing's first frame,
// held (endFrame 0), blended in over 8 frames.
static void start_fall_pose(Player *p)
{
    play_clip(p, LINK_ANIM_LANDING, 0.0f, 0, 0);
    p->jump_hold = -1;
}

// Player_SetupRoll: the landing roll animation at speed 1.25, keeping the
// current speed and direction (Player_Action_Roll steers it).
static void start_roll(Player *p)
{
    sfx_play(SFX_ROLL, 110, 64);
    fx_dust(p->x, p->y, p->z, 2);
    p->state = PS_ROLL;
    p->grounded = 1;
    p->vel_y = 0.0f;
    p->y_visual = 0.0f;
    p->hop = 0;
    p->jump_hold = 0;
    p->grab_jump = 0;
    p->roll_frame = 0.0f;
    p->clip = LINK_ANIM_ROLL;
    p->clip_speed = ROLL_ANIM_SPEED;
    p->clip_root_motion = 0;
    p->clip_ended = 0;
    p->clip_loop = 0;
    p->clip_frame = 0.0f;
    set_pose(p, POSE_CLIP, LINK_ANIM_ROLL, 1);
    p->parallel = 0;
}

static void enter_ground(Player *p, int morph)
{
    p->state = PS_GROUND;
    p->grounded = 1;
    p->vel_y = 0.0f;
    p->y_visual = 0.0f;
    p->hop = 0;
    p->jump_hold = 0;
    p->grab_jump = 0;
    p->land_stun = 0;
    p->zmove = ZM_IDLE;
    set_pose(p, p->speed > 0.0f ? POSE_MOVE : POSE_WAIT, -1, morph);
}

// func_8083A4A8 (automatic jump) or a plain fall when leaving the ground.
static void enter_air(Player *p, int jump)
{
    p->state = PS_AIR;
    p->grounded = 0;
    p->fall_start_y = p->y;
    p->jump_x = p->x;
    p->jump_z = p->z;
    p->jump_y = p->y;
    p->jump_speed = p->speed;
    p->jump_vel = 0.0f;
    if (jump) {
        const s16 diff = (s16)(p->yaw - p->shape_yaw);
        const int run_jump = abs_s16(diff) < 0x1000 && p->speed > 4.0f;
        p->vel_y = p->speed > JUMP_FULL_SPEED ? JUMP_VEL_FULL : JUMP_VEL_BASE + JUMP_VEL_PER_SPEED * p->speed;
        p->jump_hold = 1;
        p->jump_vel = p->vel_y;
        play_clip(p, run_jump ? LINK_ANIM_RUN_JUMP : LINK_ANIM_JUMP, JUMP_ANIM_SPEED, 0, 0);
        sfx_play(SFX_JUMP, 100, 64);
        sfx_play(SFX_VO_JUMP, 127, 64);
    } else {
        // actionVar2 = 0: the falling pose from the first falling frame.
        p->vel_y = 0.0f;
        start_fall_pose(p);
    }
}

// func_8083BCD0: A with the D-pad left, right or back while Z-targeting.
// dir: 1 left, 2 back (backflip), 3 right. Speed and direction are fixed for
// the whole jump.
static void start_hop(Player *p, int dir)
{
    static const int anims[4] = { 0, LINK_ANIM_HOP_LEFT, LINK_ANIM_BACKFLIP, LINK_ANIM_HOP_RIGHT };
    p->state = PS_AIR;
    p->grounded = 0;
    p->fall_start_y = p->y;
    p->vel_y = (dir & 1) ? HOP_VEL_SIDE : HOP_VEL_BACK;
    p->speed = (dir & 1) ? HOP_SPEED_SIDE : HOP_SPEED_BACK;
    p->yaw = (s16)(p->shape_yaw + (dir << 14));
    p->hop = dir;
    p->jump_hold = -1;      // the hop keeps its own animation all the way down
    p->grab_jump = 0;
    play_clip(p, anims[dir], HOP_ANIM_SPEED, 0, 0);
}

static void face_wall(Player *p, float nx, float nz)
{
    p->shape_yaw = p->yaw = atan2_angle(-nx, -nz);
    p->wall_nx = nx;
    p->wall_nz = nz;
}

// Player_ActionHandler_12: pull up onto a ledge yd units above the feet.
static void start_ledge_climb(Player *p, float nx, float nz, float wall_dist, float yd)
{
    face_wall(p, nx, nz);
    p->state = PS_LEDGE;
    p->speed = 0.0f;
    int anim;
    float rise;
    if (yd >= LEDGE_JUMP_GRAB) {
        // Player_ActionHandler_12: too high to step up. Crouch and jump
        // (250jump_start); the jump leaves the ground on frame 8 and catches
        // the ledge on the way down (update_air, then PS_HANG).
        p->speed = 1.0f;
        p->ledge_yd = yd;
        p->grab_jump = 1;
        p->jump_hold = -1;
        play_clip(p, LINK_ANIM_JUMP_250_START, LEDGE_CLIMB_SPEED, 0, 0);
        return;
    } else if (yd >= LEDGE_STEP_150) {
        anim = LINK_ANIM_STEP_UP_150;
        rise = 59.0f * CHILD_UNK_08;
    } else {
        anim = LINK_ANIM_STEP_UP_100;
        rise = 41.0f * CHILD_UNK_08;
    }
    // Move onto the ledge at once; the model is drawn lower and rises back
    // as the animation plays (shape.yOffset).
    p->x -= (wall_dist + 0.5f) * nx;
    p->z -= (wall_dist + 0.5f) * nz;
    p->y += yd;
    p->y_visual = -(yd - rise);
    play_clip(p, anim, LEDGE_CLIMB_SPEED, 0, 0);
}

// func_8083A5C4: catch the ledge yd above the feet and hang from it. Link's
// position goes onto the ledge's edge; the hanging animation draws him below.
static void start_hang(Player *p, float nx, float nz, float yd)
{
    face_wall(p, nx, nz);
    p->state = PS_HANG;
    p->grounded = 1;
    p->speed = 0.0f;
    p->vel_y = 0.0f;
    p->y_visual = 0.0f;
    p->grab_jump = 0;
    p->jump_hold = 0;
    p->hang_ready = 0;
    p->x -= (WALL_RADIUS + 1.0f) * nx;
    p->z -= (WALL_RADIUS + 1.0f) * nz;
    p->y += yd;
    play_clip(p, LINK_ANIM_JUMP_CLIMB_HOLD, 1.0f, 0, 0);
}

// func_80837B60 + func_80837B9C: let go. The world position moves to where
// the hanging model is, and Link drops away from the wall.
static void drop_from_hang(Player *p)
{
    s16 root[3];
    link_model_anim_root(p->clip, (int)p->clip_frame, root);
    const float back = root[2] * 0.01f * CHILD_ROOT_SCALE;
    p->x += sinf(angle_to_rad(p->shape_yaw)) * back;
    p->z += cosf(angle_to_rad(p->shape_yaw)) * back;
    p->y += (root[1] - LINK_STAND_ROOT_Y) * 0.01f * CHILD_ROOT_SCALE;
    p->state = PS_AIR;
    p->grounded = 0;
    p->vel_y = 0.0f;
    p->speed = HANG_DROP_SPEED;
    p->fall_start_y = p->y;
    p->jump_hold = 1;
    play_clip(p, LINK_ANIM_LANDING_WAIT, 1.0f, 1, 0);
    p->morph = 0;
}

// func_8083EC18: grab a ladder or vines.
static void start_climb(Player *p, const SceneWall *w)
{
    face_wall(p, w->nx, w->nz);
    p->state = PS_CLIMB;
    p->speed = 0.0f;
    p->climb_vines = w->wall_type == SCENE_WALL_VINES;
    p->climb_dir = 0;
    p->climb_exit = 0;
    if (!p->climb_vines) {
        // Ladders: centre on the ladder and snap to its 15-unit rungs.
        const float d = w->dist - 1.0f;
        p->x = w->centre_x + w->nx * d;
        p->z = w->centre_z + w->nz * d;
        const float above = p->y - w->min_y;
        p->y += (float)(int)(above / LADDER_RUNG + 0.5f) * LADDER_RUNG - above;
    } else {
        const float d = (WALL_RADIUS - 1.0f) - w->dist;
        p->x += w->nx * d;
        p->z += w->nz * d;
    }
    const int start = p->climb_vines ? LINK_ANIM_VINE_START : LINK_ANIM_LADDER_START;
    link_model_anim_root(start, 0, p->climb_base);
    play_clip(p, start, 1.0f, 0, 1);
}

// func_8083FBC0 / func_8083FB7C: A lets go of the ladder or vines. Link
// drops away from the wall, drifting back a little.
static void climb_drop(Player *p)
{
    // Part-way through a climbing move: keep the movement played so far.
    if (p->clip_root_motion && !p->root_committed) {
        const int ref = p->clip_speed < 0.0f ? link_model_anim_frames(p->clip) - 1 : 0;
        s16 a[3], b[3];
        link_model_anim_root(p->clip, ref, a);
        link_model_anim_root(p->clip, (int)p->clip_frame, b);
        const float dx = (b[0] - a[0]) * 0.01f, dy = (b[1] - a[1]) * 0.01f, dz = (b[2] - a[2]) * 0.01f;
        const float s = sinf(angle_to_rad(p->shape_yaw)), c = cosf(angle_to_rad(p->shape_yaw));
        p->x += dx * c + dz * s;
        p->y += dy;
        p->z += -dx * s + dz * c;
        p->root_committed = 1;
    }
    p->x += p->wall_nx * 4.0f;
    p->z += p->wall_nz * 4.0f;
    p->state = PS_AIR;
    p->grounded = 0;
    p->vel_y = 0.0f;
    p->speed = CLIMB_DROP_SPEED;
    p->fall_start_y = p->y;
    p->jump_hold = 1;
    play_clip(p, LINK_ANIM_LANDING_WAIT, 1.0f, 1, 0);
    p->morph = 0;
}

// func_8083A6AC with a climbable wall: stepping off an edge with a ladder
// or vines below, Link turns round and climbs down onto them
// (link_normal_Fclimb_startB; here the climb off the top, played backwards).
static void start_climb_down(Player *p, const SceneWall *w, float top)
{
    face_wall(p, w->nx, w->nz);
    p->state = PS_CLIMB;
    p->speed = 0.0f;
    p->vel_y = 0.0f;
    p->grounded = 1;
    p->climb_vines = w->wall_type == SCENE_WALL_VINES;
    p->climb_exit = 0;
    p->climb_dir = -1;          // the move onto the wall is playing
    link_model_anim_root(p->climb_vines ? LINK_ANIM_VINE_START : LINK_ANIM_LADDER_START, 0, p->climb_base);
    // Where he would be on the wall: against it (centred on a ladder), as
    // low as the climb off the top rises.
    const int last = link_model_anim_frames(LINK_ANIM_LADDER_END_TOP) - 1;
    s16 a[3], b[3];
    link_model_anim_root(LINK_ANIM_LADDER_END_TOP, 0, a);
    link_model_anim_root(LINK_ANIM_LADDER_END_TOP, last, b);
    const float dx = (b[0] - a[0]) * 0.01f, dy = (b[1] - a[1]) * 0.01f, dz = (b[2] - a[2]) * 0.01f;
    // The wall plane passes w->dist behind him (the normal points his way).
    const float px0 = p->x - w->nx * w->dist, pz0 = p->z - w->nz * w->dist;
    float wx = p->x, wz = p->z;             // vines: where he is
    if (!p->climb_vines) {                  // a ladder: its middle
        wx = w->centre_x;
        wz = w->centre_z;
    }
    // Onto the plane, then out from it by the climbing distance.
    const float off = (wx - px0) * w->nx + (wz - pz0) * w->nz;
    const float lx = wx - w->nx * off + w->nx * (WALL_RADIUS - 1.0f);
    const float lz = wz - w->nz * off + w->nz * (WALL_RADIUS - 1.0f);
    const float ly = top - dy;
    // Stand where the climb off the top would leave him, and play it back.
    const float sn = sinf(angle_to_rad(p->shape_yaw)), cs = cosf(angle_to_rad(p->shape_yaw));
    p->x = lx + dx * cs + dz * sn;
    p->y = ly + dy;
    p->z = lz - dx * sn + dz * cs;
    play_clip(p, LINK_ANIM_LADDER_END_TOP, -1.0f, 0, 1);
    p->camera_behind = 1;
}

// Floor height for ledge checks: raycast down from y_top at (x, z).
static float ledge_height(float x, float z, float y_top, int *found)
{
    float fy = 0.0f;
    *found = scene_floor_height(x, z, y_top, &fy);
    return fy;
}

// ---- Per-state updates ------------------------------------------------------------

static void update_climb(Player *p, int dx, int dy, u16 down)
{
    // A lets go (func_8083FBC0), except while getting on or off.
    const int getting_on = p->clip == LINK_ANIM_LADDER_START || p->clip == LINK_ANIM_VINE_START ||
                           p->clip == LINK_ANIM_LADDER_END_TOP || p->clip == LINK_ANIM_LADDER_END_BOTTOM;
    if ((down & KEY_A) && p->climb_exit == 0 && !(getting_on && !p->root_committed)) {
        climb_drop(p);
        return;
    }
    if (advance_clip(p)) {
        if (p->clip_root_motion) commit_root_motion(p);
        if (p->climb_exit) {
            // Off the top or bottom: back on the ground.
            int found;
            const float fy = ledge_height(p->x, p->z, p->y + STEP_UP, &found);
            if (found) p->y = fy;
            p->speed = 0.0f;
            enter_ground(p, 0);
            return;
        }
        p->climb_dir = 0;
    }
    if (p->climb_dir != 0) return;    // a climbing cycle is playing

    int found;
    if (dy > 0) {
        // At the top? Probe beyond the wall for a floor within reach.
        const float fy = ledge_height(p->x - p->wall_nx * 20.0f, p->z - p->wall_nz * 20.0f,
                                      p->y + LEDGE_CHECK, &found);
        // A real ledge (18 or more above, as for ledge climbing) within reach.
        if (found && fy - p->y >= STEP_UP && fy - p->y < 62.0f) {
            p->climb_exit = 1;
            p->climb_dir = 1;
            play_clip(p, LINK_ANIM_LADDER_END_TOP, 1.0f, 0, 1);
            return;
        }
        const int left = p->clip != LINK_ANIM_LADDER_UP_L && p->clip != LINK_ANIM_VINE_UP_L;
        play_clip(p, p->climb_vines ? (left ? LINK_ANIM_VINE_UP_L : LINK_ANIM_VINE_UP_R)
                                    : (left ? LINK_ANIM_LADDER_UP_L : LINK_ANIM_LADDER_UP_R), 1.0f, 0, 1);
        p->climb_dir = 1;
    } else if (dy < 0) {
        const float fy = ledge_height(p->x, p->z, p->y, &found);
        if (found && p->y - fy <= LADDER_RUNG + 1.0f) {
            if (p->climb_vines) {           // step off the vines
                p->y = fy;
                enter_ground(p, 1);
                return;
            }
            p->climb_exit = -1;
            p->climb_dir = -1;
            play_clip(p, LINK_ANIM_LADDER_END_BOTTOM, 1.0f, 0, 1);
            return;
        }
        // Climbing down plays the climbing-up cycle backwards.
        const int left = p->clip != LINK_ANIM_LADDER_UP_L && p->clip != LINK_ANIM_VINE_UP_L;
        play_clip(p, p->climb_vines ? (left ? LINK_ANIM_VINE_UP_L : LINK_ANIM_VINE_UP_R)
                                    : (left ? LINK_ANIM_LADDER_UP_L : LINK_ANIM_LADDER_UP_R), -1.0f, 0, 1);
        p->climb_dir = -1;
    } else if (p->climb_vines && dx != 0) {
        // Sideways on vines: the side cycle moves towards Link's right.
        play_clip(p, LINK_ANIM_VINE_SIDE_L, dx > 0 ? 1.0f : -1.0f, 0, 1);
        p->climb_dir = dx > 0 ? 2 : -2;
    }
}

// ---- Health -----------------------------------------------------------------------

// Player_SetIntangibility: keeps invulnerability (negative) as it is.
static void set_intangible(Player *p, int timer)
{
    if (p->invincibility >= 0) {
        p->invincibility = timer;
        p->flicker = 0;
    }
}

// func_80837B18 / Health_ChangeBy: no damage while invincible. Returns 1 if
// Link is out of health afterwards.
static int take_damage(Player *p, int damage)
{
    if (p->invincibility == 0 && damage > 0) {
        sfx_play(SFX_VO_DAMAGE, 127, 64);
        p->health -= damage;
        if (p->health < 0) p->health = 0;
        if (p->health > p->health_capacity) p->health = p->health_capacity;
    }
    return p->health == 0;
}

// func_80843E64: falls of 400 or more hurt. Returns -1 if Link is out of
// health, otherwise 0 (no damage), 1 (400-800) or 2 (800 or more).
static int fall_damage(Player *p, float fall)
{
    if (fall < FALL_STUN) return 0;
    const int large = fall >= FALL_STUN_LONG;
    if (take_damage(p, large ? FALL_DAMAGE_LARGE : FALL_DAMAGE_SMALL)) return -1;
    set_intangible(p, FALL_INTANGIBLE);
    return large + 1;
}

// One step of gravity and movement for the airborne actions added with
// damage and the jump attack (knocked into the air, the jump slash): walls
// stop Link, he lands on the floor below, and falling out of the map voids
// out. Returns 1 when he lands, 2 if he was respawned.
static int air_step(Player *p, int has_scene, float limit, float gravity)
{
    p->vel_y += gravity * DT;
    if (p->vel_y < MAX_FALL_SPEED) p->vel_y = MAX_FALL_SPEED;
    const float old_y = p->y;
    p->x += sinf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->z += cosf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->y += p->vel_y * DT;
    float fy = 0.0f;
    int found = 1;
    if (has_scene) {
        scene_push_walls(&p->x, &p->z, p->y + WALL_HEIGHT, WALL_RADIUS, NULL);
        found = scene_floor_height(p->x, p->z, (p->vel_y > 0.0f ? p->y : old_y) + 1.0f, &fy);
    } else {
        if (p->x < -limit) p->x = -limit;
        if (p->x >  limit) p->x =  limit;
        if (p->z < -limit) p->z = -limit;
        if (p->z >  limit) p->z =  limit;
    }
    if (!found && p->y < p->fall_start_y - VOID_OUT_FALL) {
        p->x = p->safe_x; p->y = p->safe_y; p->z = p->safe_z;
        p->yaw = p->shape_yaw = p->safe_yaw;
        p->speed = 0.0f;
        enter_ground(p, 0);
        return 2;
    }
    if (found && p->y <= fy && p->vel_y <= 0.0f) {
        p->y = fy;
        p->vel_y = 0.0f;
        p->grounded = 1;
        p->landed = 1;
        p->landed_fall = p->fall_start_y - p->y;
        return 1;
    }
    p->grounded = 0;
    return 0;
}

// ---- Jump attack --------------------------------------------------------------------

// A melee weapon in hand: the Kokiri Sword drawn or a Deku Stick
// (Player_GetMeleeWeaponHeld != 0).
static int melee_held(const Player *p) { return p->sword_out || p->stick_held; }

// func_8083BA90: leap forward with the weapon raised (PLAYER_MWA_JUMPSLASH_START).
static void start_jump_slash(Player *p, float speed, float vel_y)
{
    sfx_play(SFX_SWORD_SWING, 127, 64);
    sfx_play(SFX_VO_ATTACK, 127, 64);
    p->state = PS_JUMP_SLASH;
    p->grounded = 0;
    p->fall_start_y = p->y;
    p->yaw = p->shape_yaw;
    p->speed = speed;
    p->vel_y = vel_y;
    p->hop = 0;
    p->jump_hold = 0;
    p->grab_jump = 0;
    p->zshield = 0;
    p->combo_queued = 0;
    play_clip(p, LINK_ANIM_JUMP_SLASH, ANIM_ADJUSTED, 0, 0);
}

// Player_Action_80844AF4: steer a little in the air (func_8083DFE0); on
// landing, the slash comes down (PLAYER_MWA_JUMPSLASH_FINISH).
static void update_jump_slash(Player *p, s16 cam_yaw, u16 held, int has_scene, float limit)
{
    advance_clip(p);
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  dx -= 1;
    if (held & KEY_RIGHT) dx += 1;
    if (held & KEY_UP)    dy += 1;
    if (held & KEY_DOWN)  dy -= 1;
    const float target = (dx || dy) ? linear_speed((held & KEY_Y) ? STICK_WALK : STICK_FULL) : 0.0f;
    const s16 yaw_target = (dx || dy) ? (s16)(cam_yaw + atan2_angle((float)-dx, (float)dy)) : p->yaw;
    if (abs_s16((s16)(p->yaw - yaw_target)) > 0x6000) {
        p->speed = step_to(p->speed, 0.0f, 1.0f * DT);
        if (p->speed == 0.0f) p->yaw = yaw_target;
    } else {
        p->speed = asym_step_to(p->speed, target, 0.05f * DT, 0.1f * DT);
        p->yaw = step_angle(p->yaw, yaw_target, (int)(200 * ANGLE_STEP_SCALE * DT));
    }
    const int r = air_step(p, has_scene, limit, JUMP_SLASH_GRAVITY);
    if (r == 1) {
        if (fall_damage(p, p->fall_start_y - p->y) < 0) {
            enter_ground(p, 1);
            return;
        }
        p->state = PS_ATTACK;
        p->combo_queued = 0;
        play_clip(p, LINK_ANIM_JUMP_SLASH_HIT, ANIM_ADJUSTED, 0, 0);
    }
}

// stick_dir: the D-pad relative to Link's facing, as player_stick_direction
// (-1 none, 0 forward = PLAYER_STICK_DIR_FORWARD).
static void update_air(Player *p, int has_scene, float limit, int stick_dir, u16 down)
{
    // func_8083BBA0: B in the air with a weapon in hand turns a jump (or a
    // side hop, not the backflip) into the jump attack.
    if ((down & KEY_B) && melee_held(p) && p->hop != 2 && !p->grab_jump) {
        const float start = p->fall_start_y;
        start_jump_slash(p, AIR_SLASH_SPEED, AIR_SLASH_VEL);
        p->fall_start_y = start;
        return;
    }
    // The jump animations hold their last frame until the falling pose
    // takes over below.
    advance_clip(p);

    // Still facing the locked-on actor in the air (Player_UpdateShapeYaw).
    if (p->ztarget == 2)
        p->shape_yaw = step_angle(p->shape_yaw, atan2_angle(p->focus[0] - p->x, p->focus[2] - p->z),
                                  (int)(LOCK_ON_TURN * ANGLE_STEP_SCALE * DT));

    p->vel_y += GRAVITY * DT;
    if (p->vel_y < MAX_FALL_SPEED) p->vel_y = MAX_FALL_SPEED;
    const float old_x = p->x, old_z = p->z, old_y = p->y;
    p->x += sinf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->z += cosf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->y += p->vel_y * DT;

    float fy = 0.0f;
    int found = 1;
    SceneWall wall = { 0 };
    if (has_scene) {
        scene_push_walls(&p->x, &p->z, p->y + WALL_HEIGHT, WALL_RADIUS, &wall);
        // In the air only walls stop Link; a missing floor below just means
        // he keeps falling (and voids out if there is nothing at all).
        // Search down from where Link was before this step, so a floor he
        // passed through while falling fast is still found (no tunnelling).
        found = scene_floor_height(p->x, p->z, (p->vel_y > 0.0f ? p->y : old_y) + 1.0f, &fy);
        (void)old_x; (void)old_z;
    } else {
        if (p->x < -limit) p->x = -limit;
        if (p->x >  limit) p->x =  limit;
        if (p->z < -limit) p->z = -limit;
        if (p->z >  limit) p->z =  limit;
    }

    if (p->vel_y < 0.0f) {
        // Player_Action_8084411C, on the way down:
        if (p->jump_hold == 0 || (p->jump_hold == 1 && (wall.hit || p->y < p->fall_start_y))) {
            // The falling pose takes over from a jump once Link is below
            // where he took off or touches a wall (at once for a plain fall).
            start_fall_pose(p);
        } else if ((p->grab_jump || p->jump_hold < 0) && wall.hit && p->speed > 0.0f) {
            // Player_Action_8084411C: falling forward against a wall, Link
            // catches its ledge (a running jump that falls a little short
            // still makes it this way). The ledge is searched for from
            // unk_0C above his feet and must be at least unk_1C above them
            // (PLAYER_LEDGE_CLIMB_2 or more); the jump-grab catches any.
            int ledge;
            const float ly = ledge_height(p->x - wall.nx * (WALL_RADIUS + 10.0f),
                                          p->z - wall.nz * (WALL_RADIUS + 10.0f), p->y + LEDGE_CHECK, &ledge);
            const float yd = ly - p->y;
            const float yd_min = p->grab_jump ? 0.0f : LEDGE_HOP_MAX;
            if (ledge && yd >= yd_min && yd < GRAB_MAX_YD && (!found || p->y - fy + yd > GRAB_MIN_HEIGHT)) {
                start_hang(p, wall.nx, wall.nz, yd);
                return;
            }
        }
    }

    if (!found && p->y < p->fall_start_y - VOID_OUT_FALL) {
        // Fell out of the map: void out and respawn at the entrance Link
        // started from, as the game does.
        p->x = p->safe_x; p->y = p->safe_y; p->z = p->safe_z;
        p->yaw = p->shape_yaw = p->safe_yaw;
        p->speed = 0.0f;
        enter_ground(p, 0);
        return;
    }
    if (found && p->y <= fy) {
        // Landed.
        p->y = fy;
        const float fall = p->fall_start_y - p->y;
        p->landed = 1;
        p->landed_fall = fall;
        p->grounded = 1;
        p->vel_y = 0.0f;
        // Player_Action_8084411C: choose the landing. The hops have their
        // own (D_80853D4C, not locked onto an enemy).
        static const int ends[4] = { 0, LINK_ANIM_HOP_LEFT_END, LINK_ANIM_BACKFLIP_END, LINK_ANIM_HOP_RIGHT_END };
        const int hop = p->hop;
        int anim;
        if (hop) anim = ends[hop];
        else if (p->clip == LINK_ANIM_RUN_JUMP) anim = LINK_ANIM_RUN_JUMP_END;
        else if (fall <= HARD_LANDING) anim = LINK_ANIM_SHORT_LANDING;
        else if (fall < ROLL_LANDING_MAX && stick_dir == 0) {
            start_roll(p);      // a longer drop with the stick forward rolls (and takes no damage)
            return;
        } else anim = LINK_ANIM_LANDING;
        if (fall > 40.0f) fx_dust(p->x, p->y, p->z, 2);
        p->hop = 0;
        p->jump_hold = 0;
        p->grab_jump = 0;

        // Every landing below hands over to the idle action, which slows
        // Link down (Player_DecelerateToZero, in PS_LAND).
        if (fall >= FALL_STUN && fall_damage(p, fall) < 0) {
            // Out of health: Player_UpdateCommon starts the death.
            enter_ground(p, 1);
        } else if (fall >= FALL_STUN) {
            // func_80843E64: a damaging fall. The landing stops at frame 8
            // and Link is stuck there for 10 game frames (20 from 800 up)
            // before the rest plays (Player_Action_Idle's fallDamageStunTimer).
            p->state = PS_LAND;
            p->land_stun = fall >= FALL_STUN_LONG ? 20 : 10;
            play_clip(p, LINK_ANIM_LANDING, 1.0f, 0, 0);
        } else if (!hop && stick_dir >= 0 && fall <= HARD_LANDING) {
            // The idle action takes the stick at once: keep running.
            enter_ground(p, 1);
        } else {
            p->state = PS_LAND;
            play_clip(p, anim, 1.0f, 0, 0);
        }
    }
}

// Ledge, ladder and vine detection while pushing into a wall on the ground.
static int check_ledges(Player *p, const SceneWall *w, int blocked, int has_input, u16 down)
{
    float nx, nz, wall_dist;
    if (w->hit && abs_s16((s16)(p->shape_yaw - atan2_angle(-w->nx, -w->nz))) < 0x3000) {
        nx = w->nx; nz = w->nz; wall_dist = WALL_RADIUS;
    } else if (blocked) {
        // Stopped by a step too high to walk up: treat it as a wall ahead.
        nx = -sinf(angle_to_rad(p->shape_yaw));
        nz = -cosf(angle_to_rad(p->shape_yaw));
        wall_dist = WALL_RADIUS;
    } else {
        p->ledge_timer = 0;
        return 0;
    }
    if (!has_input) {
        p->ledge_timer = 0;
        return 0;
    }

    int found;
    const float fy = ledge_height(p->x - nx * (wall_dist + 10.0f), p->z - nz * (wall_dist + 10.0f),
                                  p->y + LEDGE_CHECK, &found);
    // Player_ProcessSceneCollision: no floor, or one less than 18 above, means
    // there is no ledge here at all (yDistToLedge = LEDGE_DIST_MAX), which is
    // also what lets Link grab a ladder or vines on that wall.
    float yd = found ? fy - p->y : 1000.0f;
    if (yd < STEP_UP) yd = 1000.0f;
    if (game_frame(p)) p->ledge_timer++;

    if (yd < LEDGE_HOP_MAX) {
        if (p->ledge_timer >= 3) {
            // PLAYER_LEDGE_CLIMB_1: a small hop up.
            p->vel_y = yd * 0.08f + 5.5f;
            p->speed = 2.5f;
            p->state = PS_AIR;
            p->grounded = 0;
            p->fall_start_y = p->y;
            p->jump_hold = 0;
            p->grab_jump = 0;
            play_clip(p, LINK_ANIM_JUMP, JUMP_ANIM_SPEED, 0, 0);
            return 1;
        }
    } else if (yd <= LEDGE_CHECK) {
        if ((p->ledge_timer >= 6 && !p->against_push) || (down & KEY_A)) {
            start_ledge_climb(p, nx, nz, wall_dist, yd);
            return 1;
        }
    } else if (yd >= CLIMB_WALL_MIN && w->hit &&
               (w->wall_type == SCENE_WALL_LADDER || w->wall_type == SCENE_WALL_VINES)) {
        // Ladders need Link near their middle (func_8083EC18: within 8 units).
        const float lateral = (p->x - w->centre_x) * w->nz - (p->z - w->centre_z) * w->nx;
        if (w->wall_type == SCENE_WALL_VINES || fabsf(lateral) < 8.0f) {
            start_climb(p, w);
            return 1;
        }
    }
    return 0;
}

// ---- Z-targeting movement ---------------------------------------------------------

// Player_CalcSpeedAndYawFromControlStick, SPEED_MODE_LINEAR.
static float linear_speed(float magnitude)
{
    const float s = magnitude * 0.8f * 0.14f;
    return s > RUN_SPEED_LIMIT ? RUN_SPEED_LIMIT : s;
}

// Math_ScaledStepToS(&yaw, target, |diff| * 0.1), at 60 Hz.
static s16 ease_angle(s16 v, s16 target)
{
    const int step = (int)(abs_s16((s16)(target - v)) * 0.1f * ANGLE_STEP_SCALE * DT);
    return step_angle(v, target, step < 1 ? 1 : step);
}

// func_8083FD78 (friendly lock-on or Parallel, no bow). 1: switch to running
// forward; -1: switch to running backwards; 0: stay.
static int z_direction_check(const Player *p, float speed_target, s16 yaw_target)
{
    if (p->ztarget == 2) {
        // func_8083FC68: needs more speed than the D-pad gives, so locked
        // onto a friendly actor Link always side-walks or side-runs.
        const float t = abs_s16((s16)(yaw_target - p->shape_yaw)) / 32768.0f;
        if (speed_target > t * t * 50.0f + 6.0f) return 1;
        if (speed_target > (1.0f - t) * 10.0f + 6.8f) return -1;
        return 0;
    }
    // Parallel: within about 33 degrees of the Parallel direction runs
    // forward; (almost) straight back runs backwards.
    const u16 off = (u16)abs_s16((s16)(yaw_target - p->parallel_yaw));
    if (speed_target != 0.0f && off < 6000) return 1;
    if (speed_target > sinf(angle_to_rad((s16)(0x4000 - (off >> 1)))) * 200.0f) return -1;
    return 0;
}

static void start_back_walk(Player *p, s16 yaw_target)
{
    p->zmove = ZM_BACK_WALK;    // func_8083CB2C
    p->yaw = yaw_target;
    p->phase = 0.0f;
}

static void update_z_move(Player *p, int has_input, s16 stick_yaw, u16 held)
{
    // Player_GetMovementSpeedAndYaw (linear). With no input the target yaw
    // is the target actor or the Parallel direction.
    float speed_target = has_input ? linear_speed((held & KEY_Y) ? STICK_Z_WALK : STICK_FULL) : 0.0f;
    s16 yaw_target = has_input ? stick_yaw : p->parallel_yaw;
    const int r = z_direction_check(p, speed_target, yaw_target);

    switch (p->zmove) {
    case ZM_IDLE:
        p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
        if (r > 0) { p->shape_yaw = p->yaw = yaw_target; p->zmove = ZM_RUN; }
        else if (r < 0) start_back_walk(p, yaw_target);
        else if (speed_target > Z_SIDE_RUN_SPEED) { p->zmove = ZM_SIDE_RUN; p->phase = 0.0f; }
        else if (speed_target != 0.0f) p->zmove = ZM_SIDE_WALK;
        break;

    case ZM_SIDE_WALK: {
        if (r > 0) { p->shape_yaw = p->yaw = yaw_target; p->zmove = ZM_RUN; break; }
        if (r < 0) { start_back_walk(p, yaw_target); break; }
        if (speed_target > Z_SIDE_RUN_SPEED) { p->zmove = ZM_SIDE_RUN; p->phase = 0.0f; break; }
        if (speed_target == 0.0f && p->speed == 0.0f) { p->zmove = ZM_IDLE; p->yaw = p->shape_yaw; break; }
        if (abs_s16((s16)(yaw_target - p->yaw)) > 0x4000) {
            // Reversing: stop first, then set off the other way.
            p->speed = step_to(p->speed, 0.0f, 1.5f * DT);
            if (p->speed == 0.0f) p->yaw = yaw_target;
        } else {
            p->speed = asym_step_to(p->speed, speed_target * 0.4f, 1.5f * DT, 1.5f * DT);
            p->yaw = ease_angle(p->yaw, yaw_target);
        }
        break;
    }

    case ZM_SIDE_RUN:
        if (r > 0) { p->zmove = ZM_RUN; break; }
        if (r < 0) { start_back_walk(p, yaw_target); break; }
        if (p->speed < Z_SIDE_WALK_MIN && speed_target < Z_SIDE_WALK_SPEED) { p->zmove = ZM_SIDE_WALK; break; }
        // func_80840138: blend towards the side Link is moving to.
        if (speed_target > 0.0f) p->side_blend_target = (s16)(yaw_target - p->shape_yaw) < 0 ? 0.0f : 1.0f;
        if (abs_s16((s16)(yaw_target - p->yaw)) > 0x4000) {
            p->speed = step_to(p->speed, 0.0f, 3.0f * DT);
            if (p->speed == 0.0f) p->yaw = yaw_target;
        } else {
            p->speed = asym_step_to(p->speed, speed_target * 0.9f, MOVE_ACCEL * DT, 3.0f * DT);
            p->yaw = ease_angle(p->yaw, yaw_target);
        }
        break;

    case ZM_RUN:
        // func_8083C484: a sharp turn stops him first.
        if (abs_s16((s16)(p->yaw - yaw_target)) > SHARP_TURN) {
            p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
            if (p->speed != 0.0f) break;
            speed_target = 0.0f;
            yaw_target = p->yaw;
        }
        if (speed_target != 0.0f && r <= 0) { p->zmove = ZM_IDLE; break; }
        p->speed = asym_step_to(p->speed, speed_target, MOVE_ACCEL * DT, MOVE_DECEL * DT);
        p->yaw = step_angle(p->yaw, yaw_target, (int)(TURN_STEP * ANGLE_STEP_SCALE * DT));
        if (p->speed == 0.0f && speed_target == 0.0f) p->zmove = ZM_IDLE;
        break;

    case ZM_BACK_WALK:
        if (r >= 0) {
            // func_80841458: fast backwards running brakes; otherwise stop,
            // then side-walk, side-run or run forward.
            if (p->speed > Z_BACK_BRAKE_SPEED) {
                p->zmove = ZM_BACK_BRAKE;
                play_clip(p, LINK_ANIM_BACK_BRAKE, 1.0f, 0, 0);
                break;
            }
            if (speed_target != 0.0f) {
                p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
                if (p->speed != 0.0f) break;
                speed_target = 0.0f;
            }
            if (r != 0) p->zmove = ZM_RUN;
            else if (speed_target > Z_SIDE_RUN_SPEED) { p->zmove = ZM_SIDE_RUN; p->phase = 0.0f; }
            else p->zmove = ZM_SIDE_WALK;
        } else {
            // Backwards at up to 1.5x the target speed.
            p->speed = asym_step_to(p->speed, speed_target * 1.5f, 1.5f * DT, 2.0f * DT);
            p->yaw = ease_angle(p->yaw, yaw_target);
            if (speed_target == 0.0f && p->speed == 0.0f) p->zmove = ZM_IDLE;
        }
        break;

    case ZM_BACK_BRAKE: {
        const int done = advance_clip(p);
        p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
        if (p->speed == 0.0f) {
            p->yaw = p->shape_yaw;
            if (r > 0) {
                p->zmove = ZM_RUN;
            } else if (speed_target != 0.0f || done) {
                p->zmove = ZM_BACK_BRAKE_END;
                play_clip(p, LINK_ANIM_BACK_BRAKE_END, 1.0f, 0, 0);
            }
        }
        break;
    }

    case ZM_BACK_BRAKE_END:
        if (advance_clip(p)) p->zmove = ZM_IDLE;
        break;
    }
}

// Animation for the Z-targeting movement actions.
static void update_z_pose(Player *p)
{
    switch (p->zmove) {
    case ZM_IDLE:
        p->idle_frame += DT;
        if (p->idle_frame >= link_model_anim_frames(LINK_ANIM_WAIT)) p->idle_frame = 0.0f;
        set_pose(p, POSE_WAIT, -1, 1);
        break;
    case ZM_SIDE_WALK: {
        // Player_Action_80840DE4: played forwards or backwards by the side
        // Link moves to, at speed * MREG(95), over 29 frames.
        const float dir = (s16)(p->yaw - p->shape_yaw) >= 0 ? 1.0f : -1.0f;
        p->zframe += dir * p->speed * SIDE_WALK_RATE * LINK_ANIM_RATE * DT;
        while (p->zframe >= SIDE_WALK_FRAMES) p->zframe -= SIDE_WALK_FRAMES;
        while (p->zframe < 0.0f) p->zframe += SIDE_WALK_FRAMES;
        set_pose(p, POSE_SIDE_WALK, -1, 1);
        break;
    }
    case ZM_SIDE_RUN: {
        // func_80841860
        float rate = (SIDE_RUN_BASE + SIDE_RUN_PER_SPEED * p->speed) * ANGLE_STEP_SCALE;
        if (rate > 7.25f) rate = 7.25f;
        p->phase += rate * DT;
        while (p->phase >= WALK_ANIM_FRAMES) p->phase -= WALK_ANIM_FRAMES;
        p->side_blend = step_to(p->side_blend, p->side_blend_target, 0.3f * DT);
        set_pose(p, POSE_SIDE_RUN, -1, 1);
        break;
    }
    case ZM_BACK_WALK: {
        // func_80841138
        float rate = PHASE_BASE + PHASE_PER_SPEED * p->speed;
        if (p->speed > WALK_RUN_SPEED && RUN_BLEND_RATE * (p->speed - WALK_RUN_SPEED) >= 1.0f)
            rate = 1.2f + PHASE_PER_SPEED * (p->speed - WALK_RUN_SPEED);
        p->phase += rate * ANGLE_STEP_SCALE * DT;
        while (p->phase >= WALK_ANIM_FRAMES) p->phase -= WALK_ANIM_FRAMES;
        set_pose(p, POSE_BACK, -1, 1);
        break;
    }
    case ZM_RUN: {
        float rate = PHASE_BASE + PHASE_PER_SPEED * p->speed;
        if (p->speed > WALK_RUN_SPEED && RUN_BLEND_RATE * (p->speed - WALK_RUN_SPEED) >= 1.0f)
            rate = 1.2f + PHASE_PER_SPEED * (p->speed - WALK_RUN_SPEED);
        p->phase += rate * ANGLE_STEP_SCALE * DT;
        while (p->phase >= WALK_ANIM_FRAMES) p->phase -= WALK_ANIM_FRAMES;
        set_pose(p, p->speed > 0.0f ? POSE_MOVE : POSE_WAIT, -1, 1);
        break;
    }
    case ZM_BACK_BRAKE:
    case ZM_BACK_BRAKE_END:
        break;      // the brake clips (play_clip set the pose)
    }
}

// ---- Deku Shield -------------------------------------------------------------------

// Player_ActionHandler_11: R with nothing Z-targeted. The guard snaps up (the
// defense animation is started on its last frame, without a morph) and then
// holds in defense_wait.
static void start_shield(Player *p)
{
    p->state = PS_SHIELD;
    p->shield_stab = 0;
    p->zshield = 0;
    p->upper_rot[0] = p->upper_rot[1] = p->upper_rot[2] = 0;
    p->side_blend = p->side_blend_target = 0.0f;    // func_80833C3C
    play_clip(p, LINK_ANIM_DEFENSE_WAIT, 1.0f, 1, 0);
    p->morph = 0;
}

// Math_ScaledStepToS(&v, target, max(|target - v| * 0.25, min_step)), at 60 Hz.
static s16 shield_aim_step(s16 v, s16 target, int min_step)
{
    int step = (int)(abs_s16((s16)(target - v)) * 0.25f);
    if (step < min_step) step = min_step;
    step = (int)(step * ANGLE_STEP_SCALE * DT);
    return step_angle(v, target, step < 1 ? 1 : step);
}

// DO_ACTION_PUTAWAY: the sword (or a Deku Stick) is in hand and A would
// neither roll (that needs the D-pad forward) nor attack or jump (those need
// Z-targeting).
static int can_put_away(const Player *p, int stick_dir)
{
    return p->state == PS_GROUND && melee_held(p) && !p->parallel && stick_dir != 0;
}

// Player_ApproachZeroBinang, at 60 Hz.
static s16 approach_zero(s16 v)
{
    int step = (int)(abs_s16(v) * 0.1f);
    if (step < 400) step = 400;
    if (step > 4000) step = 4000;
    return step_angle(v, 0, (int)(step * ANGLE_STEP_SCALE * DT));
}

// Player_Action_80843188: stand behind the shield, aim it with the D-pad,
// stab with B if the sword is drawn, and lower it when R is let go.
static void update_shield(Player *p, s16 cam_yaw, u16 held, u16 down)
{
    p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);   // Player_DecelerateToZero
    if (advance_clip(p) && p->shield_stab) {
        // The stab is over: back to holding the guard.
        p->shield_stab = 0;
        play_clip(p, LINK_ANIM_DEFENSE_WAIT, 1.0f, 1, 0);
        p->morph = 0;
    }

    // Aim: the stick (here the D-pad at full tilt), rotated into Link's
    // frame, pitches the guard and turns the upper body.
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  dx -= 1;
    if (held & KEY_RIGHT) dx += 1;
    if (held & KEY_UP)    dy += 1;
    if (held & KEY_DOWN)  dy -= 1;
    const float aim_y = dy * STICK_FULL * SHIELD_AIM_PITCH;
    const float aim_x = dx * STICK_FULL * SHIELD_AIM_YAW;
    const float rel = angle_to_rad((s16)(p->shape_yaw - cam_yaw));
    int pitch = (int)(sinf(rel) * aim_x + aim_y * cosf(rel));
    const s16 yaw = (s16)(int)(aim_x * cosf(rel) - sinf(rel) * aim_y);
    if (pitch > SHIELD_PITCH_MAX) pitch = SHIELD_PITCH_MAX;
    p->upper_rot[0] = shield_aim_step(p->upper_rot[0], (s16)pitch, SHIELD_PITCH_STEP_MIN);
    p->upper_rot[1] = shield_aim_step(p->upper_rot[1], yaw, SHIELD_YAW_STEP_MIN);

    if (p->shield_stab) return;     // the stab plays out first
    // Player_ActionHandler_11 is checked again each frame: Z-targeting ends
    // the standing guard (the upper-body guard takes over once it is down).
    if ((held & KEY_R) && !p->ztarget) {
        if ((down & KEY_B) && p->sword_out) {
            // func_808428D8: stab from behind the shield.
            p->shield_stab = 1;
            play_clip(p, LINK_ANIM_DEFENSE_STAB, 1.0f, 0, 0);
            p->morph = 0;
        }
        return;
    }
    // R let go: lower the shield (the models go back at once, func_8008EC70).
    p->state = PS_SHIELD_END;
    play_clip(p, LINK_ANIM_DEFENSE_END, 1.0f, 0, 0);
    p->morph = 0;
}

// func_80834758 / func_80834B5C / func_80834894: R while Z-targeting raises
// the shield on the upper body only (waitR2defense or waitL2defense, held on
// its last frame), so Link keeps strafing; letting go plays it backwards.
static void update_z_shield(Player *p, u16 held)
{
    if (p->zshield == 0 && (held & KEY_R) && p->has_shield) {
        p->zshield_anim = p->side_blend < 0.5f ? LINK_ANIM_Z_DEFENSE_R : LINK_ANIM_Z_DEFENSE_L;
        p->zshield_frame = (float)(link_model_anim_frames(p->zshield_anim) - 1);
        p->zshield = 1;
    } else if (p->zshield == 1 && !(held & KEY_R)) {
        p->zshield = 2;
    }
    if (p->zshield == 2) {
        p->zshield_frame -= LINK_ANIM_RATE * DT;
        if (p->zshield_frame <= 0.0f) p->zshield = 0;
    }
}

static void update_ground(Player *p, s16 cam_yaw, u16 held, u16 down, int has_scene, float limit)
{
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  dx -= 1;
    if (held & KEY_RIGHT) dx += 1;
    if (held & KEY_UP)    dy += 1;
    if (held & KEY_DOWN)  dy -= 1;
    const int has_input = dx != 0 || dy != 0;
    const s16 yaw_target = cam_yaw + atan2_angle((float)-dx, (float)dy);
    const int turn = (int)(TURN_STEP * ANGLE_STEP_SCALE * DT);

    // Z-targeting: with nothing targeted (Parallel) keep facing forward and
    // strafe; locked on, turn to face the target and strafe around it.
    const int was_parallel = p->parallel;
    p->parallel = p->ztarget != 0;
    if (p->parallel && !was_parallel) {
        p->parallel_yaw = p->shape_yaw;
        // Already running: keep running (func_8083C858 picks the Z-targeting run).
        p->zmove = p->speed > 0.0f ? ZM_RUN : ZM_IDLE;
    }
    if (p->ztarget == 2) p->parallel_yaw = atan2_angle(p->focus[0] - p->x, p->focus[2] - p->z);
    if (p->state == PS_GROUND && p->parallel) update_z_shield(p, held);
    else p->zshield = 0;
    const int stick_dir = has_input ? (int)((u16)((s16)(yaw_target - p->shape_yaw) + 0x2000) >> 14) : -1;

    float speed_target = has_input ? speed_from_stick((held & KEY_Y) ? STICK_WALK : STICK_FULL) : 0.0f;

    if (p->state == PS_ROLL) {
        // Player_Action_Roll.
        p->roll_frame += ROLL_ANIM_SPEED * LINK_ANIM_RATE * DT;
        p->clip_frame = p->roll_frame;
        // OOT keeps the full speed only while the stick points forward
        // (unk_84B == 0); any other direction slows the roll to 3. The D-pad
        // only has 8 directions, so "forward" is the one nearest Link's
        // facing relative to the camera: holding it keeps the speed, and
        // adding left/right (or letting go) slows the roll down. Comparing
        // the snapped directions keeps camera lag from deciding the
        // diagonals, which sit exactly on OOT's 45-degree boundary.
        float roll_speed = speed_target * 1.5f;
        const s16 facing_rel = (s16)(p->shape_yaw - cam_yaw);
        const s16 forward_dir = (s16)((facing_rel + 0x1000) & 0xE000);
        const s16 input_dir = (s16)(((s16)(yaw_target - cam_yaw) + 0x1000) & 0xE000);
        if (roll_speed < ROLL_MIN_SPEED || !has_input || input_dir != forward_dir)
            roll_speed = ROLL_MIN_SPEED;
        p->speed = asym_step_to(p->speed, roll_speed, MOVE_ACCEL * DT, MOVE_DECEL * DT);
        p->yaw = step_angle(p->yaw, p->shape_yaw, turn);
        if (p->roll_frame >= ROLL_END_FRAME) {
            p->state = PS_GROUND;
            p->zmove = ZM_IDLE;
            set_pose(p, POSE_MOVE, -1, 1);
        }
    } else if ((held & KEY_R) && p->has_shield && !p->parallel) {
        // Player_ActionHandler_11: raise the shield.
        start_shield(p);
        return;
    } else if (((down & KEY_B) || ((down & KEY_X) && p->item == ITEM_DEKU_STICK && p->stick_held)) &&
               p->zshield != 1) {
        // Kokiri Sword: draw it if needed and slash (D_80854190 forward slash).
        // B swaps a Deku Stick for the sword; the stick's button swings the
        // stick (always the forward slash). Not while shielding
        // (Player_ActionHandler_7).
        p->state = PS_ATTACK;
        sfx_play(SFX_SWORD_SWING, 127, 64);
        if (++p->swing_count & 1) sfx_play(SFX_VO_ATTACK, 127, 64);
        if ((down & KEY_B) && !p->sword_out) sfx_play(SFX_SWORD_PICKOUT, 100, 64);
        if (down & KEY_B) {
            p->sword_out = 1;
            p->stick_held = 0;
        }
        p->combo_queued = 0;
        if (has_input && !p->parallel) p->shape_yaw = p->yaw = yaw_target;
        play_clip(p, LINK_ANIM_SLASH, 1.0f, 0, 0);
        return;
    } else if ((down & KEY_X) && p->item == ITEM_DEKU_STICK && p->zshield != 1) {
        // Take a Deku Stick out (it replaces the sword in hand).
        if (p->ammo[ITEM_DEKU_STICK] > 0) {
            p->stick_held = 1;
            p->sword_out = 0;
        }
    } else if ((down & KEY_X) && p->item == ITEM_SLINGSHOT && p->have[ITEM_SLINGSHOT] && p->zshield != 1 &&
               !p->indoors) {
        // func_80834380 / CAM_MODE_AIM_CHILD: the Slingshot comes out and
        // the view goes to Link's eyes, aimed where he faces.
        p->state = PS_AIM;
        sfx_play(SFX_SLING_DRAW, 110, 64);
        p->stick_held = 0;
        p->sword_out = 0;
        p->speed = 0.0f;
        p->aim_yaw = p->shape_yaw;
        p->aim_pitch = 0;
        p->aim_cooldown = 0;
        set_pose(p, POSE_WAIT, -1, 1);
        return;
    } else if ((down & KEY_X) && p->item == ITEM_OCARINA && p->zshield != 1) {
        // Player_ActionChange: Link stops and raises the ocarina
        // (link_normal_okarina_start, then Player_Action_8084E3C4).
        p->state = PS_OCARINA;
        p->ocarina_phase = 0;
        p->ocarina_done = 0;
        p->stick_held = 0;
        p->speed = 0.0f;
        play_clip(p, LINK_ANIM_OCARINA_START, ANIM_ADJUSTED, 0, 0);
        return;
    } else if ((down & KEY_X) && p->item == ITEM_DEKU_NUT && p->zshield != 1) {
        // func_8083C61C: throw a Deku Nut (outdoors, on the ground).
        if (p->ammo[ITEM_DEKU_NUT] > 0 && !p->indoors) {
            p->state = PS_THROW;
            p->stick_held = 0;
            p->nut_thrown = 0;
            if (has_input && !p->parallel) p->shape_yaw = p->yaw = yaw_target;
            play_clip(p, LINK_ANIM_THROW_NUT, 1.0f, 0, 0);
            return;
        }
    } else if ((down & KEY_A) && p->parallel && !p->indoors && stick_dir <= 0 && melee_held(p)) {
        // Player_ActionHandler_10: A while Z-targeting with the D-pad
        // forward or released and a weapon in hand is the jump attack.
        start_jump_slash(p, JUMP_SLASH_SPEED, JUMP_SLASH_VEL);
        return;
    } else if ((down & KEY_A) && p->parallel && !p->indoors && stick_dir > 0) {
        // Player_ActionHandler_10: side hop or backflip.
        start_hop(p, stick_dir);
        return;
    } else if ((down & KEY_A) && can_put_away(p, stick_dir) && p->putaway_cooldown == 0) {
        // Player_ActionHandler_Roll: no roll without the D-pad forward, so
        // A puts the sword (or the Deku Stick) away.
        p->sword_out = 0;
        p->stick_held = 0;
        p->putaway_cooldown = PUTAWAY_COOLDOWN;
    } else if ((down & KEY_A) && (has_input || p->parallel)) {
        // Player_TryRoll; while Z-targeting A also rolls with the D-pad
        // forward or released when no weapon is in hand.
        if (!has_input) p->yaw = p->shape_yaw;
        else if (p->speed == 0.0f || p->parallel) p->yaw = p->shape_yaw = yaw_target;
        start_roll(p);
    } else if (p->parallel) {
        update_z_move(p, has_input, yaw_target, held);
    } else if (!has_input) {
        p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
    } else if (p->speed == 0.0f) {
        p->yaw = yaw_target;
        if (!p->parallel) p->shape_yaw = yaw_target;
        p->speed = asym_step_to(p->speed, speed_target, MOVE_ACCEL * DT, MOVE_DECEL * DT);
    } else {
        const s16 diff = (s16)(p->yaw - yaw_target);
        if (!p->parallel && abs_s16(diff) > SHARP_TURN) {
            p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
            if (p->speed == 0.0f) p->yaw = p->shape_yaw = yaw_target;
        } else {
            p->speed = asym_step_to(p->speed, speed_target, MOVE_ACCEL * DT, MOVE_DECEL * DT);
            p->yaw = step_angle(p->yaw, yaw_target, p->parallel ? turn * 3 : turn);
        }
    }

    if (p->state == PS_ROLL) {
        // keep the roll's facing
    } else if (p->parallel && p->zmove == ZM_RUN) {
        // Player_UpdateShapeYaw with PLAYER_STATE2_5: face the way he runs.
        p->shape_yaw = step_angle(p->shape_yaw, p->yaw, turn);
    } else if (p->parallel) {
        // Face the locked-on actor, or the Parallel direction.
        p->shape_yaw = step_angle(p->shape_yaw, p->parallel_yaw, (int)(LOCK_ON_TURN * ANGLE_STEP_SCALE * DT));
    } else {
        p->shape_yaw = step_angle(p->shape_yaw, p->yaw, turn);
    }

    // Move.
    const float old_x = p->x, old_z = p->z;
    p->x += sinf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->z += cosf(angle_to_rad(p->yaw)) * p->speed * DT;

    if (has_scene) {
        SceneWall wall;
        scene_push_walls(&p->x, &p->z, p->y + WALL_HEIGHT, WALL_RADIUS, &wall);
        float fy;
        int blocked = 0;
        int found = scene_floor_height(p->x, p->z, p->y + STEP_UP, &fy);
        if (!found) {
            // Nothing low enough here: stay put (a tall step, or outside the map).
            p->x = old_x;
            p->z = old_z;
            blocked = 1;
            found = scene_floor_height(p->x, p->z, p->y + STEP_UP, &fy);
        }
        if (p->state == PS_GROUND && !p->parallel && check_ledges(p, &wall, blocked, has_input, down))
            return;
        if (found) {
            if (fy >= p->y - AUTO_JUMP_DROP) {
                p->y = fy;                  // follow slopes and small steps
            } else if (p->state == PS_GROUND) {
                // func_8083AA10: running off a ledge jumps; anything else falls.
                const int jump = p->speed > AUTO_JUMP_SPEED &&
                                 abs_s16((s16)(p->yaw - p->shape_yaw)) < 0x2000;
                if (!jump && p->y - fy > EDGE_HANG_DROP && !p->in_water) {
                    // func_8083A6AC: the edge he stepped off, behind him.
                    // With a ladder or vines below it he climbs down onto
                    // them; otherwise he catches the edge and hangs.
                    const float mx = p->x - old_x, mz = p->z - old_z;
                    const float ml = sqrtf(mx * mx + mz * mz);
                    SceneWall edge = { 0 };
                    if (ml > 0.0f && scene_find_climbable(p->x, p->y, p->z, WALL_RADIUS + 10.0f, &edge) &&
                        (mx * edge.nx + mz * edge.nz) / ml > 0.3f) {
                        // A ladder or vines going down from the edge (the
                        // game marks these with FLOOR_PROPERTY_6 / WALL_FLAG_3).
                        start_climb_down(p, &edge, p->y);
                        return;
                    }
                    float tx = p->x, tz = p->z;
                    scene_push_walls(&tx, &tz, p->y - 20.0f, WALL_RADIUS + 10.0f, &edge);
                    if (edge.hit && edge.max_y >= p->y - 8.0f && ml > 0.0f &&
                        (mx * edge.nx + mz * edge.nz) / ml > 0.3f) {
                        // Hang from the edge: stand WALL_RADIUS out from the
                        // face first, as when catching it in a fall.
                        p->x += edge.nx * (WALL_RADIUS - edge.dist);
                        p->z += edge.nz * (WALL_RADIUS - edge.dist);
                        start_hang(p, edge.nx, edge.nz, 0.0f);
                        return;
                    }
                }
                enter_air(p, jump);
                return;
            } else {
                enter_air(p, 0);            // rolled off an edge
                return;
            }
        }
    } else {
        if (p->x < -limit) p->x = -limit;
        if (p->x >  limit) p->x =  limit;
        if (p->z < -limit) p->z = -limit;
        if (p->z >  limit) p->z =  limit;
    }

    if (p->state != PS_GROUND) return;

    // Player_UpdateDoAction: "Put Away" is offered on A while the sword is
    // drawn, Link is not Z-targeting and the D-pad is not pushed forward,
    // but A only works once it has been offered for 20 frames.
    if (game_frame(p)) {
        if (can_put_away(p, stick_dir)) {
            if (p->putaway_cooldown > 0) p->putaway_cooldown--;
        } else {
            p->putaway_cooldown = PUTAWAY_COOLDOWN;
        }
    }

    // Animation timing (Z-targeting chooses its own in update_z_move).
    if (p->parallel) {
        update_z_pose(p);
    } else if (p->speed > 0.0f) {
        // func_8084029C: phase speed grows with movement speed.
        float rate = PHASE_BASE + PHASE_PER_SPEED * p->speed;
        if (p->speed > WALK_RUN_SPEED && RUN_BLEND_RATE * (p->speed - WALK_RUN_SPEED) >= 1.0f)
            rate = 1.2f + PHASE_PER_SPEED * (p->speed - WALK_RUN_SPEED);
        p->phase += rate * ANGLE_STEP_SCALE * DT;
        while (p->phase >= WALK_ANIM_FRAMES) p->phase -= WALK_ANIM_FRAMES;
        set_pose(p, POSE_MOVE, -1, 1);
    } else {
        p->idle_frame += DT;
        if (p->idle_frame >= link_model_anim_frames(LINK_ANIM_WAIT)) p->idle_frame = 0.0f;
        set_pose(p, POSE_WAIT, -1, 1);
    }
}

// A swing of the Deku Stick that reaches a wall breaks it (func_80842AC4):
// one stick is used up and Link's hand is empty again.
static void check_stick_break(Player *p, int has_scene)
{
    if (!p->stick_held || !has_scene || !game_frame(p)) return;
    if (p->clip != LINK_ANIM_SLASH && p->clip != LINK_ANIM_COMBO && p->clip != LINK_ANIM_JUMP_SLASH_HIT) return;
    float x = p->x + sinf(angle_to_rad(p->shape_yaw)) * STICK_REACH;
    float z = p->z + cosf(angle_to_rad(p->shape_yaw)) * STICK_REACH;
    SceneWall w;
    scene_push_walls(&x, &z, p->y + 25.0f, 6.0f, &w);
    if (!w.hit) return;
    if (p->ammo[ITEM_DEKU_STICK] > 0) p->ammo[ITEM_DEKU_STICK]--;
    sfx_play(SFX_STICK_BREAK, 127, 64);
    p->stick_held = 0;
    p->stick_broke = 1;
}

static void update_attack(Player *p, u16 down, int has_scene)
{
    p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
    if ((down & KEY_B) || (p->stick_held && (down & KEY_X))) p->combo_queued = 1;
    check_stick_break(p, has_scene);
    const int done = advance_clip(p);
    if (p->clip == LINK_ANIM_SLASH && done) {
        play_clip(p, p->combo_queued ? LINK_ANIM_COMBO : LINK_ANIM_SLASH_END, 1.0f, 0, 0);
        p->combo_queued = 0;
    } else if (p->clip == LINK_ANIM_SLASH_END && p->combo_queued && p->clip_frame < 4.0f) {
        play_clip(p, LINK_ANIM_COMBO, 1.0f, 0, 0);       // second press: combo finisher
        sfx_play(SFX_SWORD_SWING, 127, 64);
        sfx_play(SFX_VO_ATTACK, 127, 64);
        p->combo_queued = 0;
    } else if (p->clip == LINK_ANIM_COMBO && done) {
        play_clip(p, LINK_ANIM_COMBO_END, 1.0f, 0, 0);
    } else if (p->clip == LINK_ANIM_JUMP_SLASH_HIT && done) {
        // Player_Action_808502D0: power_jump_kiru_end for a one-handed weapon.
        play_clip(p, LINK_ANIM_JUMP_SLASH_END, ANIM_ADJUSTED, 0, 0);
    } else if (done) {
        enter_ground(p, 1);
    }
}

// ---- Taking damage ---------------------------------------------------------------

// The shield's collider is up: standing behind it, recoiling from a block,
// or raised on the upper body while Z-targeting (PLAYER_STATE1_SHIELDING).
static int shielding(const Player *p)
{
    return (p->state == PS_SHIELD && !p->shield_stab) || p->state == PS_SHIELD_HIT ||
           (p->state == PS_GROUND && p->zshield == 1);
}

// func_808382DC, AC_BOUNCED: the attack hit the shield. Link is pushed back
// and plays the guard's recoil (on the upper body while Z-targeting).
static void shield_bounce(Player *p)
{
    const int upper = p->state == PS_GROUND;
    sfx_play(SFX_SHIELD_REFLECT, 127, 64);
    fx_hit(FX_HIT_METAL, p->x + sinf(angle_to_rad(p->shape_yaw)) * 15.0f, p->y + 25.0f,
           p->z + cosf(angle_to_rad(p->shape_yaw)) * 15.0f);
    p->shield_hit_upper = upper;
    p->state = PS_SHIELD_HIT;
    p->speed = SHIELD_RECOIL_SPEED;
    p->yaw = p->shape_yaw;
    if (upper) {
        // func_80834BD4 plays anchor_defense_hit on the upper body.
        p->zshield = 1;
        p->zshield_anim = LINK_ANIM_Z_DEFENSE_HIT;
        p->zshield_frame = 0.0f;
        set_pose(p, POSE_WAIT, -1, 1);
    } else {
        p->shield_stab = 0;
        play_clip(p, LINK_ANIM_DEFENSE_HIT, 1.0f, 0, 0);
    }
}

// Player_Action_808435C4: the recoil plays out, then back to the guard.
static void update_shield_hit(Player *p, int has_scene, float limit, int has_input)
{
    p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
    if (slide_on_ground(p, has_scene, limit)) return;
    if (p->shield_hit_upper) {
        const float last = (float)(link_model_anim_frames(LINK_ANIM_Z_DEFENSE_HIT) - 1);
        p->zshield_frame += LINK_ANIM_RATE * DT;
        if (p->zshield_frame >= last || (has_input && p->zshield_frame >= last - 4.0f)) {
            // Back to Z-targeting with the guard held up (func_80834B5C).
            p->zshield_anim = p->side_blend < 0.5f ? LINK_ANIM_Z_DEFENSE_R : LINK_ANIM_Z_DEFENSE_L;
            p->zshield_frame = (float)(link_model_anim_frames(p->zshield_anim) - 1);
            p->state = PS_GROUND;
            p->zmove = ZM_IDLE;
        }
        return;
    }
    const int done = advance_clip(p);
    const float last = (float)(link_model_anim_frames(LINK_ANIM_DEFENSE_HIT) - 1);
    if (done || (has_input && p->clip_frame >= last - 4.0f)) {
        // Player_Action_80843188 again, the guard on its last frame.
        p->state = PS_SHIELD;
        p->shield_stab = 0;
        play_clip(p, LINK_ANIM_DEFENSE_WAIT, 1.0f, 1, 0);
    }
}

// A hit while hanging or climbing: let go first (func_80837B60).
static void let_go(Player *p)
{
    if (p->state == PS_HANG) {
        drop_from_hang(p);
    } else if (p->state == PS_CLIMB || p->state == PS_LEDGE) {
        if (p->clip_root_motion && !p->root_committed) commit_root_motion(p);
        p->y += p->y_visual;
        p->y_visual = 0.0f;
        p->x += p->wall_nx * 4.0f;
        p->z += p->wall_nz * 4.0f;
    }
}

// func_80837C0C: react to a hit coming from (from_x, from_z).
static void react_to_hit(Player *p, const PlayerHit *h)
{
    s16 rel = (s16)(atan2_angle(p->x - h->x, p->z - h->z) - p->shape_yaw);
    int anim;
    p->combo_queued = 0;
    p->shield_stab = 0;
    p->zshield = 0;
    p->hop = 0;
    p->jump_hold = 0;
    p->grab_jump = 0;
    p->land_stun = 0;
    if (p->state == PS_SWIM) {
        // Player_Action_8084E30C.
        p->swim = SW_HIT;
        p->speed = 4.0f;
        p->vel_y = 0.0f;
        anim = LINK_ANIM_SWIM_HIT;
    } else if (h->knockback || !p->grounded ||
               p->state == PS_HANG || p->state == PS_CLIMB || p->state == PS_LEDGE) {
        // Player_Action_8084377C: knocked off the feet.
        let_go(p);
        p->state = PS_KNOCKDOWN;
        p->hit_phase = 0;
        p->grounded = 0;
        p->fall_start_y = p->y;
        if (h->knockback == 1) {
            p->speed = HIT_SMALL_KB_SPEED;
            p->vel_y = HIT_SMALL_KB_VEL;
        } else if (h->knockback) {
            p->speed = h->knockback_speed;
            p->vel_y = h->knockback_vel_y;
        } else {
            p->speed = HIT_SPEED;
            p->vel_y = HIT_VEL_Y;
        }
        anim = abs_s16(rel) > 0x4000 ? LINK_ANIM_FRONT_DOWN_A : LINK_ANIM_BACK_DOWN_A;
    } else if (p->speed > HIT_RUN_SPEED && !p->hostile) {
        return;     // running: hurt, but no flinch (unk_890)
    } else {
        // Player_Action_8084370C: flinch (D_808544B0).
        p->state = PS_HIT;
        int i = 0;
        if (h->damage >= HIT_LARGE_DAMAGE) {
            p->speed = HIT_LARGE_SPEED;
            i += 4;
        }
        if (abs_s16(rel) <= 0x4000) i += 2;     // from behind
        if (p->hostile) i += 1;                 // locked onto an enemy
        anim = LINK_ANIM_HIT_SMALL_FRONT + i;
    }
    // Thrown away from the attacker, facing it when hit from the front.
    p->shape_yaw = (s16)(p->shape_yaw + rel);
    p->yaw = p->shape_yaw;
    if (abs_s16(rel) > 0x4000) p->shape_yaw = (s16)(p->shape_yaw + 0x8000);
    play_clip(p, anim, ANIM_ADJUSTED, 0, 0);
}

int player_hit(Player *p, const PlayerHit *h)
{
    if (p->state == PS_DEAD || p->health == 0) return PLAYER_HIT_IGNORED;
    if (h->blockable && shielding(p)) {
        // The shield faces where the upper body aims it.
        const s16 from = atan2_angle(h->x - p->x, h->z - p->z);
        if (abs_s16((s16)(from - (s16)(p->shape_yaw + p->upper_rot[1]))) < 0x4000) {
            shield_bounce(p);
            return PLAYER_HIT_BLOCKED;
        }
    }
    // Intangible: nothing reaches Link, except a large knockback.
    if (p->invincibility > 0 && h->knockback < 2) return PLAYER_HIT_IGNORED;
    if (take_damage(p, h->damage)) {
        // Out of health: no reaction; in the air he just falls
        // (func_80837B9C), and Player_UpdateCommon starts the death.
        if (p->state == PS_HANG || p->state == PS_CLIMB || p->state == PS_LEDGE) {
            let_go(p);
            enter_air(p, 0);
        }
        return PLAYER_HIT_DAMAGED;
    }
    set_intangible(p, HIT_INTANGIBLE);
    react_to_hit(p, h);
    return PLAYER_HIT_DAMAGED;
}

// func_80853080 / func_80839F30: back to standing after a hit; Link keeps
// facing the way he is (yaw = shape.rot.y), he does not turn round to the
// direction he was thrown in.
static void recover(Player *p)
{
    p->yaw = p->shape_yaw;
    enter_ground(p, 1);
}

// func_808382BC: kept intangible while knocked down.
static void keep_intangible(Player *p)
{
    if (p->invincibility >= 0 && p->invincibility < HIT_INTANGIBLE) p->invincibility = HIT_INTANGIBLE;
}

static void update_hit(Player *p, int has_scene, float limit, int has_input)
{
    p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
    if (slide_on_ground(p, has_scene, limit)) return;
    const int done = advance_clip(p);
    const float last = (float)(link_model_anim_frames(p->clip) - 1);
    if (done || (has_input && p->clip_frame >= last - INTERRUPT_FRAMES * ANIM_ADJUSTED))
        recover(p);
}

static void update_knockdown(Player *p, int has_scene, float limit, int has_input)
{
    keep_intangible(p);
    const int front = p->yaw != p->shape_yaw;
    if (p->hit_phase == 0) {
        // Flying back; he lands, slides, and lies down once the animation
        // is over.
        const int done = advance_clip(p) || p->clip_ended;
        if (air_step(p, has_scene, limit, GRAVITY) == 2) return;
        if (done && p->grounded) {
            p->hit_phase = 1;
            play_clip(p, front ? LINK_ANIM_FRONT_DOWN_B : LINK_ANIM_BACK_DOWN_B, 1.0f, 0, 0);
        }
    } else if (p->hit_phase == 1) {
        // Player_Action_80843954: lying down until he stops.
        p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
        if (air_step(p, has_scene, limit, GRAVITY) == 2) return;
        if ((advance_clip(p) || p->clip_ended) && p->speed == 0.0f && p->grounded) {
            p->hit_phase = 2;
            play_clip(p, front ? LINK_ANIM_FRONT_DOWN_WAKE : LINK_ANIM_BACK_DOWN_WAKE, ANIM_ADJUSTED, 0, 0);
            p->yaw = p->shape_yaw;
        }
    } else {
        // Player_Action_80843A38: getting up.
        const int done = advance_clip(p);
        const float last = (float)(link_model_anim_frames(p->clip) - 1);
        if (done || (has_input && p->clip_frame >= last - INTERRUPT_FRAMES))
            recover(p);
    }
}

// func_80836448: out of health. Collapses (and stays down) on the ground; in
// the water he sinks below the surface.
static void start_death(Player *p)
{
    const int swimming = p->state == PS_SWIM;
    p->state = PS_DEAD;
    p->dead_done = 0;
    p->zshield = 0;
    p->shield_stab = 0;
    p->hop = 0;
    p->swim_pitch = 0;
    play_clip(p, swimming ? LINK_ANIM_SWIM_DEATH : LINK_ANIM_DEATH, 1.0f, 0, 0);
}

// ---- Swimming ----------------------------------------------------------------------

// func_8084B000: buoyancy, once per game frame. Above FLOAT_DEPTH Link sinks
// back in; below it he rises, slowed by his downward speed.
static void swim_buoyancy(Player *p)
{
    if (!game_frame(p)) return;
    float limit = -5.0f;
    float threshold = FLOAT_DEPTH;
    float accel;
    if (p->vel_y < 0.0f) threshold += 1.0f;
    if (p->depth < threshold) {
        accel = -0.1f - (p->vel_y <= 0.0f ? 0.0f : p->vel_y * 0.5f);
    } else {
        limit = 2.0f;
        accel = (p->vel_y >= 0.0f ? 0.0f : p->vel_y * -0.3f) + 0.1f;
    }
    p->vel_y += accel;
    if ((p->vel_y - limit) * accel > 0.0f) p->vel_y = limit;
}

// func_8084AEEC: swimming speed only builds during the stroke (frames 10-20
// of the cycle) and drifts down otherwise.
static void swim_stroke(Player *p, float *v, float target, s16 yaw_target)
{
    const float max = RUN_SPEED_LIMIT * 0.8f;
    if (*v > max) *v = max;
    float f = p->clip_frame - 10.0f;
    if (f > 0.0f && f < 10.0f) {
        f *= 6.0f;
    } else {
        f = 0.0f;
        target = 0.0f;
    }
    *v = asym_step_to(*v, target * 0.8f, f * DT, (fabsf(*v) * 0.02f + 0.05f) * DT);
    p->yaw = step_angle(p->yaw, yaw_target, (int)(SWIM_TURN * ANGLE_STEP_SCALE * DT));
}

// func_8084B158: the stroke plays faster with speed; A or B kicks harder.
static void swim_anim_speed(Player *p, u16 down, float v)
{
    float speed = (down & (KEY_A | KEY_B)) ? 1.0f : 0.5f;
    speed *= v;
    if (speed < 1.0f) speed = 1.0f;
    p->clip_speed = speed;
}

// func_8083D36C: into deep water.
static void start_swim(Player *p)
{
    const int was_grounded = p->grounded;
    let_go(p);
    p->state = PS_SWIM;
    p->swim = SW_IDLE;
    p->grounded = 0;
    p->hop = 0;
    p->jump_hold = 0;
    p->grab_jump = 0;
    p->land_stun = 0;
    p->zshield = 0;
    p->shield_stab = 0;
    p->combo_queued = 0;
    p->swim_ledge_timer = 0;
    play_clip(p, was_grounded ? LINK_ANIM_WAIT_TO_SWIM : LINK_ANIM_LAND_TO_SWIM, 1.0f, 0, 0);
}

// Player_ActionHandler_12 while swimming: climb out onto a ledge just above
// the water (swim_15step_up).
static int swim_climb_out(Player *p, const SceneWall *w, int has_input, u16 down)
{
    if (!w->hit || !has_input || p->depth >= SWIM_CLIMB_DEPTH ||
        abs_s16((s16)(p->shape_yaw - atan2_angle(-w->nx, -w->nz))) >= 0x3000) {
        p->swim_ledge_timer = 0;
        return 0;
    }
    int found;
    const float fy = ledge_height(p->x - w->nx * (WALL_RADIUS + 10.0f), p->z - w->nz * (WALL_RADIUS + 10.0f),
                                  p->y + LEDGE_CHECK, &found);
    const float yd = fy - p->y;
    if (!found || yd < STEP_UP || yd > SWIM_CLIMB_MAX) {
        p->swim_ledge_timer = 0;
        return 0;
    }
    if (game_frame(p)) p->swim_ledge_timer++;
    if (p->swim_ledge_timer < 6 && !(down & KEY_A)) return 0;
    face_wall(p, w->nx, w->nz);
    p->state = PS_LEDGE;
    p->speed = 0.0f;
    p->vel_y = 0.0f;
    p->grounded = 1;
    p->swim_pitch = 0;
    p->x -= (WALL_RADIUS + 0.5f) * w->nx;
    p->z -= (WALL_RADIUS + 0.5f) * w->nz;
    p->y += yd;
    p->y_visual = -(yd - SWIM_CLIMB_RISE);
    play_clip(p, LINK_ANIM_SWIM_CLIMB_OUT, 1.0f, 0, 0);
    return 1;
}

// func_8083D12C: A dives from the surface; a rising dive breaks the surface.
static int swim_dive_check(Player *p, u16 down)
{
    if (p->swim != SW_DIVE && (down & KEY_A) && abs_s16(p->swim_pitch) < 12000) {
        p->swim = SW_DIVE;
        p->swim_phase = 0;
        p->swim_pitch = 0;
        p->vel_y = 0.0f;
        play_clip(p, LINK_ANIM_DIVE_START, 1.0f, 0, 0);
        return 1;
    }
    if (p->swim == SW_DIVE && p->vel_y > 0.0f && p->depth < SURFACE_DEPTH && p->swim_phase > 0) {
        p->swim = SW_SURFACE;
        play_clip(p, LINK_ANIM_DIVE_END, 1.0f, 0, 0);
        return 1;
    }
    return 0;
}

static void update_swim(Player *p, s16 cam_yaw, u16 held, u16 down, int has_scene, float limit)
{
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  dx -= 1;
    if (held & KEY_RIGHT) dx += 1;
    if (held & KEY_UP)    dy += 1;
    if (held & KEY_DOWN)  dy -= 1;
    const int has_input = dx || dy;
    // Player_GetMovementSpeedAndYaw (linear).
    const float target = has_input ? linear_speed((held & KEY_Y) ? STICK_WALK : STICK_FULL) : 0.0f;
    const s16 yaw_target = has_input ? (s16)(cam_yaw + atan2_angle((float)-dx, (float)dy)) : p->shape_yaw;
    int done;

    switch (p->swim) {
    case SW_IDLE:
        // The entry animation, then treading water.
        if (advance_clip(p) && p->clip != LINK_ANIM_SWIM_WAIT)
            play_clip(p, LINK_ANIM_SWIM_WAIT, 1.0f, 1, 0);
        swim_buoyancy(p);
        if (swim_dive_check(p, down)) break;
        if (target != 0.0f) {
            if (abs_s16((s16)(p->shape_yaw - yaw_target)) > 0x6000) {
                p->speed = step_to(p->speed, 0.0f, 1.0f * DT);
                if (p->speed != 0.0f) break;
            }
            // func_8084D574: swim off that way.
            p->swim = SW_MOVE;
            p->shape_yaw = p->yaw = yaw_target;
            play_clip(p, LINK_ANIM_SWIM, 1.0f, 1, 0);
        }
        swim_stroke(p, &p->speed, target, yaw_target);
        break;

    case SW_MOVE:
        swim_anim_speed(p, down, p->speed);
        advance_clip(p);
        swim_buoyancy(p);
        if (swim_dive_check(p, down)) break;
        if (target == 0.0f || abs_s16((s16)(p->shape_yaw - yaw_target)) > 0x6000) {
            p->swim = SW_IDLE;      // func_80838F18
            play_clip(p, LINK_ANIM_SWIM_WAIT, 1.0f, 1, 0);
        }
        swim_stroke(p, &p->speed, target, yaw_target);
        p->shape_yaw = p->yaw;
        break;

    case SW_DIVE:
        if (p->swim_phase == 0) {
            // Ducking under: the dive starts on frame 20; letting go of A
            // after frame 22 ends it early.
            const float before = p->clip_frame;
            done = advance_clip(p);
            if (before < 20.0f && p->clip_frame >= 20.0f) p->vel_y = -2.0f;
            if (done || (p->clip_frame >= 22.0f && !(held & KEY_A))) {
                // func_8083D330: swimming down.
                play_clip(p, LINK_ANIM_SWIM, 1.0f, 1, 0);
                p->swim_pitch = DIVE_PITCH;
                p->swim_phase = 1;
            }
            p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
        } else if (p->swim_phase == 1) {
            // Holding A keeps swimming down, as far as the dive depth.
            swim_anim_speed(p, down, fabsf(p->vel_y));
            advance_clip(p);
            p->swim_pitch = DIVE_PITCH;
            if ((held & KEY_A) && p->depth < DIVE_MAX_DEPTH && !p->grounded) {
                swim_stroke(p, &p->speed, target * 0.5f, yaw_target);
                const s16 keep = p->yaw;
                swim_stroke(p, &p->vel_y, -2.0f, p->yaw);
                p->yaw = keep;
            } else {
                p->swim_phase = 2;
                play_clip(p, LINK_ANIM_SWIM_WAIT, 1.0f, 1, 0);
            }
        } else if (p->swim_phase == 2) {
            // Floating; once the body has levelled out, swim back up.
            advance_clip(p);
            swim_buoyancy(p);
            if (p->swim_pitch < 10000) {
                p->swim_phase = 3;
                p->swim_depth = p->depth;
                play_clip(p, LINK_ANIM_SWIM, 1.0f, 1, 0);
            }
        } else if (!swim_dive_check(p, down)) {
            swim_anim_speed(p, down, fabsf(p->vel_y));
            advance_clip(p);
            p->swim_pitch = step_angle(p->swim_pitch, RISE_PITCH, (int)(800 * ANGLE_STEP_SCALE * DT));
            float rise = p->swim_depth * 0.018f + 4.0f;
            if (rise > 8.0f) rise = 8.0f;
            swim_stroke(p, &p->speed, target * 0.5f, yaw_target);
            const s16 keep = p->yaw;
            swim_stroke(p, &p->vel_y, rise, p->yaw);
            p->yaw = keep;
        }
        p->shape_yaw = p->yaw;
        break;

    case SW_SURFACE:
        // Player_Action_8084E1EC: a breath at the surface.
        swim_buoyancy(p);
        swim_stroke(p, &p->speed, 0.0f, p->shape_yaw);
        if (advance_clip(p)) {
            p->swim = SW_IDLE;
            play_clip(p, LINK_ANIM_SWIM_WAIT, 1.0f, 1, 0);
        }
        break;

    case SW_HIT:
        swim_buoyancy(p);
        swim_stroke(p, &p->speed, 0.0f, p->shape_yaw);
        if (advance_clip(p)) {
            p->swim = SW_IDLE;
            play_clip(p, LINK_ANIM_SWIM_WAIT, 1.0f, 1, 0);
        }
        break;
    }
    if (p->state != PS_SWIM) return;
    // Player_UpdateCommon levels the body out every frame (the dive's own
    // steering outweighs it while diving).
    p->swim_pitch = step_angle(p->swim_pitch, 0, (int)(400 * ANGLE_STEP_SCALE * DT));

    // Move: Link floats at the depth buoyancy holds him at; the floor stops
    // him sinking, and walls stop him (or let him climb out).
    p->x += sinf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->z += cosf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->y += p->vel_y * DT;
    if (has_scene) {
        SceneWall wall;
        scene_push_walls(&p->x, &p->z, p->y + WALL_HEIGHT, WALL_RADIUS, &wall);
        float fy;
        p->grounded = 0;
        if (scene_floor_height(p->x, p->z, p->y + STEP_UP, &fy) && p->y <= fy) {
            p->y = fy;
            if (p->vel_y < 0.0f) p->vel_y = 0.0f;
            p->grounded = 1;
        }
        if ((p->swim == SW_IDLE || p->swim == SW_MOVE) && swim_climb_out(p, &wall, has_input, down))
            return;
    } else {
        if (p->x < -limit) p->x = -limit;
        if (p->x >  limit) p->x =  limit;
        if (p->z < -limit) p->z = -limit;
        if (p->z >  limit) p->z =  limit;
    }
}

// ---- Deku Nuts ------------------------------------------------------------------

// Player_Action_8084E604: the nut leaves the hand on frame 3, then the end
// of the throw (light_bom_end, which the D-pad interrupts).
static void update_throw(Player *p, int has_input)
{
    p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
    const int done = advance_clip(p);
    if (p->clip == LINK_ANIM_THROW_NUT) {
        if (!p->nut_thrown && p->clip_frame >= NUT_RELEASE_FRAME) {
            p->nut_thrown = 1;
            if (p->ammo[ITEM_DEKU_NUT] > 0) p->ammo[ITEM_DEKU_NUT]--;
            // From Link's right hand, about chest high and in front.
            const float s = sinf(angle_to_rad(p->shape_yaw)), c = cosf(angle_to_rad(p->shape_yaw));
            p->throw_pos[0] = p->x + s * 12.0f - c * 6.0f;
            p->throw_pos[1] = p->y + 30.0f;
            p->throw_pos[2] = p->z + c * 12.0f + s * 6.0f;
            p->throw_request = 1;
        }
        if (done) play_clip(p, LINK_ANIM_THROW_NUT_END, 1.0f, 0, 0);
    } else if (done || has_input) {
        enter_ground(p, 1);
    }
}

// ---- Public -------------------------------------------------------------------

void player_init(Player *p, float x, float y, float z, s16 yaw)
{
    *p = (Player){ 0 };
    p->x = x; p->y = y; p->z = z;
    p->yaw = p->shape_yaw = yaw;
    p->safe_x = x; p->safe_y = y; p->safe_z = z; p->safe_yaw = yaw;
    p->state = PS_GROUND;
    p->grounded = 1;
    p->pose_kind = POSE_WAIT;
    p->pose_clip = -1;
    p->child_root_adjust = 1;
    p->has_shield = 1;
    p->health = p->health_capacity = START_HEALTH;
    p->ammo[ITEM_DEKU_STICK] = STICK_MAX;
    p->ammo[ITEM_DEKU_NUT] = NUT_MAX;
    p->ammo[ITEM_OCARINA] = 1;      // the Fairy Ocarina (Saria gives it; here Link starts with it)
    p->have[ITEM_DEKU_STICK] = p->have[ITEM_DEKU_NUT] = p->have[ITEM_OCARINA] = 1;
    p->have[ITEM_SLINGSHOT] = 0;    // in the Deku Tree's chest
    p->item = ITEM_DEKU_STICK;
    update_pose(p);
}

int player_damage_tint(const Player *p)
{
    // Player_Draw: while intangible, Link is fogged red with a far plane
    // swinging between 2000 and 6000 (about 16% to 50% red).
    if (p->invincibility <= 0) return 0;
    const float far = 4000.0f - cosf(angle_to_rad((s16)(p->flicker * 256))) * 2000.0f;
    return (int)(31.0f * 1000.0f / far);
}

// Keep moving on the ground at the current speed while an animation plays:
// the landings slow down to a stop (Player_DecelerateToZero), the jump-grab's
// crouch keeps pressing into the wall. Returns 1 if Link left the ground.
static int slide_on_ground(Player *p, int has_scene, float limit)
{
    if (p->state == PS_LAND) p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
    if (p->speed == 0.0f) return 0;
    const float old_x = p->x, old_z = p->z;
    p->x += sinf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->z += cosf(angle_to_rad(p->yaw)) * p->speed * DT;
    if (!has_scene) {
        if (p->x < -limit) p->x = -limit;
        if (p->x >  limit) p->x =  limit;
        if (p->z < -limit) p->z = -limit;
        if (p->z >  limit) p->z =  limit;
        return 0;
    }
    scene_push_walls(&p->x, &p->z, p->y + WALL_HEIGHT, WALL_RADIUS, NULL);
    float fy;
    if (!scene_floor_height(p->x, p->z, p->y + STEP_UP, &fy)) {
        p->x = old_x;               // a tall step, or outside the map
        p->z = old_z;
        return 0;
    }
    if (fy >= p->y - AUTO_JUMP_DROP) {
        p->y = fy;
        return 0;
    }
    enter_air(p, 0);                // slid off an edge
    return 1;
}

// ---- Sliding doors -------------------------------------------------------------

#define DOOR_WALK_SPEED 3.0f    // units per game frame through the door

void player_start_door(Player *p, s16 yaw, float to_x, float to_z)
{
    p->state = PS_DOOR;
    p->door_phase = 0;
    p->door_open = 0;
    p->door_done = 0;
    p->door_x = to_x;
    p->door_z = to_z;
    p->yaw = p->shape_yaw = yaw;
    p->speed = 0.0f;
    p->parallel = 0;
    set_pose(p, POSE_WAIT, -1, 1);
}

// Player_ActionHandler_1 then func_80845CA4: wait facing the door while it
// slides up, then walk through it (its wall is not pushed against meanwhile)
// to the point past it.
static void update_door(Player *p, int has_scene)
{
    if (p->door_phase == 0) {
        p->speed = 0.0f;
        set_pose(p, POSE_WAIT, -1, 1);
        if (p->door_open) p->door_phase = 1;
        return;
    }
    p->speed = step_to(p->speed, DOOR_WALK_SPEED, 1.0f * DT);
    const float dx = p->door_x - p->x, dz = p->door_z - p->z;
    const float dist = sqrtf(dx * dx + dz * dz), step = p->speed * DT;
    if (dist <= step) {
        p->x = p->door_x;
        p->z = p->door_z;
        p->door_done = 1;
        enter_ground(p, 1);
    } else {
        p->x += dx / dist * step;
        p->z += dz / dist * step;
    }
    float fy;
    if (has_scene && scene_floor_height(p->x, p->z, p->y + 18.0f, &fy)) p->y = fy;
    p->phase += (PHASE_BASE + PHASE_PER_SPEED * p->speed) * ANGLE_STEP_SCALE * DT;
    while (p->phase >= WALK_ANIM_FRAMES) p->phase -= WALK_ANIM_FRAMES;
    if (p->state == PS_DOOR) set_pose(p, POSE_MOVE, -1, 1);
}

// ---- Treasure chests and the Slingshot ------------------------------------------

void player_start_chest(Player *p, float x, float z, s16 yaw)
{
    p->state = PS_CHEST;
    p->x = x;
    p->z = z;
    p->yaw = p->shape_yaw = yaw;
    p->speed = 0.0f;
    p->parallel = 0;
    p->sword_out = 0;
    p->stick_held = 0;
    p->get_item_up = 0;
    p->get_item_done = 0;
    // The opening moves Link (ANIM_FLAG_UPDATE_XZ | UPDATE_Y): played with
    // root motion, committed when it ends.
    link_model_anim_root(LINK_ANIM_CHEST_OPEN, 0, p->climb_base);
    play_clip(p, LINK_ANIM_CHEST_OPEN, ANIM_ADJUSTED, 0, 1);
}

static void update_chest(Player *p)
{
    p->speed = 0.0f;
    if (p->state == PS_CHEST) {
        if (advance_clip(p)) {
            if (p->clip_root_motion && !p->root_committed) commit_root_motion(p);
            // Player_Action_8084E6D4: hold the item up (link_demo_get_itemA,
            // which stays on its last frame) while its text shows.
            p->state = PS_GET_ITEM;
            p->get_item_up = 1;
            sfx_play(SFX_GET_ITEM, 110, 64);
            play_clip(p, LINK_ANIM_GET_ITEM, ANIM_ADJUSTED, 0, 0);
        }
        return;
    }
    advance_clip(p);
    if (p->get_item_done) {
        // The animation has turned him round: he stays facing away from the chest.
        p->get_item_done = 0;
        p->yaw = p->shape_yaw = (s16)(p->shape_yaw + 0x8000);
        enter_ground(p, 0);
    }
}

#define AIM_TURN      (0x240 * ANGLE_STEP_SCALE)   // per game frame with the D-pad held (Y: a quarter)
#define AIM_PITCH_MAX 0x2C00
#define AIM_EYE_Y     40.0f                        // child Link's eyes above his feet
#define SHOT_COOLDOWN (10 * 3)                     // 60 Hz steps to pull the next seed back

void player_hands_point(const Player *p, float out[3])
{
    static const float origin[3] = { 0.0f, 0.0f, 0.0f };
    float l[3], r[3], wl[3], wr[3];
    link_model_limb_point(p->pose, p->child_root_adjust, p->upper_rot, LINK_LIMB_L_HAND, origin, l);
    link_model_limb_point(p->pose, p->child_root_adjust, p->upper_rot, LINK_LIMB_R_HAND, origin, r);
    model_to_world(p, l, wl);
    model_to_world(p, r, wr);
    for (int i = 0; i < 3; i++) out[i] = (wl[i] + wr[i]) * 0.5f;
}

void player_aim_ray(const Player *p, float eye[3], float dir[3])
{
    const float yaw = angle_to_rad(p->aim_yaw), pitch = angle_to_rad(p->aim_pitch);
    dir[0] = sinf(yaw) * cosf(pitch);
    dir[1] = sinf(pitch);
    dir[2] = cosf(yaw) * cosf(pitch);
    eye[0] = p->x + sinf(yaw) * 8.0f;
    eye[1] = p->y + AIM_EYE_Y;
    eye[2] = p->z + cosf(yaw) * 8.0f;
}

// Aiming in first person: the D-pad turns the view (Y held: finely), X
// shoots a seed while there are any, B or A puts the Slingshot away.
static void update_aim(Player *p, u16 held, u16 down)
{
    p->speed = 0.0f;
    const int turn = (int)(((held & KEY_Y) ? AIM_TURN / 4 : AIM_TURN) * DT);
    if (held & KEY_LEFT) p->aim_yaw = (s16)(p->aim_yaw + turn);
    if (held & KEY_RIGHT) p->aim_yaw = (s16)(p->aim_yaw - turn);
    int pitch = p->aim_pitch;
    if (held & KEY_UP) pitch += turn;
    if (held & KEY_DOWN) pitch -= turn;
    if (pitch > AIM_PITCH_MAX) pitch = AIM_PITCH_MAX;
    if (pitch < -AIM_PITCH_MAX) pitch = -AIM_PITCH_MAX;
    p->aim_pitch = (s16)pitch;
    p->yaw = p->shape_yaw = p->aim_yaw;
    if (p->aim_cooldown > 0) p->aim_cooldown--;
    if ((down & KEY_X) && p->aim_cooldown == 0 && p->ammo[ITEM_SLINGSHOT] > 0) {
        p->ammo[ITEM_SLINGSHOT]--;
        sfx_play(SFX_SLING_SHOT, 127, 64);
        p->shoot_request = 1;
        p->aim_cooldown = SHOT_COOLDOWN;
    }
    if (down & (KEY_B | KEY_A)) enter_ground(p, 1);
}

// ---- The burning Deku Stick -----------------------------------------------------

void player_light_stick(Player *p)
{
    // ObjSyokudai_Update: unlit it starts at 210; lit, it is topped up to 200.
    if (p->stick_fire == 0) p->stick_fire = 210;
    else if (p->stick_fire < 200) p->stick_fire = 200;
}

int player_stick_tip(const Player *p, float out[3])
{
    if (!p->stick_held) return 0;
    const float local[3] = { DEKU_STICK_LENGTH + 1200.0f, 500.0f, 0.0f };
    float m[3];
    link_model_limb_point(p->pose, p->child_root_adjust, p->upper_rot, LINK_LIMB_L_HAND, local, m);
    model_to_world(p, m, out);
    return 1;
}

// Player_UpdateBurningDekuStick: the flame burns down one game frame at a
// time; when it runs out the stick is used up. Water puts it out.
static void update_stick_fire(Player *p)
{
    if (!p->stick_held) {
        p->stick_fire = 0;
        return;
    }
    if (p->stick_fire == 0 || !game_frame(p)) return;
    if (p->in_water) {
        p->stick_fire = 0;
        return;
    }
    if (--p->stick_fire == 0) {
        if (p->ammo[ITEM_DEKU_STICK] > 0) p->ammo[ITEM_DEKU_STICK]--;
        p->stick_held = 0;
    }
}

void player_update(Player *p, s16 cam_yaw, u16 held, u16 down, int has_scene, float limit)
{
    p->frame_tick++;
    // Footsteps (the walk animations' sound frames, about one a step).
    if (p->state == PS_GROUND && p->grounded && !p->in_water && p->speed > 0.5f) {
        p->step_dist += p->speed * DT;
        if (p->step_dist >= 35.0f) {
            p->step_dist = 0.0f;
            sfx_play(SFX_STEP, p->speed > 3.0f ? 90 : 60, 64);
        }
    }
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  dx -= 1;
    if (held & KEY_RIGHT) dx += 1;
    if (held & KEY_UP)    dy += 1;
    if (held & KEY_DOWN)  dy -= 1;

    // SELECT puts the next item on the X button.
    if (down & KEY_SELECT) {
        for (int k = 1; k <= ITEM_COUNT; k++) {
            const int next = (p->item + k) % ITEM_COUNT;
            if (p->have[next]) {
                p->item = (PlayerItem)next;
                break;
            }
        }
    }
    if (p->stick_held && p->ammo[ITEM_DEKU_STICK] == 0) p->stick_held = 0;

    if (game_frame(p)) {
        // Player_UpdateCommon: the invincibility timer counts towards zero,
        // and the damage flicker advances while it is positive.
        if (p->invincibility < 0) p->invincibility++;
        else if (p->invincibility > 0) p->invincibility--;
        if (p->invincibility > 0) {
            const int step = 50 - p->invincibility;
            p->flicker += step < 8 ? 8 : step > 40 ? 40 : step;
        }
    }

    // Out of health: drop off ladders and ledges, then die on the ground or
    // in the water (Player_UpdateCommon, func_80836448).
    if (p->health == 0 && p->state != PS_DEAD) {
        if (p->state == PS_HANG || p->state == PS_CLIMB || p->state == PS_LEDGE) {
            let_go(p);
            enter_air(p, 0);
        } else if (p->state == PS_SWIM || (p->grounded && p->state != PS_AIR && p->state != PS_KNOCKDOWN &&
                                           p->state != PS_JUMP_SLASH)) {
            start_death(p);
        }
    }

    switch (p->state) {
    case PS_GROUND:
    case PS_ROLL:
        update_ground(p, cam_yaw, held, down, has_scene, limit);
        break;
    case PS_AIR:
        update_air(p, has_scene, limit, player_stick_direction(p, cam_yaw, held), down);
        break;
    case PS_LAND:
        if (p->land_stun) {
            // Stunned: play up to frame 8, hold it while the timer runs out
            // (one tick per game frame), then the rest of the landing plays.
            if (p->clip_frame < STUN_LANDING_FRAME) {
                advance_clip(p);
                if (p->clip_frame > STUN_LANDING_FRAME) p->clip_frame = STUN_LANDING_FRAME;
            } else if (game_frame(p)) {
                p->land_stun--;
            }
            break;
        }
        if (slide_on_ground(p, has_scene, limit)) break;
        if (advance_clip(p) || ((dx || dy) && p->clip_frame > 4.0f))
            enter_ground(p, 1);
        break;
    case PS_LEDGE: {
        if (p->clip == LINK_ANIM_JUMP_250_START) {
            // The jump-grab's crouch, still pressing against the wall.
            p->speed = 1.0f;
            const float before = p->clip_frame;
            advance_clip(p);
            if (slide_on_ground(p, has_scene, limit)) break;
            if (before < GRAB_JUMP_FRAME && p->clip_frame >= GRAB_JUMP_FRAME) {
                // func_80838940 with no new animation: the crouch plays on
                // through the jump.
                const float yd = p->ledge_yd < LEDGE_CHECK ? p->ledge_yd : LEDGE_CHECK;
                p->state = PS_AIR;
                p->grounded = 0;
                p->fall_start_y = p->y;
                p->vel_y = yd * GRAB_JUMP_VEL + 1.0f;
            }
            break;
        }
        const int done = advance_clip(p);
        // The model rises back to the ledge (150-unit steps of shape.yOffset).
        if (p->clip == LINK_ANIM_STEP_UP_100 || p->clip_frame > 5.0f)
            p->y_visual = step_to(p->y_visual, 0.0f, LEDGE_PULL_RATE * DT);
        if (done) enter_ground(p, 1);
        break;
    }
    case PS_HANG:
        // Player_Action_8084BBE4: the catch plays, then Link hangs (loop).
        if (advance_clip(p) && p->clip == LINK_ANIM_JUMP_CLIMB_HOLD)
            play_clip(p, LINK_ANIM_JUMP_CLIMB_WAIT, 1.0f, 1, 0);
        if (p->clip_frame >= 1.0f || p->clip != LINK_ANIM_JUMP_CLIMB_HOLD) p->hang_ready = 1;
        if (!p->hang_ready) break;
        if (dx || dy) {
            // Any direction climbs up (func_8083A9B8).
            p->state = PS_LEDGE;
            play_clip(p, LINK_ANIM_JUMP_CLIMB_UP, LEDGE_CLIMB_SPEED, 0, 0);
            p->morph = 0;
        } else if (down & KEY_A) {
            drop_from_hang(p);
        }
        break;
    case PS_CLIMB:
        update_climb(p, dx, dy, down);
        break;
    case PS_ATTACK:
        update_attack(p, down, has_scene);
        break;
    case PS_SHIELD_HIT:
        update_shield_hit(p, has_scene, limit, dx || dy);
        break;
    case PS_HIT:
        update_hit(p, has_scene, limit, dx || dy);
        break;
    case PS_KNOCKDOWN:
        update_knockdown(p, has_scene, limit, dx || dy);
        break;
    case PS_JUMP_SLASH:
        update_jump_slash(p, cam_yaw, held, has_scene, limit);
        break;
    case PS_SWIM:
        update_swim(p, cam_yaw, held, down, has_scene, limit);
        break;
    case PS_THROW:
        update_throw(p, dx || dy);
        break;
    case PS_DOOR:
        update_door(p, has_scene);
        break;
    case PS_CHEST:
    case PS_GET_ITEM:
        update_chest(p);
        break;
    case PS_AIM:
        update_aim(p, held, down);
        break;
    case PS_OCARINA:
        // Player_Action_8084E3C4: raise it, play (link_normal_okarina_swing)
        // until the ocarina is put away, then lower it.
        p->speed = 0.0f;
        if (p->ocarina_phase == 0) {
            if (advance_clip(p)) {
                p->ocarina_phase = 1;
                p->ocarina_request = 1;
                play_clip(p, LINK_ANIM_OCARINA_PLAY, ANIM_ADJUSTED, 1, 0);
            }
        } else if (p->ocarina_phase == 1) {
            advance_clip(p);
            if (p->ocarina_done) {
                p->ocarina_phase = 2;
                play_clip(p, LINK_ANIM_OCARINA_END, ANIM_ADJUSTED, 0, 0);
            }
        } else if (advance_clip(p)) {
            p->yaw = p->shape_yaw;
            enter_ground(p, 1);
        }
        break;
    case PS_DEAD:
        if (p->clip == LINK_ANIM_SWIM_DEATH) {
            // Player_Action_8084E368: sinking, still buoyed by the water.
            swim_buoyancy(p);
            swim_stroke(p, &p->speed, 0.0f, p->shape_yaw);
            p->y += p->vel_y * DT;
            float fy;
            if (has_scene && scene_floor_height(p->x, p->z, p->y + STEP_UP, &fy) && p->y < fy) {
                p->y = fy;
                p->vel_y = 0.0f;
            }
            if (advance_clip(p)) p->dead_done = 1;
        } else {
            p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
            if (p->clip_frame < DEATH_END_FRAME) {
                advance_clip(p);
                if (p->clip_frame >= DEATH_END_FRAME) {
                    p->clip_frame = DEATH_END_FRAME;
                    p->dead_done = 1;
                }
            }
        }
        break;
    case PS_SHIELD:
        update_shield(p, cam_yaw, held, down);
        break;
    case PS_SHIELD_END:
        // The idle action (func_8083A060) takes any input at once; R raises
        // the shield again.
        if (advance_clip(p) || dx || dy || (held & KEY_R) || down) {
            enter_ground(p, 1);
            update_ground(p, cam_yaw, held, down, has_scene, limit);
        }
        break;
    }
    // func_8083D53C: the water surface above Link's feet. Deep enough and
    // he swims; shallow enough again and he stands up.
    float surface;
    p->in_water = has_scene && scene_water_surface(p->x, p->z, &surface) && surface > p->y;
    p->depth = p->in_water ? surface - p->y : 0.0f;
    if (p->state == PS_SWIM) {
        if (p->depth < LEAVE_WATER_DEPTH) {
            // func_8083D0A8: out of the water.
            p->swim_pitch = 0;
            if (p->grounded) {
                p->speed = 0.0f;
                enter_ground(p, 1);
            } else {
                enter_air(p, 0);
            }
        }
    } else if (p->depth > SWIM_DEPTH && p->state != PS_LEDGE && p->state != PS_CLIMB &&
               p->state != PS_HANG && p->state != PS_DEAD) {
        start_swim(p);
    }

    if (p->state != PS_GROUND && p->state != PS_SHIELD_HIT) {
        p->zshield = 0;
        p->putaway_cooldown = PUTAWAY_COOLDOWN;
    }
    if (p->state != PS_SHIELD)
        for (int i = 0; i < 3; i++) p->upper_rot[i] = approach_zero(p->upper_rot[i]);

    if (game_frame(p))
        p->blink_face = link_blink_update(&p->blink);
    update_stick_fire(p);
    update_pose(p);
    update_weapon(p);
    if (game_frame(p)) update_body_cylinder(p);
    skeleton_build_walk_pose(&p->rig, p->phase * (2.0f * PI / WALK_ANIM_FRAMES), p->speed > 0.0f);
}

// A point in Link's model space (model units) in the world.
static void model_to_world(const Player *p, const float m[3], float out[3])
{
    const float s = sinf(angle_to_rad(p->shape_yaw)), c = cosf(angle_to_rad(p->shape_yaw));
    out[0] = p->x + (m[0] * c + m[2] * s) * 0.01f;
    out[1] = p->y + p->y_visual + m[1] * 0.01f;
    out[2] = p->z + (-m[0] * s + m[2] * c) * 0.01f;
}

// Player_Action_808502D0 / func_8084285C: the blade is "out" (meleeWeaponState
// > 0) between each attack's first and last active frame (D_80854190), and
// from frame 7 of the jump attack's leap (Player_Action_80844AF4).
static int weapon_frames(const Player *p, int *jump)
{
    *jump = 0;
    if (p->state == PS_JUMP_SLASH) {
        *jump = 1;
        return p->clip_frame >= 7.0f;
    }
    if (p->state != PS_ATTACK) return 0;
    const float f = p->clip_frame;
    switch (p->clip) {
    case LINK_ANIM_SLASH: return f >= 1.0f && f <= 4.0f;
    case LINK_ANIM_COMBO: return f <= 5.0f;
    case LINK_ANIM_JUMP_SLASH_HIT: *jump = 1; return f >= 1.0f && f <= 2.0f;
    }
    return 0;
}

// Player_CalcMeleeWeaponTipPositions and Player_UpdateMeleeWeaponInfo: the two
// quads run from the left hand along the blade, crossed, and sweep from the
// last step's position to this one's.
static void update_weapon(Player *p)
{
    int jump;
    p->weapon.active = melee_held(p) && weapon_frames(p, &jump);
    if (!p->weapon.active) {
        p->weapon_prev_valid = 0;
        return;
    }
    p->weapon.dmg = p->stick_held ? (jump ? PLAYER_DMG_JUMP_MASTER : PLAYER_DMG_DEKU_STICK)
                                  : (jump ? PLAYER_DMG_JUMP_KOKIRI : PLAYER_DMG_SLASH_KOKIRI);
    const float tip = (p->stick_held ? DEKU_STICK_LENGTH : KOKIRI_SWORD_LENGTH) + 1200.0f;
    const float local[2][2][3] = {
        { { tip, -400.0f, 1000.0f }, { 0.0f, 1400.0f, -1000.0f } },
        { { tip, 1400.0f, -1000.0f }, { 0.0f, -400.0f, 1000.0f } },
    };
    for (int q = 0; q < 2; q++) {
        float now[2][3];
        for (int k = 0; k < 2; k++) {
            float m[3];
            link_model_limb_point(p->pose, p->child_root_adjust, p->upper_rot, LINK_LIMB_L_HAND, local[q][k], m);
            model_to_world(p, m, now[k]);
        }
        if (!p->weapon_prev_valid)
            for (int k = 0; k < 2; k++)
                for (int i = 0; i < 3; i++) p->weapon_prev[q][k][i] = now[k][i];
        for (int i = 0; i < 3; i++) {
            p->weapon.quad[q][0][i] = p->weapon_prev[q][0][i];
            p->weapon.quad[q][1][i] = p->weapon_prev[q][1][i];
            p->weapon.quad[q][2][i] = now[0][i];
            p->weapon.quad[q][3][i] = now[1][i];
            p->weapon_prev[q][0][i] = now[0][i];
            p->weapon_prev[q][1][i] = now[1][i];
        }
    }
    p->weapon_prev_valid = 1;
}

// Player_UpdateCommon: the body cylinder runs from the feet to 10 above the
// head, 80% as tall while shielding.
static void update_body_cylinder(Player *p)
{
    static const float origin[3] = { 0.0f, 0.0f, 0.0f };
    float m[3], w[3];
    link_model_limb_point(p->pose, p->child_root_adjust, p->upper_rot, LINK_LIMB_HEAD, origin, m);
    model_to_world(p, m, w);
    float height = w[1] + BODY_HEAD_MARGIN - p->y;
    if (height < 10.0f) height = 10.0f;
    if (shielding(p)) height *= 0.8f;
    p->body_top = p->y + height;
}

int player_stick_direction(const Player *p, s16 cam_yaw, u16 held)
{
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  dx -= 1;
    if (held & KEY_RIGHT) dx += 1;
    if (held & KEY_UP)    dy += 1;
    if (held & KEY_DOWN)  dy -= 1;
    if (!dx && !dy) return -1;
    const s16 yaw = cam_yaw + atan2_angle((float)-dx, (float)dy);
    return (int)((u16)((s16)(yaw - p->shape_yaw) + 0x2000) >> 14);
}

u32 player_link_groups(const Player *p)
{
    // gPlayerModelTypes and Player_SetModelsForHoldingShield: with the sword
    // drawn, or while shielding, the shield is in the right fist; otherwise
    // it hangs on the back over the sheathed sword.
    const int shielding = p->state == PS_SHIELD || p->state == PS_SHIELD_HIT || p->zshield == 1;
    const int in_hand = p->has_shield && (p->sword_out || shielding);
    // A Deku Stick (PLAYER_MODELGROUP_10) closes both hands, the stick in
    // the left.
    u32 g = LINK_GROUP_BIT(ALWAYS);
    g |= p->sword_out ? LINK_GROUP_BIT(LEFT_FIST_SWORD) :
         p->stick_held ? LINK_GROUP_BIT(LEFT_FIST_STICK) : LINK_GROUP_BIT(LEFT_HAND);
    if (p->state == PS_OCARINA)     // PLAYER_MODELTYPE_RH_OCARINA
        g |= LINK_GROUP_BIT(RIGHT_HAND_OCARINA);
    else
        g |= in_hand ? LINK_GROUP_BIT(RIGHT_FIST_SHIELD) :
             p->stick_held ? LINK_GROUP_BIT(RIGHT_FIST) : LINK_GROUP_BIT(RIGHT_HAND);
    if (p->sword_out) g |= LINK_GROUP_BIT(BACK_EMPTY);
    else if (p->has_shield && !shielding) g |= LINK_GROUP_BIT(BACK_SHIELD_SWORD);
    else g |= LINK_GROUP_BIT(BACK_SWORD);
    return g;
}

const char *player_state_name(const Player *p)
{
    switch (p->state) {
    case PS_GROUND:
        if (p->zshield == 1) return "Z-target shield";
        if (p->ztarget == 2) return p->speed > 0.0f ? "lock-on move" : "lock-on";
        if (p->parallel) return p->speed > 0.0f ? "Z-target move" : "Z-target";
        if (p->stick_held) return p->speed == 0.0f ? "wait (stick)" : "run (stick)";
        return p->speed == 0.0f ? "wait" : p->speed > WALK_RUN_SPEED ? "run" : "walk";
    case PS_ROLL: return "roll";
    case PS_AIR:
        if (p->hop) return p->hop == 2 ? "backflip" : "side hop";
        return p->vel_y > 0.0f ? "jump" : "fall";
    case PS_LAND: return p->land_stun ? "land (stunned)" : "land";
    case PS_HANG: return "hang from ledge";
    case PS_LEDGE: return "climb ledge";
    case PS_CLIMB: return p->climb_vines ? "vines" : "ladder";
    case PS_ATTACK: return "sword";
    case PS_SHIELD: return p->shield_stab ? "shield stab" : "shield";
    case PS_SHIELD_END: return "lower shield";
    case PS_SHIELD_HIT: return "shield block";
    case PS_HIT: return "hit";
    case PS_KNOCKDOWN: return p->hit_phase == 0 ? "knocked down" : p->hit_phase == 1 ? "down" : "get up";
    case PS_DEAD: return "dead";
    case PS_JUMP_SLASH: return "jump attack";
    case PS_SWIM:
        switch (p->swim) {
        case SW_IDLE: return "swim (tread)";
        case SW_MOVE: return "swim";
        case SW_DIVE: return "dive";
        case SW_SURFACE: return "surface";
        case SW_HIT: return "swim (hit)";
        }
        return "swim";
    case PS_THROW: return "throw Deku Nut";
    case PS_OCARINA: return "ocarina";
    case PS_DOOR: return "door";
    case PS_CHEST: return "chest";
    case PS_GET_ITEM: return "get item";
    case PS_AIM: return "aim";
    }
    return "";
}
