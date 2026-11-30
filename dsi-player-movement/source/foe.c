// SPDX-License-Identifier: CC0-1.0
// The Deku Tree's enemies. See foe.h.
//
// Values are the decompilation's, per 20 Hz game frame; the enemies act once
// per game frame (only in the rooms being shown, as the game unloads the
// others) and are drawn between their last two states.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "foe.h"
#include "dungeon.h"
#include "boss.h"
#include "sfx.h"
#include "fx.h"
#include "projectile.h"
#include "scene.h"
#include "text.h"

#define PI 3.14159265358979323846f
#define OOT_TO_DS (100.0f / 4096.0f)
#define MAX_FOES 40
#define MAX_NUTS 6
#define ANIM_RATE 1.5f              // SkelAnime_Update: playSpeed * R_UPDATE_RATE * 0.5
#define DRAW_DISTANCE 1000.0f
#define LINK_RADIUS 12.0f
#define LINK_HEIGHT 45.0f

// Animations (convert_enemies.py MODELS order).
enum { BABA_ANIM_CHOMP, BABA_ANIM_IDLE };
enum { ST_ANIM_IDLE, ST_ANIM_005B98, ST_ANIM_LAND };
enum {
    NUTS_ANIM_STAND, NUTS_ANIM_UP, NUTS_ANIM_BURROW, NUTS_ANIM_LOOK, NUTS_ANIM_SPIT, NUTS_ANIM_UNBURROW,
    NUTS_ANIM_RUN, NUTS_ANIM_FREEZE, NUTS_ANIM_TALK,
};
enum {
    GOL_ANIM_STAND, GOL_ANIM_RUN, GOL_ANIM_PREPARE_JUMP, GOL_ANIM_JUMP, GOL_ANIM_LAND, GOL_ANIM_DAMAGED,
    GOL_ANIM_DEATH, GOL_ANIM_DEAD,
};
// Parts (convert_enemies.py PARTS / MODELS).
enum { BABA_PART_STEM0, BABA_PART_STEM1, BABA_PART_STEM2, BABA_PART_LEAVES, BABA_PART_STICK };
enum { ST_PART_TOKEN };
enum { NUTS_PART_NUT, NUTS_PART_FLOWER };
enum { GOL_PART_EGG };

// Damage the Kokiri Sword and the like deal (the shared damage tables).
#define DMG_SWORD 1
#define DMG_JUMP  2
#define DMG_STICK 2

typedef struct {
    float pos[3];
    s16 rot[3];
    float scale;
    s16 stem[3];
} FoeView;

typedef struct Foe {
    const EnemyPlacement *pl;
    int kind, room, alive, gone;    // gone: for good (a token taken, a scrub that left)
    float home[3], pos[3];
    float vel_y, speed, gravity;
    s16 rot[3];                     // shape.rot
    s16 move_yaw;                   // world.rot.y
    float scale, y_offset;
    int action, state, timer, timer2, health;
    int anim, anim_loop, anim_done;
    float frame, anim_speed;
    int flash, flash_tint;          // colour filter
    int hurt;                       // frames before it can be hit again
    int was_shown;
    // EnDekubaba
    s16 stem[3], wobble;
    float sf;                       // scaleFac
    // EnSt
    float floor_y, ceil_y, size;
    int stun, sway, spin_hit, spin_gave, rot_away, rot_toward, bounces, death;
    s16 initial_yaw;
    // EnSw
    int gold;
    float dash_to[3];
    s16 rot_z_target;
    // EnHintnuts
    int text_id, friendly, talking;
    s16 run_yaw;
    // EnGoma
    float egg_y_offset, egg_scale;
    int egg;
    float knock[2];
    FoeView prev, cur;
} Foe;

typedef struct {
    int active, reflected, timer;
    float pos[3], vel_y;
    s16 yaw, spin;
} Nut;

static Foe foes[MAX_FOES];
static Nut nuts[MAX_NUTS];
static int foe_count, step_tick, current_scene = -1, tokens;
static int puzzle_counter;          // sPuzzleCounter
static u64 gone_flags;              // placements gone for good in this dungeon visit
static EnemyPlacement spawned_pl[3];   // Gohma's eggs
static int spawned_slot[3] = { -1, -1, -1 };

// ---- Helpers ------------------------------------------------------------------------

static float sin_s(s16 a) { return sinf(a * (PI / 32768.0f)); }
static float cos_s(s16 a) { return cosf(a * (PI / 32768.0f)); }
static s16 yaw_to(const float a[3], float x, float z) { return (s16)(atan2f(x - a[0], z - a[2]) * (32768.0f / PI)); }
static float dist_xz(const float a[3], float x, float z) { const float dx = x - a[0], dz = z - a[2]; return sqrtf(dx * dx + dz * dz); }
static int abs_i(int v) { return v < 0 ? -v : v; }

static float step_to(float v, float target, float step)
{
    if (v < target) return v + step < target ? v + step : target;
    return v - step > target ? v - step : target;
}

// Math_ScaledStepToS: returns 1 when it gets there.
static int scaled_step(s16 *v, s16 target, int step)
{
    const int diff = (s16)(target - *v);
    if (abs_i(diff) <= step) { *v = target; return 1; }
    *v = (s16)(*v + (diff > 0 ? step : -step));
    return 0;
}

// Math_ApproachS: a 1/scale of the way, at most max.
static void approach_s(s16 *v, s16 target, int scale, int max)
{
    int d = (s16)(target - *v) / scale;
    if (d > max) d = max;
    if (d < -max) d = -max;
    *v = (s16)(*v + d);
}

// Math_SmoothStepToS (scale, max step, min step); returns the remaining difference.
static int smooth_step_s(s16 *v, s16 target, int scale, int max, int min)
{
    int diff = (s16)(target - *v);
    if (diff == 0) return 0;
    int step = diff / scale;
    if (step > max) step = max;
    if (step < -max) step = -max;
    if (step >= 0 && step < min) step = min;
    if (step < 0 && step > -min) step = -min;
    if (abs_i(step) >= abs_i(diff)) { *v = target; return 0; }
    *v = (s16)(*v + step);
    return diff - step;
}

static void play_anim(Foe *f, int model, int anim, float speed, int loop, float start)
{
    f->anim = anim;
    f->anim_speed = speed;
    f->anim_loop = loop;
    f->anim_done = 0;
    f->frame = start < 0.0f ? (float)(enemy_model_frames(model, anim) - 1) : start;
    (void)model;
}

// SkelAnime_Update: returns 1 when a one-shot animation ends.
static int update_anim(Foe *f, int model)
{
    const float last = (float)(enemy_model_frames(model, f->anim) - 1);
    f->frame += f->anim_speed * ANIM_RATE;
    if (f->anim_loop) {
        while (last > 0.0f && f->frame >= last) f->frame -= last;
        while (last > 0.0f && f->frame < 0.0f) f->frame += last;
        return 0;
    }
    if (f->frame >= last) { f->frame = last; f->anim_done = 1; }
    if (f->frame <= 0.0f && f->anim_speed < 0.0f) { f->frame = 0.0f; f->anim_done = 1; }
    return f->anim_done;
}

static int on_frame(const Foe *f, float frame)
{
    const float prev = f->frame - f->anim_speed * ANIM_RATE;
    return f->anim_speed >= 0.0f ? (prev < frame && f->frame >= frame) || (f->frame == frame && prev == frame)
                                 : (prev > frame && f->frame <= frame);
}

static void set_flash(Foe *f, int tint, int frames)
{
    f->flash_tint = tint;
    f->flash = frames;
}

// The weapon's hit on a cylinder, once per swing (`hurt` frames between hits).
static int weapon_hit(Foe *f, const Player *p, const float c[3], float r, float h, int *dmg)
{
    if (f->hurt > 0 || !p->weapon.active) return 0;
    if (!enemy_weapon_hits(&p->weapon, c, r, h)) return 0;
    *dmg = (p->weapon.dmg & (PLAYER_DMG_JUMP_KOKIRI | PLAYER_DMG_JUMP_MASTER)) ? DMG_JUMP
         : (p->weapon.dmg & PLAYER_DMG_DEKU_STICK) ? DMG_STICK : DMG_SWORD;
    sfx_play_at(SFX_SWORD_STRIKE, c[0], c[1], c[2]);
    fx_hit_weapon(FX_HIT_WHITE, &p->weapon, c, h);
    f->hurt = 8;
    return 1;
}

// A cylinder touching Link's body.
static int touches_link(const float c[3], float r, float h, const Player *p)
{
    const float dx = p->x - c[0], dz = p->z - c[2];
    const float reach = r + LINK_RADIUS;
    return dx * dx + dz * dz < reach * reach && p->y < c[1] + h && p->y + LINK_HEIGHT > c[1];
}

static void hurt_link(const Foe *f, Player *p, int damage, int knockback, float kb_speed, float kb_vel)
{
    const PlayerHit hit = { .damage = damage, .x = f->pos[0], .z = f->pos[2], .knockback = knockback,
                            .knockback_speed = kb_speed, .knockback_vel_y = kb_vel, .blockable = 1 };
    player_hit(p, &hit);
}

// Walk on the floor and against walls.
static int ground_move(Foe *f, float radius, float height)
{
    f->pos[0] += sin_s(f->move_yaw) * f->speed;
    f->pos[2] += cos_s(f->move_yaw) * f->speed;
    f->vel_y += f->gravity;
    if (f->vel_y < -20.0f) f->vel_y = -20.0f;
    f->pos[1] += f->vel_y;
    scene_push_walls(&f->pos[0], &f->pos[2], f->pos[1] + height * 0.5f, radius, NULL);
    float fy;
    if (scene_floor_height(f->pos[0], f->pos[2], f->pos[1] + 20.0f, &fy) && f->pos[1] <= fy) {
        f->pos[1] = fy;
        if (f->vel_y < 0.0f) f->vel_y = 0.0f;
        return 1;
    }
    return 0;
}

static void drop_random(const float at[3], int table)
{
    // Item_DropCollectibleRandom: a recovery heart, Deku Nuts, Deku Seeds,
    // a Deku Stick, or nothing (the game's tables also hold rupees and
    // magic, which this prototype does not have).
    static unsigned seed = 12345;
    seed = seed * 1103515245u + 12345u;
    const int r = (seed >> 16) % 100;
    if (table == 14 ? r < 35 : r < 30) dungeon_spawn_drop(DROP_HEART, at[0], at[1], at[2]);
    else if (r < 45) dungeon_spawn_drop(DROP_SEEDS, at[0], at[1], at[2]);
    else if (r < 60) dungeon_spawn_drop(DROP_NUTS, at[0], at[1], at[2]);
}

static void kill(Foe *f) { f->alive = 0; }

// ---- EnDekubaba -------------------------------------------------------------------

enum {
    BABA_WAIT, BABA_EXIT, BABA_ENTER, BABA_CHOMP_AIR, BABA_PREPARE, BABA_ATTACK, BABA_RECOVER, BABA_SOOTHE,
    BABA_ATTACKED, BABA_VULNERABLE, BABA_WOBBLE, BABA_DIE_STICK, BABA_DIE, BABA_STICK,
};
enum { ATTACKED_STRENGTHENED, ATTACKED_WEAKENED, ATTACKED_STUNNED };

static void baba_setup_wait(Foe *f)
{
    f->stem[0] = f->stem[1] = f->stem[2] = f->rot[0] = -0x4000;
    f->pos[0] = f->home[0];
    f->pos[2] = f->home[2];
    f->pos[1] = f->home[1] + 14.0f * f->sf;
    f->scale = f->sf * 0.01f * 0.5f;
    f->state = 45;
    f->action = BABA_WAIT;
}

static void baba_setup_exit(Foe *f)
{
    play_anim(f, 0, BABA_ANIM_CHOMP, (enemy_model_frames(0, BABA_ANIM_CHOMP) - 1) / 15.0f, 0, 0.0f);
    f->state = 15;
    f->action = BABA_EXIT;
}

static void baba_setup_enter(Foe *f)
{
    play_anim(f, 0, BABA_ANIM_CHOMP, -1.5f, 0, -1.0f);
    f->state = 15;
    f->action = BABA_ENTER;
}

static void baba_setup_chomp_air(Foe *f)
{
    f->state = (enemy_model_frames(0, BABA_ANIM_CHOMP) - 1) * 2;
    play_anim(f, 0, BABA_ANIM_CHOMP, 1.0f, 1, 0.0f);
    f->action = BABA_CHOMP_AIR;
}

static void baba_setup_prepare(Foe *f)
{
    f->state = 8;
    f->anim_speed = 0.0f;
    f->action = BABA_PREPARE;
}

static void baba_setup_soothe(Foe *f)
{
    f->state = 9;
    f->anim_speed = -1.0f;
    f->action = BABA_SOOTHE;
}

static void baba_setup_attacked(Foe *f, int type)
{
    play_anim(f, 0, BABA_ANIM_IDLE, 1.0f, 0, 0.0f);
    f->state = type;
    f->scale = f->sf * 0.01f;
    if (type != ATTACKED_STUNNED) sfx_play_at(SFX_BABA_DAMAGE, f->pos[0], f->pos[1], f->pos[2]);
    set_flash(f, type == ATTACKED_STUNNED ? ENEMY_TINT_BLUE : ENEMY_TINT_RED, type == ATTACKED_STUNNED ? 62 : 42);
    f->action = BABA_ATTACKED;
}

static void baba_head_pos(Foe *f)
{
    const float dxz = (cos_s(f->stem[0]) + cos_s(f->stem[1]) + cos_s(f->stem[2])) * 20.0f;
    f->pos[0] = f->home[0] + dxz * f->sf * sin_s(f->rot[1]);
    f->pos[1] = f->home[1] - (sin_s(f->stem[0]) + sin_s(f->stem[1]) + sin_s(f->stem[2])) * 20.0f * f->sf;
    f->pos[2] = f->home[2] + dxz * f->sf * cos_s(f->rot[1]);
}

// EnDekubaba_ExitGround / EnterGround: the stem unfolds (or folds) with the head.
static float baba_unfold(Foe *f, float dy, int entering)
{
    float dxz;
    const s16 x = f->rot[0];
    if (x < -0x38E3) {
        dxz = 0.0f;
    } else if (x < -0x238E) {
        scaled_step(&f->stem[0], entering ? -0x4000 : -0x5555, entering ? 0x555 : 0x38E);
        dxz = 20.0f * cos_s(f->stem[0]);
    } else {
        if (x < -0xE38) {
            scaled_step(&f->stem[0], entering ? -0x5555 : -0xAAA, entering ? 0x555 : 0x38E);
            scaled_step(&f->stem[1], entering ? -0x4000 : -0x5555, entering ? 0x555 : 0x38E);
            scaled_step(&f->stem[2], entering ? -0x4000 : -0x5555, entering ? 0x333 : 0x222);
        } else {
            scaled_step(&f->stem[0], entering ? -0x5555 : -0xAAA, entering ? 0x555 : 0x38E);
            scaled_step(&f->stem[1], entering ? -0x5555 : -0x31C7, entering ? 0x333 : 0x222);
            scaled_step(&f->stem[2], entering ? -0x4000 : -0x5555, entering ? 0x333 : 0x222);
        }
        dxz = 20.0f * (cos_s(f->stem[0]) + cos_s(f->stem[1])) +
              ((dy - 20.0f * (-sin_s(f->stem[0]) - sin_s(f->stem[1]))) * cos_s(f->stem[2])) / -sin_s(f->stem[2]);
    }
    return dxz;
}

static void baba_act(Foe *f, Player *p)
{
    const float home_dist = dist_xz(f->home, p->x, p->z);
    const float xz = dist_xz(f->pos, p->x, p->z);
    switch (f->action) {
    case BABA_WAIT:
        if (f->state) f->state--;
        if (f->state == 0 && xz < 200.0f * f->sf && fabsf(p->y - f->pos[1]) < 30.0f * f->sf) baba_setup_exit(f);
        break;
    case BABA_EXIT:
    case BABA_ENTER: {
        const int entering = f->action == BABA_ENTER;
        if (f->state) f->state--;
        update_anim(f, 0);
        float k;
        if (!entering) {
            f->scale = f->sf * 0.01f * (0.5f + ((15 - f->state) * 0.5f) / 15.0f);
            scaled_step(&f->rot[0], 0x1800, 0x800);
            k = (15 - f->state) / 15.0f;
        } else {
            f->scale = f->sf * 0.01f * (0.5f + f->state / 30.0f);
            scaled_step(&f->rot[0], -0x4000, 0x300);
            k = f->state * 0.033f;
        }
        const float dy = sinf((k > 0.7f ? 0.7f : k) * PI) * 32.0f + 14.0f;
        const float dxz = baba_unfold(f, dy, entering);
        if (!entering && f->state < 10) approach_s(&f->rot[1], yaw_to(f->home, p->x, p->z), 2, 0xE38);
        f->pos[1] = f->home[1] + dy * f->sf;
        f->pos[0] = f->home[0] + dxz * f->sf * sin_s(f->rot[1]);
        f->pos[2] = f->home[2] + dxz * f->sf * cos_s(f->rot[1]);
        if (f->state == 0) {
            if (entering) baba_setup_wait(f);
            else if (home_dist < 240.0f * f->sf) baba_setup_prepare(f);
            else baba_setup_enter(f);
        }
        break;
    }
    case BABA_CHOMP_AIR:
        update_anim(f, 0);
        if (f->state) f->state--;
        approach_s(&f->rot[1], yaw_to(f->home, p->x, p->z), 2, (f->state % 5) * 0x222);
        if (f->state < 10) {
            f->stem[0] += 0x16C; f->stem[1] += 0x16C; f->stem[2] += 0xB6; f->rot[0] += 0x222;
        } else if (f->state < 20) {
            f->stem[0] -= 0x16C; f->stem[1] += 0x111; f->rot[0] += 0x16C;
        } else if (f->state < 30) {
            f->stem[1] -= 0x111; f->rot[0] -= 0xB6;
        } else {
            f->stem[1] -= 0xB6; f->stem[2] += 0xB6; f->rot[0] -= 0x16C;
        }
        baba_head_pos(f);
        if (home_dist > 240.0f * f->sf) baba_setup_enter(f);
        else if (f->state == 0 || xz < 80.0f * f->sf) baba_setup_prepare(f);
        break;
    case BABA_PREPARE:
        if (f->state) f->state--;
        smooth_step_s(&f->rot[0], 0x1800, 2, 0xE38, 0x71C);
        approach_s(&f->rot[1], yaw_to(f->home, p->x, p->z), 2, 0xE38);
        scaled_step(&f->stem[0], 0xAAA, 0x444);
        scaled_step(&f->stem[1], -0x4718, 0x888);
        scaled_step(&f->stem[2], -0x6AA4, 0x888);
        if (f->state == 0) {
            play_anim(f, 0, BABA_ANIM_IDLE, 1.0f, 0, 0.0f);
            f->action = BABA_ATTACK;
            sfx_play_at(SFX_BABA_BITE, f->pos[0], f->pos[1], f->pos[2]);
        }
        baba_head_pos(f);
        break;
    case BABA_ATTACK:
        update_anim(f, 0);
        if (f->state == 0) {
            // The lunge: straight at Link, the stem unfolding fast.
            scaled_step(&f->rot[0], 0, 0x222);
            const int base = (int)(f->frame * 10.0f);
            int down = 1;
            down &= scaled_step(&f->stem[0], -0xE38, base + 0x38E);
            down &= scaled_step(&f->stem[1], -0xE38, base + 0x71C);
            down &= scaled_step(&f->stem[2], -0xE38, base + 0xE38);
            if (down) {
                play_anim(f, 0, BABA_ANIM_CHOMP, 4.0f, 1, 0.0f);
                f->state = 1;
            }
        } else if (f->state > 10) {
            play_anim(f, 0, BABA_ANIM_IDLE, 1.0f, 0, 15.0f);
            f->state = 0;
            f->action = BABA_RECOVER;
        } else {
            f->state++;
            const s16 to = yaw_to(f->pos, p->x, p->z);
            if (f->state >= 4 && abs_i((s16)(to - f->rot[1])) > 0x16C) approach_s(&f->rot[1], to, 15, 0x71C);
        }
        baba_head_pos(f);
        break;
    case BABA_RECOVER:
        // EnDekubaba_RecoverFromAttackMiss: lying on the ground, then rearing
        // back up through a set of poses.
        update_anim(f, 0);
        if (f->state == 0) {
            scaled_step(&f->rot[0], -0x93E, 0x38E);
            scaled_step(&f->stem[0], -0x888, 0x16C);
            scaled_step(&f->stem[1], -0x888, 0x16C);
            if (scaled_step(&f->stem[2], -0x888, 0x16C)) f->state = 1;
        } else if (f->state == 11) {
            scaled_step(&f->rot[0], -0x93E, 0x200);
            scaled_step(&f->stem[0], -0xAAA, 0x200);
            scaled_step(&f->stem[2], -0x5C71, 0x200);
            if (scaled_step(&f->stem[1], 0x238C, 0x200)) f->state = 12;
        } else if (f->state == 18) {
            scaled_step(&f->rot[0], 0x2AA8, 0xAAA);
            if (scaled_step(&f->stem[0], 0x1554, 0x5B0)) f->state = 25;
            scaled_step(&f->stem[1], -0x38E3, 0xAAA);
            scaled_step(&f->stem[2], -0x5C71, 0x2D8);
        } else if (f->state == 25) {
            scaled_step(&f->rot[0], -0x5550, 0xAAA);
            if (scaled_step(&f->stem[0], -0x6388, 0x93E)) f->state = 26;
            scaled_step(&f->stem[1], -0x3FFC, 0x4FA);
            scaled_step(&f->stem[2], -0x238C, 0x444);
        } else if (f->state == 26) {
            scaled_step(&f->rot[0], 0x1800, 0x93E);
            if (scaled_step(&f->stem[0], -0x1555, 0x71C)) f->state = 27;
            scaled_step(&f->stem[1], -0x38E3, 0x2D8);
            scaled_step(&f->stem[2], -0x5C71, 0x5B0);
        } else if (f->state >= 27) {
            if (++f->state > 30) {
                if (xz < 80.0f * f->sf) baba_setup_prepare(f);
                else baba_setup_chomp_air(f);
            }
        } else {
            f->state++;
            if (f->state >= 12) scaled_step(&f->stem[2], -0x5C71, 0x88);
        }
        baba_head_pos(f);
        break;
    case BABA_SOOTHE:
        update_anim(f, 0);
        if (f->state >= 9) {
            int remains = 0;
            remains |= smooth_step_s(&f->rot[0], 0x1800, 1, 0x11C6, 0x71C);
            remains |= smooth_step_s(&f->stem[0], -0x1555, 1, 0xAAA, 0x71C);
            remains |= smooth_step_s(&f->stem[1], -0x38E3, 1, 0xE38, 0x71C);
            remains |= smooth_step_s(&f->stem[2], -0x5C71, 1, 0x11C6, 0x71C);
            if (!remains) f->state = 8;
        } else {
            if (f->state) f->state--;
            if (f->state == 0) baba_setup_chomp_air(f);
        }
        baba_head_pos(f);
        break;
    case BABA_ATTACKED: {
        update_anim(f, 0);
        int up = 1;
        up &= scaled_step(&f->rot[0], -0x4000, 0xE38);
        up &= scaled_step(&f->stem[0], -0x4000, 0xE38);
        up &= scaled_step(&f->stem[1], -0x4000, 0xE38);
        up &= scaled_step(&f->stem[2], -0x4000, 0xE38);
        if (up) {
            if (f->health == 0) {
                play_anim(f, 0, BABA_ANIM_CHOMP, -1.5f, 0, -1.0f);
                f->action = BABA_DIE;
            } else if (f->state == ATTACKED_STRENGTHENED) {
                if (xz < 80.0f * f->sf) baba_setup_prepare(f);
                else baba_setup_soothe(f);
            } else {
                // EnDekubaba_SetupVulnerable: upright, chomping (weakened)
                // or still (stunned), its stem open to the sword.
                if (f->state == ATTACKED_WEAKENED) {
                    play_anim(f, 0, BABA_ANIM_CHOMP, 4.0f, 1, 0.0f);
                    f->state = 40;
                } else {
                    play_anim(f, 0, BABA_ANIM_CHOMP, 0.0f, 1, 0.0f);
                    f->state = 60;
                }
                f->pos[0] = f->home[0];
                f->pos[1] = f->home[1] + 60.0f * f->sf;
                f->pos[2] = f->home[2];
                f->action = BABA_VULNERABLE;
            }
        }
        if (f->action == BABA_ATTACKED) baba_head_pos(f);
        break;
    }
    case BABA_VULNERABLE:
        update_anim(f, 0);
        if (f->state) f->state--;
        if (f->state == 0) {
            if (xz < 80.0f * f->sf) baba_setup_prepare(f);
            else baba_setup_soothe(f);
        }
        break;
    case BABA_WOBBLE:
        update_anim(f, 0);
        scaled_step(&f->rot[0], f->stem[0], 0x71C);
        scaled_step(&f->stem[0], f->stem[1], 0x71C);
        scaled_step(&f->stem[1], f->stem[2], 0x71C);
        if (scaled_step(&f->stem[2], f->wobble, 0x71C))
            f->wobble = (s16)(-16384.0f - ((f->wobble + 0x4000) * 0.8f));
        if (abs_i((s16)(f->wobble + 0x4000)) < 0x100) {
            if (xz < 80.0f * f->sf) baba_setup_prepare(f);
            else baba_setup_soothe(f);
        }
        baba_head_pos(f);
        break;
    case BABA_DIE_STICK:
        // The head flies off backwards, falls and bursts, leaving a Deku Stick.
        f->speed = step_to(f->speed, 0.0f, f->sf * 0.1f);
        if (f->state == 0) {
            scaled_step(&f->rot[0], 0x4800, 0x71C);
            scaled_step(&f->stem[0], 0x4800, 0x71C);
            scaled_step(&f->stem[1], 0x4800, 0x71C);
            const int landed = ground_move(f, 10.0f, 15.0f * f->sf);
            if (landed) {
                f->scale = 0.03f;
                f->rot[0] = (s16)(f->rot[0] - 0x4000);
                f->state = 200;
                f->action = BABA_STICK;
            }
        }
        break;
    case BABA_STICK:
        if (f->state) f->state--;
        // Actor_OfferGetItemNearby: Link picks it up when close.
        if (f->state == 0) { kill(f); break; }
        if (dist_xz(f->pos, p->x, p->z) < 50.0f && fabsf(p->y - f->pos[1]) < 10.0f &&
            p->ammo[ITEM_DEKU_STICK] < 10) {
            p->ammo[ITEM_DEKU_STICK]++;
            kill(f);
        }
        break;
    case BABA_DIE:
        // Shrinks spinning into the ground and drops Deku Nuts.
        f->pos[1] = step_to(f->pos[1], f->home[1], f->sf * 5.0f);
        f->scale = step_to(f->scale, f->sf * 0.001f, f->sf * 0.001f);
        f->rot[2] = (s16)(f->rot[2] + 0x1C70);
        if (f->scale <= f->sf * 0.001f) {
            dungeon_spawn_drop(DROP_NUTS, f->pos[0], f->home[1], f->pos[2]);
            fx_enemy_death(f->pos[0], f->pos[1], f->pos[2]);
            kill(f);
        }
        break;
    }
}

// EnDekubaba_CheckCollide: the head (and, while vulnerable, the stem).
static void baba_damage(Foe *f, int dmg, int stun)
{
    if (f->action == BABA_WAIT || f->action >= BABA_DIE_STICK || f->action == BABA_ATTACKED ||
        f->action == BABA_WOBBLE) return;
    int health = f->health - dmg;
    if (f->action != BABA_VULNERABLE) {
        if (stun) { baba_setup_attacked(f, ATTACKED_STUNNED); return; }
        if (f->action == BABA_RECOVER) {
            if (health <= 0) health = 1;
            baba_setup_attacked(f, ATTACKED_WEAKENED);
        } else {
            baba_setup_attacked(f, ATTACKED_STRENGTHENED);
        }
    } else {
        if (stun) return;
        if (health > 0) {
            f->wobble = -0x6000;
            f->stem[2] = -0x5000;
            f->stem[1] = -0x4800;
            set_flash(f, ENEMY_TINT_RED, 35);
            sfx_play_at(SFX_BABA_DAMAGE, f->pos[0], f->pos[1], f->pos[2]);
            f->action = BABA_WOBBLE;
        } else {
            f->state = 0;
            f->anim_speed = 0.0f;
            f->gravity = -0.8f;
            f->vel_y = 4.0f;
            f->move_yaw = (s16)(f->rot[1] + 0x8000);
            f->speed = f->sf * 3.0f;
            f->action = BABA_DIE_STICK;
            sfx_play_at(SFX_BABA_DAMAGE, f->pos[0], f->pos[1], f->pos[2]);
        }
    }
    f->health = health < 0 ? 0 : health;
}

static void baba_hits(Foe *f, Player *p, int nut)
{
    int dmg;
    if (nut) baba_damage(f, 0, 1);
    const int head_open = f->action != BABA_WAIT && f->action < BABA_DIE_STICK;
    if (head_open && weapon_hit(f, p, f->pos, 15.0f * f->sf, 15.0f * f->sf, &dmg)) baba_damage(f, dmg, 0);
    if (f->action == BABA_VULNERABLE) {
        // The stem: upright between the head and the ground.
        const float c[3] = { f->home[0], f->home[1], f->home[2] };
        if (weapon_hit(f, p, c, 8.0f * f->sf, 60.0f * f->sf, &dmg)) baba_damage(f, dmg, 0);
    }
    // The head bites while lunging (AT on in EnDekubaba_Attack).
    if (f->action == BABA_ATTACK && touches_link(f->pos, 15.0f * f->sf, 15.0f * f->sf, p) && p->invincibility == 0) {
        hurt_link(f, p, 8, 0, 0.0f, 0.0f);
        baba_setup_soothe(f);      // AT_HIT
    }
}

static void baba_init(Foe *f)
{
    f->sf = f->pl->params == 1 ? 2.5f : 1.0f;      // EN_DEKUBABA_TYPE_BIG
    f->health = f->pl->params == 1 ? 4 : 2;
    f->rot[1] = f->pl->yaw;
    play_anim(f, 0, BABA_ANIM_CHOMP, 1.0f, 0, 0.0f);
    baba_setup_wait(f);
    f->state = 0;
}

static int baba_draw(const Foe *f, const FoeView *v, int tint)
{
    int tris = 0;
    s16 pose[(ENEMY_MAX_LIMBS + 1) * 3];
    if (f->action == BABA_STICK) {
        if (f->state > 40 || (f->state & 1)) {
            glPushMatrix();
            glTranslatef(v->pos[0] * OOT_TO_DS, (v->pos[1] + 10.0f) * OOT_TO_DS, v->pos[2] * OOT_TO_DS);
            glRotateYi(v->rot[1] >> 1);
            glRotateXi(v->rot[0] >> 1);
            const float k = v->scale / 0.01f;
            glScalef(k, k, k);
            tris += enemy_model_draw_part(0, BABA_PART_STICK, ENEMY_TINT_NONE);
            glPopMatrix(1);
        }
        return tris;
    }
    // The head.
    enemy_model_sample(0, f->anim, f->frame, pose);
    glPushMatrix();
    glTranslatef(v->pos[0] * OOT_TO_DS, v->pos[1] * OOT_TO_DS, v->pos[2] * OOT_TO_DS);
    glRotateYi(v->rot[1] >> 1);
    glRotateXi(v->rot[0] >> 1);
    glRotateZi(v->rot[2] >> 1);
    float k = v->scale / 0.01f;
    glScalef(k, k, k);
    tris += enemy_model_draw(0, pose, tint);
    glPopMatrix(1);
    // The stem (EnDekubaba_DrawStem / DrawStem0).
    const float sf = f->sf;
    if (f->action == BABA_WAIT) {
        glPushMatrix();
        glTranslatef(f->home[0] * OOT_TO_DS, (f->home[1] - 6.0f * sf) * OOT_TO_DS, f->home[2] * OOT_TO_DS);
        glRotateYi(v->rot[1] >> 1);
        glRotateXi(v->stem[0] >> 1);
        k = sf;
        glScalef(k, k, k);
        tris += enemy_model_draw_part(0, BABA_PART_STEM0, tint);
        glPopMatrix(1);
    } else if (f->action != BABA_DIE) {
        float at[3] = { v->pos[0], v->pos[1], v->pos[2] };
        const int parts = f->action == BABA_DIE_STICK ? 2 : 3;
        for (int i = 0; i < parts; i++) {
            at[1] += 20.0f * sin_s(v->stem[i]) * sf;
            const float dxz = cos_s(v->stem[i]) * 20.0f * sf;
            at[0] -= dxz * sin_s(v->rot[1]);
            at[2] -= dxz * cos_s(v->rot[1]);
            glPushMatrix();
            glTranslatef(at[0] * OOT_TO_DS, at[1] * OOT_TO_DS, at[2] * OOT_TO_DS);
            glRotateYi(v->rot[1] >> 1);
            glRotateXi(v->stem[i] >> 1);
            glScalef(sf, sf, sf);
            tris += enemy_model_draw_part(0, BABA_PART_STEM0 + i, tint);
            glPopMatrix(1);
        }
    }
    // The leaves at the base.
    glPushMatrix();
    glTranslatef(f->home[0] * OOT_TO_DS, f->home[1] * OOT_TO_DS, f->home[2] * OOT_TO_DS);
    glRotateYi(f->pl->yaw >> 1);
    glScalef(sf, sf, sf);
    tris += enemy_model_draw_part(0, BABA_PART_LEAVES, ENEMY_TINT_NONE);
    glPopMatrix(1);
    return tris;
}

// ---- EnSt (Skulltula) -------------------------------------------------------------

enum { ST_CEILING, ST_DROP, ST_LAND, ST_GROUND, ST_RETURN, ST_BOUNCE, ST_FINISH, ST_DIE };

static int st_close_to_player(const Foe *f, const Player *p)
{
    if (f->spin_hit) return 0;
    if (dist_xz(f->pos, p->x, p->z) > 160.0f) return 0;
    const float dy = f->pos[1] - p->y;
    if (dy < 0.0f || dy > 400.0f) return 0;
    return p->y >= f->floor_y - 1.0f;
}

static void st_init(Foe *f)
{
    f->size = f->pl->params == 1 ? 1.4f : 1.0f;
    f->scale = 0.04f * f->size;
    f->health = 2;
    f->rot[1] = f->move_yaw = f->initial_yaw = f->pl->yaw;
    float fy;
    f->floor_y = scene_floor_height(f->pos[0], f->pos[2], f->pos[1], &fy) ? fy : f->pos[1] - 400.0f;
    play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE, 1.0f, 1, 0.0f);
    f->rot_away = 60;
    f->action = (f->pos[1] - f->floor_y <= 32.0f * f->size) ? ST_GROUND : ST_CEILING;
    if (f->action == ST_GROUND) f->pos[1] = f->floor_y + 32.0f * f->size;
}

// EnSt_UpdateYaw: on the ground it turns its back to Link for 30 frames,
// then its face, and so on; spinning when hit or after hitting him.
static void st_update_yaw(Foe *f, const Player *p)
{
    if (f->stun) {
        if (f->stun < 30) f->rot[1] = (s16)(f->rot[1] + ((f->stun & 1) ? 0x800 : -0x800));
        return;
    }
    if (f->sway || f->death) return;
    if (f->spin_hit || f->spin_gave) {
        f->rot[1] = (s16)(f->rot[1] + 0x2000);
        return;
    }
    if (f->action != ST_GROUND) {
        f->rot_away = 30;
        f->rot_toward = 0;
    }
    u16 dir = 0;
    if (f->rot_away) {
        if (--f->rot_away == 0) f->rot_toward = 30;
    } else if (f->rot_toward) {
        if (--f->rot_toward == 0) f->rot_away = 30;
        dir = 0x8000;
    }
    const s16 target = (s16)((f->action == ST_GROUND ? yaw_to(f->pos, p->x, p->z) : f->initial_yaw) ^ dir);
    if (abs_i((s16)(f->rot[1] - target)) <= 0x4000) smooth_step_s(&f->rot[1], target, 4, 0x2000, 1);
    else f->rot[1] = (s16)(f->rot[1] + 0x2000);
    int timer = -1;
    if (dir == 0 && f->rot_away < 10) timer = f->rot_away;
    else if (dir == 0x8000 && f->rot_toward < 10) timer = f->rot_toward;
    if (timer >= 0) f->rot[1] = (s16)(f->rot[1] + ((timer & 1) ? 0x800 : -0x800));
}

static void st_bob(Foe *f)
{
    const float target = ((step_tick / 3) & 8) ? -0.5f : 0.5f;
    f->vel_y += (target - f->vel_y) * 0.4f;
}

static void st_act(Foe *f, Player *p)
{
    if (f->hurt) f->hurt--;
    if (f->spin_hit) f->spin_hit--;
    if (f->spin_gave) f->spin_gave--;
    if (f->sway) f->sway--;
    switch (f->action) {
    case ST_CEILING:
        if (st_close_to_player(f, p)) {
            play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_LAND, 1.0f, 0, 0.0f);
            f->vel_y = -10.0f;
            f->action = ST_DROP;
        } else {
            st_bob(f);
        }
        break;
    case ST_DROP:
        if (!st_close_to_player(f, p)) {
            play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE, 4.0f, 0, 0.0f);
            f->action = ST_RETURN;
        } else if (f->pos[1] + f->vel_y * 2.0f - f->floor_y <= 32.0f * f->size) {
            f->pos[1] = f->floor_y + 32.0f * f->size;
            play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_LAND, 1.0f, 0, 0.0f);
            f->action = ST_LAND;
            sfx_play_at(SFX_SKULL_DOWN, f->pos[0], f->pos[1], f->pos[2]);
            f->timer = 0;
        }
        break;
    case ST_LAND:
        if (f->anim_done) play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE, 1.0f, 1, 0.0f);
        if (f->floor_y + 32.0f * f->size < f->pos[1]) f->action = ST_GROUND;
        else f->vel_y += (2.0f - f->vel_y) * 0.3f;
        break;
    case ST_GROUND:
        if (f->anim_done) play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE, 1.0f, 1, 0.0f);
        if (!st_close_to_player(f, p)) {
            play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE, 4.0f, 0, 0.0f);
            f->action = ST_RETURN;
        } else {
            st_bob(f);
            // EnSt_WaitOnGround: the laugh every 64 frames.
            if (++f->timer2 >= 64) { f->timer2 = 0; sfx_play_at(SFX_SKULL_LAUGH, f->pos[0], f->pos[1], f->pos[2]); }
        }
        break;
    case ST_RETURN: {
        const float last = (float)(enemy_model_frames(ENEMY_MODEL_SKULLTULA, f->anim) - 1);
        const float pct = last > 0.0f ? f->frame / last : 1.0f;
        if (pct >= 1.0f) play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE, 4.0f, 0, 0.0f);
        if (st_close_to_player(f, p)) {
            play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_LAND, 1.0f, 0, 0.0f);
            f->vel_y = -10.0f;
            f->action = ST_DROP;
        } else if (f->pos[1] + f->vel_y * 2.0f >= f->home[1]) {
            play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE, 1.0f, 1, 0.0f);
            f->action = ST_CEILING;
        } else {
            f->vel_y = 4.0f * pct;
        }
        break;
    }
    case ST_BOUNCE:
    case ST_FINISH: {
        // EnSt_BounceAround / FinishBouncing: it tumbles, bouncing lower each
        // time, then rolls onto its back.
        f->vel_y += f->gravity;
        f->pos[0] += sin_s(f->move_yaw) * f->speed;
        f->pos[2] += cos_s(f->move_yaw) * f->speed;
        f->pos[1] += f->vel_y;
        float fy;
        const int ground = scene_floor_height(f->pos[0], f->pos[2], f->pos[1] + 20.0f, &fy) && f->pos[1] <= fy;
        if (ground) f->pos[1] = fy;
        if (f->action == ST_BOUNCE) {
            f->rot[0] = (s16)(f->rot[0] + 0x800);
            f->rot[2] = (s16)(f->rot[2] - 0x800);
            f->y_offset = step_to(f->y_offset, 400.0f, 100.0f);
            if (ground && f->vel_y <= 0.0f && f->bounces) {
                f->vel_y = 6.0f / (4 - f->bounces);
                if (--f->bounces == 0) {
                    f->vel_y = 0.0f;
                    f->speed = 1.0f;
                    f->gravity = -2.0f;
                    f->action = ST_FINISH;
                }
            }
        } else {
            if (--f->death <= 0) {
                f->timer = 8;
                f->action = ST_DIE;
                break;
            }
            smooth_step_s(&f->rot[0], 0x3FFC, 4, 0x2710, 1);
            smooth_step_s(&f->rot[2], 0, 4, 0x2710, 1);
            if (ground && f->vel_y < 0.0f) f->vel_y = 0.0f;
        }
        return;
    }
    case ST_DIE:
        if (--f->timer <= 0) {
            drop_random(f->pos, 14);
            fx_enemy_death(f->pos[0], f->pos[1], f->pos[2]);
            kill(f);
        }
        return;
    }
    if (f->stun == 0 && f->sway == 0) f->pos[1] += f->vel_y;
    st_update_yaw(f, p);
    if (f->stun) f->stun--;
}

static void st_damage(Foe *f, int dmg, int stun)
{
    if (f->action >= ST_BOUNCE || f->hurt) return;
    f->hurt = 8;
    if (stun) {
        if (!f->stun) { f->stun = 120; set_flash(f, ENEMY_TINT_BLUE, 120); }
        return;
    }
    f->sway = f->stun = 0;
    f->spin_gave = 1;
    play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE, 1.0f, 1, 0.0f);
    f->spin_hit = enemy_model_frames(ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE);
    set_flash(f, ENEMY_TINT_RED, f->spin_hit);
    f->health -= dmg;
    if (f->health > 0) return;
    f->health = 0;
    f->bounces = 3;
    f->death = 20;
    f->gravity = -1.0f;
    f->action = ST_BOUNCE;
}

static void st_hits(Foe *f, Player *p, int nut)
{
    if (nut) st_damage(f, 0, 1);
    if (f->action >= ST_BOUNCE) return;
    const float body_y = f->pos[1] - 24.0f * f->size;
    const float c[3] = { f->pos[0], body_y, f->pos[2] };
    int dmg;
    if (weapon_hit(f, p, c, 32.0f * f->size, 50.0f * f->size, &dmg)) {
        // The front is a hard shield (colliderCylinders[2]): a blow from the
        // side it faces only makes it sway; its back takes the damage.
        const s16 to_link = yaw_to(f->pos, p->x, p->z);
        if (abs_i((s16)(to_link - f->rot[1])) < 0x4000 && !f->stun) {
            f->sway = 60;
            sfx_play_at(SFX_SWORD_STRIKE_HARD, f->pos[0], f->pos[1], f->pos[2]);
            fx_hit_weapon(FX_HIT_METAL, &p->weapon, c, 50.0f * f->size);
        } else {
            f->hurt = 0;
            st_damage(f, dmg, 0);
        }
    }
    // Touching Link: half a heart and a big knockback (EnSt_CheckHitPlayer).
    if (!f->stun && !f->spin_hit && f->action != ST_CEILING && f->action != ST_RETURN &&
        touches_link(c, 20.0f * f->size, 60.0f * f->size, p) && p->invincibility == 0) {
        f->spin_gave = 30;
        const PlayerHit hit = { .damage = 8, .x = f->pos[0], .z = f->pos[2], .knockback = 2,
                                .knockback_speed = 4.0f, .knockback_vel_y = 6.0f };
        player_hit(p, &hit);
    }
}

static int st_draw(const Foe *f, const FoeView *v, int tint)
{
    s16 pose[(ENEMY_MAX_LIMBS + 1) * 3];
    enemy_model_sample(ENEMY_MODEL_SKULLTULA, f->anim, f->frame, pose);
    glPushMatrix();
    glTranslatef(v->pos[0] * OOT_TO_DS, (v->pos[1] + f->y_offset * v->scale) * OOT_TO_DS, v->pos[2] * OOT_TO_DS);
    glRotateYi(v->rot[1] >> 1);
    glRotateXi(v->rot[0] >> 1);
    glRotateZi(v->rot[2] >> 1);
    const float k = v->scale / 0.01f;
    glScalef(k, k, k);
    const int tris = enemy_model_draw(ENEMY_MODEL_SKULLTULA, pose, tint);
    glPopMatrix(1);
    // Its thread up to where it hangs from.
    if (f->action < ST_BOUNCE) {
        glBindTexture(0, 0);
        glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
        glColor3b(220, 220, 220);
        const float x = v->pos[0] * OOT_TO_DS, z = v->pos[2] * OOT_TO_DS, w = 0.4f * OOT_TO_DS;
        glBegin(GL_QUADS);
        glVertex3f(x - w, f->home[1] * OOT_TO_DS + 1.0f, z);
        glVertex3f(x + w, f->home[1] * OOT_TO_DS + 1.0f, z);
        glVertex3f(x + w, v->pos[1] * OOT_TO_DS, z);
        glVertex3f(x - w, v->pos[1] * OOT_TO_DS, z);
        glEnd();
    }
    return tris + 2;
}

// ---- EnSw (Skullwalltula, Gold Skulltula) -----------------------------------------

enum { WALL_IDLE, WALL_DASH, WALL_STOP, WALL_RETURN, WALL_FALL, WALL_POP, WALL_TOKEN };

static void sw_init(Foe *f)
{
    u16 params = f->pl->params;
    int type = (params >> 13) & 7;
    if (params & 0x8000) type = ((params - 0x8000) >> 13 & 7) + 1;
    f->gold = type > 0;
    f->health = f->gold ? 2 : 1;
    f->scale = 0.02f;
    f->rot[1] = f->move_yaw = f->pl->yaw;
    // func_80B0DFFC: onto the wall behind it, 6 out from it.
    float from[3] = { f->pos[0], f->pos[1], f->pos[2] };
    float to[3] = { f->pos[0] - sin_s(f->rot[1]) * 60.0f, f->pos[1], f->pos[2] - cos_s(f->rot[1]) * 60.0f };
    if (scene_camera_clip(from, to)) {
        f->pos[0] = to[0] + sin_s(f->rot[1]) * 6.0f;
        f->pos[2] = to[2] + cos_s(f->rot[1]) * 6.0f;
    }
    memcpy(f->home, f->pos, sizeof(f->home));
    play_anim(f, ENEMY_MODEL_SKULLTULA, ST_ANIM_IDLE, 0.0f, 1, 0.0f);
    f->timer = 15 + (int)(f->pl->x & 31);
    f->action = WALL_IDLE;
}

// func_80B0DE34: the angle on the wall from its middle towards a point.
static s16 sw_wall_angle(const Foe *f, const float at[3])
{
    const s16 yaw = (s16)(yaw_to(f->pos, at[0], at[2]) - f->rot[1]);
    const float dx = at[0] - f->pos[0], dz = at[2] - f->pos[2];
    const s16 pitch = (s16)((s16)(atan2f(at[1] - f->pos[1], sqrtf(dx * dx + dz * dz)) * (32768.0f / PI)) - 0x4000);
    return (s16)(pitch * (yaw >= 0 ? -1 : 1));
}

static void sw_act(Foe *f, Player *p)
{
    if (f->hurt) f->hurt--;
    const float link[3] = { p->x, p->y + 30.0f, p->z };
    const float dx = link[0] - f->pos[0], dy = link[1] - f->pos[1], dz = link[2] - f->pos[2];
    const float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    switch (f->action) {
    case WALL_IDLE:
        // Turning on the wall now and then; a climbing Link within 130 in
        // front of it makes it dash (func_80B0DEA8: PLAYER_STATE1_21).
        update_anim(f, ENEMY_MODEL_SKULLTULA);
        if (f->timer2 > 0) {
            f->timer2--;
            f->anim_speed = step_to(f->anim_speed, 0.0f, 1.0f);
        } else {
            f->anim_speed = step_to(f->anim_speed, 6.0f, 1.0f);
            if (scaled_step(&f->rot[2], f->rot_z_target, 0x3E8)) {
                f->rot_z_target = (s16)(((f->pl->y * 37 + step_tick) % 20000 + 0x2EE0) * ((step_tick & 1) ? 1 : -1) +
                                        f->rot[2]);
                f->timer2 = 10 + (step_tick % 30);
            }
        }
        if (f->gold) break;
        if (f->timer) f->timer--;
        if (f->timer == 0 && p->state == PS_CLIMB && dist < 130.0f &&
            abs_i((s16)(sw_wall_angle(f, link) - f->rot[2])) < 0x1FC2) {
            f->timer = 20;
            f->action = WALL_DASH;
        }
        break;
    case WALL_DASH:
        // At Link along the wall for 20 frames, then back home.
        update_anim(f, ENEMY_MODEL_SKULLTULA);
        f->anim_speed = 6.0f;
        if (f->timer) f->timer--;
        if (f->timer && p->state == PS_CLIMB && dist < 130.0f) {
            memcpy(f->dash_to, link, sizeof(f->dash_to));
            scaled_step(&f->rot[2], sw_wall_angle(f, link), 0xFA0);
            f->speed += (8.0f - f->speed) * 0.3f;
            if (dist > 0.0f) {
                // Along the wall's plane only.
                const float nx = sin_s(f->rot[1]), nz = cos_s(f->rot[1]);
                float mx = dx / dist, my = dy / dist, mz = dz / dist;
                const float into = mx * nx + mz * nz;
                mx -= into * nx;
                mz -= into * nz;
                f->pos[0] += mx * f->speed;
                f->pos[1] += my * f->speed;
                f->pos[2] += mz * f->speed;
            }
        } else {
            f->action = WALL_RETURN;
        }
        break;
    case WALL_RETURN: {
        update_anim(f, ENEMY_MODEL_SKULLTULA);
        f->speed = step_to(f->speed, 2.0f, 1.0f);
        const float hx = f->home[0] - f->pos[0], hy = f->home[1] - f->pos[1], hz = f->home[2] - f->pos[2];
        const float hd = sqrtf(hx * hx + hy * hy + hz * hz);
        if (hd <= 4.0f) {
            memcpy(f->pos, f->home, sizeof(f->pos));
            f->timer = 10;
            f->action = WALL_IDLE;
        } else {
            f->pos[0] += hx / hd * f->speed;
            f->pos[1] += hy / hd * f->speed;
            f->pos[2] += hz / hd * f->speed;
        }
        break;
    }
    case WALL_FALL: {
        // func_80B0DB00: off the wall, tumbling, a few bounces, then it bursts.
        f->rot[0] = (s16)(f->rot[0] + 0x1000);
        f->rot[2] = (s16)(f->rot[2] + 0x1000);
        f->vel_y += -1.0f;
        f->pos[1] += f->vel_y;
        float fy;
        if (scene_floor_height(f->pos[0], f->pos[2], f->pos[1] + 20.0f, &fy) && f->pos[1] <= fy && f->vel_y < 0.0f) {
            f->pos[1] = fy;
            if (f->state == 0) {
                f->timer = 10;
                f->action = WALL_POP;
            } else {
                f->vel_y = (f->state--) * 8.0f * 0.5f;
            }
        }
        break;
    }
    case WALL_POP:
        f->rot[0] = (s16)(f->rot[0] + 0x1000);
        f->rot[2] = (s16)(f->rot[2] + 0x1000);
        if (--f->timer <= 0) {
            drop_random(f->pos, 3);
            fx_enemy_death(f->pos[0], f->pos[1], f->pos[2]);
            kill(f);
        }
        break;
    case WALL_TOKEN:
        // EnSi: the token turns where the Gold Skulltula was; touching it
        // collects it.
        f->rot[1] = (s16)(f->rot[1] + 0x400);
        if (dist_xz(f->pos, p->x, p->z) < 30.0f && fabsf(p->y + 20.0f - f->pos[1]) < 40.0f) {
            tokens++;
            sfx_play(SFX_GET_ITEM, 110, 64);
            f->gone = 1;
            kill(f);
        }
        break;
    case WALL_STOP:
        break;
    }
}

static void sw_damage(Foe *f, int dmg)
{
    if (f->action >= WALL_FALL || f->hurt) return;
    f->hurt = 16;
    set_flash(f, ENEMY_TINT_RED, 16);
    sfx_play_at(SFX_SKULL_DAMAGE, f->pos[0], f->pos[1], f->pos[2]);
    f->health -= dmg;
    if (f->health > 0) return;
    f->health = 0;
    if (f->gold) {
        // func_80B0D878 then EnSi: it leaves a token.
        f->pos[0] += sin_s(f->rot[1]) * 10.0f;
        f->pos[2] += cos_s(f->rot[1]) * 10.0f;
        f->rot[0] = f->rot[2] = 0;
        f->scale = 0.25f;
        f->action = WALL_TOKEN;
    } else {
        f->state = 2;
        f->vel_y = 0.0f;
        f->action = WALL_FALL;
    }
}

static void sw_hits(Foe *f, Player *p)
{
    if (f->action >= WALL_FALL) return;
    int dmg;
    if (weapon_hit(f, p, f->pos, 21.0f, 21.0f, &dmg)) { f->hurt = 0; sw_damage(f, dmg); }
    // Touching Link: half a heart (a whole one for gold), knocking him off the wall.
    const float c[3] = { f->pos[0], f->pos[1] - 21.0f, f->pos[2] };
    if (touches_link(c, 21.0f, 42.0f, p) && p->invincibility == 0)
        hurt_link(f, p, f->gold ? 16 : 8, 1, 4.0f, 4.0f);
}

static int sw_draw(const Foe *f, const FoeView *v, int tint)
{
    glPushMatrix();
    glTranslatef(v->pos[0] * OOT_TO_DS, v->pos[1] * OOT_TO_DS, v->pos[2] * OOT_TO_DS);
    glRotateYi(v->rot[1] >> 1);
    if (f->action == WALL_TOKEN) {
        glScalef(v->scale / 0.01f, v->scale / 0.01f, v->scale / 0.01f);
        const int tris = enemy_model_draw_part(ENEMY_MODEL_SKULLTULA, ST_PART_TOKEN, ENEMY_TINT_NONE);
        glPopMatrix(1);
        return tris;
    }
    glRotateXi(v->rot[0] >> 1);
    glRotateZi(v->rot[2] >> 1);
    const float k = v->scale / 0.01f;
    glScalef(k, k, k);
    s16 pose[(ENEMY_MAX_LIMBS + 1) * 3];
    enemy_model_sample(ENEMY_MODEL_SKULLTULA, f->anim, f->frame, pose);
    const int tris = enemy_model_draw(ENEMY_MODEL_SKULLTULA, pose, tint != ENEMY_TINT_NONE ? tint
                                      : f->gold ? ENEMY_TINT_GOLD : ENEMY_TINT_NONE);
    glPopMatrix(1);
    return tris;
}

// ---- EnHintnuts (Deku Scrub) and EnNutsball --------------------------------------------

enum {
    NUTS_WAIT, NUTS_LOOK, NUTS_STAND, NUTS_THROW, NUTS_BURROW, NUTS_BEGIN_RUN, NUTS_RUN, NUTS_TALK, NUTS_LEAVE,
    NUTS_BEGIN_FREEZE, NUTS_FREEZE,
};

static void nuts_setup_wait(Foe *f)
{
    play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_UP, 0.0f, 0, 0.0f);
    f->timer = 100 + (f->pl->x & 63);
    memcpy(f->pos, f->home, sizeof(f->pos));
    f->action = NUTS_WAIT;
}

static void nuts_setup_burrow(Foe *f)
{
    play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_BURROW, 1.0f, 0, 0.0f);
    f->action = NUTS_BURROW;
}

static void nuts_setup_stand(Foe *f, int after_throw)
{
    play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_STAND, 1.0f, 1, 0.0f);
    f->timer = after_throw ? (2 | 0x1000) : 1;
    f->action = NUTS_STAND;
}

static void nuts_init(Foe *f)
{
    f->text_id = 0x1000 | (f->pl->params >> 8);
    f->state = f->pl->params & 0xFF;          // the puzzle's order (1-3), 0 elsewhere
    f->health = 1;
    f->scale = 0.01f;
    f->rot[1] = f->pl->yaw;
    // The scrub in the hint room goes once the puzzle room has been cleared.
    if (f->text_id == 0x109B && dungeon_room_cleared(9)) {
        f->alive = 0;
        return;
    }
    nuts_setup_wait(f);
}

static void spit_nut(const Foe *f)
{
    for (int i = 0; i < MAX_NUTS; i++) {
        Nut *n = &nuts[i];
        if (n->active) continue;
        memset(n, 0, sizeof(*n));
        n->active = 1;
        n->timer = 30;
        n->yaw = f->rot[1];
        n->pos[0] = f->pos[0] + sin_s(f->rot[1]) * 23.0f;
        n->pos[1] = f->pos[1] + 12.0f;
        n->pos[2] = f->pos[2] + cos_s(f->rot[1]) * 23.0f;
        return;
    }
}

// EnHintnuts_HitByScrubProjectile1/2: its own nut, bounced back.
static void nuts_hit_by_nut(Foe *f)
{
    if (f->action == NUTS_WAIT && f->anim_speed < 0.5f) return;
    if (f->action >= NUTS_BEGIN_RUN) return;
    if (f->text_id && !f->friendly && (f->state == 0 || puzzle_counter == 2)) f->friendly = 1;
    play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_UNBURROW, 1.0f, 0, 0.0f);
    sfx_play_at(SFX_SCRUB_DAMAGE, f->pos[0], f->pos[1], f->pos[2]);
    if (f->state > 0 && f->state < 4 && !f->friendly) {
        if (puzzle_counter == -4) puzzle_counter = 0;
        if (f->state == puzzle_counter + 1) puzzle_counter++;
        else {
            if (puzzle_counter > 0) puzzle_counter = -puzzle_counter;
            puzzle_counter--;
        }
        f->action = NUTS_BEGIN_FREEZE;
    } else {
        f->action = NUTS_BEGIN_RUN;
    }
}

static void nuts_act(Foe *f, Player *p)
{
    const float xz = dist_xz(f->pos, p->x, p->z);
    const s16 to_link = yaw_to(f->pos, p->x, p->z);
    switch (f->action) {
    case NUTS_WAIT: {
        // Hidden in its flower; it comes up when Link is 160 to 480 away.
        const int slow = f->anim_speed < 0.5f;
        if (slow && f->timer) f->timer--;
        if (!slow && xz < 120.0f) nuts_setup_burrow(f);
        else if (update_anim(f, ENEMY_MODEL_SCRUB)) {
            if (xz < 120.0f) nuts_setup_burrow(f);
            else if (f->timer == 0 && xz > 320.0f) {
                play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_LOOK, 1.0f, 1, 0.0f);
                f->timer = 2;
                f->action = NUTS_LOOK;
            } else nuts_setup_stand(f, 0);
        }
        if (slow && xz > 160.0f && fabsf(p->y - f->pos[1]) < 120.0f && (f->timer == 0 || xz < 480.0f))
        {
            if (f->anim_speed < 0.5f) sfx_play_at(SFX_SCRUB_UP, f->pos[0], f->pos[1], f->pos[2]);
            f->anim_speed = 1.0f;
        }
        break;
    }
    case NUTS_LOOK:
        update_anim(f, ENEMY_MODEL_SCRUB);
        if (on_frame(f, 0.0f) && f->timer) f->timer--;
        if (xz < 120.0f || f->timer == 0) nuts_setup_burrow(f);
        break;
    case NUTS_STAND:
        update_anim(f, ENEMY_MODEL_SCRUB);
        if (on_frame(f, 0.0f) && (f->timer & 0xFF)) f->timer--;
        if (!(f->timer & 0x1000)) approach_s(&f->rot[1], to_link, 2, 0xE38);
        if (xz < 120.0f || f->timer == 0x1000) nuts_setup_burrow(f);
        else if (f->timer == 0) {
            play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_SPIT, 1.0f, 0, 0.0f);
            f->action = NUTS_THROW;
        }
        break;
    case NUTS_THROW:
        approach_s(&f->rot[1], to_link, 2, 0xE38);
        if (xz < 120.0f) nuts_setup_burrow(f);
        else if (update_anim(f, ENEMY_MODEL_SCRUB)) nuts_setup_stand(f, 1);
        else if (on_frame(f, 6.0f)) { spit_nut(f); sfx_play_at(SFX_SCRUB_THROW, f->pos[0], f->pos[1], f->pos[2]); }
        break;
    case NUTS_BURROW:
        if (update_anim(f, ENEMY_MODEL_SCRUB)) nuts_setup_wait(f);
        f->pos[0] += (f->home[0] - f->pos[0]) * 0.5f;
        f->pos[2] += (f->home[2] - f->pos[2]) * 0.5f;
        break;
    case NUTS_BEGIN_RUN:
        if (update_anim(f, ENEMY_MODEL_SCRUB)) {
            f->run_yaw = (s16)(to_link + 0x8000);
            play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_RUN, 1.0f, 1, 0.0f);
            f->timer = 5;
            f->move_yaw = f->rot[1];
            f->action = NUTS_RUN;
        }
        approach_s(&f->rot[1], to_link, 2, 0xE38);
        break;
    case NUTS_RUN:
        // Running about in circles away from Link; once he catches it (it is
        // friendly now) it talks, else after a while it goes back home.
        update_anim(f, ENEMY_MODEL_SCRUB);
        if (on_frame(f, 0.0f) && f->timer) f->timer--;
        f->speed = step_to(f->speed, 7.5f, 1.0f);
        if (smooth_step_s(&f->move_yaw, f->run_yaw, 1, 0xE38, 0xB6) == 0) {
            if (f->timer == 0) {
                const s16 home = yaw_to(f->pos, f->home[0], f->home[2]);
                const s16 d = (s16)(home - to_link);
                f->run_yaw = abs_i(d) >= 0x2001 ? home : (s16)((d >= 0 ? -8192 : 8192) + to_link);
            } else {
                f->run_yaw = (s16)(to_link + 0x8000);
            }
        }
        {
            const float before[2] = { f->pos[0], f->pos[2] };
            ground_move(f, 18.0f, 32.0f);
            const float moved = fabsf(f->pos[0] - before[0]) + fabsf(f->pos[2] - before[1]);
            if (moved < f->speed * 0.3f) f->run_yaw = (s16)(f->run_yaw + 0x4000);     // a wall
        }
        f->rot[1] = (s16)(f->move_yaw + 0x8000);
        if (f->friendly && xz < 60.0f && text_start(f->text_id)) {
            play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_TALK, 1.0f, 1, 0.0f);
            f->speed = 0.0f;
            f->talking = 1;
            f->action = NUTS_TALK;
        } else if (f->timer == 0 && dist_xz(f->pos, f->home[0], f->home[2]) < 20.0f) {
            f->speed = 0.0f;
            nuts_setup_burrow(f);
        }
        break;
    case NUTS_TALK:
        update_anim(f, ENEMY_MODEL_SCRUB);
        smooth_step_s(&f->rot[1], to_link, 3, 0x400, 0x100);
        if (!text_active()) {
            // EnHintnuts_SetupLeave: a recovery heart, then it runs off.
            play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_RUN, 1.0f, 1, 0.0f);
            f->speed = 3.0f;
            f->timer = 100;
            f->move_yaw = f->rot[1];
            dungeon_spawn_drop(DROP_HEART, f->pos[0], f->pos[1], f->pos[2]);
            f->action = NUTS_LEAVE;
        }
        break;
    case NUTS_LEAVE:
        update_anim(f, ENEMY_MODEL_SCRUB);
        if (f->timer) f->timer--;
        scaled_step(&f->rot[1], (s16)(to_link + 0x8000), 0x800);
        f->move_yaw = f->rot[1];
        ground_move(f, 18.0f, 32.0f);
        if (f->timer == 0) {
            if (f->state == 3) {
                dungeon_set_room_cleared(f->room);
                puzzle_counter = 3;
            }
            f->gone = 1;
            kill(f);
        }
        break;
    case NUTS_BEGIN_FREEZE:
        if (update_anim(f, ENEMY_MODEL_SCRUB)) {
            play_anim(f, ENEMY_MODEL_SCRUB, NUTS_ANIM_FREEZE, 1.0f, 1, 0.0f);
            set_flash(f, ENEMY_TINT_BLUE, 1);
            f->timer = 0;
            if (puzzle_counter == -3) puzzle_counter = -4;
            f->action = NUTS_FREEZE;
        }
        break;
    case NUTS_FREEZE:
        set_flash(f, ENEMY_TINT_BLUE, 2);
        update_anim(f, ENEMY_MODEL_SCRUB);
        if (f->timer == 0) {
            if (puzzle_counter == 3) f->timer = 1;
            else if (puzzle_counter == -4) f->timer = 2;
        } else {
            f->pos[1] = step_to(f->pos[1], f->home[1] - 35.0f, 7.0f);
            if (f->pos[1] <= f->home[1] - 35.0f) {
                if (f->timer == 1) { f->gone = 1; kill(f); }
                else { f->flash = 0; nuts_setup_wait(f); }
            }
        }
        break;
    }
}

static void nuts_hits(Foe *f, Player *p, int nut)
{
    // Struck by anything but its nut, it ducks back in (EnHintnuts_ColliderCheck).
    const int up = !(f->action == NUTS_WAIT && f->frame < 9.0f) && f->action != NUTS_BURROW &&
                   f->action < NUTS_BEGIN_RUN;
    if (!up) return;
    int dmg;
    if (weapon_hit(f, p, f->pos, 18.0f, 32.0f, &dmg)) nuts_setup_burrow(f);
    if (nut) { nuts_hit_by_nut(f); return; }
}

static int nuts_draw(const Foe *f, const FoeView *v, int tint)
{
    s16 pose[(ENEMY_MAX_LIMBS + 1) * 3];
    enemy_model_sample(ENEMY_MODEL_SCRUB, f->anim, f->frame, pose);
    glPushMatrix();
    glTranslatef(v->pos[0] * OOT_TO_DS, v->pos[1] * OOT_TO_DS, v->pos[2] * OOT_TO_DS);
    glRotateYi(v->rot[1] >> 1);
    int tris = enemy_model_draw(ENEMY_MODEL_SCRUB, pose, tint);
    glPopMatrix(1);
    // Its flower stays at home (the child actor, params 0xA).
    glPushMatrix();
    glTranslatef(f->home[0] * OOT_TO_DS, f->home[1] * OOT_TO_DS, f->home[2] * OOT_TO_DS);
    glRotateYi(f->pl->yaw >> 1);
    tris += enemy_model_draw_part(ENEMY_MODEL_SCRUB, NUTS_PART_FLOWER, ENEMY_TINT_NONE);
    glPopMatrix(1);
    return tris;
}

// EnNutsball: 10 a frame for 30 frames, then falling; Link's Deku Shield
// sends it back the way he faces, and back at the scrubs it hits them.
static void nuts_projectiles(Player *p)
{
    for (int i = 0; i < MAX_NUTS; i++) {
        Nut *n = &nuts[i];
        if (!n->active) continue;
        if (--n->timer == 0) n->vel_y = -1.0f;
        if (n->timer < 0) n->vel_y -= 1.0f;
        n->spin = (s16)(n->spin + 0x2AA8);
        const float from[3] = { n->pos[0], n->pos[1], n->pos[2] };
        n->pos[0] += sin_s(n->yaw) * 10.0f;
        n->pos[2] += cos_s(n->yaw) * 10.0f;
        n->pos[1] += n->vel_y;
        float to[3] = { n->pos[0], n->pos[1], n->pos[2] };
        if (scene_camera_clip(from, to) || n->timer < -300) { n->active = 0; continue; }
        if (!n->reflected) {
            const float c[3] = { n->pos[0], n->pos[1] - 6.0f, n->pos[2] };
            if (touches_link(c, 13.0f, 13.0f, p)) {
                const PlayerHit hit = { .damage = 8, .x = from[0], .z = from[2], .blockable = 1 };
                if (player_hit(p, &hit) == PLAYER_HIT_BLOCKED) {
                    n->reflected = 1;
                    n->yaw = p->shape_yaw;
                    n->timer = 30;
                    n->vel_y = 0.0f;
                } else {
                    n->active = 0;
                }
            }
        } else {
            for (int k = 0; k < foe_count; k++) {
                Foe *f = &foes[k];
                if (!f->alive || f->kind != ENEMY_KIND_SCRUB) continue;
                if (dist_xz(f->pos, n->pos[0], n->pos[2]) < 18.0f + 13.0f && n->pos[1] > f->pos[1] - 10.0f &&
                    n->pos[1] < f->pos[1] + 40.0f) {
                    nuts_hits(f, p, 1);
                    n->active = 0;
                    break;
                }
            }
        }
    }
}

// ---- EnGoma (Gohma Larva) -------------------------------------------------------------

enum {
    GOL_EGG, GOL_EGG_FALL, GOL_HATCH, GOL_STAND, GOL_CHASE, GOL_PREPARE_JUMP, GOL_JUMP, GOL_LAND, GOL_HURT,
    GOL_FLEE, GOL_DIE, GOL_DEAD, GOL_STUNNED,
};

static void gol_setup_stand(Foe *f)
{
    f->timer = 10 + (step_tick % 30);
    play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_STAND, 1.0f, 1, 0.0f);
    f->action = GOL_STAND;
}

static void gol_init(Foe *f)
{
    f->health = 2;
    f->scale = 0.01f;
    f->egg = 1;
    f->egg_scale = 1.0f;
    f->egg_y_offset = f->pl->params >= 8 ? -1500.0f : 1500.0f;
    f->rot[1] = f->move_yaw = f->pl->yaw;
    play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_STAND, 1.0f, 1, 0.0f);
    f->action = GOL_EGG;
    if (f->pl->params < 3) {
        // Laid by Gohma (EnGoma_EggFallToGround): it falls, bounces and
        // hatches 80 frames after landing.
        f->gravity = -1.3f;
        f->speed = 1.5f;
        f->hurt = 10;
        f->state = 0;
        f->action = GOL_EGG_FALL;
    }
}

static void gol_act(Foe *f, Player *p)
{
    if (f->timer) f->timer--;
    if (f->hurt) f->hurt--;
    const s16 to_link = yaw_to(f->pos, p->x, p->z);
    const float xz = dist_xz(f->pos, p->x, p->z);
    int ground = 0;
    switch (f->action) {
    case GOL_EGG:
        // On the ceiling until Link has been under it for 10 frames.
        if (fabsf(f->pos[0] - p->x) < 100.0f && fabsf(f->pos[2] - p->z) < 100.0f) {
            if (++f->timer2 > 9) { f->gravity = -1.3f; f->action = GOL_EGG_FALL; f->state = 0; }
        } else {
            f->timer2 = 0;
        }
        return;
    case GOL_EGG_FALL:
        f->egg_y_offset = step_to(f->egg_y_offset, 1500.0f, 150.0f);
        ground = ground_move(f, 20.0f, 30.0f);
        if (ground && f->pl->params < 3 && f->state != 3) {
            // hatchState 0-3: squashed, a bounce, then 80 frames waiting.
            if (f->state == 0) { f->state = 1; f->timer = 3; f->egg_scale = 1.5f; }
            else if (f->state == 1 && f->timer == 0) { f->state = 2; f->timer = 3; f->egg_scale = 0.75f; f->vel_y = 5.0f; f->speed = 2.0f; }
            else if (f->state == 2 && f->timer == 0) { f->state = 3; f->timer = 80; }
            f->speed = step_to(f->speed, 0.0f, 0.05f);
            return;
        }
        if (f->pl->params < 3 && f->state == 3) {
            f->egg_scale += (1.0f - f->egg_scale) * 0.1f;
            f->speed = step_to(f->speed, 0.0f, 0.05f);
            if (f->timer != 0) return;
            ground = 1;
        }
        if (ground) {
            // EnGoma_SetupHatch: a little larva jumps out, growing.
            sfx_play_at(SFX_LARVA_CRY, f->pos[0], f->pos[1], f->pos[2]);
            play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_JUMP, 1.0f, 0, 0.0f);
            f->scale = 0.005f;
            f->egg = 0;
            f->timer = 5;
            f->rot[1] = f->move_yaw = to_link;
            f->speed = 0.0f;
            f->action = GOL_HATCH;
        }
        return;
    case GOL_HATCH:
        update_anim(f, ENEMY_MODEL_LARVA);
        if (f->timer == 0) gol_setup_stand(f);
        break;
    case GOL_STAND:
        update_anim(f, ENEMY_MODEL_LARVA);
        f->speed = step_to(f->speed, 0.0f, 0.5f);
        approach_s(&f->rot[1], to_link, 2, 3000);
        if (f->timer == 0) {
            play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_RUN, 1.0f, 1, 0.0f);
            f->timer = 70 + (step_tick % 110);
            f->action = GOL_CHASE;
        }
        break;
    case GOL_CHASE:
        update_anim(f, ENEMY_MODEL_LARVA);
        f->speed = step_to(f->speed, 10.0f / 3.0f, 2.0f);
        approach_s(&f->move_yaw, to_link, 3, 2000);
        approach_s(&f->rot[1], f->move_yaw, 2, 3000);
        if (xz <= 150.0f) {
            play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_PREPARE_JUMP, 1.0f, 0, 0.0f);
            f->timer = 30;
            f->action = GOL_PREPARE_JUMP;
            sfx_play_at(SFX_LARVA_CRY, f->pos[0], f->pos[1], f->pos[2]);
        }
        break;
    case GOL_PREPARE_JUMP:
        update_anim(f, ENEMY_MODEL_LARVA);
        f->speed = step_to(f->speed, 0.0f, 2.0f);
        approach_s(&f->move_yaw, to_link, 2, 4000);
        approach_s(&f->rot[1], to_link, 2, 3000);
        if (f->timer == 0) {
            play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_JUMP, 1.0f, 0, 0.0f);
            f->vel_y = 8.0f;
            f->action = GOL_JUMP;
        }
        break;
    case GOL_JUMP:
        update_anim(f, ENEMY_MODEL_LARVA);
        f->speed = step_to(f->speed, 10.0f, 5.0f);
        break;
    case GOL_LAND:
        update_anim(f, ENEMY_MODEL_LARVA);
        f->speed = step_to(f->speed, 0.0f, 2.0f);
        if (f->timer == 0) gol_setup_stand(f);
        break;
    case GOL_HURT:
        update_anim(f, ENEMY_MODEL_LARVA);
        f->speed = step_to(f->speed, 0.0f, 2.0f);
        if (f->timer == 0) {
            if (f->health <= 0) {
                play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_DEATH, 1.0f, 0, 0.0f);
                f->timer = 30;
                f->action = GOL_DIE;
            } else {
                play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_RUN, 2.0f, 1, 0.0f);
                f->timer = 20;
                f->action = GOL_FLEE;
            }
        }
        break;
    case GOL_FLEE:
        update_anim(f, ENEMY_MODEL_LARVA);
        f->speed = step_to(f->speed, 20.0f / 3.0f, 2.0f);
        approach_s(&f->move_yaw, (s16)(to_link + 0x8000), 3, 2000);
        approach_s(&f->rot[1], f->move_yaw, 2, 3000);
        if (f->timer == 0) gol_setup_stand(f);
        break;
    case GOL_DIE:
        update_anim(f, ENEMY_MODEL_LARVA);
        f->speed = step_to(f->speed, 0.0f, 2.0f);
        if (f->timer == 0) {
            play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_DEAD, 1.0f, 1, 0.0f);
            f->timer = 3;
            f->action = GOL_DEAD;
            sfx_play_at(SFX_LARVA_DEAD, f->pos[0], f->pos[1], f->pos[2]);
        }
        break;
    case GOL_DEAD:
        update_anim(f, ENEMY_MODEL_LARVA);
        if (f->timer == 0) {
            f->y_offset = step_to(f->y_offset, 1.0f, 0.225f);      // scale.y shrinking to nothing
            if (f->y_offset >= 1.0f) {
                drop_random(f->pos, 3);
                kill(f);
            }
        }
        break;
    case GOL_STUNNED:
        set_flash(f, ENEMY_TINT_BLUE, 2);
        f->speed = step_to(f->speed, 0.0f, 2.0f);
        if (f->state == 0) gol_setup_stand(f);
        else if (--f->state < 30) {
            const float d = (f->state & 1) ? 1.5f : -1.5f;
            f->pos[0] += d;
            f->pos[2] += d;
        }
        break;
    }
    ground = ground_move(f, 15.0f, 30.0f);
    f->pos[0] += f->knock[0];
    f->pos[2] += f->knock[1];
    f->knock[0] = step_to(f->knock[0], 0.0f, 3.0f);
    f->knock[1] = step_to(f->knock[1], 0.0f, 3.0f);
    if (f->action == GOL_JUMP && f->vel_y <= 0.0f && ground) {
        play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_LAND, 1.0f, 0, 0.0f);
        f->timer = 10;
        f->action = GOL_LAND;
    }
    if (!f->egg && f->scale < 0.01f) f->scale = step_to(f->scale, 0.01f, 0.00075f);
}

static void gol_damage(Foe *f, const Player *p, int dmg, int stun, int shield)
{
    if (f->hurt || f->health <= 0 || (f->action >= GOL_DIE && f->action != GOL_STUNNED)) return;
    if (f->egg) {
        if (f->action == GOL_EGG_FALL || f->action == GOL_EGG) { fx_enemy_death(f->pos[0], f->pos[1], f->pos[2]); kill(f); }     // an egg just breaks
        return;
    }
    if (shield) {
        if (f->action == GOL_JUMP) {
            play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_LAND, 1.0f, 0, 0.0f);
            f->timer = 10;
            f->vel_y = 0.0f;
            f->speed = -5.0f;
            f->action = GOL_LAND;
        } else {
            f->knock[0] = sin_s(p->shape_yaw) * 20.0f;
            f->knock[1] = cos_s(p->shape_yaw) * 20.0f;
        }
        return;
    }
    if (stun) {
        if (f->action != GOL_STUNNED) {
            f->state = 100;
            play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_STAND, 1.0f, 1, 0.0f);
            f->action = GOL_STUNNED;
            f->hurt = 8;
        }
        return;
    }
    f->health -= dmg;
    play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_DAMAGED, 1.0f, 0, 0.0f);
    f->timer = f->health <= 0 ? 5 : 10;
    f->speed = 20.0f;
    f->move_yaw = (s16)(yaw_to(f->pos, p->x, p->z) + 0x8000);
    set_flash(f, ENEMY_TINT_RED, 5);
    f->hurt = 13;
    f->action = GOL_HURT;
    sfx_play_at(SFX_LARVA_DAMAGE, f->pos[0], f->pos[1], f->pos[2]);
}

static void gol_hits(Foe *f, Player *p, int nut)
{
    if (nut) gol_damage(f, p, 0, 1, 0);
    int dmg;
    const float r = p->weapon.active ? 35.0f : 15.0f;
    const float c[3] = { f->pos[0], f->pos[1] + (p->weapon.active ? 0.0f : 10.0f), f->pos[2] };
    if (f->egg && f->action == GOL_EGG) {
        const float egg_c[3] = { f->pos[0], f->pos[1] - 30.0f, f->pos[2] };
        if (weapon_hit(f, p, egg_c, 20.0f, 30.0f, &dmg)) gol_damage(f, p, dmg, 0, 0);
        return;
    }
    if (f->hurt == 0 && weapon_hit(f, p, c, r, 35.0f, &dmg)) {
        f->hurt = 0;
        gol_damage(f, p, dmg, 0, 0);
    }
    // Its body hurts Link; against the shield it bounces off.
    if (!f->egg && f->health > 0 && f->action != GOL_STUNNED && f->action < GOL_DIE &&
        touches_link(f->pos, 15.0f, 30.0f, p) && p->invincibility == 0) {
        const PlayerHit hit = { .damage = 8, .x = f->pos[0], .z = f->pos[2], .blockable = 1 };
        if (player_hit(p, &hit) == PLAYER_HIT_BLOCKED) gol_damage(f, p, 0, 0, 1);
        else if (f->action == GOL_JUMP) {
            play_anim(f, ENEMY_MODEL_LARVA, GOL_ANIM_LAND, 1.0f, 0, 0.0f);
            f->timer = 10;
            f->speed = 0.0f;
            f->vel_y = 0.0f;
            f->action = GOL_LAND;
        }
    }
}

static int gol_draw(const Foe *f, const FoeView *v, int tint)
{
    glPushMatrix();
    glTranslatef(v->pos[0] * OOT_TO_DS, v->pos[1] * OOT_TO_DS, v->pos[2] * OOT_TO_DS);
    int tris;
    if (f->egg) {
        glTranslatef32(0, (int)f->egg_y_offset, 0);     // model units (actor scale 0.01)
        glScalef(f->egg_scale, 1.0f / f->egg_scale, f->egg_scale);
        tris = enemy_model_draw_part(ENEMY_MODEL_LARVA, GOL_PART_EGG, tint);
    } else {
        glRotateYi(v->rot[1] >> 1);
        const float k = v->scale / 0.01f;
        glScalef(k, k * (1.0f - f->y_offset), k);
        s16 pose[(ENEMY_MAX_LIMBS + 1) * 3];
        enemy_model_sample(ENEMY_MODEL_LARVA, f->anim, f->frame, pose);
        tris = enemy_model_draw(ENEMY_MODEL_LARVA, pose, tint);
    }
    glPopMatrix(1);
    return tris;
}

// ---- The list ---------------------------------------------------------------------------

static void snapshot(const Foe *f, FoeView *v)
{
    memcpy(v->pos, f->pos, sizeof(v->pos));
    memcpy(v->rot, f->rot, sizeof(v->rot));
    memcpy(v->stem, f->stem, sizeof(v->stem));
    v->scale = f->scale;
}

static void place(Foe *f)
{
    const EnemyPlacement *pl = f->pl;
    const int kind = f->kind, room = f->room, gone = f->gone;
    memset(f, 0, sizeof(*f));
    f->pl = pl;
    f->kind = kind;
    f->room = room;
    f->gone = gone;
    f->alive = !gone;
    f->home[0] = f->pos[0] = pl->x;
    f->home[1] = f->pos[1] = pl->y;
    f->home[2] = f->pos[2] = pl->z;
    if (!f->alive) return;
    switch (kind) {
    case ENEMY_KIND_DEKUBABA: baba_init(f); break;
    case ENEMY_KIND_SKULLTULA: st_init(f); break;
    case ENEMY_KIND_SKULLWALLTULA: sw_init(f); break;
    case ENEMY_KIND_SCRUB: nuts_init(f); break;
    case ENEMY_KIND_LARVA: gol_init(f); break;
    }
    snapshot(f, &f->cur);
    f->prev = f->cur;
}

void foe_set_scene(int scene, const EnemyPlacement *placements, int count)
{
    if (scene != current_scene) {
        gone_flags = 0;
        current_scene = scene;
    }
    foe_count = 0;
    puzzle_counter = 0;
    for (int k = 0; k < 3; k++) spawned_slot[k] = -1;
    memset(nuts, 0, sizeof(nuts));
    for (int i = 0; i < count && foe_count < MAX_FOES; i++) {
        const EnemyPlacement *pl = &placements[i];
        if (pl->scene != scene || pl->kind == ENEMY_KIND_KAREBABA) continue;
        Foe *f = &foes[foe_count];
        f->pl = pl;
        f->kind = pl->kind;
        f->room = pl->room;
        f->gone = (gone_flags >> (foe_count & 63)) & 1;
        place(f);
        foe_count++;
    }
}

void foe_step(Player *p, int has_scene)
{
    (void)has_scene;
    const int game_frame = (++step_tick % 3) == 0;
    const int nut = projectiles_nut_burst();
    for (int i = 0; i < foe_count; i++) {
        Foe *f = &foes[i];
        const int shown = scene_room_shown(f->room);
        // The game unloads a room's actors with the room: coming back, the
        // enemies are there again (not the ones gone for good).
        if (!shown) {
            if (f->was_shown) place(f);
            f->was_shown = 0;
            continue;
        }
        f->was_shown = 1;
        if (!f->alive) continue;
        if (game_frame) {
            f->prev = f->cur;
            if (f->flash) f->flash--;
            switch (f->kind) {
            case ENEMY_KIND_DEKUBABA: baba_act(f, p); break;
            case ENEMY_KIND_SKULLTULA: st_act(f, p); update_anim(f, ENEMY_MODEL_SKULLTULA); break;
            case ENEMY_KIND_SKULLWALLTULA: sw_act(f, p); break;
            case ENEMY_KIND_SCRUB: nuts_act(f, p); break;
            case ENEMY_KIND_LARVA: gol_act(f, p); break;
            }
            if (f->kind != ENEMY_KIND_SKULLTULA && f->kind != ENEMY_KIND_LARVA && f->hurt) f->hurt--;
            if (f->gone) gone_flags |= 1ull << (i & 63);
            snapshot(f, &f->cur);
        }
        if (!f->alive) continue;
        switch (f->kind) {
        case ENEMY_KIND_DEKUBABA: baba_hits(f, p, nut); break;
        case ENEMY_KIND_SKULLTULA: st_hits(f, p, nut); break;
        case ENEMY_KIND_SKULLWALLTULA: sw_hits(f, p); break;
        case ENEMY_KIND_SCRUB: nuts_hits(f, p, 0); break;
        case ENEMY_KIND_LARVA: gol_hits(f, p, nut); break;
        }
    }
    if (game_frame) nuts_projectiles(p);
}

static s16 lerp_angle(s16 a, s16 b, float t) { return (s16)(a + (s16)(b - a) * t); }

int foe_draw(float ex, float ey, float ez, float fx, float fy, float fz, float t)
{
    int sent = 0;
    // Polygon RAM is read once (it waits for the geometry engine), then
    // what is sent here is counted.
    int room_left = enemy_poly_room();
    for (int i = 0; i < foe_count; i++) {
        const Foe *f = &foes[i];
        if (!f->alive || !scene_room_shown(f->room)) continue;
        const float dx = f->pos[0] - ex, dy = f->pos[1] - ey, dz = f->pos[2] - ez;
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        const float ahead = dx * fx + dy * fy + dz * fz;
        // Off screen (outside a cone round the view, as the Withered Deku
        // Babas) or past the usual actor cull distance: not drawn.
        if (d > DRAW_DISTANCE || ahead < -80.0f || ahead < d * 0.5f - 80.0f) continue;
        if (room_left - sent < 160) break;
        FoeView v;
        for (int k = 0; k < 3; k++) {
            v.pos[k] = f->prev.pos[k] + (f->cur.pos[k] - f->prev.pos[k]) * t;
            v.rot[k] = lerp_angle(f->prev.rot[k], f->cur.rot[k], t);
            v.stem[k] = lerp_angle(f->prev.stem[k], f->cur.stem[k], t);
        }
        v.scale = f->prev.scale + (f->cur.scale - f->prev.scale) * t;
        const int tint = f->flash ? f->flash_tint : ENEMY_TINT_NONE;
        enemy_set_tint_strength(f->flash >= 8 ? 256 : f->flash * 32);
        switch (f->kind) {
        case ENEMY_KIND_DEKUBABA: sent += baba_draw(f, &v, tint); break;
        case ENEMY_KIND_SKULLTULA: sent += st_draw(f, &v, tint); break;
        case ENEMY_KIND_SKULLWALLTULA: sent += sw_draw(f, &v, tint); break;
        case ENEMY_KIND_SCRUB: sent += nuts_draw(f, &v, tint); break;
        case ENEMY_KIND_LARVA: sent += gol_draw(f, &v, tint); break;
        }
    }
    // The scrubs' nuts.
    for (int i = 0; i < MAX_NUTS; i++) {
        const Nut *n = &nuts[i];
        if (!n->active) continue;
        glPushMatrix();
        glTranslatef(n->pos[0] * OOT_TO_DS, (n->pos[1] + 4.0f) * OOT_TO_DS, n->pos[2] * OOT_TO_DS);
        glRotateYi((s16)(atan2f(ex - n->pos[0], ez - n->pos[2]) * (32768.0f / PI)) >> 1);
        glRotateZi(n->spin >> 1);
        sent += enemy_model_draw_part(ENEMY_MODEL_SCRUB, NUTS_PART_NUT, ENEMY_TINT_NONE);
        glPopMatrix(1);
    }
    return sent;
}

int foe_attention_get(int i, float *x, float *y, float *z, float *focus_y, int *range)
{
    if (i == foe_count) return boss_attention_get(x, y, z, focus_y, range);
    if (i < 0 || i >= foe_count) return 0;
    const Foe *f = &foes[i];
    *x = f->pos[0];
    *y = f->pos[1];
    *z = f->pos[2];
    *focus_y = f->pos[1] + 20.0f;
    int targetable = f->alive && scene_room_shown(f->room);
    switch (f->kind) {
    case ENEMY_KIND_DEKUBABA:
        targetable &= f->action != BABA_WAIT && f->action < BABA_DIE_STICK;
        *range = f->sf > 1.0f ? 2 : 1;
        *focus_y = f->pos[1];
        break;
    case ENEMY_KIND_SKULLTULA:
        targetable &= f->action < ST_BOUNCE;
        *range = 2;
        *focus_y = f->pos[1] - 10.0f;
        break;
    case ENEMY_KIND_SKULLWALLTULA:
        targetable &= !f->gold && f->action < WALL_FALL;
        *range = 1;
        *focus_y = f->pos[1];
        break;
    case ENEMY_KIND_SCRUB:
        targetable &= f->action != NUTS_WAIT && f->action != NUTS_FREEZE;
        *range = 2;
        break;
    case ENEMY_KIND_LARVA:
        targetable &= !f->egg && f->health > 0;
        *range = 1;
        *focus_y = f->pos[1] + 20.0f;
        break;
    }
    if (!targetable) *range = -1;
    return 1;
}

int foe_room_clear(int room)
{
    for (int i = 0; i < foe_count; i++) {
        const Foe *f = &foes[i];
        if (f->room != room || !f->alive) continue;
        // Gold Skulltulas (and the token) are not enemies (ACTORCAT_NPC);
        // a scrub that has made friends is not either (ACTORCAT_BG).
        if (f->kind == ENEMY_KIND_SKULLWALLTULA && f->gold) continue;
        if (f->kind == ENEMY_KIND_SCRUB && f->friendly) continue;
        return 0;
    }
    return 1;
}

int foe_seed_hit(const float a[3], const float b[3])
{
    for (int i = 0; i < foe_count; i++) {
        Foe *f = &foes[i];
        if (!f->alive || !scene_room_shown(f->room)) continue;
        // The nearest point of the seed's path to the enemy's middle.
        float c[3] = { f->pos[0], f->pos[1], f->pos[2] };
        float r = 20.0f;
        switch (f->kind) {
        case ENEMY_KIND_DEKUBABA: r = 15.0f * f->sf; if (f->action == BABA_WAIT || f->action >= BABA_DIE_STICK) continue; break;
        case ENEMY_KIND_SKULLTULA: c[1] -= 24.0f * f->size; r = 32.0f * f->size; if (f->action >= ST_BOUNCE) continue; break;
        case ENEMY_KIND_SKULLWALLTULA: r = 21.0f; if (f->action >= WALL_FALL) continue; break;
        case ENEMY_KIND_SCRUB: c[1] += 16.0f; r = 18.0f; if (f->action == NUTS_WAIT) continue; break;
        case ENEMY_KIND_LARVA: c[1] += 15.0f; r = 18.0f; if (f->egg && f->action == GOL_EGG) c[1] -= 45.0f; break;
        }
        float d[3], m[3];
        for (int k = 0; k < 3; k++) { d[k] = b[k] - a[k]; m[k] = c[k] - a[k]; }
        const float l2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        float t = l2 > 0.0f ? (m[0] * d[0] + m[1] * d[1] + m[2] * d[2]) / l2 : 0.0f;
        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        float e2 = 0.0f;
        for (int k = 0; k < 3; k++) { const float e = a[k] + d[k] * t - c[k]; e2 += e * e; }
        if (e2 > r * r) continue;
        // Slingshot damage: 1 (the shared tables).
        switch (f->kind) {
        case ENEMY_KIND_DEKUBABA: baba_damage(f, 1, 0); break;
        case ENEMY_KIND_SKULLTULA: f->hurt = 0; st_damage(f, 1, 0); break;
        case ENEMY_KIND_SKULLWALLTULA: sw_damage(f, 1); break;
        case ENEMY_KIND_SCRUB: nuts_setup_burrow(f); break;
        case ENEMY_KIND_LARVA: { Player dummy; memset(&dummy, 0, sizeof(dummy)); gol_damage(f, &dummy, 1, 0, 0); break; }
        }
        return 1;
    }
    return 0;
}

int foe_tokens(void) { return tokens; }

void foe_spawn_larva(int i, float x, float y, float z, s16 yaw, int room)
{
    if (i < 0 || i >= 3) return;
    int slot = spawned_slot[i];
    if (slot < 0) {
        if (foe_count >= MAX_FOES) return;
        slot = spawned_slot[i] = foe_count++;
    }
    spawned_pl[i] = (EnemyPlacement){ .scene = (u8)current_scene, .kind = ENEMY_KIND_LARVA, .room = (u8)room,
                                      .x = (s16)x, .y = (s16)y, .z = (s16)z, .yaw = yaw, .params = (u16)i };
    Foe *f = &foes[slot];
    f->pl = &spawned_pl[i];
    f->kind = ENEMY_KIND_LARVA;
    f->room = room;
    f->gone = 0;
    place(f);
    f->was_shown = 1;
}

int foe_larva_state(int i)
{
    if (i < 0 || i >= 3 || spawned_slot[i] < 0) return 0;
    return foes[spawned_slot[i]].alive ? 1 : -1;
}

int foe_test_back_turned(const Player *p)
{
    for (int i = 0; i < foe_count; i++) {
        const Foe *f = &foes[i];
        if (f->alive && f->kind == ENEMY_KIND_SKULLTULA && f->action == ST_GROUND && !f->sway &&
            abs_i((s16)(yaw_to(f->pos, p->x, p->z) - f->rot[1])) > 0x5000)
            return 1;
    }
    return 0;
}

void foe_debug(char *out, int size)
{
    int n = 0;
    out[0] = 0;
    static const int order[] = { ENEMY_KIND_DEKUBABA, ENEMY_KIND_SCRUB, ENEMY_KIND_LARVA, ENEMY_KIND_SKULLTULA,
                                 ENEMY_KIND_SKULLWALLTULA };
    for (int o = 0; o < 5; o++)
    for (int i = 0; i < foe_count && n < size - 8; i++) {
        const Foe *f = &foes[i];
        if (!scene_room_shown(f->room) || f->kind != order[o]) continue;
        n += snprintf(out + n, size - n, "%d:%d%s ", f->kind, f->alive ? f->action : 99, f->flash ? "*" : "");
    }
}
