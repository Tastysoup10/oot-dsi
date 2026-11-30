// SPDX-License-Identifier: CC0-1.0
// Gohma (BossGoma). See boss.h.
//
// The fight follows the decompilation (z_boss_goma.c), per 20 Hz game frame:
//   - on the ceiling she walks to the middle of the room and lays three eggs
//     (the larvae are foe.c's EnGoma); once Link has beaten them she drops to
//     the floor. A Slingshot seed in her eye while it is red (when she gets
//     ready to lay) brings her crashing down, stunned.
//   - on the floor she stalks Link; close by she rears up, her eye red, and
//     strikes. A seed (or a Deku Nut) in the red eye stuns her, and then the
//     sword hurts her. Recovered, she runs off, climbs the wall to the
//     ceiling and starts again.
//   - she shuts her eye when Link fires unless it is red.
// The game's cutscenes (her entrance, her death) are shortened to their
// moves, without the camera work; the title card is not shown.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "boss.h"
#include "enemy.h"
#include "foe.h"
#include "gxlist.h"
#include "music.h"
#include "projectile.h"
#include "scene.h"
#include "text.h"
#include "dungeon.h"
#include "sfx.h"
#include "fx.h"

#if __has_include("boss_model.h")
#include "boss_model.h"
#define BOSS_PRESENT 1
#else
#define BOSS_PRESENT 0
#endif

#if BOSS_PRESENT

#define PI 3.14159265358979323846f
#define OOT_TO_DS (100.0f / 4096.0f)
#define LIMB_DONE 255
#define ANIM_RATE 1.5f              // SkelAnime_Update at 20 Hz
#define STRIDE ((BOSS_LIMB_COUNT + 1) * 3)
#define FLOOR_Y (-640.0f)
#define CEILING_Y (-300.0f)
#define CENTER_X (-150.0f)          // roomCenter
#define CENTER_Z (-350.0f)
#define WARP_X 0.0f                 // DoorWarp1, WARP_DUNGEON_CHILD
#define WARP_Z 0.0f
#define HEART_X 141.0f              // ItemBHeart
#define HEART_Z (-84.0f)
#define TEXT_HEART_CONTAINER 0x00C6
#define LINK_RADIUS 12.0f

// Limbs (BOSSGOMA_LIMB_* - 1).
enum {
    L_EYE = 4, L_TAIL4 = 10, L_TAIL3 = 11, L_TAIL2 = 12, L_TAIL1 = 13, L_R_FEET_BACK = 20, L_R_FEET = 21,
    L_R_SHIN = 22, L_R_THIGH_SHELL = 28, L_LID_BOTTOM_ROOT2 = 31, L_LID_TOP_ROOT2 = 34, L_IRIS_ROOT2 = 37,
    L_IRIS = 38, L_L_ANTENNA_CLAW = 56, L_R_ANTENNA_CLAW = 63, L_L_FEET_BACK = 72, L_L_FEET = 73, L_L_SHIN = 74,
    L_L_THIGH_SHELL = 80,
};
// Collider spheres (sColliderJntSphElementsInit; element 0 is the eye).
static const struct { u8 limb; s16 z; u8 r; } spheres[] = {
    { L_EYE, 1200, 20 }, { L_TAIL4, 0, 20 }, { L_TAIL3, 0, 15 }, { L_TAIL2, 0, 12 }, { L_TAIL1, 0, 25 },
    { L_R_FEET, 0, 30 }, { L_R_SHIN, 0, 15 }, { L_R_THIGH_SHELL, 0, 15 }, { L_L_ANTENNA_CLAW, 0, 20 },
    { L_R_ANTENNA_CLAW, 0, 20 }, { L_L_FEET, 0, 30 }, { L_L_SHIN, 0, 15 }, { L_L_THIGH_SHELL, 0, 15 },
};
#define SPHERE_COUNT ((int)(sizeof(spheres) / sizeof(spheres[0])))

// Animations (convert_boss.py ANIMS).
enum {
    A_WALK, A_WALK_CROUCHED, A_IDLE_CROUCHED, A_HANG, A_LAND, A_CRASH, A_STUNNED, A_PREPARE_ATTACK, A_STAND,
    A_ATTACK, A_REST_AFTER_ATTACK, A_RECOVER_AFTER_ATTACK, A_DAMAGE, A_DEATH, A_CLIMB, A_PREPARE_EGGS,
    A_LAY_EGGS, A_EYE_ROLL, A_INITIAL_LANDING,
};

typedef enum {
    G_ENCOUNTER, G_DEFEATED, G_FLOOR_ATTACK_POSTURE, G_FLOOR_PREPARE_ATTACK, G_FLOOR_ATTACK, G_FLOOR_DAMAGED,
    G_FLOOR_LAND_STRUCK_DOWN, G_FLOOR_LAND, G_FLOOR_STUNNED, G_FALL_JUMP, G_FALL_STRUCK_DOWN,
    G_CEILING_SPAWN, G_CEILING_PREPARE_SPAWN, G_FLOOR_IDLE, G_CEILING_IDLE, G_FLOOR_MAIN, G_WALL_CLIMB,
    G_CEILING_MOVE_TO_CENTER, G_GONE,
} Action;

enum { EYE_FOLLOW_BONUS_IFRAMES, EYE_FOLLOW_NO_IFRAMES, EYE_NO_FOLLOW_NO_IFRAMES };
enum { VIS_DEFAULT, VIS_RED, VIS_DEFEATED, VIS_STUNNED, VIS_HIT };

typedef struct {
    float pos[3], rot_x, rot_y;
} View;

static struct {
    int present;                // in her chamber
    Action action;
    int state;                  // actionState
    float pos[3], speed, vel_y, gravity;
    s16 rot_x, rot_y, move_yaw; // shape.rot.x, shape.rot.y (= world.rot.y once acted), world.rot.y
    int anim, anim_loop;
    float frame, anim_speed;
    int next, timer, patience, eye_closed, invincible, frame_count, spawn_timer, sfx_faint;
    int children[3];
    int tail_timer[4];
    float tail_scale[4];
    s16 lid_bottom, lid_top, iris_x, iris_y;
    float iris_sx, iris_sy;
    int eye_state, visual, health, disable_logic, no_move, wall_hit;
    s16 wall_yaw;
    float main_env[3], eye_env[3];
    int shot_recent;
    float limb_pos[BOSS_LIMB_COUNT][3];   // world positions of the limbs (after the last game frame)
    float eye_pos[3];
    // After the fight.
    int warp_on, heart_on, heart_taken, warp_taken, death_timer;
    float heart_y, heart_vel;
    s16 heart_rot;
    int fade_out;               // frames of fading away at the end
    View prev, cur;
} g;

static int defeated;            // Flags_GetClear for her room (kept for the session)
static int heart_taken_ever;
static int texture_names[BOSS_TEXTURE_COUNT];
static u32 **part_lists[BOSS_PART_COUNT];
static int step_tick, warp_used;
static u8 ambient_r = 128, ambient_g = 128, ambient_b = 128;

// ---- Model -----------------------------------------------------------------------

static inline u32 pack_normal(int x, int y, int z)
{
    return (u32)((x * 4) & 0x3FF) | ((u32)((y * 4) & 0x3FF) << 10) | ((u32)((z * 4) & 0x3FF) << 20);
}

// The part's triangles at the current matrix (no matrix restores: the limb's
// matrix is the current one as the skeleton is walked).
static u32 *build_list(const LinkVertex *vertices, const LinkBatch *batch)
{
    GxList l;
    if (!gx_list_init(&l, batch->count * 6 + 4)) return NULL;
    gx_cmd1(&l, GX_BEGIN_VTXS, GL_TRIANGLES);
    const LinkVertex *v = &vertices[batch->first];
    for (int i = 0; i < batch->count; i++, v++) {
        if (batch->texture >= 0) gx_cmd1(&l, GX_TEXCOORD, ((u32)(u16)v->v << 16) | (u16)v->u);
        if (batch->lit) gx_cmd1(&l, GX_NORMAL, pack_normal(v->a, v->b, v->c));
        else gx_cmd1(&l, GX_COLOR, RGB15(v->a >> 3, v->b >> 3, v->c >> 3));
        gx_vertex(&l, v->x, v->y, v->z);
    }
    return gx_list_finish(&l);
}

int boss_available(void) { return 1; }

void boss_set_ambient(u8 r, u8 g_, u8 b) { ambient_r = r; ambient_g = g_; ambient_b = b; }

int boss_textures_load(void)
{
    glGenTextures(BOSS_TEXTURE_COUNT, texture_names);
    for (int i = 0; i < BOSS_TEXTURE_COUNT; i++) {
        const LinkTexture *t = &boss_textures[i];
        glBindTexture(0, texture_names[i]);
        if (!glTexImage2D(0, 0, GL_RGBA, t->width, t->height, 0, TEXGEN_TEXCOORD, t->pixels)) return 0;
    }
    glBindTexture(0, 0);
    return 1;
}

void boss_textures_unload(void) { glDeleteTextures(BOSS_TEXTURE_COUNT, texture_names); }

int boss_init(void)
{
    if (!boss_textures_load()) return 0;
    for (int p = 0; p < BOSS_PART_COUNT; p++) {
        const BossPart *bp = &boss_parts[p];
        if (!(part_lists[p] = malloc(sizeof(u32 *) * (bp->batch_count ? bp->batch_count : 1)))) return 0;
        for (int b = 0; b < bp->batch_count; b++)
            if (!(part_lists[p][b] = build_list(bp->vertices, &bp->batches[b]))) return 0;
    }
    return 1;
}

// ---- Helpers ---------------------------------------------------------------------

static float sin_s(s16 a) { return sinf(a * (PI / 32768.0f)); }
static float cos_s(s16 a) { return cosf(a * (PI / 32768.0f)); }
static s16 yaw_to(const float a[3], float x, float z) { return (s16)(atan2f(x - a[0], z - a[2]) * (32768.0f / PI)); }
static float dist_xz(const float a[3], float x, float z) { const float dx = x - a[0], dz = z - a[2]; return sqrtf(dx * dx + dz * dz); }

static float step_to(float v, float target, float step)
{
    if (v < target) return v + step < target ? v + step : target;
    return v - step > target ? v - step : target;
}

// Math_ApproachF: a fraction of the way, at most `max`.
static float approach_f(float v, float target, float scale, float max)
{
    float d = (target - v) * scale;
    if (d > max) d = max;
    if (d < -max) d = -max;
    return v + d;
}

static void approach_s(s16 *v, s16 target, int scale, int max)
{
    int d = (s16)(target - *v) / scale;
    if (d > max) d = max;
    if (d < -max) d = -max;
    *v = (s16)(*v + d);
}

static int anim_last(int anim) { return boss_anims[anim].frames - 1; }

static void play(int anim, float speed, int loop, float start)
{
    g.anim = anim;
    g.anim_speed = speed;
    g.anim_loop = loop;
    g.frame = start;
}

static void update_anim(void)
{
    const float last = (float)anim_last(g.anim);
    g.frame += g.anim_speed * ANIM_RATE;
    if (g.anim_loop) {
        while (last > 0.0f && g.frame >= last) g.frame -= last;
        while (last > 0.0f && g.frame < 0.0f) g.frame += last;
    } else {
        if (g.frame > last) g.frame = last;
        if (g.frame < 0.0f) g.frame = 0.0f;
    }
}

// Animation_OnFrame: the frame was passed during the last update.
static int on_frame(float f)
{
    const float before = g.frame - g.anim_speed * ANIM_RATE;
    if (g.anim_speed >= 0.0f) return (before < f && g.frame >= f) || (g.frame == f && before == f && f == 0.0f);
    return before > f && g.frame <= f;
}

static int anim_ended(void) { return !g.anim_loop && g.frame >= (float)anim_last(g.anim); }

static void sample(s16 *pose)
{
    const BossAnim *a = &boss_anims[g.anim];
    int f0 = (int)g.frame;
    if (f0 < 0) f0 = 0;
    if (f0 >= a->frames) f0 = a->frames - 1;
    const int f1 = f0 + 1 < a->frames ? f0 + 1 : (g.anim_loop ? 0 : f0);
    const int t = (int)((g.frame - (int)g.frame) * 256.0f);
    for (int i = 0; i < STRIDE; i++) {
        const int idx = a->joints[i];
        if (idx < a->static_max) { pose[i] = a->data[idx]; continue; }
        const s16 v0 = a->data[idx + f0], v1 = a->data[idx + f1];
        pose[i] = i < 3 ? (s16)(v0 + (((v1 - v0) * t) >> 8)) : (s16)(v0 + (((s16)(v1 - v0) * t) >> 8));
    }
}

// ---- Where her limbs are (for the colliders) ---------------------------------------
//
// Fixed point (the ARM9 has no FPU): rotations in 4096ths, translations in
// model units, worked out in her model space and turned into world positions
// only for the limbs the colliders use.

typedef struct { s32 m[3][4]; } FMtx;

// M = M * R(axis): only the two columns the rotation mixes change.
static void fmtx_rot(FMtx *m, int axis, s16 angle)
{
    if (!angle) return;
    const s32 s = sinLerp(angle >> 1), c = cosLerp(angle >> 1);
    const int a = (axis + 1) % 3, b = (axis + 2) % 3;
    for (int i = 0; i < 3; i++) {
        const s32 ma = m->m[i][a], mb = m->m[i][b];
        m->m[i][a] = (s32)(((s64)ma * c + (s64)mb * s) >> 12);
        m->m[i][b] = (s32)(((s64)mb * c - (s64)ma * s) >> 12);
    }
}

static void fmtx_translate(FMtx *m, s32 x, s32 y, s32 z)
{
    for (int i = 0; i < 3; i++)
        m->m[i][3] += (s32)(((s64)m->m[i][0] * x + (s64)m->m[i][1] * y + (s64)m->m[i][2] * z) >> 12);
}

static void limb_rot_adjust(int limb, s16 *rot)
{
    // BossGoma_OverrideLimbDraw's eyelid and iris turns.
    if (limb == L_LID_BOTTOM_ROOT2) rot[0] = (s16)(rot[0] + g.lid_bottom);
    else if (limb == L_LID_TOP_ROOT2) rot[0] = (s16)(rot[0] + g.lid_top);
    else if (limb == L_IRIS_ROOT2) { rot[0] = (s16)(rot[0] + g.iris_x); rot[1] = (s16)(rot[1] + g.iris_y); }
}

static s32 model_pos[BOSS_LIMB_COUNT][3];   // limb origins in her model space
static s32 model_eye[3];

static void walk_positions(int limb, const FMtx *parent, const s16 *pose)
{
    while (limb != LIMB_DONE) {
        const BossLimb *l = &boss_limbs[limb];
        FMtx m = *parent;
        if (limb == 0) fmtx_translate(&m, pose[0], pose[1], pose[2]);
        else fmtx_translate(&m, l->x, l->y, l->z);
        s16 rot[3] = { pose[3 + limb * 3], pose[4 + limb * 3], pose[5 + limb * 3] };
        limb_rot_adjust(limb, rot);
        fmtx_rot(&m, 2, rot[2]);
        fmtx_rot(&m, 1, rot[1]);
        fmtx_rot(&m, 0, rot[0]);
        for (int i = 0; i < 3; i++) model_pos[limb][i] = m.m[i][3];
        if (limb == L_EYE)      // the eye sphere's centre, (0, 0, 1200) in the eye's space
            for (int i = 0; i < 3; i++) model_eye[i] = m.m[i][3] + ((m.m[i][2] * 1200) >> 12);
        if (l->child != LIMB_DONE) walk_positions(l->child, &m, pose);
        limb = l->sibling;
    }
}

// Model space to world: Actor_Draw's translate (with shape.yOffset 4000 *
// scale 0.01) and rotate Y then X, scale 0.01, after BossGoma_Draw's
// (0, -4000, 0).
static void to_world(const s32 in[3], float out[3])
{
    const float x = in[0] * 0.01f, y = (in[1] - 4000) * 0.01f, z = in[2] * 0.01f;
    const float sx = sin_s(g.rot_x), cx = cos_s(g.rot_x), sy = sin_s(g.rot_y), cy = cos_s(g.rot_y);
    // Rx then Ry.
    const float y1 = y * cx - z * sx, z1 = y * sx + z * cx;
    out[0] = g.pos[0] + x * cy + z1 * sy;
    out[1] = g.pos[1] + 40.0f + y1;
    out[2] = g.pos[2] - x * sy + z1 * cy;
}

static void update_positions(void)
{
    s16 pose[STRIDE];
    sample(pose);
    FMtx m;
    memset(&m, 0, sizeof(m));
    m.m[0][0] = m.m[1][1] = m.m[2][2] = 4096;
    walk_positions(0, &m, pose);
    for (int i = 0; i < SPHERE_COUNT; i++) to_world(model_pos[spheres[i].limb], g.limb_pos[spheres[i].limb]);
    to_world(model_eye, g.eye_pos);
}

// ---- Setups (BossGoma_Setup*) ------------------------------------------------------

static void setup_floor_idle(void)
{
    g.next = 20 + (rand() % 30);
    play(A_IDLE_CROUCHED, 1.0f, 1, 0.0f);
    g.action = G_FLOOR_IDLE;
}

static void setup_ceiling_idle(void)
{
    g.next = 20 + (rand() % 30);
    play(A_HANG, 1.0f, 1, 0.0f);
    g.action = G_CEILING_IDLE;
}

static void setup_fall(Action a)
{
    play(a == G_FALL_JUMP ? A_LAND : A_CRASH, 1.0f, 0, 0.0f);
    g.anim_speed = 0.0f;            // held on its first frame until landing
    g.action = a;
    g.speed = 0.0f;
    g.vel_y = 0.0f;
    g.gravity = -2.0f;
}

static void setup_ceiling_move_to_center(void)
{
    play(A_WALK, 1.0f, 1, 0.0f);
    g.action = G_CEILING_MOVE_TO_CENTER;
    g.speed = g.vel_y = g.gravity = 0.0f;
    g.next = 30 + (rand() % 60);
}

static void setup_floor_main(void)
{
    play(A_WALK_CROUCHED, 1.0f, 1, 0.0f);
    g.action = G_FLOOR_MAIN;
    g.next = 70 + (rand() % 110);
}

static void setup_floor_stunned(void)
{
    play(A_STUNNED, 1.0f, 1, 0.0f);
    g.action = G_FLOOR_STUNNED;
}

static void setup_defeated(void)
{
    sfx_play_at(SFX_GOHMA_DEAD, g.pos[0], g.pos[1], g.pos[2]);
    play(A_DEATH, 1.0f, 0, 0.0f);
    g.action = G_DEFEATED;
    g.disable_logic = 1;
    g.next = 1200;
    g.state = 0;
    g.speed = 0.0f;
    music_play(MUSIC_SONG_NONE);
}

// ---- Actions ---------------------------------------------------------------------

static void ceiling_movement(float target_speed, int to_center)
{
    update_anim();
    g.speed = approach_f(g.speed, target_speed, 0.5f, 2.0f);
    if (to_center) {
        const float c[3] = { CENTER_X, 0.0f, CENTER_Z };
        approach_s(&g.move_yaw, (s16)(yaw_to(g.pos, c[0], c[2]) + 0x8000), 3, 0x3E8);
        (void)c;
    }
}

static void spawn_child(int i)
{
    const float *t = g.limb_pos[L_TAIL4];
    foe_spawn_larva(i, t[0], t[1] - 50.0f, t[2], (s16)(i * (0x10000 / 3)), scene_room());
    g.children[i] = 1;
}

static void act(Player *p)
{
    const s16 to_link = yaw_to(g.pos, p->x, p->z);
    const float xz = dist_xz(g.pos, p->x, p->z);
    switch (g.action) {
    case G_ENCOUNTER:
        // BossGoma_Encounter, without its camera: she waits on the ceiling
        // until Link has come in, opens her eye, runs across the ceiling and
        // drops in front of him; the music starts as she lands.
        switch (g.state) {
        case 0:
            update_anim();
            if (fabsf(p->x - 150.0f) < 60.0f && fabsf(p->z - 350.0f) < 60.0f) {
                g.state = 4;
                play(A_EYE_ROLL, 1.0f, 0, 0.0f);
                g.pos[0] = CENTER_X;
                g.pos[1] = -320.0f;
                g.pos[2] = CENTER_Z;
                g.next = 50;
            }
            break;
        case 4:
            update_anim();
            if (g.next <= 40 && anim_ended()) {
                g.state = 5;
                play(A_WALK, 2.0f, 1, 0.0f);
                g.next = 30;
            }
            break;
        case 5:
            update_anim();
            g.speed = approach_f(g.speed, 5.0f, 0.5f, 2.0f);
            approach_s(&g.move_yaw, to_link, 3, 0x7D0);
            if (g.next == 0) {
                g.state = 9;
                play(A_INITIAL_LANDING, 1.0f, 0, 0.0f);
                g.anim_speed = 0.0f;
                g.speed = 0.0f;
                g.gravity = -2.0f;
            }
            break;
        case 9:
            approach_s(&g.rot_x, 0, 2, 0xBB8);
            approach_s(&g.move_yaw, to_link, 2, 0x7D0);
            if (g.pos[1] <= FLOOR_Y + 0.5f) {
                g.state = 130;
                play(A_INITIAL_LANDING, 1.0f, 0, 0.0f);
                g.next = 15;
            }
            break;
        case 130:
            update_anim();
            if (on_frame(40.0f)) { music_play(MUSIC_SONG_BOSS); sfx_play_at(SFX_GOHMA_CRY, g.pos[0], g.pos[1], g.pos[2]); }
            if (anim_ended()) {
                g.state = 140;
                play(A_STAND, 1.0f, 1, 0.0f);
                g.next = 20;
            }
            break;
        case 140:
            update_anim();
            if (g.next == 0) { g.next = 30; g.state = 150; }
            break;
        case 150:
            update_anim();
            if (g.next == 0) {
                setup_floor_main();
                g.patience = 200;
                g.disable_logic = 0;
            }
            break;
        }
        break;
    case G_DEFEATED:
        // Her death throes, then she fades away; the blue warp and her
        // heart container appear (BossGoma_Defeated, shortened).
        update_anim();
        g.visual = VIS_DEFEATED;
        if (g.state == 0 && anim_ended()) { g.state = 1; g.fade_out = 40; }
        if (g.state == 1 && (g.fade_out % 8) == 0)
            fx_enemy_death(g.pos[0] + (rand() % 160) - 80, g.pos[1] + 40.0f, g.pos[2] + (rand() % 160) - 80);
        if (g.state == 1 && --g.fade_out <= 0) {
            g.action = G_GONE;
            defeated = 1;
            g.warp_on = 1;
            g.heart_on = !heart_taken_ever;
            g.heart_y = FLOOR_Y + 60.0f;
            dungeon_set_room_cleared(scene_room());
        }
        break;
    case G_FLOOR_ATTACK_POSTURE:
        update_anim();
        g.speed = step_to(g.speed, 0.0f, 2.0f);
        if (g.frame >= 19.333f && g.frame <= 30.0f) approach_s(&g.move_yaw, to_link, 3, 0xBB8);
        if (anim_ended()) {
            if (xz < 250.0f) { play(A_STAND, 1.0f, 1, 0.0f); g.action = G_FLOOR_PREPARE_ATTACK; g.next = 0; }
            else setup_floor_main();
        }
        g.eye_state = EYE_FOLLOW_NO_IFRAMES;
        g.visual = VIS_RED;
        break;
    case G_FLOOR_PREPARE_ATTACK:
        update_anim();
        if (g.next == 0) { play(A_ATTACK, 1.0f, 0, 0.0f); g.action = G_FLOOR_ATTACK; g.state = 0; g.next = 0; }
        g.eye_state = EYE_FOLLOW_NO_IFRAMES;
        g.visual = VIS_RED;
        break;
    case G_FLOOR_ATTACK:
        update_anim();
        if (g.state == 0) {
            if (anim_ended()) {
                g.state = 1;
                play(A_REST_AFTER_ATTACK, 1.0f, 1, 0.0f);
                if (g.next == 0) g.timer = (rand() % 30) + 30;
            }
        } else if (g.state == 1) {
            if (g.timer == 0) { g.state = 2; play(A_RECOVER_AFTER_ATTACK, 1.0f, 0, 0.0f); }
        } else if (anim_ended()) {
            setup_floor_idle();
        }
        g.eye_state = EYE_FOLLOW_NO_IFRAMES;
        g.visual = VIS_RED;
        break;
    case G_FLOOR_DAMAGED:
        update_anim();
        if (anim_ended()) { setup_floor_stunned(); g.patience = 0; }
        g.eye_state = EYE_NO_FOLLOW_NO_IFRAMES;
        g.iris_sx = approach_f(g.iris_sx, 0.4f, 0.5f, 0.2f);
        g.visual = VIS_HIT;
        break;
    case G_FLOOR_LAND_STRUCK_DOWN:
        update_anim();
        if (anim_ended()) { setup_floor_stunned(); g.sfx_faint = 92; g.patience = 0; g.next = 150; }
        break;
    case G_FLOOR_LAND:
        update_anim();
        if (anim_ended()) { setup_floor_idle(); g.patience = 200; }
        break;
    case G_FLOOR_STUNNED:
        update_anim();
        g.speed = step_to(g.speed, 0.0f, 1.0f);
        if (g.next == 0) {
            setup_floor_main();
            if (g.patience == 0 && xz < 130.0f) g.timer = 20;
        }
        approach_s(&g.rot_x, 0, 2, 0xBB8);
        g.eye_state = EYE_NO_FOLLOW_NO_IFRAMES;
        g.iris_sx = approach_f(g.iris_sx, 0.4f, 0.5f, 0.2f);
        g.visual = VIS_STUNNED;
        break;
    case G_FALL_JUMP:
    case G_FALL_STRUCK_DOWN:
        approach_s(&g.rot_x, 0, 2, 0xBB8);
        approach_s(&g.move_yaw, to_link, g.action == G_FALL_JUMP ? 2 : 3, 0x7D0);
        if (g.pos[1] <= FLOOR_Y + 0.5f) {
            g.vel_y = 0.0f;
            if (g.action == G_FALL_JUMP) { play(A_LAND, 1.0f, 0, 0.0f); g.action = G_FLOOR_LAND; }
            else { play(A_CRASH, 1.0f, 0, 0.0f); g.action = G_FLOOR_LAND_STRUCK_DOWN; }
        }
        break;
    case G_CEILING_SPAWN:
        update_anim();
        g.speed = step_to(g.speed, 0.0f, 2.0f);
        g.spawn_timer++;
        if (g.spawn_timer == 24) g.tail_timer[3] = 10;
        else if (g.spawn_timer == 32) g.tail_timer[2] = 10;
        else if (g.spawn_timer == 40) g.tail_timer[1] = 10;
        else if (g.spawn_timer == 48) g.tail_timer[0] = 10;
        if (g.tail_timer[0] == 2) {
            for (int i = 0; i < 3; i++)
                if (g.children[i] == 0) { spawn_child(i); break; }
            if (g.children[0] == 0 || g.children[1] == 0 || g.children[2] == 0) g.spawn_timer = 23;
        }
        if (g.spawn_timer >= 64) setup_ceiling_idle();
        g.eye_state = EYE_NO_FOLLOW_NO_IFRAMES;
        break;
    case G_CEILING_PREPARE_SPAWN:
        update_anim();
        if (g.next == 0) { play(A_LAY_EGGS, 1.0f, 1, 0.0f); g.action = G_CEILING_SPAWN; g.spawn_timer = 0; }
        g.eye_state = EYE_NO_FOLLOW_NO_IFRAMES;
        g.visual = VIS_RED;
        break;
    case G_FLOOR_IDLE:
        update_anim();
        g.speed = step_to(g.speed, 0.0f, 2.0f);
        approach_s(&g.rot_x, 0, 2, 0xBB8);
        if (g.next == 0) setup_floor_main();
        break;
    case G_CEILING_IDLE:
        update_anim();
        g.speed = step_to(g.speed, 0.0f, 2.0f);
        if (g.next == 0) {
            if (g.children[0] == 0 && g.children[1] == 0 && g.children[2] == 0) {
                play(A_PREPARE_EGGS, 1.0f, 1, 0.0f);
                g.action = G_CEILING_PREPARE_SPAWN;
                g.next = 70;
            } else if (g.children[0] < 0 && g.children[1] < 0 && g.children[2] < 0) {
                setup_fall(G_FALL_JUMP);
            } else {
                setup_ceiling_move_to_center();
            }
        }
        break;
    case G_FLOOR_MAIN: {
        update_anim();
        if (on_frame(1.0f) || on_frame(30.0f) || on_frame(15.0f) || on_frame(16.0f)) g.no_move = 1;
        if (on_frame(15.0f) || on_frame(30.0f)) sfx_play_at(SFX_GOHMA_WALK, g.pos[0], g.pos[1], g.pos[2]);
        if (!g.no_move) {
            s16 rot = to_link;
            if (g.patience != 0) {
                g.patience--;
                if (xz < 150.0f) {
                    play(A_PREPARE_ATTACK, 1.0f, 0, 0.0f);
                    g.action = G_FLOOR_ATTACK_POSTURE;
                    sfx_play_at(SFX_GOHMA_CRY, g.pos[0], g.pos[1], g.pos[2]);
                    break;
                }
                g.speed = approach_f(g.speed, 10.0f / 3.0f, 0.5f, 2.0f);
                approach_s(&g.move_yaw, rot, 5, 0x3E8);
            } else {
                if (g.timer != 0) {
                    // Backing away from Link.
                    g.speed = approach_f(g.speed, -10.0f, 0.5f, 2.0f);
                    g.anim_speed = -3.0f;
                    if (g.timer == 1) g.speed = 0.0f;
                } else {
                    // Running away from him.
                    g.speed = approach_f(g.speed, 20.0f / 3.0f, 0.5f, 2.0f);
                    g.anim_speed = 2.0f;
                    rot = (s16)(rot + 0x8000);
                }
                approach_s(&g.move_yaw, rot, 3, 0x9C4);
            }
        }
        if (g.wall_hit) {
            play(A_CLIMB, 1.0f, 1, 0.0f);
            g.action = G_WALL_CLIMB;
            g.speed = g.vel_y = g.gravity = 0.0f;
        } else if (g.next == 0 && g.patience != 0) {
            setup_floor_idle();
        }
        break;
    }
    case G_WALL_CLIMB:
        update_anim();
        g.vel_y = approach_f(g.vel_y, 5.0f, 0.5f, 2.0f);
        approach_s(&g.rot_x, -0x4000, 2, 0x7D0);
        approach_s(&g.move_yaw, (s16)(g.wall_yaw + 0x8000), 2, 0x5DC);
        if (g.pos[1] > -320.0f) {
            setup_ceiling_move_to_center();
            g.children[0] = g.children[1] = g.children[2] = 0;
        }
        break;
    case G_CEILING_MOVE_TO_CENTER:
        ceiling_movement(-5.0f, 1);
        approach_s(&g.rot_x, (s16)-0x8000, 3, 0x3E8);
        if (g.next == 0 && fabsf(CENTER_X - g.pos[0]) < 100.0f && fabsf(CENTER_Z - g.pos[2]) < 100.0f)
            setup_ceiling_idle();
        break;
    case G_GONE:
        break;
    }
}

// BossGoma_UpdateEye.
static void update_eye(const Player *p)
{
    if (g.disable_logic) return;
    if (g.eye_state == EYE_FOLLOW_BONUS_IFRAMES) {
        if (g.shot_recent) { g.shot_recent = 0; g.eye_closed = 12; }
        if (g.frame_count % 16 == 0 && (rand() % 10) < 3) g.eye_closed = 7;
    }
    if (g.children[0] > 0 || g.children[1] > 0 || g.children[2] > 0) g.eye_closed = 7;
    if (g.eye_closed) {
        g.eye_closed--;
        approach_s(&g.lid_bottom, -0xA98, 1, 0x7D0);
        approach_s(&g.lid_top, 0x1600, 1, 0x7D0);
    } else {
        approach_s(&g.lid_bottom, 0, 1, 0x7D0);
        approach_s(&g.lid_top, 0, 1, 0x7D0);
    }
    if (g.eye_state != EYE_NO_FOLLOW_NO_IFRAMES) {
        s16 ty = (s16)(yaw_to(g.pos, p->x, p->z) - g.rot_y);
        const float dx = p->x - g.pos[0], dz = p->z - g.pos[2];
        s16 tx = (s16)((s16)(atan2f(-(p->y - g.pos[1]), sqrtf(dx * dx + dz * dz)) * (32768.0f / PI)) - g.rot_x);
        if (g.rot_x > 0x4000 || g.rot_x < -0x4000) { ty = (s16)-(s16)(ty + 0x8000); tx = -0xBB8; }
        if (ty > 0x1770) ty = 0x1770;
        if (ty < -0x1770) ty = -0x1770;
        approach_s(&g.iris_y, ty, 3, 0x7D0);
        approach_s(&g.iris_x, tx, 3, 0x7D0);
    } else {
        approach_s(&g.iris_y, 0, 3, 0x3E8);
        approach_s(&g.iris_x, 0, 3, 0x3E8);
    }
    g.iris_sx = approach_f(g.iris_sx, 1.0f, 0.2f, 0.07f);
    g.iris_sy = approach_f(g.iris_sy, 1.0f, 0.2f, 0.07f);
}

// BossGoma_UpdateMainEnvColor / UpdateEyeEnvColor.
static void update_colours(void)
{
    static const float colors1[][3] = {
        { 255, 17, 0 }, { 0, 255, 170 }, { 50, 50, 50 }, { 0, 255, 170 }, { 0, 255, 170 }, { 0, 255, 170 } };
    static const float colors2[][3] = {
        { 255, 17, 0 }, { 0, 255, 170 }, { 50, 50, 50 }, { 0, 255, 170 }, { 0, 0, 255 }, { 255, 17, 0 } };
    static const float eye[][3] = {
        { 255, 17, 0 }, { 255, 255, 255 }, { 50, 50, 50 }, { 0, 255, 170 }, { 0, 255, 170 }, { 0, 255, 170 } };
    // The game's VISUALSTATE order is RED, DEFAULT, DEFEATED, (3), STUNNED, HIT:
    // index the tables the same way.
    static const int index_of[] = { 1, 0, 2, 4, 5 };
    const int v = index_of[g.visual];
    for (int i = 0; i < 3; i++) {
        if (g.visual == VIS_DEFAULT && (g.frame_count & 0x10)) g.main_env[i] = approach_f(g.main_env[i], 50.0f, 0.5f, 20.0f);
        else if (g.invincible) g.main_env[i] = (g.invincible & 2) ? colors2[v][i] : colors1[v][i];
        else g.main_env[i] = approach_f(g.main_env[i], colors1[v][i], 0.5f, 20.0f);
        g.eye_env[i] = approach_f(g.eye_env[i], eye[v][i], 0.5f, 20.0f);
    }
}

static void update_tail(void)
{
    // BossGoma_UpdateTailLimbsScale: each tail segment swells as an egg passes.
    for (int i = 0; i < 4; i++) {
        if (g.tail_timer[i]) {
            g.tail_timer[i]--;
            g.tail_scale[i] = approach_f(g.tail_scale[i], 1.5f, 0.2f, 0.1f);
        } else {
            g.tail_scale[i] = approach_f(g.tail_scale[i], 1.0f, 0.2f, 0.1f);
        }
    }
}

// Moving, with the walls and the floor (Actor_MoveXZGravity, Actor_UpdateBgCheckInfo).
static void move(void)
{
    g.rot_y = g.move_yaw;
    g.wall_hit = 0;
    if (g.no_move) { g.no_move = 0; return; }
    g.pos[0] += sin_s(g.move_yaw) * g.speed;
    g.pos[2] += cos_s(g.move_yaw) * g.speed;
    g.vel_y += g.gravity;
    if (g.vel_y < -20.0f) g.vel_y = -20.0f;
    g.pos[1] += g.vel_y;
    SceneWall wall = { 0 };
    const float before[2] = { g.pos[0], g.pos[2] };
    scene_push_walls(&g.pos[0], &g.pos[2], g.pos[1] + 40.0f, 30.0f, &wall);
    if (wall.hit && (fabsf(g.pos[0] - before[0]) > 0.01f || fabsf(g.pos[2] - before[1]) > 0.01f)) {
        g.wall_hit = 1;
        g.wall_yaw = (s16)(atan2f(wall.nx, wall.nz) * (32768.0f / PI));
    }
    if (g.pos[1] < -400.0f) {
        float fy;
        if (scene_floor_height(g.pos[0], g.pos[2], g.pos[1] + 30.0f, &fy) && g.pos[1] <= fy) {
            g.pos[1] = fy;
            if (g.vel_y < 0.0f) g.vel_y = 0.0f;
        } else if (g.pos[1] < FLOOR_Y) {
            g.pos[1] = FLOOR_Y;
            g.vel_y = 0.0f;
        }
    }
    if (g.pos[1] > CEILING_Y) g.pos[1] = CEILING_Y;
}

// The sword reaching her eye while she is stunned (BossGoma_UpdateHit).
static void sword_hits(const Player *p)
{
    if (g.invincible || g.eye_closed || g.action != G_FLOOR_STUNNED || !p->weapon.active) return;
    const float c[3] = { g.eye_pos[0], g.eye_pos[1] - 20.0f, g.eye_pos[2] };
    if (!enemy_weapon_hits(&p->weapon, c, 20.0f, 40.0f)) return;
    // CollisionCheck_GetSwordDamage: Kokiri Sword 1, its jump attack 2, a Deku Stick 2.
    const int dmg = (p->weapon.dmg & (PLAYER_DMG_JUMP_KOKIRI | PLAYER_DMG_JUMP_MASTER)) ? 2
                  : (p->weapon.dmg & PLAYER_DMG_DEKU_STICK) ? 2 : 1;
    g.health -= dmg;
    sfx_play_at(SFX_SWORD_STRIKE, g.eye_pos[0], g.eye_pos[1], g.eye_pos[2]);
    fx_hit(FX_HIT_WHITE, g.eye_pos[0], g.eye_pos[1], g.eye_pos[2]);
    if (g.health > 0) { play(A_DAMAGE, 1.0f, 0, 0.0f); g.action = G_FLOOR_DAMAGED; sfx_play_at(SFX_GOHMA_DAMAGE, g.pos[0], g.pos[1], g.pos[2]); }
    else setup_defeated();
    g.invincible = 10;
}

// A stun from a seed or a nut in the eye (BossGoma_UpdateHit).
static int eye_hit(int nut)
{
    if (g.disable_logic || g.invincible || g.eye_closed || g.action == G_CEILING_SPAWN) return 0;
    if (g.action == G_CEILING_MOVE_TO_CENTER || g.action == G_CEILING_IDLE || g.action == G_CEILING_PREPARE_SPAWN) {
        setup_fall(G_FALL_STRUCK_DOWN);
        sfx_play_at(SFX_GOHMA_DAMAGE, g.pos[0], g.pos[1], g.pos[2]);
        return 1;
    }
    if (g.action != G_FLOOR_STUNNED && g.patience != 0) {
        g.invincible = 10;
        setup_floor_stunned();
        sfx_play_at(SFX_GOHMA_FAINT, g.pos[0], g.pos[1], g.pos[2]);
        g.sfx_faint = 100;
        g.next = nut ? 40 : 90;
        g.timer = 4;
        return 1;
    }
    return 0;
}

// Her body hurting Link (the collider's AT), except while stunned.
static void touch_link(Player *p)
{
    if (g.disable_logic || g.action == G_FLOOR_STUNNED || g.action == G_FLOOR_DAMAGED ||
        (g.action == G_FLOOR_MAIN && g.timer != 0))
        return;
    for (int i = 1; i < SPHERE_COUNT; i++) {
        const float *c = g.limb_pos[spheres[i].limb];
        const float dx = p->x - c[0], dz = p->z - c[2];
        const float r = spheres[i].r + LINK_RADIUS;
        if (dx * dx + dz * dz > r * r || c[1] + spheres[i].r < p->y || c[1] - spheres[i].r > p->y + 50.0f) continue;
        const PlayerHit hit = { .damage = 8, .x = g.pos[0], .z = g.pos[2], .knockback = 2,
                                .knockback_speed = 8.0f, .knockback_vel_y = 6.0f, .blockable = 1 };
        if (player_hit(p, &hit) != PLAYER_HIT_IGNORED && g.action == G_FLOOR_ATTACK) g.next = 10;
        return;
    }
}

static void after_fight(Player *p)
{
    if (g.heart_on) {
        // ItemBHeart: bobbing and turning above the floor until Link takes it.
        g.heart_rot = (s16)(g.heart_rot + 0x400);
        g.heart_vel = approach_f(g.heart_vel, 2.0f, 1.0f, 0.1f);
        const float target = FLOOR_Y + sin_s((s16)(g.frame_count * 0x60C)) * 5.0f + 20.0f;
        g.heart_y = approach_f(g.heart_y, target, 0.1f, g.heart_vel);
        const float at[3] = { HEART_X, g.heart_y, HEART_Z };
        if (dist_xz(at, p->x, p->z) < 30.0f + LINK_RADIUS && fabsf(p->y - FLOOR_Y) < 40.0f && !text_active()) {
            g.heart_on = 0;
            heart_taken_ever = 1;
            p->health_capacity += 16;
            p->health = p->health_capacity;
            text_start(TEXT_HEART_CONTAINER);
        }
    }
    if (g.warp_on && !warp_used && !text_active()) {
        const float at[3] = { WARP_X, FLOOR_Y, WARP_Z };
        if (dist_xz(at, p->x, p->z) < 50.0f && fabsf(p->y - FLOOR_Y) < 20.0f) {
            warp_used = 1;
            g.warp_taken = 1;
        }
    }
}

// ---- The scene -------------------------------------------------------------------

static void snapshot(View *v)
{
    memcpy(v->pos, g.pos, sizeof(v->pos));
    v->rot_x = g.rot_x;
    v->rot_y = g.rot_y;
}

void boss_set_scene(int scene)
{
    memset(&g, 0, sizeof(g));
    warp_used = 0;
    g.present = strcmp(scene_name_of(scene), "ydan_boss") == 0;
    if (!g.present) return;
    g.health = 10;
    g.iris_sx = g.iris_sy = 1.0f;
    for (int i = 0; i < 4; i++) g.tail_scale[i] = 1.0f;
    g.main_env[1] = 255.0f; g.main_env[2] = 170.0f;
    if (defeated) {
        // Flags_GetClear: the warp and (if not taken) the heart are there.
        g.action = G_GONE;
        g.warp_on = 1;
        g.heart_on = !heart_taken_ever;
        g.heart_y = FLOOR_Y + 20.0f;
        return;
    }
    // BossGoma_Init: upside down on the ceiling, walking (SetupEncounter).
    g.pos[0] = -160.0f;
    g.pos[1] = CEILING_Y;
    g.pos[2] = -371.0f;
    g.rot_x = (s16)-0x8000;
    g.disable_logic = 1;
    g.action = G_ENCOUNTER;
    play(A_WALK, 1.0f, 1, 0.0f);
    update_positions();
    snapshot(&g.cur);
    g.prev = g.cur;
}

void boss_step(Player *p)
{
    if (!g.present) return;
    if ((++step_tick % 3) != 0) return;
    g.prev = g.cur;
    if (g.action == G_GONE) {
        g.frame_count++;
        after_fight(p);
        return;
    }
    g.visual = VIS_DEFAULT;
    g.frame_count++;
    if (g.next) g.next--;
    if (g.timer) g.timer--;
    if (g.sfx_faint) g.sfx_faint--;
    for (int i = 0; i < 3; i++)
        if (g.children[i] > 0 && foe_larva_state(i) < 0) g.children[i] = -1;
    g.eye_state = EYE_FOLLOW_BONUS_IFRAMES;
    act(p);
    move();
    update_eye(p);
    update_colours();
    update_tail();
    update_positions();
    if (!g.disable_logic) {
        if (g.invincible) g.invincible--;
        else sword_hits(p);
        if (projectiles_nut_burst() && dist_xz(g.pos, p->x, p->z) < 300.0f) eye_hit(1);
        touch_link(p);
    }
    if (g.shot_recent) g.shot_recent--;
    snapshot(&g.cur);
}

void boss_note_shot(void) { g.shot_recent = 4; }

int boss_seed_hit(const float a[3], const float b[3])
{
    if (!g.present || g.action == G_GONE || g.disable_logic) return 0;
    const float *c = g.eye_pos;
    float d[3], m[3];
    for (int k = 0; k < 3; k++) { d[k] = b[k] - a[k]; m[k] = c[k] - a[k]; }
    const float l2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    float t = l2 > 0.0f ? (m[0] * d[0] + m[1] * d[1] + m[2] * d[2]) / l2 : 0.0f;
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    float e2 = 0.0f;
    for (int k = 0; k < 3; k++) { const float e = a[k] + d[k] * t - c[k]; e2 += e * e; }
    if (e2 > 22.0f * 22.0f) {
        // The rest of her body stops the seed.
        for (int i = 1; i < SPHERE_COUNT; i++) {
            const float *s = g.limb_pos[spheres[i].limb];
            float f2 = 0.0f;
            for (int k = 0; k < 3; k++) { const float e = a[k] + d[k] * t - s[k]; f2 += e * e; }
            if (f2 < spheres[i].r * spheres[i].r) return 1;
        }
        return 0;
    }
    eye_hit(0);
    return 1;
}

int boss_attention_get(float *x, float *y, float *z, float *focus_y, int *range)
{
    if (!g.present || g.action == G_GONE || g.action == G_DEFEATED) return 0;
    *x = g.pos[0];
    *y = g.pos[1];
    *z = g.pos[2];
    *focus_y = g.eye_pos[1];
    *range = g.disable_logic ? -1 : 2;     // ATTENTION_RANGE_2
    return 1;
}

int boss_warp_taken(void)
{
    if (!g.warp_taken) return 0;
    g.warp_taken = 0;
    return 1;
}

int boss_fighting(void) { return g.present && g.action != G_GONE && g.action != G_ENCOUNTER; }

int boss_test_eye_red(void)
{
    return g.present && !g.disable_logic && !g.eye_closed &&
           (g.action == G_FLOOR_ATTACK_POSTURE || g.action == G_FLOOR_PREPARE_ATTACK || g.action == G_FLOOR_ATTACK ||
            g.action == G_CEILING_PREPARE_SPAWN);
}

int boss_test_stunned(void) { return g.present && g.action == G_FLOOR_STUNNED; }
void boss_test_set_health(int h) { g.health = h; }
int boss_test_gone(void) { return g.present && g.action == G_GONE; }

float boss_test_eye_dist(const Player *p) { return dist_xz(g.eye_pos, p->x, p->z); }

void boss_test_aim(const Player *p)
{
    // Point the Slingshot straight at her eye.
    Player *q = (Player *)p;
    const float dx = g.eye_pos[0] - p->x, dz = g.eye_pos[2] - p->z;
    const float dy = g.eye_pos[1] - (p->y + 30.0f);
    q->aim_yaw = (s16)(atan2f(dx, dz) * (32768.0f / PI));
    q->aim_pitch = (s16)(atan2f(dy, sqrtf(dx * dx + dz * dz)) * (32768.0f / PI));
}

void boss_debug(char *out, int size)
{
    snprintf(out, size, "G%d.%d hp%d eye%d p%d k%d%d%d", g.action, g.state, g.health, g.eye_closed, g.patience,
             g.children[0], g.children[1], g.children[2]);
}

// ---- Drawing ---------------------------------------------------------------------

static void draw_part(int part, const float env[3])
{
    const BossPart *bp = &boss_parts[part];
    for (int i = 0; i < bp->batch_count; i++) {
        const LinkBatch *batch = &bp->batches[i];
        if (batch->texture >= 0) {
            glBindTexture(0, texture_names[batch->texture]);
            glTexParameter(0, TEXGEN_TEXCOORD | batch->tex_flags);
        } else {
            glBindTexture(0, 0);
        }
        u32 fmt = POLY_ALPHA(31) | POLY_CULL_BACK | POLY_FOG;
        if (batch->lit) {
            // The environment colour mixed in (convert_boss.py).
            const u8 *dk = &bp->dark[i * 3];
            const int r = dk[0] + (int)((batch->r - dk[0]) * env[0] / 255.0f);
            const int gg = dk[1] + (int)((batch->g - dk[1]) * env[1] / 255.0f);
            const int b = dk[2] + (int)((batch->b - dk[2]) * env[2] / 255.0f);
            glMaterialf(GL_AMBIENT, RGB15((r * ambient_r) >> 11, (gg * ambient_g) >> 11, (b * ambient_b) >> 11));
            glMaterialf(GL_DIFFUSE, RGB15(r >> 3, gg >> 3, b >> 3));
            fmt |= POLY_FORMAT_LIGHT0 | POLY_FORMAT_LIGHT1;
        }
        glPolyFmt(fmt);
        glCallList(part_lists[part][i]);
    }
}

static int tris_sent;

static void draw_limbs(int limb, const s16 *pose)
{
    while (limb != LIMB_DONE) {
        const BossLimb *l = &boss_limbs[limb];
        glPushMatrix();
        if (limb == 0) glTranslatef32(pose[0], pose[1], pose[2]);
        else glTranslatef32(l->x, l->y, l->z);
        s16 rot[3] = { pose[3 + limb * 3], pose[4 + limb * 3], pose[5 + limb * 3] };
        limb_rot_adjust(limb, rot);
        glRotateZi(rot[2] >> 1);
        glRotateYi(rot[1] >> 1);
        glRotateXi(rot[0] >> 1);
        if (l->part >= 0) {
            int hidden = 0;
            float env[3] = { g.main_env[0], g.main_env[1], g.main_env[2] };
            float scale = 1.0f;
            if (limb == L_EYE || limb == L_IRIS) {
                // The eye under shut lids is not drawn.
                hidden = g.eye_state == EYE_FOLLOW_BONUS_IFRAMES && g.lid_bottom < -0xA8C;
                if (limb == L_EYE) {
                    if (g.invincible) { env[0] = rand() & 255; env[1] = rand() & 255; env[2] = rand() & 255; }
                    else { env[0] = g.eye_env[0]; env[1] = g.eye_env[1]; env[2] = g.eye_env[2]; }
                } else {
                    env[0] = env[1] = env[2] = g.visual == VIS_DEFEATED ? 50.0f : 255.0f;
                }
            }
            if (limb >= L_TAIL4 && limb <= L_TAIL1) scale = g.tail_scale[limb - L_TAIL4];
            if (!hidden) {
                glPushMatrix();
                if (limb == L_IRIS) glScalef(g.iris_sx, g.iris_sy, 1.0f);
                else if (scale != 1.0f) glScalef(scale, scale, scale);
                draw_part(l->part, env);
                glPopMatrix(1);
                tris_sent += boss_parts[l->part].tri_count;
            }
        }
        if (l->child != LIMB_DONE) draw_limbs(l->child, pose);
        glPopMatrix(1);
        limb = l->sibling;
    }
}

static int draw_after(const float eye[3])
{
    int sent = 0;
    if (g.warp_on) {
        // DoorWarp1 (WARP_DUNGEON_CHILD): a column of blue light, drawn
        // here as a turning translucent cylinder.
        const int sides = 12;
        const float r = 45.0f, h = 230.0f;
        glBindTexture(0, 0);
        glPolyFmt(POLY_ALPHA(14) | POLY_CULL_NONE | POLY_ID(40));
        glPushMatrix();
        glTranslatef(WARP_X * OOT_TO_DS, (FLOOR_Y + 1.0f) * OOT_TO_DS, WARP_Z * OOT_TO_DS);
        glRotateYi((s16)(g.frame_count * 0x300) >> 1);
        glBegin(GL_QUADS);
        for (int i = 0; i < sides; i++) {
            const float a0 = i * 2.0f * PI / sides, a1 = (i + 1) * 2.0f * PI / sides;
            const float x0 = sinf(a0) * r * OOT_TO_DS, z0 = cosf(a0) * r * OOT_TO_DS;
            const float x1 = sinf(a1) * r * OOT_TO_DS, z1 = cosf(a1) * r * OOT_TO_DS;
            glColor3b(i & 1 ? 120 : 60, 200, 255);
            glVertex3f(x0, 0.0f, z0);
            glVertex3f(x1, 0.0f, z1);
            glColor3b(0, 60, 255);
            glVertex3f(x1, h * OOT_TO_DS, z1);
            glVertex3f(x0, h * OOT_TO_DS, z0);
        }
        glEnd();
        glPopMatrix(1);
        sent += sides * 2;
    }
    if (g.heart_on) {
        const s16 ry = g.heart_rot;
        glPushMatrix();
        glTranslatef(HEART_X * OOT_TO_DS, g.heart_y * OOT_TO_DS, HEART_Z * OOT_TO_DS);
        glRotateYi(ry >> 1);
        sent += scene_draw_model(DUNGEON_MODEL_HEART_CONTAINER_BORDER, OOT_TO_DS);
        sent += scene_draw_model(DUNGEON_MODEL_HEART_CONTAINER, OOT_TO_DS);
        glPopMatrix(1);
    }
    (void)eye;
    return sent;
}

int boss_draw(const float eye[3])
{
    if (!g.present) return 0;
    int sent = draw_after(eye);
    if (g.action == G_GONE) return sent;
    if (g.action == G_DEFEATED && g.state == 1 && (g.fade_out & 1)) return sent;   // flickering away
    const float t = (step_tick % 3) / 3.0f;
    float pos[3];
    for (int k = 0; k < 3; k++) pos[k] = g.prev.pos[k] + (g.cur.pos[k] - g.prev.pos[k]) * t;
    const s16 rx = (s16)(g.prev.rot_x + (s16)(g.cur.rot_x - g.prev.rot_x) * t);
    const s16 ry = (s16)(g.prev.rot_y + (s16)(g.cur.rot_y - g.prev.rot_y) * t);
    s16 pose[STRIDE];
    sample(pose);
    tris_sent = 0;
    glPushMatrix();
    glTranslatef(pos[0] * OOT_TO_DS, (pos[1] + 40.0f) * OOT_TO_DS, pos[2] * OOT_TO_DS);
    glRotateYi(ry >> 1);
    glRotateXi(rx >> 1);
    glTranslatef32(0, -4000, 0);
    draw_limbs(0, pose);
    glPopMatrix(1);
    glBindTexture(0, 0);
    return sent + tris_sent;
}

#else  // no generated Gohma

int boss_available(void) { return 0; }
int boss_init(void) { return 1; }
void boss_textures_unload(void) {}
int boss_textures_load(void) { return 1; }
void boss_set_ambient(u8 r, u8 g, u8 b) { (void)r; (void)g; (void)b; }
void boss_set_scene(int scene) { (void)scene; }
void boss_step(Player *p) { (void)p; }
int boss_draw(const float eye[3]) { (void)eye; return 0; }
void boss_note_shot(void) {}
int boss_seed_hit(const float a[3], const float b[3]) { (void)a; (void)b; return 0; }
int boss_attention_get(float *x, float *y, float *z, float *focus_y, int *range)
{
    (void)x; (void)y; (void)z; (void)focus_y; (void)range;
    return 0;
}
int boss_warp_taken(void) { return 0; }
int boss_fighting(void) { return 0; }
void boss_debug(char *out, int size) { if (size > 0) out[0] = 0; }
int boss_test_eye_red(void) { return 0; }
int boss_test_stunned(void) { return 0; }
void boss_test_set_health(int h) { (void)h; }
int boss_test_gone(void) { return 0; }
float boss_test_eye_dist(const Player *p) { (void)p; return 0.0f; }
void boss_test_aim(const Player *p) { (void)p; }

#endif
