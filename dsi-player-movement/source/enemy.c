// SPDX-License-Identifier: CC0-1.0
// Enemies. See enemy.h.
//
// EnKarebaba, the Withered Deku Baba: buried until Link comes within 200,
// then it rises on its stem and chomps, every 40 frames swinging its head in
// a circle. A sword hit sends the head flying; it bursts on landing and
// leaves a Deku Stick, and after a while the plant grows back. Its head hurts
// Link by half a heart.
//
// Values are the decompilation's, per 20 Hz game frame; the enemies act once
// per game frame and are drawn between their last two states.
#include <math.h>
#include <stdlib.h>
#include "enemy.h"
#include "foe.h"
#include "sfx.h"
#include "fx.h"
#include "gxlist.h"
#include "scene.h"

#if __has_include("enemy_model.h")
#include "enemy_model.h"
#define ENEMY_PRESENT 1
#else
#define ENEMY_PRESENT 0
#endif

#if ENEMY_PRESENT

#define PI 3.14159265358979323846f
#define LIMB_DONE 255
#define MAX_ACTIVE 8
#define OOT_TO_DS (100.0f / 4096.0f)
#define DRAW_DISTANCE 1600.0f
#define POLYGON_BUDGET 1950
#define VERTEX_BUDGET 5900
#define ANIM_RATE 1.5f              // SkelAnime_Update: playSpeed * R_UPDATE_RATE * 0.5

// EnKarebaba
#define AWAKEN_RANGE      200.0f    // xzDistToPlayer
#define AWAKEN_HEIGHT      30.0f    //   and |yDistToPlayer|
#define RETRACT_RANGE     240.0f    // from home
#define STEM_LENGTH        60.0f    // head height when upright
#define BURIED_HEIGHT      14.0f
#define HEAD_RADIUS         4       // sHeadColliderInit
#define HEAD_HEIGHT_BURIED 25
#define HEAD_HEIGHT_UP     80
#define BODY_RADIUS_BURIED  7       // sBodyColliderInit
#define BODY_RADIUS_UP     15
#define HEAD_DAMAGE         8       // { 0xFFCFFFFF, HIT_SPECIAL_EFFECT_NONE, 0x08 }
#define LINK_RADIUS        12.0f    // the player's body cylinder
#define PICKUP_RANGE_XZ    50.0f    // Actor_OfferGetItemNearby
#define PICKUP_RANGE_Y     10.0f
#define STICK_MAX          10
#define BABA_ATTENTION_RANGE 1      // ATTENTION_RANGE_1
#define WITHER 87                   // 256ths of the colour left (1 - 990/1500)

// Upright, the body takes these hits ((DMG_SWORD | DMG_BOOMERANG) & ~DMG_JUMP_MASTER
// for child Link): the Kokiri Sword's slashes and jump attack.
#define BODY_DMG_UPRIGHT (PLAYER_DMG_SLASH_KOKIRI | PLAYER_DMG_JUMP_KOKIRI)

enum { PART_STEM0, PART_STEM1, PART_STEM2, PART_LEAVES, PART_STICK };

typedef enum {
    BABA_GROW, BABA_IDLE, BABA_AWAKEN, BABA_UPRIGHT, BABA_SPIN, BABA_DYING,
    BABA_ITEM, BABA_RETRACT, BABA_DEAD, BABA_REGROW,
} BabaAction;

typedef struct {
    float pos[3], rot_x, rot_y, scale;   // what is drawn (interpolated between two of these)
} BabaView;

typedef struct {
    const EnemyPlacement *place;
    BabaAction action;
    float home[3];
    float pos[3];               // world.pos: the head
    s16 rot_x, rot_y;           // shape.rot
    float scale;
    float speed, vel_y, gravity;
    s16 move_yaw;               // world.rot.y
    float y_offset;             // shape.yOffset
    int params;                 // actor.params, a timer from Init on
    float frame, anim_speed;    // the chomp animation
    int anim_loop;
    int head_radius, head_height, body_radius, body_height, body_hard;
    int grounded;
    float dist;                 // to the camera, for drawing order
    BabaView prev, cur;
} Baba;

static int texture_names[ENEMY_TEXTURE_COUNT];
static u32 *head_lists[BABA_HEAD_BATCH_COUNT];
static u32 **part_lists[BABA_PART_COUNT];
static Baba active[MAX_ACTIVE];

// ---- Shared models (the enemies in foe.c) ----
static const EnemyModel *models[ENEMY_MODEL_COUNT];
static EnemyModel baba_model;
static u32 **model_lists[ENEMY_MODEL_COUNT];          // per model, per batch
static u32 **model_part_lists[ENEMY_MODEL_COUNT][4];  // per model, per part, per batch
static int active_count, step_counter;
static u8 ambient_r = 128, ambient_g = 128, ambient_b = 128;
static int tint_strength = 256;

static inline u32 pack_normal(int x, int y, int z)
{
    return (u32)((x * 4) & 0x3FF) | ((u32)((y * 4) & 0x3FF) << 10) | ((u32)((z * 4) & 0x3FF) << 20);
}

static u32 *build_list(const LinkVertex *vertices, const LinkBatch *batch)
{
    GxList l;
    if (!gx_list_init(&l, batch->count * 7 + 4)) return NULL;
    gx_cmd1(&l, GX_BEGIN_VTXS, GL_TRIANGLES);
    int current = -1;
    const LinkVertex *v = &vertices[batch->first];
    for (int i = 0; i < batch->count; i++, v++) {
        if (v->mtx != current) {
            current = v->mtx;
            gx_cmd1(&l, GX_MTX_RESTORE, LINK_MTX_SLOT_BASE + current);
        }
        if (batch->texture >= 0) gx_cmd1(&l, GX_TEXCOORD, ((u32)(u16)v->v << 16) | (u16)v->u);
        if (batch->lit) gx_cmd1(&l, GX_NORMAL, pack_normal(v->a, v->b, v->c));
        else gx_cmd1(&l, GX_COLOR, RGB15(v->a >> 3, v->b >> 3, v->c >> 3));
        gx_vertex(&l, v->x, v->y, v->z);
    }
    return gx_list_finish(&l);
}

int enemy_available(void) { return 1; }
int enemy_active_count(void) { return active_count; }

void enemy_set_ambient(u8 r, u8 g, u8 b)
{
    ambient_r = r;
    ambient_g = g;
    ambient_b = b;
}

int enemy_textures_load(void)
{
    glGenTextures(ENEMY_TEXTURE_COUNT, texture_names);
    for (int i = 0; i < ENEMY_TEXTURE_COUNT; i++) {
        const LinkTexture *t = &enemy_textures[i];
        glBindTexture(0, texture_names[i]);
        if (!glTexImage2D(0, 0, GL_RGBA, t->width, t->height, 0, TEXGEN_TEXCOORD, t->pixels)) return 0;
    }
    glBindTexture(0, 0);
    return 1;
}

void enemy_textures_unload(void)
{
    glDeleteTextures(ENEMY_TEXTURE_COUNT, texture_names);
}

static int build_model_lists(int m)
{
    const EnemyModel *em = models[m];
    if (!(model_lists[m] = malloc(sizeof(u32 *) * (em->batch_count ? em->batch_count : 1)))) return 0;
    for (int b = 0; b < em->batch_count; b++)
        if (!(model_lists[m][b] = build_list(em->vertices, &em->batches[b]))) return 0;
    for (int pt = 0; pt < em->part_count && pt < 4; pt++) {
        const EnemyMesh *mesh = &em->parts[pt];
        if (!(model_part_lists[m][pt] = malloc(sizeof(u32 *) * (mesh->batch_count ? mesh->batch_count : 1))))
            return 0;
        for (int b = 0; b < mesh->batch_count; b++)
            if (!(model_part_lists[m][pt][b] = build_list(mesh->vertices, &mesh->batches[b]))) return 0;
    }
    return 1;
}

int enemy_init(void)
{
    if (!enemy_textures_load()) return 0;
    baba_model = (EnemyModel){ baba_limbs, BABA_LIMB_COUNT, BABA_MTX_COUNT, baba_head_vertices, baba_head_batches,
                               BABA_HEAD_BATCH_COUNT, BABA_HEAD_TRI_COUNT, baba_anims,
                               sizeof(baba_anims) / sizeof(baba_anims[0]), baba_parts, BABA_PART_COUNT };
    models[0] = &baba_model;
    model_lists[0] = head_lists;      // built below
    for (int m = 1; m < ENEMY_MODEL_COUNT && m - 1 < ENEMY_MODEL_EXTRA_COUNT; m++) {
        models[m] = &enemy_models_extra[m - 1];
        if (!build_model_lists(m)) return 0;
    }
    for (int b = 0; b < BABA_HEAD_BATCH_COUNT; b++)
        if (!(head_lists[b] = build_list(baba_head_vertices, &baba_head_batches[b]))) return 0;
    for (int p = 0; p < BABA_PART_COUNT; p++) {
        const EnemyMesh *m = &baba_parts[p];
        if (!(part_lists[p] = malloc(sizeof(u32 *) * m->batch_count))) return 0;
        for (int b = 0; b < m->batch_count; b++)
            if (!(part_lists[p][b] = build_list(m->vertices, &m->batches[b]))) return 0;
    }
    return 1;
}

// ---- EnKarebaba actions ---------------------------------------------------------

static float step_to(float v, float target, float step)
{
    if (v < target) return (v + step > target) ? target : v + step;
    return (v - step < target) ? target : v - step;
}
static int abs_i(int v) { return v < 0 ? -v : v; }
static float sin_s(s16 a) { return sinf(a * (PI / 32768.0f)); }
static float cos_s(s16 a) { return cosf(a * (PI / 32768.0f)); }

// Math_ScaledStepToS(&v, target, step) at 20 Hz.
static s16 scaled_step(s16 v, s16 target, int step)
{
    const s16 diff = (s16)(target - v);
    step = (int)(step * ANIM_RATE);
    if (diff > step) return (s16)(v + step);
    if (diff < -step) return (s16)(v - step);
    return target;
}

static void play_chomp(Baba *b, float speed, int loop)
{
    b->anim_speed = speed;
    b->anim_loop = loop;
    if (!loop && speed < 0.0f)
        b->frame = (float)(baba_anims[0].frames - 1);
}

static void update_anim(Baba *b)
{
    const float last = (float)baba_anims[0].frames;
    b->frame += b->anim_speed * ANIM_RATE;
    if (b->anim_loop) {
        while (b->frame >= last) b->frame -= last;
        while (b->frame < 0.0f) b->frame += last;
    } else {
        if (b->frame < 0.0f) b->frame = 0.0f;
        if (b->frame > last - 1.0f) b->frame = last - 1.0f;
    }
}

// EnKarebaba_ResetCollider: the buried plant's colliders (hard: the sword
// glances off).
static void reset_collider(Baba *b)
{
    b->body_radius = BODY_RADIUS_BURIED;
    b->body_height = HEAD_HEIGHT_BURIED;
    b->body_hard = 1;
    b->head_height = HEAD_HEIGHT_BURIED;
}

static void setup_idle(Baba *b)
{
    b->scale = 0.005f;
    b->rot_x = -0x4000;
    b->action = BABA_IDLE;
    b->pos[1] = b->home[1] + BURIED_HEIGHT;
}

static void setup_upright(Baba *b)
{
    if (b->action != BABA_SPIN) {
        b->scale = 0.01f;
        b->body_hard = 0;
        b->body_radius = BODY_RADIUS_UP;
        b->body_height = HEAD_HEIGHT_UP;
        b->head_height = HEAD_HEIGHT_UP;
    }
    b->params = 40;
    b->action = BABA_UPRIGHT;
}

static void setup_dying(Baba *b)
{
    sfx_play_at(SFX_SWORD_STRIKE, b->pos[0], b->pos[1], b->pos[2]);
    fx_hit(FX_HIT_WHITE, b->pos[0], b->pos[1], b->pos[2]);
    sfx_play_at(SFX_BABA_DAMAGE, b->pos[0], b->pos[1], b->pos[2]);
    b->params = 0;
    b->gravity = -0.8f;
    b->vel_y = 4.0f;
    b->move_yaw = (s16)(b->rot_y + 0x8000);
    b->speed = 3.0f;
    b->grounded = 0;
    b->action = BABA_DYING;
}

static void setup_dead(Baba *b)
{
    b->anim_speed = 0.0f;
    b->frame = 0.0f;
    reset_collider(b);
    b->rot_x = -0x4000;
    b->params = 200;
    for (int i = 0; i < 3; i++) b->pos[i] = b->home[i];
    b->action = BABA_DEAD;
}

// Hits from Link's sword (the body collider's AC), as in the actions that
// check AC_HIT.
static int point_in_cylinder(const float p[3], const float c[3], float r, float h)
{
    const float dx = p[0] - c[0], dz = p[2] - c[2];
    return dx * dx + dz * dz < r * r && p[1] >= c[1] && p[1] <= c[1] + h;
}

// The weapon's swept quads against a cylinder (sampled on a 5x5 grid).
static int weapon_hits(const PlayerWeapon *w, const float c[3], float r, float h)
{
    for (int q = 0; q < 2; q++) {
        const float (*v)[3] = w->quad[q];
        for (int i = 0; i <= 4; i++) {
            const float s = i * 0.25f;              // previous step -> now
            for (int j = 0; j <= 4; j++) {
                const float t = j * 0.25f;          // tip -> base
                float p[3];
                for (int k = 0; k < 3; k++) {
                    const float tip = v[0][k] + (v[2][k] - v[0][k]) * s;
                    const float base = v[1][k] + (v[3][k] - v[1][k]) * s;
                    p[k] = tip + (base - tip) * t;
                }
                if (point_in_cylinder(p, c, r, h)) return 1;
            }
        }
    }
    return 0;
}

static int body_hit(const Baba *b, const Player *p)
{
    if (!p->weapon.active || b->body_hard) return 0;
    if (!(p->weapon.dmg & BODY_DMG_UPRIGHT)) return 0;
    return weapon_hits(&p->weapon, b->pos, (float)b->body_radius, (float)b->body_height);
}

static void baba_act(Baba *b, Player *p, int has_scene)
{
    const float dx = p->x - b->pos[0], dz = p->z - b->pos[2];
    const float xz_dist = sqrtf(dx * dx + dz * dz);
    const float y_dist = p->y - b->pos[1];

    switch (b->action) {
    case BABA_GROW:
    case BABA_REGROW: {
        b->params++;
        const float s = b->params * 0.05f;
        b->scale = 0.005f * s;
        b->pos[1] = b->home[1] + BURIED_HEIGHT * s;
        if (b->params == 20) setup_idle(b);
        break;
    }
    case BABA_IDLE:
        if (xz_dist < AWAKEN_RANGE && fabsf(y_dist) < AWAKEN_HEIGHT) {
            play_chomp(b, 4.0f, 1);
            b->action = BABA_AWAKEN;
        }
        break;
    case BABA_AWAKEN:
        update_anim(b);
        b->scale = step_to(b->scale, 0.01f, 0.0005f);
        b->pos[1] = step_to(b->pos[1], b->home[1] + STEM_LENGTH, 5.0f);
        b->rot_y = (s16)(b->rot_y + 0x1999);
        if (b->pos[1] == b->home[1] + STEM_LENGTH) setup_upright(b);
        break;
    case BABA_UPRIGHT: {
        update_anim(b);
        if (b->params != 0) b->params--;
        const float hx = p->x - b->home[0], hz = p->z - b->home[2];
        if (body_hit(b, p)) setup_dying(b);
        else if (sqrtf(hx * hx + hz * hz) > RETRACT_RANGE) {
            play_chomp(b, -3.0f, 0);
            reset_collider(b);
            b->action = BABA_RETRACT;
        } else if (b->params == 0) {
            b->params = 40;
            b->action = BABA_SPIN;
        }
        break;
    }
    case BABA_SPIN: {
        if (b->params != 0) b->params--;
        update_anim(b);
        int value = 20 - b->params;
        value = 20 - abs_i(value);
        if (value > 10) value = 10;
        b->head_radius = HEAD_RADIUS + value * 2;
        b->rot_x = (s16)(0xC000 - value * 0x100);
        b->rot_y = (s16)(b->rot_y + value * 0x2C0);
        b->pos[1] = sin_s(b->rot_x) * -STEM_LENGTH + b->home[1];
        const float c = cos_s(b->rot_x) * STEM_LENGTH;
        b->pos[0] = sin_s(b->rot_y) * c + b->home[0];
        b->pos[2] = cos_s(b->rot_y) * c + b->home[2];
        if (body_hit(b, p)) setup_dying(b);
        else if (b->params == 0) setup_upright(b);
        break;
    }
    case BABA_DYING: {
        // Actor_MoveXZGravity and Actor_UpdateBgCheckInfo: flung away from
        // where it faced, it falls and bursts on the ground or a wall.
        b->speed = step_to(b->speed, 0.0f, 0.1f);
        b->vel_y += b->gravity;
        if (b->vel_y < -20.0f) b->vel_y = -20.0f;
        b->pos[0] += sin_s(b->move_yaw) * b->speed;
        b->pos[2] += cos_s(b->move_yaw) * b->speed;
        b->pos[1] += b->vel_y;
        int wall = 0, touch = 0;
        if (has_scene) {
            SceneWall w;
            scene_push_walls(&b->pos[0], &b->pos[2], b->pos[1] + 10.0f, 15.0f, &w);
            wall = w.hit;
            float fy;
            if (scene_floor_height(b->pos[0], b->pos[2], b->pos[1] + 15.0f, &fy) && b->pos[1] <= fy) {
                b->pos[1] = fy;
                b->vel_y = 0.0f;
                touch = !b->grounded;
                b->grounded = 1;
            } else {
                b->grounded = 0;
            }
        } else if (b->pos[1] <= 0.0f) {
            b->pos[1] = 0.0f;
            b->vel_y = 0.0f;
            touch = !b->grounded;
            b->grounded = 1;
        }
        if (b->params == 0) {
            b->rot_x = scaled_step(b->rot_x, 0x4800, 0x71C);
            if (b->scale > 0.005f && (touch || wall)) {
                b->scale = 0.0f;
                b->speed = 0.0f;
            }
            if (touch) b->params = 1;
        } else {
            // EnKarebaba_SetupDeadItemDrop: the Deku Stick it leaves.
            fx_enemy_death(b->pos[0], b->pos[1], b->pos[2]);
            b->scale = 0.03f;
            b->rot_x = (s16)(b->rot_x - 0x4000);
            b->y_offset = 1000.0f;
            b->gravity = 0.0f;
            b->vel_y = 0.0f;
            b->params = 200;
            b->action = BABA_ITEM;
        }
        break;
    }
    case BABA_ITEM: {
        if (b->params != 0) b->params--;
        // Actor_OfferGetItemNearby: Link picks it up within 50 (and 10 up
        // or down).
        const int near = xz_dist < PICKUP_RANGE_XZ && fabsf(y_dist) < PICKUP_RANGE_Y &&
                         p->state != PS_DEAD;
        if (near) {
            if (p->ammo[ITEM_DEKU_STICK] < STICK_MAX) p->ammo[ITEM_DEKU_STICK]++;
            sfx_play(SFX_GET_ITEM, 110, 64);
            setup_dead(b);
        } else if (b->params == 0) {
            setup_dead(b);
        }
        break;
    }
    case BABA_RETRACT:
        update_anim(b);
        b->scale = step_to(b->scale, 0.005f, 0.0005f);
        b->pos[1] = step_to(b->pos[1], b->home[1] + BURIED_HEIGHT, 5.0f);
        b->rot_y = (s16)(b->rot_y + 0x1999);
        if (b->pos[1] == b->home[1] + BURIED_HEIGHT) setup_idle(b);
        break;
    case BABA_DEAD:
        update_anim(b);
        if (b->params != 0) b->params--;
        if (b->params == 0) {
            // EnKarebaba_SetupRegrow.
            b->y_offset = 0.0f;
            b->head_radius = HEAD_RADIUS;
            b->scale = 0.0f;
            b->action = BABA_REGROW;
        }
        break;
    }
}

// The head's collider attacks (AT) in every action but growing, dying and
// dead; it also pushes Link aside (OC).
static int head_attacks(const Baba *b)
{
    return b->action != BABA_GROW && b->action != BABA_REGROW && b->action != BABA_DYING &&
           b->action != BABA_ITEM && b->action != BABA_DEAD;
}

static void touch_link(const Baba *b, Player *p)
{
    if (!head_attacks(b)) return;
    // Do Link's body cylinder and the head's overlap?
    const float top = b->pos[1] + b->head_height;
    if (p->body_top < b->pos[1] || p->y > top) return;
    const float dx = p->x - b->pos[0], dz = p->z - b->pos[2];
    const float reach = LINK_RADIUS + b->head_radius;
    const float d2 = dx * dx + dz * dz;
    if (d2 >= reach * reach) return;
    const PlayerHit hit = { .damage = HEAD_DAMAGE, .x = b->pos[0], .z = b->pos[2], .blockable = 1 };
    player_hit(p, &hit);
    // OC: the heavy plant does not move; Link is pushed out.
    const float d = sqrtf(d2);
    if (d > 0.01f) {
        p->x = b->pos[0] + dx / d * reach;
        p->z = b->pos[2] + dz / d * reach;
    }
}

static void snapshot(Baba *b, BabaView *v)
{
    for (int i = 0; i < 3; i++) v->pos[i] = b->pos[i];
    v->rot_x = b->rot_x;
    v->rot_y = b->rot_y;
    v->scale = b->scale;
}

void enemy_set_scene(int scene)
{
    active_count = 0;
    for (int i = 0; i < ENEMY_PLACEMENT_COUNT && active_count < MAX_ACTIVE; i++) {
        const EnemyPlacement *pl = &enemy_placements[i];
        if (pl->scene != scene || pl->kind != ENEMY_KIND_KAREBABA) continue;
        Baba *b = &active[active_count++];
        *b = (Baba){ .place = pl };
        b->home[0] = b->pos[0] = pl->x;
        b->home[1] = b->pos[1] = pl->y;
        b->home[2] = b->pos[2] = pl->z;
        b->rot_y = pl->yaw;
        b->head_radius = HEAD_RADIUS;
        reset_collider(b);
        if (pl->params == 0) {      // EnKarebaba_SetupGrow
            b->scale = 0.0f;
            b->rot_x = -0x4000;
            b->action = BABA_GROW;
            b->pos[1] = b->home[1] + BURIED_HEIGHT;
        } else {
            setup_idle(b);
        }
        snapshot(b, &b->cur);
        b->prev = b->cur;
    }
    step_counter = 0;
    foe_set_scene(scene, enemy_placements, ENEMY_PLACEMENT_COUNT);
}

void enemy_step(Player *p, int has_scene)
{
    const int game_frame = (++step_counter % 3) == 0;
    for (int i = 0; i < active_count; i++) {
        Baba *b = &active[i];
        if (game_frame) {
            b->prev = b->cur;
            const BabaAction before = b->action;
            baba_act(b, p, has_scene);
            snapshot(b, &b->cur);
            // Jumps back home: no blending across them.
            if (b->action == BABA_DEAD && before != BABA_DEAD) b->prev = b->cur;
        }
        touch_link(b, p);
    }
    foe_step(p, has_scene);
}

int enemy_attention_get(int i, float *x, float *y, float *z, float *focus_y, int *range)
{
    if (i >= active_count) return foe_attention_get(i - active_count, x, y, z, focus_y, range);
    if (i < 0) return 0;
    const Baba *b = &active[i];
    *x = b->home[0];
    *y = b->home[1];
    *z = b->home[2];
    // Actor_SetFocus(scale * 10 / 0.01), clamped to 40 above home.
    float fy = b->pos[1] + b->scale * 1000.0f;
    if (fy > b->home[1] + 40.0f) fy = b->home[1] + 40.0f;
    *focus_y = fy;
    // ACTOR_FLAG_ATTENTION_ENABLED is cleared when the head bursts and set
    // again when the plant has grown back.
    const int targetable = !(b->action == BABA_ITEM || b->action == BABA_DEAD || b->action == BABA_REGROW ||
                             (b->action == BABA_DYING && b->scale == 0.0f));
    *range = targetable ? BABA_ATTENTION_RANGE : -1;
    return 1;
}

// ---- Drawing -----------------------------------------------------------------------

static void call_batches(u32 *const *lists, const LinkBatch *batches, int count)
{
    for (int i = 0; i < count; i++) {
        const LinkBatch *batch = &batches[i];
        if (batch->texture >= 0) {
            glBindTexture(0, texture_names[batch->texture]);
            glTexParameter(0, TEXGEN_TEXCOORD | batch->tex_flags);
        } else {
            glBindTexture(0, 0);
        }
        u32 fmt = POLY_ALPHA(31) | POLY_CULL_BACK | POLY_FOG;
        if (batch->lit) {
            // func_80026230(play, &black, 1, 2): drawn in black fog that
            // starts at 0 and is full at 1500, which takes the plant about
            // two thirds of the way to black (the withered look). The DS
            // cannot fog one model like that, so its colours are darkened.
            const int r = (batch->r * WITHER) >> 8, g = (batch->g * WITHER) >> 8, b = (batch->b * WITHER) >> 8;
            glMaterialf(GL_AMBIENT, RGB15((r * ambient_r) >> 11, (g * ambient_g) >> 11, (b * ambient_b) >> 11));
            glMaterialf(GL_DIFFUSE, RGB15(r >> 3, g >> 3, b >> 3));
            fmt |= POLY_FORMAT_LIGHT0 | POLY_FORMAT_LIGHT1;
        }
        glPolyFmt(fmt);
        glCallList(lists[i]);
    }
}

static void draw_part(int part)
{
    glStoreMatrix(LINK_MTX_SLOT_BASE);
    call_batches(part_lists[part], baba_parts[part].batches, baba_parts[part].batch_count);
}

// Rotations in N64 binary angles; libnds uses 32768 per circle.
static void rotate_yx(s16 y, s16 x)
{
    glRotateYi(y >> 1);
    glRotateXi(x >> 1);
}

static void scale_actor(float s)
{
    // Model units are drawn at actor scale 0.01.
    const float k = s / 0.01f;
    glScalef(k, k, k);
}

static void build_head(int limb, const s16 *pose)
{
    while (limb != LIMB_DONE) {
        const LinkLimb *l = &baba_limbs[limb];
        glPushMatrix();
        if (limb == 0) glTranslatef32(pose[0], pose[1], pose[2]);
        else glTranslatef32(l->x, l->y, l->z);
        const s16 *rot = &pose[3 + limb * 3];
        glRotateZi(rot[2] >> 1);
        glRotateYi(rot[1] >> 1);
        glRotateXi(rot[0] >> 1);
        if (l->mtx >= 0) glStoreMatrix(LINK_MTX_SLOT_BASE + l->mtx);
        if (l->child != LIMB_DONE) build_head(l->child, pose);
        glPopMatrix(1);
        limb = l->sibling;
    }
}

static void sample_head(const Baba *b, s16 *pose)
{
    const NpcAnim *a = &baba_anims[0];
    const int stride = (BABA_LIMB_COUNT + 1) * 3;
    const int f0 = ((int)b->frame) % a->frames;
    const int f1 = (f0 + 1) % a->frames;
    const int t = (int)((b->frame - (int)b->frame) * 256.0f);
    const s16 *p = a->data + f0 * stride, *q = a->data + f1 * stride;
    for (int i = 0; i < 3; i++) pose[i] = p[i] + (((q[i] - p[i]) * t) >> 8);
    for (int i = 3; i < stride; i++) pose[i] = (s16)(p[i] + (((s16)(q[i] - p[i]) * t) >> 8));
}

static s16 lerp_angle(float a, float b, float t)
{
    return (s16)(a + (s16)((s16)b - (s16)a) * t);
}

static int draw_baba(const Baba *b, float t)
{
    BabaView v;
    for (int i = 0; i < 3; i++) v.pos[i] = b->prev.pos[i] + (b->cur.pos[i] - b->prev.pos[i]) * t;
    v.scale = b->prev.scale + (b->cur.scale - b->prev.scale) * t;
    const s16 rx = lerp_angle(b->prev.rot_x, b->cur.rot_x, t);
    const s16 ry = lerp_angle(b->prev.rot_y, b->cur.rot_y, t);
    int tris = 0;

    if (b->action == BABA_ITEM) {
        // The Deku Stick, blinking for its last 40 frames.
        if (b->params > 40 || (b->params & 1)) {
            glPushMatrix();
            glTranslatef(v.pos[0] * OOT_TO_DS, (v.pos[1] + b->y_offset * v.scale) * OOT_TO_DS,
                         v.pos[2] * OOT_TO_DS);
            rotate_yx(ry, rx);
            scale_actor(v.scale);
            glTranslatef32(0, 0, 200);
            draw_part(PART_STICK);
            glPopMatrix(1);
            tris += baba_parts[PART_STICK].tri_count;
        }
    } else if (b->action != BABA_DEAD) {
        // The head (SkelAnime_DrawOpa at the actor's matrix).
        if (v.scale > 0.0f) {
            s16 pose[(BABA_LIMB_COUNT + 1) * 3];
            sample_head(b, pose);
            glPushMatrix();
            glTranslatef(v.pos[0] * OOT_TO_DS, v.pos[1] * OOT_TO_DS, v.pos[2] * OOT_TO_DS);
            rotate_yx(ry, rx);
            scale_actor(v.scale);
            build_head(0, pose);
            call_batches(head_lists, baba_head_batches, BABA_HEAD_BATCH_COUNT);
            glPopMatrix(1);
            tris += BABA_HEAD_TRI_COUNT;
        }
        // The stem, hanging back from the head in 20-unit segments.
        const float stem_scale = (b->action == BABA_REGROW || b->action == BABA_GROW) ? b->params * 0.0005f : 0.01f;
        glPushMatrix();
        glTranslatef(v.pos[0] * OOT_TO_DS, v.pos[1] * OOT_TO_DS, v.pos[2] * OOT_TO_DS);
        scale_actor(stem_scale);
        rotate_yx(ry, rx);
        const int segments = b->action == BABA_DYING ? 2 : 3;
        for (int i = 0; i < segments; i++) {
            glTranslatef32(0, 0, -2000);
            draw_part(PART_STEM0 + i);
            tris += baba_parts[PART_STEM0 + i].tri_count;
        }
        glPopMatrix(1);
    }

    // The leaves at the base (and, while the head flies off, the stump).
    const float base_scale = b->action == BABA_GROW ? b->params * 0.0005f : 0.01f;
    glPushMatrix();
    glTranslatef(b->home[0] * OOT_TO_DS, b->home[1] * OOT_TO_DS, b->home[2] * OOT_TO_DS);
    scale_actor(base_scale);
    glRotateYi(b->place->yaw >> 1);
    draw_part(PART_LEAVES);
    tris += baba_parts[PART_LEAVES].tri_count;
    if (b->action == BABA_DYING) {
        rotate_yx((s16)(ry - b->place->yaw), -0x4000);
        draw_part(PART_STEM2);
        tris += baba_parts[PART_STEM2].tri_count;
    }
    glPopMatrix(1);
    return tris;
}

static int by_distance(const void *a, const void *b)
{
    const float d = (*(const Baba *const *)a)->dist - (*(const Baba *const *)b)->dist;
    return d < 0 ? -1 : d > 0;
}

int enemy_draw(float ex, float ey, float ez, float fx, float fy, float fz)
{
    if (scene_is_prerendered()) return 0;
    const float t = (step_counter % 3) / 3.0f;
    Baba *order[MAX_ACTIVE];
    int n = 0;
    for (int i = 0; i < active_count; i++) {
        Baba *b = &active[i];
        const float dx = b->home[0] - ex, dy = b->home[1] + 30.0f - ey, dz = b->home[2] - ez;
        b->dist = sqrtf(dx * dx + dy * dy + dz * dz);
        const float ahead = dx * fx + dy * fy + dz * fz;
        if (b->dist > DRAW_DISTANCE || ahead < -80.0f || ahead < b->dist * 0.5f - 80.0f) continue;
        order[n++] = b;
    }
    qsort(order, n, sizeof(order[0]), by_distance);
    int sent = 0;
    const int room = n ? enemy_poly_room() : 0;
    for (int i = 0; i < n; i++) {
        if (sent + 80 > room) break;
        sent += draw_baba(order[i], t);
    }
    sent += foe_draw(ex, ey, ez, fx, fy, fz, t);
    glBindTexture(0, 0);
    return sent;
}

// ---- Shared model API ------------------------------------------------------------

int enemy_model_frames(int model, int anim)
{
    if (model < 0 || model >= ENEMY_MODEL_COUNT || !models[model] || anim < 0 || anim >= models[model]->anim_count)
        return 1;
    return models[model]->anims[anim].frames;
}

void enemy_model_sample(int model, int anim, float frame, s16 *pose)
{
    const EnemyModel *em = models[model];
    const NpcAnim *a = &em->anims[anim];
    const int stride = (em->limb_count + 1) * 3;
    int f0 = (int)frame;
    if (f0 < 0) f0 = 0;
    f0 %= a->frames;
    const int f1 = (f0 + 1) % a->frames;
    const int t = (int)((frame - (int)frame) * 256.0f);
    const s16 *p0 = a->data + f0 * stride, *p1 = a->data + f1 * stride;
    for (int i = 0; i < 3; i++) pose[i] = p0[i] + (((p1[i] - p0[i]) * t) >> 8);
    for (int i = 3; i < stride; i++) pose[i] = (s16)(p0[i] + (((s16)(p1[i] - p0[i]) * t) >> 8));
}

static void build_limbs(const EnemyModel *em, int limb, const s16 *pose)
{
    while (limb != LIMB_DONE) {
        const LinkLimb *l = &em->limbs[limb];
        glPushMatrix();
        if (limb == 0) glTranslatef32(pose[0], pose[1], pose[2]);
        else glTranslatef32(l->x, l->y, l->z);
        const s16 *rot = &pose[3 + limb * 3];
        glRotateZi(rot[2] >> 1);
        glRotateYi(rot[1] >> 1);
        glRotateXi(rot[0] >> 1);
        if (l->mtx >= 0) glStoreMatrix(LINK_MTX_SLOT_BASE + l->mtx);
        if (l->child != LIMB_DONE) build_limbs(em, l->child, pose);
        glPopMatrix(1);
        limb = l->sibling;
    }
}

// Draw batches with a tint: ENEMY_TINT_RED / BLUE replace the lit colour
// (Actor_SetColorFilter); unlit batches keep their vertex colours.
static void draw_batches(u32 *const *lists, const LinkBatch *batches, int count, int tint)
{
    for (int i = 0; i < count; i++) {
        const LinkBatch *batch = &batches[i];
        if (batch->texture >= 0) {
            glBindTexture(0, texture_names[batch->texture]);
            glTexParameter(0, TEXGEN_TEXCOORD | batch->tex_flags);
        } else {
            glBindTexture(0, 0);
        }
        u32 fmt = POLY_ALPHA(31) | POLY_CULL_BACK | POLY_FOG;
        if (batch->lit) {
            int r = batch->r, g = batch->g, b = batch->b;
            int tr = r, tg = g, tb = b;
            if (tint == ENEMY_TINT_RED) { tr = 255; tg = g >> 2; tb = b >> 2; }
            else if (tint == ENEMY_TINT_BLUE) { tr = r >> 2; tg = g >> 1; tb = 255; }
            else if (tint == ENEMY_TINT_GOLD) { tr = 255; tg = 200; tb = 60; }
            // The colour filter fades out at its end (tint_strength, 0-256).
            const int k = tint == ENEMY_TINT_GOLD ? 256 : tint_strength;
            r += ((tr - r) * k) >> 8;
            g += ((tg - g) * k) >> 8;
            b += ((tb - b) * k) >> 8;
            glMaterialf(GL_AMBIENT, RGB15((r * ambient_r) >> 11, (g * ambient_g) >> 11, (b * ambient_b) >> 11));
            glMaterialf(GL_DIFFUSE, RGB15(r >> 3, g >> 3, b >> 3));
            fmt |= POLY_FORMAT_LIGHT0 | POLY_FORMAT_LIGHT1;
        }
        glPolyFmt(fmt);
        glCallList(lists[i]);
    }
}

void enemy_set_tint_strength(int k) { tint_strength = k < 0 ? 0 : k > 256 ? 256 : k; }

int enemy_model_draw(int model, const s16 *pose, int tint)
{
    const EnemyModel *em = models[model];
    if (!em || !model_lists[model]) return 0;
    build_limbs(em, 0, pose);
    draw_batches(model_lists[model], em->batches, em->batch_count, tint);
    return em->tri_count;
}

int enemy_model_draw_part(int model, int part, int tint)
{
    const EnemyModel *em = models[model];
    if (!em || part < 0 || part >= em->part_count || part >= 4) return 0;
    u32 **lists = model == 0 ? part_lists[part] : model_part_lists[model][part];
    if (!lists) return 0;
    glStoreMatrix(LINK_MTX_SLOT_BASE);
    draw_batches(lists, em->parts[part].batches, em->parts[part].batch_count, tint);
    return em->parts[part].tri_count;
}

int enemy_weapon_hits(const PlayerWeapon *w, const float c[3], float r, float h)
{
    return weapon_hits(w, c, r, h);
}

static int last_polygons = 2048;
void enemy_note_polygons(int polygons) { last_polygons = polygons; }

int enemy_poly_room(void)
{
    // With room to spare last frame, there is no need to wait for the
    // geometry engine to catch up to read the count.
    if (last_polygons < 1400) return 2048 - last_polygons;
    while (GFX_STATUS & (1 << 27)) {}
    int polys = 0, verts = 0;
    glGetInt(GL_GET_POLYGON_RAM_COUNT, &polys);
    glGetInt(GL_GET_VERTEX_RAM_COUNT, &verts);
    const int by_verts = (VERTEX_BUDGET - verts) / 3;
    const int left = POLYGON_BUDGET - polys;
    return left < by_verts ? left : by_verts;
}

int enemy_room_budget_ok(int polys_needed)
{
    while (GFX_STATUS & (1 << 27)) {}
    int polys = 0, verts = 0;
    glGetInt(GL_GET_POLYGON_RAM_COUNT, &polys);
    glGetInt(GL_GET_VERTEX_RAM_COUNT, &verts);
    return polys + polys_needed <= POLYGON_BUDGET && verts + polys_needed * 3 <= VERTEX_BUDGET;
}

int enemy_karebaba_alive_in_room(int scene, int room)
{
    for (int i = 0; i < active_count; i++) {
        const Baba *b = &active[i];
        if (b->place->scene == scene && b->place->room == room && b->action != BABA_DEAD &&
            b->action != BABA_ITEM && b->action != BABA_REGROW && b->action != BABA_DYING)
            return 1;
    }
    return 0;
}

#else  // no generated enemies

int enemy_available(void) { return 0; }
int enemy_init(void) { return 1; }
int enemy_textures_load(void) { return 1; }
void enemy_textures_unload(void) {}
void enemy_set_scene(int scene) { (void)scene; }
void enemy_set_ambient(u8 r, u8 g, u8 b) { (void)r; (void)g; (void)b; }
void enemy_step(Player *p, int has_scene) { (void)p; (void)has_scene; }
int enemy_draw(float ex, float ey, float ez, float fx, float fy, float fz)
{
    (void)ex; (void)ey; (void)ez; (void)fx; (void)fy; (void)fz;
    return 0;
}
int enemy_active_count(void) { return 0; }
int enemy_attention_get(int i, float *x, float *y, float *z, float *focus_y, int *range)
{
    (void)i; (void)x; (void)y; (void)z; (void)focus_y; (void)range;
    return 0;
}
int enemy_model_frames(int model, int anim) { (void)model; (void)anim; return 1; }
void enemy_model_sample(int model, int anim, float frame, s16 *pose) { (void)model; (void)anim; (void)frame; (void)pose; }
int enemy_model_draw(int model, const s16 *pose, int tint) { (void)model; (void)pose; (void)tint; return 0; }
int enemy_model_draw_part(int model, int part, int tint) { (void)model; (void)part; (void)tint; return 0; }
int enemy_room_budget_ok(int polys_needed) { (void)polys_needed; return 1; }
void enemy_set_tint_strength(int k) { (void)k; }
int enemy_poly_room(void) { return 0; }
void enemy_note_polygons(int polygons) { (void)polygons; }
int enemy_weapon_hits(const PlayerWeapon *w, const float c[3], float r, float h)
{ (void)w; (void)c; (void)r; (void)h; return 0; }
int enemy_karebaba_alive_in_room(int scene, int room) { (void)scene; (void)room; return 0; }

#endif
