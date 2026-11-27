// SPDX-License-Identifier: CC0-1.0
// Child Link's player controls. See player.h.
//
// Values are taken from the decompilation's documentation of z_player.c,
// z_player_lib.c and child Link's sAgeProperties, converted from OOT's 20 Hz
// game frame to this prototype's 60 Hz steps (per-frame steps x 1/3).
#include <math.h>
#include "player.h"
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
#define CHILD_ROOT_SCALE 0.64f
#define CHILD_UNK_08     (11.0f / 17.0f)
#define LEDGE_PULL_RATE  1.5f   // Math_StepToF(&shape.yOffset, 0, 150) per frame
#define LEDGE_CLIMB_SPEED 1.3f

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
#define SHEATHE_FRAMES   60     // approximation: sheathe after 3 s without attacking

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

static void update_pose(Player *p)
{
    s16 target[LINK_ANIM_STRIDE];
    if (p->pose_kind == POSE_CLIP) {
        link_model_sample(p->clip, frame_fx(p->clip_frame), target);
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
        const int anim = p->sword_out ? LINK_ANIM_SIDE_WALK : LINK_ANIM_SIDE_WALK_FREE;
        link_model_sample(anim, frame_fx(p->zframe), target);
    } else if (p->pose_kind == POSE_SIDE_RUN) {
        // func_80841860: the right and left side runs at phase * 16/29,
        // blended by side_blend.
        s16 left[LINK_ANIM_STRIDE];
        const float f = p->phase * (16.0f / WALK_ANIM_FRAMES);
        link_model_sample(LINK_ANIM_SIDE_RUN_R, frame_fx(f), target);
        link_model_sample(LINK_ANIM_SIDE_RUN_L, frame_fx(f), left);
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
        link_model_sample(LINK_ANIM_WALK, frame_fx(p->phase), target);
        link_model_sample(LINK_ANIM_RUN, frame_fx(p->phase * (RUN_ANIM_FRAMES / WALK_ANIM_FRAMES)), run);
        const float w = RUN_BLEND_RATE * (p->speed - WALK_RUN_SPEED);
        if (w > 0.0f) link_model_blend(target, run, w >= 1.0f ? 256 : (int)(w * 256.0f), target);
    } else {
        link_model_sample(LINK_ANIM_WAIT, frame_fx(p->idle_frame), target);
    }

    if (p->morph > 0) {
        p->morph--;
        link_model_blend(target, p->morph_from, (p->morph * 256) / MORPH_VBLANKS, p->pose);
    } else {
        for (int i = 0; i < LINK_ANIM_STRIDE; i++) p->pose[i] = target[i];
    }
    p->child_root_adjust = !(p->pose_kind == POSE_CLIP && p->clip_root_motion);
}

// ---- State changes ------------------------------------------------------------

static void enter_ground(Player *p, int morph)
{
    p->state = PS_GROUND;
    p->grounded = 1;
    p->vel_y = 0.0f;
    p->y_visual = 0.0f;
    p->hop = 0;
    p->zmove = ZM_IDLE;
    set_pose(p, p->speed > 0.0f ? POSE_MOVE : POSE_WAIT, -1, morph);
}

// func_8083A4A8 (automatic jump) or a plain fall when leaving the ground.
static void enter_air(Player *p, int jump)
{
    p->state = PS_AIR;
    p->grounded = 0;
    p->fall_start_y = p->y;
    if (jump) {
        const s16 diff = (s16)(p->yaw - p->shape_yaw);
        const int run_jump = abs_s16(diff) < 0x1000 && p->speed > 4.0f;
        p->vel_y = p->speed > JUMP_FULL_SPEED ? JUMP_VEL_FULL : JUMP_VEL_BASE + JUMP_VEL_PER_SPEED * p->speed;
        play_clip(p, run_jump ? LINK_ANIM_RUN_JUMP : LINK_ANIM_JUMP, 1.0f, 0, 0);
    } else {
        p->vel_y = 0.0f;
        play_clip(p, LINK_ANIM_FALL, 1.0f, 1, 0);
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
        // Approximation: the jump-and-grab is shown as the grab's pull-up.
        anim = LINK_ANIM_JUMP_CLIMB_UP;
        rise = 37.4f;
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

// Floor height for ledge checks: raycast down from y_top at (x, z).
static float ledge_height(float x, float z, float y_top, int *found)
{
    float fy = 0.0f;
    *found = scene_floor_height(x, z, y_top, &fy);
    return fy;
}

// ---- Per-state updates ------------------------------------------------------------

static void update_climb(Player *p, int dx, int dy)
{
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

static void update_air(Player *p, int has_scene, float limit)
{
    if (advance_clip(p) && (p->clip == LINK_ANIM_RUN_JUMP || p->clip == LINK_ANIM_JUMP))
        play_clip(p, LINK_ANIM_FALL, 1.0f, 1, 0);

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
    if (has_scene) {
        scene_push_walls(&p->x, &p->z, p->y + WALL_HEIGHT, WALL_RADIUS, NULL);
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
        p->grounded = 1;
        p->vel_y = 0.0f;
        if (p->hop) {
            // The hop's own landing (D_80853D4C, not locked onto an enemy).
            // Approximation: the speed stops at once (the game's idle action
            // brakes it within a frame or two).
            static const int ends[4] = { 0, LINK_ANIM_HOP_LEFT_END, LINK_ANIM_BACKFLIP_END, LINK_ANIM_HOP_RIGHT_END };
            const int end = ends[p->hop];
            p->hop = 0;
            p->speed = 0.0f;
            p->state = PS_LAND;
            play_clip(p, end, 1.0f, 0, 0);
        } else if (p->speed > 0.5f && fall < HARD_LANDING) {
            enter_ground(p, 1);             // keep running
        } else {
            p->speed = 0.0f;
            p->state = PS_LAND;
            play_clip(p, fall >= HARD_LANDING ? LINK_ANIM_LANDING : LINK_ANIM_SHORT_LANDING, 1.0f, 0, 0);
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
            play_clip(p, LINK_ANIM_JUMP, 1.0f, 0, 0);
            return 1;
        }
    } else if (yd <= LEDGE_CHECK) {
        if (p->ledge_timer >= 6 || (down & KEY_A)) {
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
    } else if (down & KEY_B) {
        // Kokiri Sword: draw it if needed and slash (D_80854190 forward slash).
        p->state = PS_ATTACK;
        p->sword_out = 1;
        p->sheathe_timer = SHEATHE_FRAMES;
        p->combo_queued = 0;
        if (has_input && !p->parallel) p->shape_yaw = p->yaw = yaw_target;
        play_clip(p, LINK_ANIM_SLASH, 1.0f, 0, 0);
        return;
    } else if ((down & KEY_A) && p->parallel && !p->indoors && stick_dir > 0) {
        // Player_ActionHandler_10: side hop or backflip.
        start_hop(p, stick_dir);
        return;
    } else if ((down & KEY_A) && (has_input || p->parallel)) {
        // Player_TryRoll; while Z-targeting A also rolls with the D-pad
        // forward or released (the jump attack is not implemented yet).
        p->state = PS_ROLL;
        p->roll_frame = 0.0f;
        if (!has_input) p->yaw = p->shape_yaw;
        else if (p->speed == 0.0f || p->parallel) p->yaw = p->shape_yaw = yaw_target;
        p->clip = LINK_ANIM_ROLL;
        p->clip_speed = ROLL_ANIM_SPEED;
        p->clip_root_motion = 0;
        p->clip_ended = 0;
        p->clip_loop = 0;
        p->clip_frame = 0.0f;
        set_pose(p, POSE_CLIP, LINK_ANIM_ROLL, 1);
        p->parallel = 0;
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

    // Sheathe the sword after a while without attacking.
    if (p->sword_out && !p->parallel && game_frame(p) && --p->sheathe_timer <= 0)
        p->sword_out = 0;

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

static void update_attack(Player *p, u16 down)
{
    p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
    if (down & KEY_B) p->combo_queued = 1;
    const int done = advance_clip(p);
    if (p->clip == LINK_ANIM_SLASH && done) {
        play_clip(p, p->combo_queued ? LINK_ANIM_COMBO : LINK_ANIM_SLASH_END, 1.0f, 0, 0);
        p->combo_queued = 0;
    } else if (p->clip == LINK_ANIM_SLASH_END && p->combo_queued && p->clip_frame < 4.0f) {
        play_clip(p, LINK_ANIM_COMBO, 1.0f, 0, 0);       // second press: combo finisher
        p->combo_queued = 0;
    } else if (p->clip == LINK_ANIM_COMBO && done) {
        play_clip(p, LINK_ANIM_COMBO_END, 1.0f, 0, 0);
    } else if (done) {
        p->sheathe_timer = SHEATHE_FRAMES;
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
    update_pose(p);
}

void player_update(Player *p, s16 cam_yaw, u16 held, u16 down, int has_scene, float limit)
{
    p->frame_tick++;
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  dx -= 1;
    if (held & KEY_RIGHT) dx += 1;
    if (held & KEY_UP)    dy += 1;
    if (held & KEY_DOWN)  dy -= 1;

    switch (p->state) {
    case PS_GROUND:
    case PS_ROLL:
        update_ground(p, cam_yaw, held, down, has_scene, limit);
        break;
    case PS_AIR:
        update_air(p, has_scene, limit);
        break;
    case PS_LAND:
        if (advance_clip(p) || ((dx || dy) && p->clip_frame > 4.0f))
            enter_ground(p, 1);
        break;
    case PS_LEDGE: {
        const int done = advance_clip(p);
        // The model rises back to the ledge (150-unit steps of shape.yOffset).
        if (p->clip == LINK_ANIM_STEP_UP_100 || p->clip_frame > 5.0f)
            p->y_visual = step_to(p->y_visual, 0.0f, LEDGE_PULL_RATE * DT);
        if (done) enter_ground(p, 1);
        break;
    }
    case PS_CLIMB:
        update_climb(p, dx, dy);
        break;
    case PS_ATTACK:
        update_attack(p, down);
        break;
    }

    if (game_frame(p))
        p->blink_face = link_blink_update(&p->blink);
    update_pose(p);
    skeleton_build_walk_pose(&p->rig, p->phase * (2.0f * PI / WALK_ANIM_FRAMES), p->speed > 0.0f);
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
    return p->sword_out ? LINK_GROUPS_SWORD_OUT : LINK_GROUPS_SHEATHED;
}

const char *player_state_name(const Player *p)
{
    switch (p->state) {
    case PS_GROUND:
        if (p->ztarget == 2) return p->speed > 0.0f ? "lock-on move" : "lock-on";
        if (p->parallel) return p->speed > 0.0f ? "Z-target move" : "Z-target";
        return p->speed == 0.0f ? "wait" : p->speed > WALK_RUN_SPEED ? "run" : "walk";
    case PS_ROLL: return "roll";
    case PS_AIR:
        if (p->hop) return p->hop == 2 ? "backflip" : "side hop";
        return p->vel_y > 0.0f ? "jump" : "fall";
    case PS_LAND: return "land";
    case PS_LEDGE: return "climb ledge";
    case PS_CLIMB: return p->climb_vines ? "vines" : "ladder";
    case PS_ATTACK: return "sword";
    }
    return "";
}
