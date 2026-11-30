// SPDX-License-Identifier: CC0-1.0
// Dungeon actors. See dungeon.h.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "dungeon.h"
#include "scene.h"
#include "text.h"
#include "enemy.h"
#include "foe.h"
#include "boss.h"
#include "sfx.h"

#define MAX_DOORS    16
#define MAX_TORCHES  16
#define MAX_WEBS     12
#define MAX_CHESTS   8
#define MAX_SWITCHES 8
#define MAX_SEEDS    4

// ---- Switch flags ---------------------------------------------------------------

static u64 switch_flags;
static int flags_scene = -1;

static int dbg_stop[3];
static u32 treasure_flags;      // opened chests (Flags_GetTreasure)
static int has_map, has_compass;

static int flag_get(int f) { return f >= 0 && f < 64 && (switch_flags >> f) & 1; }
static void flag_set(int f) { if (f >= 0 && f < 64) switch_flags |= 1ull << f; }
static void flag_clear(int f) { if (f >= 0 && f < 64) switch_flags &= ~(1ull << f); }

// Room clear flags (Flags_GetClear): set once every enemy of the room is
// gone (Flags_GetTempClear), or by the scrub puzzle.
static u32 clear_flags;
int dungeon_room_cleared(int room) { return room >= 0 && room < 32 && ((clear_flags >> room) & 1); }
void dungeon_set_room_cleared(int room) { if (room >= 0 && room < 32) clear_flags |= 1u << room; }

static int room_clear(int room)
{
    if (dungeon_room_cleared(room)) return 1;
    if (!foe_room_clear(room) || enemy_karebaba_alive_in_room(scene_current(), room)) return 0;
    dungeon_set_room_cleared(room);
    return 1;
}

// ---- Collectibles (EnItem00) ---------------------------------------------------

#define MAX_DROPS 16
typedef struct {
    int active, kind, timer, fixed;
    float pos[3], vel_y;
    s16 spin;
} Drop;
static Drop drops[MAX_DROPS];

static void add_drop(int kind, float x, float y, float z, int fixed)
{
    for (int i = 0; i < MAX_DROPS; i++) {
        Drop *d = &drops[i];
        if (d->active) continue;
        *d = (Drop){ .active = 1, .kind = kind, .fixed = fixed, .pos = { x, y, z } };
        // EnItem00_Init with a random drop: it pops up (velocity 8, gravity
        // -0.9 at 20 Hz) and lasts 15 seconds, blinking at the end.
        if (!fixed) d->vel_y = 8.0f;
        d->timer = fixed ? -1 : 300;
        return;
    }
}

void dungeon_spawn_drop(int kind, float x, float y, float z) { add_drop(kind, x, y, z, 0); }

static void update_drops(Player *p)
{
    for (int i = 0; i < MAX_DROPS; i++) {
        Drop *d = &drops[i];
        if (!d->active) continue;
        d->spin = (s16)(d->spin + 0x3C0);
        if (!d->fixed) {
            d->vel_y -= 0.9f;
            if (d->vel_y < -15.0f) d->vel_y = -15.0f;
            d->pos[1] += d->vel_y;
            float fy;
            if (scene_floor_height(d->pos[0], d->pos[2], d->pos[1] + 30.0f, &fy) && d->pos[1] <= fy) {
                d->pos[1] = fy;
                d->vel_y = 0.0f;
            }
            if (--d->timer <= 0) { d->active = 0; continue; }
        }
        // Touching Link collects it.
        const float dx = d->pos[0] - p->x, dz = d->pos[2] - p->z;
        if (dx * dx + dz * dz < 30.0f * 30.0f && d->pos[1] > p->y - 20.0f && d->pos[1] < p->y + 50.0f &&
            p->state != PS_DEAD) {
            sfx_play(d->kind == DROP_HEART ? SFX_HEART : SFX_GET_ITEM, 110, 64);
            switch (d->kind) {
            case DROP_HEART:
                p->health += 16;
                if (p->health > p->health_capacity) p->health = p->health_capacity;
                break;
            case DROP_NUTS:
                p->ammo[ITEM_DEKU_NUT] += 5;
                if (p->ammo[ITEM_DEKU_NUT] > 20) p->ammo[ITEM_DEKU_NUT] = 20;
                break;
            case DROP_SEEDS:
                p->ammo[ITEM_SLINGSHOT] += 5;
                if (p->ammo[ITEM_SLINGSHOT] > SEEDS_MAX) p->ammo[ITEM_SLINGSHOT] = SEEDS_MAX;
                break;
            case DROP_STICK:
                if (p->ammo[ITEM_DEKU_STICK] < 10) p->ammo[ITEM_DEKU_STICK]++;
                break;
            }
            d->active = 0;
        }
    }
}

// ---- Actors -----------------------------------------------------------------------

enum { DOOR_CLOSED, DOOR_OPENING, DOOR_OPEN, DOOR_CLOSING };

typedef struct {
    int transition;
    const SceneTransition *t;
    float lift, vel;        // slid up by `lift` (0..200), at `vel` per game frame
    int state;
    float bars;             // barsClosedAmount: 0 open, 1 barred
    int was_barred;
} Door;

typedef struct {
    const SceneActor *a;
    int type;               // 0 golden, 1 timed, 2 wooden
    int lit_timer;          // litTimer: -1 lit for good, > 0 game frames left, 0 out
    int scroll;             // flameTexScroll
} Torch;

enum { WEB_WHOLE, WEB_BURNING, WEB_BREAKING, WEB_GONE };

typedef struct {
    const SceneActor *a;
    int wall;               // WEB_WALL, else WEB_FLOOR
    int dyna;
    int state, timer;
    float drop;             // a breaking floor web sinking
} Web;

// EnBox: params bits 12-15 type, 5-11 get-item id, 0-4 treasure flag.
enum { GI_SLINGSHOT = 0x05, GI_COMPASS = 0x40, GI_DUNGEON_MAP = 0x41, GI_RECOVERY_HEART = 0x48 };

typedef struct {
    const SceneActor *a;
    int big;                // ENBOX_TYPE_SMALL and its kin are small
    int gi, flag;
    int dyna;
    int opening;            // the lid is moving
    float frame;            // on the lid animation (at 1.5 frames per game frame)
} Chest;

// ObjSwitch: params bits 0-2 type, 4-6 subtype, 8-13 switch flag.
enum { SWITCH_FLOOR = 0, SWITCH_EYE = 2 };
enum { SUB_ONCE = 0, SUB_TOGGLE = 1 };

typedef struct {
    const SceneActor *a;
    int type, sub, flag;
    int dyna;
    float scale_y;          // floor: 0.165 up, 0.0165 down (ObjSwitch_FloorPress)
    float top;              // floor: height of the top above the base when up
    int down, was_on;       // floor: pressed; Link was on it last frame
    int eye, eye_timer;     // eye: 0 open, 1 half, 2 closed
    float centre[3], radius;    // eye: where seeds hit it
} Switch;

typedef struct {
    int active;
    float pos[3], vel[3];   // world units, per game frame
    int timer;              // game frames left (EnArrow: 15)
    s16 yaw;
} Seed;

// Platforms and push blocks (below).
static void plats_reset(void);
static void place_plats(const SceneActor *a);
static int seed_hits_plats(const float a[3], const float b[3]);

static Chest chests[MAX_CHESTS];
static Switch switches[MAX_SWITCHES];
static Seed seeds[MAX_SEEDS];
static int chest_count, switch_count;
static int prompt_chest = -1;   // the chest A opens
static int active_chest = -1;   // the chest Link is opening
static int item_shown;          // the get-item id Link holds up (0 none)
static int item_timer;          // game frames it has been up

static Door doors[MAX_DOORS];
static Torch torches[MAX_TORCHES];
static Web webs[MAX_WEBS];
static int door_count, torch_count, web_count;
static int lit_torches;     // sLitTorchCount
static int has_mouth;       // the Deku Tree's mouth (Kokiri Forest)

// BgTreemouth_Update: the mouth's position for opening amount 1 (open, as
// after the Deku Tree has let Link in).
#define MOUTH_X (4029.0f - 160.0f)
#define MOUTH_Y (136.0f - 399.0f)
#define MOUTH_Z (-1255.0f + 92.0f)
static s16 torch_cylinders[MAX_TORCHES][5];
static int prompt_door = -1;    // the door A opens, -1 none
static int active_door = -1;    // the door Link is going through
static int step_tick;

static int game_frame(void) { return step_tick % 3 == 0; }

static inline float to_rad(s16 a) { return a * (3.14159265f / 32768.0f); }

// Actor_WorldToActorCoords (yaw only).
static void to_local(float ax, float ay, float az, s16 yaw, float x, float y, float z, float out[3])
{
    const float s = sinf(to_rad(yaw)), c = cosf(to_rad(yaw));
    const float dx = x - ax, dz = z - az;
    out[0] = dx * c - dz * s;
    out[1] = y - ay;
    out[2] = dx * s + dz * c;
}

void dungeon_set_scene(int scene)
{
    if (scene != flags_scene) {
        switch_flags = 0;
        treasure_flags = 0;
        clear_flags = 0;
        has_map = has_compass = 0;
        flags_scene = scene;
    }
    door_count = torch_count = web_count = 0;
    chest_count = switch_count = 0;
    plats_reset();
    memset(drops, 0, sizeof(drops));
    prompt_chest = active_chest = -1;
    item_shown = 0;
    memset(seeds, 0, sizeof(seeds));
    has_mouth = 0;
    lit_torches = 0;
    prompt_door = active_door = -1;
    scene_set_prop_cylinders(NULL, 0);
    scene_dyna_clear();
    if (scene_is_prerendered()) return;

    for (int i = 0; i < scene_transition_count() && door_count < MAX_DOORS; i++) {
        const SceneTransition *t = scene_transition(i);
        if (t->kind != SCENE_TRANS_SLIDING_DOOR) continue;
        Door *d = &doors[door_count++];
        memset(d, 0, sizeof(*d));
        d->transition = i;
        d->t = t;
    }
    if (scene_model_count() == 0) return;     // no dungeon objects converted

    int n = 0;
    const SceneActor *list = scene_actors(&n);
    for (int i = 0; i < n; i++) {
        const SceneActor *a = &list[i];
        if (a->kind == SCENE_ACTOR_TORCH && torch_count < MAX_TORCHES) {
            Torch *t = &torches[torch_count];
            t->a = a;
            t->type = (a->params >> 12) & 0xF;
            if (t->type > 2) t->type = 2;
            // ObjSyokudai_Init: lit from the start (bit 10), or by its switch flag.
            t->lit_timer = ((a->params & 0x400) || (t->type != 2 && flag_get(a->params & 0x3F))) ? -1 : 0;
            t->scroll = (i * 7) & 31;
            const s16 cyl[5] = { a->x, a->y, a->z, 12, 45 };     // sCylInitStand
            memcpy(torch_cylinders[torch_count], cyl, sizeof(cyl));
            torch_count++;
        } else if (a->kind == SCENE_ACTOR_TREEMOUTH && !has_mouth) {
            has_mouth = 1;
            scene_dyna_add(DUNGEON_COL_TREEMOUTH, MOUTH_X, MOUTH_Y, MOUTH_Z, 0, 0, 0);
        } else if (a->kind == SCENE_ACTOR_CHEST && chest_count < MAX_CHESTS) {
            Chest *c = &chests[chest_count++];
            memset(c, 0, sizeof(*c));
            c->a = a;
            const int type = (a->params >> 12) & 0xF;
            c->big = !(type >= 5 && type <= 8);
            c->gi = (a->params >> 5) & 0x7F;
            c->flag = a->params & 0x1F;
            if (treasure_flags & (1u << c->flag)) c->frame = scene_chest_lid_frames() - 1;
            c->dyna = scene_dyna_add(c->big ? DUNGEON_COL_CHEST_BIG : DUNGEON_COL_CHEST_SMALL, a->x, a->y, a->z,
                                     0, a->rot_y, 0);
        } else if (a->kind == SCENE_ACTOR_SWITCH && switch_count < MAX_SWITCHES) {
            Switch *w = &switches[switch_count];
            memset(w, 0, sizeof(*w));
            w->a = a;
            w->type = a->params & 7;
            w->sub = (a->params >> 4) & 7;
            w->flag = (a->params >> 8) & 0x3F;
            w->dyna = -1;
            if (w->type == SWITCH_FLOOR) {
                w->scale_y = 0.165f;
                w->dyna = scene_dyna_add(DUNGEON_COL_FLOOR_SWITCH, a->x, a->y, a->z, 0, a->rot_y, 0);
                s16 lo[3], hi[3];
                w->top = scene_dyna_bounds(w->dyna, lo, hi) ? hi[1] - a->y : 0.0f;
                if (w->sub == SUB_ONCE && flag_get(w->flag)) {
                    // Pressed for good already (ObjSwitch_FloorDownInit).
                    w->down = 1;
                    w->scale_y = 0.0165f;
                    scene_dyna_translate(w->dyna, 0.0f, -w->top * 0.9f, 0.0f);
                }
            } else if (w->type == SWITCH_EYE) {
                w->eye = flag_get(w->flag) ? 2 : 0;
                float c[3], r;
                if (!scene_model_sphere(DUNGEON_MODEL_EYE_OPEN, c, &r)) continue;
                const float s = sinf(to_rad(a->rot_y)), co = cosf(to_rad(a->rot_y));
                w->centre[0] = a->x + c[0] * co + c[2] * s;
                w->centre[1] = a->y + c[1];
                w->centre[2] = a->z - c[0] * s + c[2] * co;
                w->radius = r;
            } else {
                continue;
            }
            switch_count++;
        } else if (a->kind == SCENE_ACTOR_ITEM00) {
            if ((a->params & 0xFF) == 3) add_drop(DROP_HEART, a->x, a->y, a->z, 1);   // ITEM00_RECOVERY_HEART
        } else if (a->kind >= SCENE_ACTOR_LIFT) {
            place_plats(a);
        } else if (a->kind == SCENE_ACTOR_WEB && web_count < MAX_WEBS) {
            // BgYdanSp_Init: params bits 0-5 destroyed flag, 6-11 burn flag, 12-15 type.
            if (flag_get(a->params & 0x3F)) continue;
            Web *w = &webs[web_count++];
            memset(w, 0, sizeof(*w));
            w->a = a;
            w->wall = (a->params >> 12) & 0xF;
            w->dyna = scene_dyna_add(w->wall ? DUNGEON_COL_WEB_WALL : DUNGEON_COL_WEB_FLOOR,
                                     a->x, a->y, a->z, a->rot_x, a->rot_y, a->rot_z);
        }
    }
    scene_set_prop_cylinders((const s16 (*)[5])torch_cylinders, torch_count);
}

// ---- Doors ------------------------------------------------------------------------

// DoorShutter_GetPlayerSide: 1 in front facing it, -1 behind facing it, 0 not
// near (within 50 ahead or behind, 20 to the side and 15 up or down; a little
// wider to the side here, without an analogue stick).
static int door_side(const Door *d, const Player *p)
{
    float l[3];
    to_local(d->t->x, d->t->y, d->t->z, d->t->yaw, p->x, p->y, p->z, l);
    if (fabsf(l[0]) > 30.0f || fabsf(l[1]) > 15.0f || fabsf(l[2]) >= 50.0f) return 0;
    s16 diff = (s16)(p->shape_yaw - d->t->yaw);
    if (l[2] > 0.0f) diff = (s16)(0x8000 - diff);
    if (diff > 0x3000 || diff < -0x3000) return 0;
    return l[2] >= 0.0f ? 1 : -1;
}

// DoorShutter_SetupDoor: from its front room (sides[0]) a door is a plain
// one; from the back room it keeps its type, barred until the room is
// cleared (SHUTTER_FRONT_CLEAR) or its switch flag is set (SHUTTER_FRONT_SWITCH).
static int door_type(const Door *d)
{
    const SceneTransition *t = d->t;
    if (t->side_room[0] != t->side_room[1] && scene_room() == t->side_room[0]) return 0;
    return (t->params >> 6) & 0xF;
}

static int door_barred(const Door *d)
{
    switch (door_type(d)) {
    case 1: return !room_clear(scene_room());                     // SHUTTER_FRONT_CLEAR
    case 2: case 7: return !flag_get(d->t->params & 0x3F);        // SHUTTER_FRONT_SWITCH(_BACK_CLEAR)
    case 3: return 1;                                             // SHUTTER_BACK_LOCKED
    default: return 0;
    }
}

static void open_door(int i, Player *p, int side)
{
    Door *d = &doors[i];
    // Player_ActionHandler_1: face through the door and walk to 120 units
    // past it along its axis.
    s16 yaw = d->t->yaw;
    if (side > 0) yaw = (s16)(yaw - 0x8000);
    const float s = sinf(to_rad(d->t->yaw)), c = cosf(to_rad(d->t->yaw));
    player_start_door(p, yaw, p->x - side * 120.0f * s, p->z - side * 120.0f * c);
    d->state = DOOR_OPENING;
    d->vel = 0.0f;
    sfx_play(SFX_DOOR_OPEN, 110, 64);
    active_door = i;
    scene_set_room_open(d->transition, 1);
}

static float step_to(float v, float target, float step)
{
    if (v < target) return v + step < target ? v + step : target;
    return v - step > target ? v - step : target;
}

static void update_doors(Player *p)
{
    prompt_door = -1;
    for (int i = 0; i < door_count; i++) {
        Door *d = &doors[i];
        if (d->state == DOOR_CLOSED) {
            // DoorShutter_UpdateBarsClosed: the bars slide in or out at 0.2
            // a game frame.
            if (game_frame()) {
                // The bars lifting (a room cleared, a switch): the puzzle chime.
                const int barred = door_barred(d);
                if (d->was_barred && !barred && d->bars > 0.0f) sfx_play(SFX_CORRECT, 127, 64);
                d->was_barred = barred;
                d->bars = step_to(d->bars, barred ? 1.0f : 0.0f, 0.2f);
            }
            if (p->state == PS_GROUND && prompt_door < 0 && d->bars == 0.0f && !door_barred(d) &&
                door_side(d, p) != 0)
                prompt_door = i;
            continue;
        }
        if (!game_frame()) continue;
        if (d->state == DOOR_OPENING) {
            // DoorShutter_UpdateOpening: up 200 units, speeding up to 15.
            d->vel = step_to(d->vel, 15.0f, 3.0f);
            d->lift = step_to(d->lift, 200.0f, d->vel);
            if (d->lift >= 200.0f) {
                d->state = DOOR_OPEN;
                if (i == active_door) p->door_open = 1;
            }
        } else if (d->state == DOOR_OPEN) {
            if (i == active_door && (p->door_done || p->state != PS_DOOR)) {
                sfx_play(SFX_DOOR_CLOSE, 110, 64);
                d->state = DOOR_CLOSING;
                d->vel = 0.0f;
            }
        } else {
            // DoorShutter_Close: down at up to 20; then the room Link is in
            // becomes the current one (DoorShutter_SetupClosed).
            d->vel = step_to(d->vel, 20.0f, 8.0f);
            d->lift = step_to(d->lift, 0.0f, d->vel);
            if (d->lift <= 0.0f) {
                d->state = DOOR_CLOSED;
                float l[3];
                to_local(d->t->x, d->t->y, d->t->z, d->t->yaw, p->x, p->y, p->z, l);
                scene_set_room_open(d->transition, 0);
                scene_enter_room(d->t->side_room[l[2] < 0.0f ? 0 : 1]);
                if (i == active_door) active_door = -1;
            }
        }
    }
}

int dungeon_prompt(void) { return prompt_door >= 0 ? 1 : prompt_chest >= 0 ? 2 : 0; }
int dungeon_has_map(void) { return has_map; }
int dungeon_has_compass(void) { return has_compass; }

// ---- Chests -------------------------------------------------------------------------

// EnBox_WaitOpen: Link in front of the chest (0 to 50 before it, within 20 to
// the side and 10 up or down) and facing it (Player_IsFacingActor, 0x3000).
static int chest_reachable(const Chest *c, const Player *p)
{
    const SceneActor *a = c->a;
    float l[3];
    to_local(a->x, a->y, a->z, a->rot_y, p->x, p->y, p->z, l);
    if (!(l[2] > -50.0f && l[2] < 0.0f && fabsf(l[1]) < 10.0f && fabsf(l[0]) < 20.0f)) return 0;
    const s16 to_chest = (s16)(atan2f(a->x - p->x, a->z - p->z) * (32768.0f / 3.14159265f));
    const s16 diff = (s16)(p->shape_yaw - to_chest);
    return diff < 0x3000 && diff > -0x3000;
}

// Item_Give for what the Deku Tree's chests hold; returns its message.
static int give_item(Player *p, int gi)
{
    switch (gi) {
    case GI_SLINGSHOT:
        p->have[ITEM_SLINGSHOT] = 1;
        p->ammo[ITEM_SLINGSHOT] = SEEDS_MAX;
        return 0x0030;
    case GI_DUNGEON_MAP:
        has_map = 1;
        return 0x0066;
    case GI_COMPASS:
        has_compass = 1;
        return 0x0067;
    case GI_RECOVERY_HEART:
        p->health += 16;
        if (p->health > p->health_capacity) p->health = p->health_capacity;
        return 0x0055;
    default:
        return 0;
    }
}

static void update_chests(Player *p)
{
    prompt_chest = -1;
    for (int i = 0; i < chest_count; i++) {
        Chest *c = &chests[i];
        if (c->opening) {
            // The lid starts to lift a third of the way through Link's move.
            const float before = c->frame;
            c->frame += 1.5f * (1.0f / 3.0f);
            const float lift = (scene_chest_lid_frames() - 1) * 0.3f;
            if (before < lift && c->frame >= lift) sfx_play(SFX_CHEST_OPEN, 127, 64);
            if (c->frame >= scene_chest_lid_frames() - 1) {
                c->frame = scene_chest_lid_frames() - 1;
                c->opening = 0;
            }
        } else if (!(treasure_flags & (1u << c->flag)) && p->state == PS_GROUND && prompt_chest < 0 &&
                   scene_room_shown(c->a->room) && chest_reachable(c, p)) {
            prompt_chest = i;
        }
    }
    // Player_Action_8084E6D4: once Link holds the item up, its text shows;
    // when the text is closed he puts it away.
    if (p->state == PS_GET_ITEM && p->get_item_up && active_chest >= 0) {
        p->get_item_up = 0;
        item_shown = chests[active_chest].gi;
        item_timer = 0;
        const int msg = give_item(p, item_shown);
        if (msg) text_start(msg);
    }
    if (item_shown && game_frame()) item_timer++;
    if (item_shown && p->state == PS_GET_ITEM && item_timer > 10 && !text_active()) {
        p->get_item_done = 1;
        item_shown = 0;
        active_chest = -1;
    }
    if (p->state != PS_CHEST && p->state != PS_GET_ITEM) item_shown = 0;
}

// ---- Switches -----------------------------------------------------------------------

static int on_switch(const Switch *w, const Player *p)
{
    s16 lo[3], hi[3];
    if (!p->grounded || !scene_dyna_bounds(w->dyna, lo, hi)) return 0;
    return p->x >= lo[0] && p->x <= hi[0] && p->z >= lo[2] && p->z <= hi[2] && fabsf(p->y - hi[1]) < 3.0f;
}

static void switch_on(Switch *w) { flag_set(w->flag); }

// ObjSwitch_FloorUp / FloorPress / FloorDown and the eye switch's actions,
// once per game frame.
static void update_switch(Switch *w, const Player *p)
{
    if (w->type == SWITCH_FLOOR) {
        const int on = on_switch(w, p);
        float target = w->scale_y;
        if (!w->down) {
            if ((w->sub == SUB_ONCE && on) || (w->sub == SUB_TOGGLE && on && !w->was_on)) {
                sfx_play(SFX_FOOT_SWITCH, 127, 64);
                w->down = 1;
                switch_on(w);
            }
        } else if (w->sub == SUB_TOGGLE && on && !w->was_on) {
            sfx_play(SFX_FOOT_SWITCH, 127, 64);
            w->down = 0;
            flag_clear(w->flag);
        } else if (w->sub == SUB_ONCE && !flag_get(w->flag)) {
            w->down = 0;
        }
        w->was_on = on;
        target = w->down ? step_to(w->scale_y, 0.0165f, 99.0f / 2000.0f) : step_to(w->scale_y, 0.165f, 99.0f / 2000.0f);
        if (target != w->scale_y) {
            scene_dyna_translate(w->dyna, 0.0f, w->top * (target - w->scale_y) / 0.165f, 0.0f);
            w->scale_y = target;
        }
    } else if (w->type == SWITCH_EYE) {
        // ObjSwitch_EyeClosing / EyeOpening: through the half-closed eye.
        const int want = flag_get(w->flag) ? 2 : 0;
        if (w->eye != want && ++w->eye_timer >= 2) {
            w->eye_timer = 0;
            w->eye += want > w->eye ? 1 : -1;
        }
    }
}

// ObjSwitch_EyeIsHit: a seed from in front of the eye (moving against the
// way it faces) closes it; the toggling kind opens again on the next hit.
static int seed_hits_eye(Switch *w, const float a[3], const float b[3], s16 yaw)
{
    if (w->type != SWITCH_EYE || w->radius <= 0.0f) return 0;
    const s16 diff = (s16)(yaw - w->a->rot_y);
    if (diff < 0x5000 && diff > -0x5000) return 0;
    float d[3], m[3];
    for (int i = 0; i < 3; i++) {
        d[i] = b[i] - a[i];
        m[i] = w->centre[i] - a[i];
    }
    const float len2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    float t = len2 > 0.0f ? (m[0] * d[0] + m[1] * d[1] + m[2] * d[2]) / len2 : 0.0f;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    float e2 = 0.0f;
    for (int i = 0; i < 3; i++) {
        const float e = a[i] + d[i] * t - w->centre[i];
        e2 += e * e;
    }
    if (e2 > w->radius * w->radius) return 0;
    sfx_play(SFX_FOOT_SWITCH, 127, 64);
    if (flag_get(w->flag)) {
        if (w->sub == SUB_TOGGLE) flag_clear(w->flag);
    } else {
        flag_set(w->flag);
    }
    return 1;
}

// ---- Seeds ---------------------------------------------------------------------------

// EnArrow (ARROW_SEED): 80 units a game frame for 15 frames, falling a little
// at the end; it stops at walls and closes eye switches.
static void shoot_seed(const Player *p)
{
    boss_note_shot();     // Player unk_A73
    float eye[3], dir[3];
    player_aim_ray(p, eye, dir);
    for (int i = 0; i < MAX_SEEDS; i++) {
        Seed *q = &seeds[i];
        if (q->active) continue;
        q->active = 1;
        q->timer = 15;
        q->yaw = p->aim_yaw;
        for (int k = 0; k < 3; k++) {
            q->pos[k] = eye[k] + dir[k] * 10.0f;
            q->vel[k] = dir[k] * 80.0f;
        }
        return;
    }
}

static void update_seeds(void)
{
    for (int i = 0; i < MAX_SEEDS; i++) {
        Seed *q = &seeds[i];
        if (!q->active) continue;
        if (game_frame()) {
            if (--q->timer <= 0) {
                q->active = 0;
                continue;
            }
            if (q->timer < 7) q->vel[1] -= 0.4f;
        }
        const float from[3] = { q->pos[0], q->pos[1], q->pos[2] };
        float to[3];
        for (int k = 0; k < 3; k++) to[k] = from[k] + q->vel[k] * (1.0f / 3.0f);
        for (int k = 0; k < switch_count; k++) {
            if (seed_hits_eye(&switches[k], from, to, q->yaw)) {
                q->active = 0;
                break;
            }
        }
        if (q->active && seed_hits_plats(from, to)) q->active = 0;
        if (q->active && foe_seed_hit(from, to)) q->active = 0;
        if (q->active && boss_seed_hit(from, to)) q->active = 0;
        if (!q->active) continue;
        if (scene_camera_clip(from, to)) {      // a wall or floor
            dbg_stop[0] = (int)to[0]; dbg_stop[1] = (int)to[1]; dbg_stop[2] = (int)to[2];
            q->active = 0;
            continue;
        }
        for (int k = 0; k < 3; k++) q->pos[k] = to[k];
    }
}

// ---- Torches ------------------------------------------------------------------------

// ObjSyokudai_Update (once per game frame).
static void update_torch(Torch *t, Player *p, const float *tip)
{
    const SceneActor *a = t->a;
    int count = (a->params >> 6) & 0xF;
    const int scale = count;
    if (count == 10) count = 24;
    const int flag = a->params & 0x3F;
    if (a->params & 0x400) t->lit_timer = -1;
    if (count != 0) {
        if (flag_get(flag)) {
            if (t->lit_timer >= 0) t->lit_timer = -1;
        } else if (t->lit_timer < 0) {
            t->lit_timer = 20;
        }
    }
    if (tip) {
        // The Deku Stick's tip within 20 units of the flame (67 above the base).
        const float dx = tip[0] - a->x, dy = tip[1] - a->y - 67.0f, dz = tip[2] - a->z;
        if (dx * dx + dy * dy + dz * dz < 20.0f * 20.0f) {
            if (t->lit_timer != 0) {
                if (p->stick_fire == 0) sfx_play(SFX_TORCH, 110, 64);
                player_light_stick(p);
                if (t->lit_timer >= 0 && t->lit_timer < 50 * scale + 100 && t->type != 0)
                    t->lit_timer = 50 * scale + 100;
            } else if (t->type != 0 && p->stick_fire != 0) {
                sfx_play_at(SFX_TORCH, a->x, a->y + 67.0f, a->z);
                if (p->stick_fire < 200) p->stick_fire = 200;
                if (count == 0) {
                    t->lit_timer = -1;
                    if (t->type != 2) flag_set(flag);
                } else if (++lit_torches >= count) {
                    flag_set(flag);
                    t->lit_timer = -1;
                } else {
                    t->lit_timer = scale * 50 + 110;
                }
            }
        }
    }
    if (t->lit_timer > 0 && --t->lit_timer == 0 && t->type != 0) lit_torches--;
    t->scroll++;
}

// ---- Webs ---------------------------------------------------------------------------

static void burn_web(Web *w)
{
    // BgYdanSp_BurnWeb: 30 game frames of burning, then it is gone.
    w->state = WEB_BURNING;
    w->timer = 30;
    flag_set(w->a->params & 0x3F);
}

static void update_web(Web *w, Player *p, const float *tip)
{
    const SceneActor *a = w->a;
    if (w->state == WEB_BURNING || w->state == WEB_BREAKING) {
        if (w->state == WEB_BREAKING) w->drop = step_to(w->drop, 200.0f, 20.0f);
        if (--w->timer <= 0) {
            w->state = WEB_GONE;
            scene_dyna_set_active(w->dyna, 0);
        }
        return;
    }
    if (w->state != WEB_WHOLE) return;
    if (flag_get((a->params >> 6) & 0x3F)) {        // burnSwitchFlag (wall webs)
        burn_web(w);
        return;
    }
    if (!tip || p->stick_fire == 0) return;
    if (w->wall) {
        // BgYdanSp_WallWebIdle: the burning tip on the web (in front of it
        // or through it, within 100 to the side and 200 up).
        float l[3];
        to_local(a->x, a->y, a->z, a->rot_y, tip[0], tip[1], tip[2], l);
        if (fabsf(l[0]) < 100.0f && l[2] < 1.0f && l[1] < 200.0f) burn_web(w);
    } else {
        // Player_IsBurningStickInRange: within 70 across and 50 up or down
        // of a point 50 below the web.
        const float dx = tip[0] - a->x, dz = tip[2] - a->z, dy = tip[1] - (a->y - 50.0f);
        if (dx * dx + dz * dz < 70.0f * 70.0f && fabsf(dy) < 50.0f) burn_web(w);
    }
}

// BgYdanSp_FloorWebIdle: landing on a floor web after a fall of more than
// 750 units, within 80 of its middle, breaks it. Checked just before Link
// would land, so he falls on through.
static void check_web_fall(Player *p)
{
    if (p->state != PS_AIR && p->state != PS_JUMP_SLASH) return;
    for (int i = 0; i < web_count; i++) {
        Web *w = &webs[i];
        if (w->wall || w->state != WEB_WHOLE) continue;
        const float dx = p->x - w->a->x, dz = p->z - w->a->z;
        if (dx * dx + dz * dz >= 80.0f * 80.0f) continue;
        if (p->fall_start_y - w->a->y <= 750.0f || p->y > w->a->y + 20.0f || p->y < w->a->y - 20.0f) continue;
        w->state = WEB_BREAKING;
        w->timer = 10;
        scene_dyna_set_active(w->dyna, 0);
        flag_set(w->a->params & 0x3F);
    }
}

#define WALL_RADIUS_LINK 15.0f   // Link's collision cylinder (player.c WALL_RADIUS)

// ---- Platforms and push blocks ----------------------------------------------------

enum {
    PLAT_LIFT,          // ObjLift: falls a while after Link steps on it
    PLAT_SLIDE,         // BgYdanHasi HASI_WATER_BLOCK: slides to and fro on the water
    PLAT_WATER,         // BgYdanHasi HASI_WATER: the water level (lowered by a switch)
    PLAT_RISE,          // BgYdanHasi HASI_THREE_BLOCKS: rise while their switch flag is set
    PLAT_LADDER,        // BgYdanMaruta 1: a ladder that drops when hit
    PLAT_SPIKES,        // BgYdanMaruta 0: a spinning spiked log
    PLAT_BLOCK,         // ObjOshihiki: a push block
};

enum { PL_IDLE, PL_ACTIVE, PL_SHAKE, PL_FALL, PL_BACK, PL_GONE };

typedef struct {
    const SceneActor *a;
    int kind, state;
    int dyna;
    float pos[3], home[3];
    float applied[3];       // where the collision mesh has been moved to (whole units)
    float vel;
    int timer, flag;
    s16 spin;               // the spiked log's roll
    int water_box;          // PLAT_WATER / PLAT_SLIDE: the water box
    // Push blocks.
    float push_dist, push_speed, push_from[3];
    int push_dx, push_dz, push_timer, contact;
    int spawner;            // placed by ObjMakeoshihiki (room 3's block)
    int cant_move;
} Plat;

#define MAX_PLATS 12
static int dbg_lx = 999, dbg_hy = 999;
static Plat plats[MAX_PLATS];
static int plat_count;
static u32 plat_frames;     // gameplayFrames, for the sliding platform

// ObjMakeoshihiki's block in the Deku Tree (sBlocks[1]): where the small
// block starts, and where it lands when pushed off its ledge (then it sets
// switch flag 16 and stays put).
static const float spawner_start[3] = { -605.0f, -820.0f, -290.0f };
static const float spawner_end[3] = { -365.0f, -905.0f, -290.0f };

// Move the collision mesh to the platform's position; Link, standing on
// it, goes with it (DYNA_TRANSFORM_POS).
static void plat_sync(Plat *q, Player *p)
{
    if (q->dyna < 0) return;
    float d[3];
    int moved = 0;
    for (int i = 0; i < 3; i++) {
        d[i] = (float)(int)(q->pos[i] - q->applied[i]);
        if (d[i] != 0.0f) moved = 1;
    }
    if (!moved) return;
    s16 lo[3], hi[3];
    const int carried = p && p->grounded && scene_dyna_bounds(q->dyna, lo, hi) &&
                        p->x >= lo[0] - 2 && p->x <= hi[0] + 2 && p->z >= lo[2] - 2 && p->z <= hi[2] + 2 &&
                        fabsf(p->y - hi[1]) < 4.0f;
    scene_dyna_translate(q->dyna, d[0], d[1], d[2]);
    for (int i = 0; i < 3; i++) q->applied[i] += d[i];
    if (carried) {
        p->x += d[0];
        p->y += d[1];
        p->z += d[2];
    }
}

static int on_plat(const Plat *q, const Player *p)
{
    s16 lo[3], hi[3];
    return q->dyna >= 0 && p->grounded && scene_dyna_bounds(q->dyna, lo, hi) && p->x >= lo[0] && p->x <= hi[0] &&
           p->z >= lo[2] && p->z <= hi[2] && fabsf(p->y - hi[1]) < 4.0f;
}

// The highest floor under (x, z) at or below y_top, not counting this
// platform's own collision.
static int floor_below(Plat *q, float x, float z, float y_top, float *fy)
{
    scene_dyna_set_active(q->dyna, 0);
    const int found = scene_floor_height(x, z, y_top, fy);
    scene_dyna_set_active(q->dyna, 1);
    return found;
}

static void add_plat(const SceneActor *a, int kind, int mesh)
{
    if (plat_count >= MAX_PLATS) return;
    Plat *q = &plats[plat_count++];
    memset(q, 0, sizeof(*q));
    q->a = a;
    q->kind = kind;
    q->pos[0] = q->home[0] = q->applied[0] = a->x;
    q->pos[1] = q->home[1] = q->applied[1] = a->y;
    q->pos[2] = q->home[2] = q->applied[2] = a->z;
    q->dyna = mesh >= 0 ? scene_dyna_add(mesh, a->x, a->y, a->z, 0, a->rot_y, 0) : -1;
    q->water_box = -1;
}

static void place_plats(const SceneActor *a)
{
    switch (a->kind) {
    case SCENE_ACTOR_LIFT: {
        // ObjLift_Init: switch flag bits 2-7; gone for good once it has fallen.
        const int flag = (a->params >> 2) & 0x3F;
        if (flag_get(flag)) return;
        add_plat(a, PLAT_LIFT, DUNGEON_COL_LIFT);
        plats[plat_count - 1].flag = flag;
        break;
    }
    case SCENE_ACTOR_HASI: {
        const int type = a->params & 0xFF, flag = (a->params >> 8) & 0x3F;
        if (type == 0) {
            add_plat(a, PLAT_SLIDE, DUNGEON_COL_SLIDING_PLATFORM);
            plats[plat_count - 1].water_box = scene_water_box_at(a->x, a->z);
        } else if (type == 1) {
            // BgYdanHasi_Init: the water starts 5 lower than the actor.
            add_plat(a, PLAT_WATER, -1);
            Plat *q = &plats[plat_count - 1];
            q->pos[1] = q->home[1] = a->y - 5.0f;
            q->water_box = scene_water_box_at(a->x, a->z);
            scene_set_water_surface(q->water_box, q->pos[1]);
        } else {
            add_plat(a, PLAT_RISE, DUNGEON_COL_RISING_PLATFORMS);
        }
        plats[plat_count - 1].flag = flag;
        break;
    }
    case SCENE_ACTOR_MARUTA:
        if ((a->params >> 8) == 0) {
            add_plat(a, PLAT_SPIKES, -1);
        } else {
            // The ladder rests 280 below where it hangs; already down if hit.
            add_plat(a, PLAT_LADDER, DUNGEON_COL_FALLING_LADDER);
            Plat *q = &plats[plat_count - 1];
            q->flag = a->params & 0xFF;
            q->home[1] -= 280.0f;
            if (flag_get(q->flag)) {
                q->pos[1] = q->home[1];
                q->state = PL_GONE;     // down for good
            }
        }
        break;
    case SCENE_ACTOR_PUSH_BLOCK:
        add_plat(a, PLAT_BLOCK, DUNGEON_COL_PUSH_BLOCK);
        break;
    case SCENE_ACTOR_PUSH_SPAWNER: {
        // ObjMakeoshihiki_Init: the block where it was left (flag 16 set: at
        // the bottom, stuck), else at its start.
        const int flag = a->params & 0x3F;
        const int done = !(a->params & 0x40) && flag_get(flag);
        const float *at = done ? spawner_end : spawner_start;
        add_plat(a, PLAT_BLOCK, -1);
        Plat *q = &plats[plat_count - 1];
        for (int i = 0; i < 3; i++) q->pos[i] = q->home[i] = q->applied[i] = at[i];
        q->dyna = scene_dyna_add(DUNGEON_COL_PUSH_BLOCK, at[0], at[1], at[2], 0, 0, 0);
        q->spawner = 1;
        q->flag = flag;
        q->cant_move = done;
        break;
    }
    default:
        break;
    }
}

// ObjOshihiki_CheckFloor: the highest floor under the block's bottom corners
// and middle.
static int block_floor(Plat *q, float *fy)
{
    static const float pts[5][2] = { { 29.99f, -29.99f }, { -29.99f, -29.99f }, { -29.99f, 29.99f },
                                     { 29.99f, 29.99f }, { 0.0f, 0.0f } };
    int found = 0;
    float best = -1.0e9f;
    for (int i = 0; i < 5; i++) {
        float f;
        if (floor_below(q, q->pos[0] + pts[i][0], q->pos[2] + pts[i][1], q->pos[1] + 1.01f, &f) && f > best) {
            best = f;
            found = 1;
        }
    }
    *fy = best;
    return found;
}

// Link pushing against one of the block's faces (Player's push action
// hands the block a direction, dyna.unk_150): standing at the face, facing
// into it and walking.
static int pushing_face(const Plat *q, const Player *p, int *dx, int *dz)
{
    if (p->state != PS_GROUND || p->speed <= 0.0f) return 0;
    if (p->y < q->pos[1] - 10.0f || p->y > q->pos[1] + 40.0f) return 0;
    const float rx = p->x - q->pos[0], rz = p->z - q->pos[2];
    const float reach = 30.0f + WALL_RADIUS_LINK + 3.0f;
    int ax = 0, az = 0;
    if (fabsf(rx) >= fabsf(rz)) {
        if (fabsf(rx) > reach || fabsf(rz) > 25.0f) return 0;
        ax = rx > 0.0f ? -1 : 1;
    } else {
        if (fabsf(rz) > reach || fabsf(rx) > 25.0f) return 0;
        az = rz > 0.0f ? -1 : 1;
    }
    // Facing the way it would go (within 0x2000).
    const s16 want = (s16)(atan2f((float)ax, (float)az) * (32768.0f / 3.14159265f));
    const s16 diff = (s16)(p->shape_yaw - want);
    if (diff > 0x2000 || diff < -0x2000) return 0;
    *dx = ax;
    *dz = az;
    return 1;
}

// Something solid where the block would move (ObjOshihiki_CheckWall).
static int block_wall_ahead(Plat *q, int dx, int dz)
{
    float from[3] = { q->pos[0], q->pos[1] + 30.0f, q->pos[2] };
    float to[3] = { from[0] + dx * 50.0f, from[1], from[2] + dz * 50.0f };
    scene_dyna_set_active(q->dyna, 0);
    const int hit = scene_camera_clip(from, to);
    scene_dyna_set_active(q->dyna, 1);
    return hit;
}

static void update_block(Plat *q, Player *p)
{
    if (q->state == PL_IDLE) {
        if (q->timer > 0) q->timer--;
        int dx, dz;
        if (!q->cant_move && pushing_face(q, p, &dx, &dz)) {
            // Pushing for a moment starts the block moving.
            if (++q->contact >= 8 && q->timer == 0 && !block_wall_ahead(q, dx, dz)) {
                q->state = PL_ACTIVE;
                q->push_dx = dx;
                q->push_dz = dz;
                q->push_dist = q->push_speed = 0.0f;
                for (int i = 0; i < 3; i++) q->push_from[i] = q->pos[i];
                q->contact = 0;
            }
        } else {
            q->contact = 0;
        }
    } else if (q->state == PL_ACTIVE) {
        // ObjOshihiki_Push: 20 units, speeding up to 2 a frame.
        q->push_speed += 0.5f;
        if (q->push_speed > 2.0f) q->push_speed = 2.0f;
        q->push_dist = step_to(q->push_dist, 20.0f, q->push_speed);
        q->pos[0] = q->push_from[0] + q->push_dx * q->push_dist;
        q->pos[2] = q->push_from[2] + q->push_dz * q->push_dist;
        float fy;
        if (!block_floor(q, &fy) || fy < q->pos[1] - 1.0f) {
            q->state = PL_FALL;         // pushed off its floor
            q->vel = 0.0f;
        } else {
            if (fy > q->pos[1]) q->pos[1] = fy;     // onto a slightly higher floor
            if (q->push_dist >= 20.0f) {
                q->state = PL_IDLE;
                q->timer = 10;
            }
        }
    } else if (q->state == PL_FALL) {
        q->vel -= 1.0f;
        if (q->vel < -20.0f) q->vel = -20.0f;
        q->pos[1] += q->vel;
        float fy;
        if (block_floor(q, &fy) && q->pos[1] <= fy) {
            q->pos[1] = fy;
            q->state = PL_IDLE;
            q->timer = 10;
            // ObjMakeoshihiki: landed where it belongs, set its flag and stay.
            if (q->spawner && fabsf(q->pos[0] - spawner_end[0]) < 1.0f && fabsf(q->pos[2] - spawner_end[2]) < 1.0f) {
                flag_set(q->flag);
                q->cant_move = 1;
            }
        } else if (q->pos[1] < q->home[1] - 2000.0f) {
            q->state = PL_GONE;
        }
    }
}

// The ladder's collider (BgYdanMaruta sTrisElementsInit[1]): 32 wide and 135
// high, turned with the actor. Returns 1 if a seed's path crosses it.
static int seed_hits_ladder(Plat *q, const float a[3], const float b[3])
{
    if (q->kind != PLAT_LADDER || q->state != PL_IDLE) return 0;
    const float yaw = to_rad(q->a->rot_y);
    const float nx = sinf(yaw), nz = cosf(yaw), ux = cosf(yaw), uz = -sinf(yaw);
    const float da = (a[0] - q->pos[0]) * nx + (a[2] - q->pos[2]) * nz;
    const float db = (b[0] - q->pos[0]) * nx + (b[2] - q->pos[2]) * nz;
    if ((da > 0.0f) == (db > 0.0f)) return 0;
    const float t = da / (da - db);
    const float hx = a[0] + (b[0] - a[0]) * t - q->pos[0], hy = a[1] + (b[1] - a[1]) * t - q->pos[1];
    const float hz = a[2] + (b[2] - a[2]) * t - q->pos[2];
    const float lx = hx * ux + hz * uz;
    dbg_lx = (int)lx;
    dbg_hy = (int)hy;
    if (fabsf(lx) > 16.0f || hy < 0.0f || hy > 135.0f) return 0;
    // func_808BF078: hit, it shakes, then drops.
    flag_set(q->flag);
    q->state = PL_SHAKE;
    q->timer = 20;
    return 1;
}

static void plats_reset(void) { plat_count = 0; }

static int seed_hits_plats(const float a[3], const float b[3])
{
    for (int k = 0; k < plat_count; k++)
        if (seed_hits_ladder(&plats[k], a, b)) return 1;
    return 0;
}

// Once per game frame.
static void update_plat(Plat *q, Player *p)
{
    switch (q->kind) {
    case PLAT_LIFT:
        if (q->state == PL_IDLE) {
            // ObjLift_Wait (sFallTimerDurations[params >> 8 & 7]), then a shake.
            static const s16 fall_timers[] = { 0, 10, 20, 30, 40, 50, 60, 0 };
            if (on_plat(q, p)) {
                if (q->timer <= 0) {
                    q->state = PL_SHAKE;
                    q->timer = 20;
                }
            } else {
                q->timer = fall_timers[(q->a->params >> 8) & 7];
            }
            if (q->timer > 0) q->timer--;
        } else if (q->state == PL_SHAKE) {
            // ObjLift_Shake: a jitter of 3 across and 1 up.
            q->spin = (s16)(q->spin + 18000);
            q->pos[0] = q->home[0] + sinf(to_rad(q->spin)) * 3.0f;
            q->pos[2] = q->home[2] + cosf(to_rad(q->spin)) * 3.0f;
            q->pos[1] = q->home[1] + sinf(to_rad((s16)(q->spin * 2))) * 1.0f;
            if (--q->timer <= 0) {
                q->state = PL_FALL;
                q->vel = 0.0f;
                for (int i = 0; i < 3; i++) q->pos[i] = q->home[i];
            }
        } else if (q->state == PL_FALL) {
            // ObjLift_Fall: gravity -0.6 down to -15; it breaks within 18 of the floor.
            q->vel -= 0.6f;
            if (q->vel < -15.0f) q->vel = -15.0f;
            q->pos[1] += q->vel;
            float fy;
            if (floor_below(q, q->pos[0], q->pos[2], q->pos[1] + 1.0f, &fy) && q->pos[1] - fy <= 18.0f) {
                flag_set(q->flag);
                q->state = PL_GONE;
                scene_dyna_set_active(q->dyna, 0);
            }
        }
        break;
    case PLAT_SLIDE: {
        // BgYdanHasi_UpdateFloatingBlock: 165 either way along its facing,
        // 20 above the water, bobbing 2.
        const float k = sinf((plat_frames & 0xFF) * (3.14159265f / 128.0f)) * 165.0f;
        const float yaw = to_rad(q->a->rot_y);
        q->pos[0] = q->home[0] + sinf(yaw) * k;
        q->pos[2] = q->home[2] + cosf(yaw) * k;
        float surface = q->home[1];
        scene_water_surface(q->home[0], q->home[2], &surface);
        if (q->timer > 0) q->timer--;
        if (q->timer == 0) q->timer = 50;
        q->pos[1] = surface + 20.0f + 2.0f * sinf(q->timer * (3.14159265f / 25.0f));
        break;
    }
    case PLAT_WATER:
        // BgYdanHasi_InitWater / MoveWater / DecWaterTimer: its switch
        // lowers the water 47 for 600 frames.
        if (q->state == PL_IDLE) {
            if (flag_get(q->flag)) {
                q->state = PL_ACTIVE;
                q->timer = 600;
            }
        } else if (q->state == PL_ACTIVE) {
            q->pos[1] = step_to(q->pos[1], q->home[1] - 47.0f, 0.5f);
            if (q->pos[1] <= q->home[1] - 47.0f && --q->timer <= 0) q->state = PL_BACK;
        } else if (q->state == PL_BACK) {
            q->pos[1] = step_to(q->pos[1], q->home[1], 1.0f);
            if (q->pos[1] >= q->home[1]) {
                flag_clear(q->flag);
                q->state = PL_IDLE;
            }
        }
        scene_set_water_surface(q->water_box, q->pos[1]);
        break;
    case PLAT_RISE:
        // BgYdanHasi_SetupThreeBlocks / UpdateThreeBlocks: shown and rising
        // 120 for 260 frames once their switch is pressed, then back down.
        if (q->state == PL_IDLE) {
            if (flag_get(q->flag)) {
                q->state = PL_ACTIVE;
                q->timer = 260;
            }
        } else {
            if (q->timer > 0) q->timer--;
            if (q->timer == 0) {
                q->pos[1] = step_to(q->pos[1], q->home[1], 3.0f);
                if (q->pos[1] <= q->home[1]) {
                    flag_clear(q->flag);
                    q->state = PL_IDLE;
                }
            } else {
                q->pos[1] = step_to(q->pos[1], q->home[1] + 120.0f, 3.0f);
            }
        }
        break;
    case PLAT_LADDER:
        if (q->state == PL_SHAKE) {
            // func_808BF108: a shake sideways, then func_808BF1EC drops it.
            int d = (q->timer % 4) - 2;
            d = d == -2 ? 0 : d * 2;
            const float yaw = to_rad(q->a->rot_y);
            q->pos[0] = q->a->x + cosf(yaw) * d;
            q->pos[2] = q->a->z + sinf(yaw) * d;
            if (--q->timer <= 0) {
                q->state = PL_FALL;
                q->vel = 0.0f;
                q->pos[0] = q->a->x;
                q->pos[2] = q->a->z;
            }
        } else if (q->state == PL_FALL) {
            q->vel += 1.0f;
            q->pos[1] = step_to(q->pos[1], q->home[1], q->vel);
            if (q->pos[1] <= q->home[1]) q->state = PL_GONE;
        }
        break;
    case PLAT_SPIKES: {
        // func_808BEFF4: it turns 0x360 a frame; touching it knocks Link
        // back along its facing, without damage.
        q->spin = (s16)(q->spin + 0x360);
        const float yaw = to_rad(q->a->rot_y);
        const float ux = cosf(yaw), uz = -sinf(yaw), nx = sinf(yaw), nz = cosf(yaw);
        const float rx = p->x - q->pos[0], rz = p->z - q->pos[2];
        if (fabsf(rx * ux + rz * uz) < 220.0f && fabsf(rx * nx + rz * nz) < WALL_RADIUS_LINK + 10.0f &&
            p->y < q->pos[1] + 10.0f && p->y + 45.0f > q->pos[1] - 10.0f &&
            p->state != PS_KNOCKDOWN && p->state != PS_HIT && p->state != PS_DEAD) {
            const PlayerHit hit = { .damage = 0, .x = p->x - nx * 10.0f, .z = p->z - nz * 10.0f, .knockback = 2,
                                    .knockback_speed = 7.0f, .knockback_vel_y = 6.0f };
            player_hit(p, &hit);
        }
        break;
    }
    case PLAT_BLOCK:
        update_block(q, p);
        break;
    }
}

void dungeon_test_set_flag(int flag) { flag_set(flag); }

void dungeon_debug(char *out, int size)
{
    int n = 0;
    out[0] = 0;
    for (int i = 0; i < plat_count && n < size - 12; i++)
        n += snprintf(out + n, size - n, "%d:%d,%d ", plats[i].kind, plats[i].state, (int)plats[i].pos[1]);
    if (n < size - 8) snprintf(out + n, size - n, "f%d", (int)(switch_flags >> 60));
    if (dbg_lx != 999) {
        for (int i = 0; i < plat_count; i++)
            if (plats[i].kind == PLAT_LADDER)
                snprintf(out, size, "seed x%d y%d ladder %d %d", dbg_lx, dbg_hy, plats[i].state, (int)plats[i].pos[1]);
    }
    else if (dbg_stop[1]) snprintf(out, size, "stop %d %d %d", dbg_stop[0], dbg_stop[1], dbg_stop[2]);
}

// ---- Per frame ----------------------------------------------------------------------

u16 dungeon_input(Player *p, u16 down)
{
    p->against_push = 0;
    for (int i = 0; i < plat_count; i++) {
        int dx, dz;
        if (plats[i].kind == PLAT_BLOCK && plats[i].state != PL_GONE && pushing_face(&plats[i], p, &dx, &dz))
            p->against_push = 1;
    }
    check_web_fall(p);
    if ((down & KEY_A) && prompt_chest >= 0 && p->state == PS_GROUND && active_chest < 0 &&
        chest_reachable(&chests[prompt_chest], p)) {
        // Player_ActionHandler_2: Link lifts the lid and takes what is in it.
        // 29.4 in front of the chest, facing it (Player_ActionHandler_2).
        Chest *c = &chests[prompt_chest];
        const float s = sinf(to_rad(c->a->rot_y)), co = cosf(to_rad(c->a->rot_y));
        player_start_chest(p, c->a->x - s * 29.4343f, c->a->z - co * 29.4343f, c->a->rot_y);
        c->opening = 1;
        c->frame = 0.0f;
        sfx_play(SFX_CHEST_UNLOCK, 127, 64);
        treasure_flags |= 1u << c->flag;
        active_chest = prompt_chest;
        prompt_chest = -1;
        return down & ~KEY_A;
    }
    if ((down & KEY_A) && prompt_door >= 0 && p->state == PS_GROUND && active_door < 0) {
        const int side = door_side(&doors[prompt_door], p);
        if (side != 0) {
            open_door(prompt_door, p, side);
            down &= ~KEY_A;
        }
    }
    return down;
}

void dungeon_update(Player *p)
{
    step_tick++;
    update_doors(p);
    update_chests(p);
    if (p->shoot_request) {
        p->shoot_request = 0;
        shoot_seed(p);
    }
    update_seeds();
    if (game_frame()) {
        plat_frames++;
        for (int i = 0; i < plat_count; i++) update_plat(&plats[i], p);
    }
    for (int i = 0; i < plat_count; i++) plat_sync(&plats[i], p);
    if (!game_frame()) return;
    update_drops(p);
    for (int i = 0; i < switch_count; i++) update_switch(&switches[i], p);
    float tip_pos[3];
    const float *tip = player_stick_tip(p, tip_pos) ? tip_pos : NULL;
    for (int i = 0; i < torch_count; i++)
        if (scene_room_shown(torches[i].a->room)) update_torch(&torches[i], p, tip);
    for (int i = 0; i < web_count; i++)
        update_web(&webs[i], p, tip);
}

// ---- Drawing ------------------------------------------------------------------------

static s16 yaw_to(float fx, float fz, float tx, float tz)
{
    return (s16)(atan2f(tx - fx, tz - fz) * (32768.0f / 3.14159265f));
}

// The model at (x, y, z) rotated as an actor (Y, then X, then Z).
static int draw_at(int model, float x, float y, float z, s16 rx, s16 ry, s16 rz, float sx, float sy, float sz,
                   float world_to_ds)
{
    glPushMatrix();
    glTranslatef(x * world_to_ds, y * world_to_ds, z * world_to_ds);
    if (ry) glRotateYi(ry >> 1);
    if (rx) glRotateXi(rx >> 1);
    if (rz) glRotateZi(rz >> 1);
    if (sx != 1.0f || sy != 1.0f || sz != 1.0f) glScalef(sx, sy, sz);
    const int n = scene_draw_model(model, world_to_ds);
    glPopMatrix(1);
    return n;
}

// The flame billboard (gEffFire1DL) standing at (x, y, z), turned to the camera.
static int draw_flame(float x, float y, float z, float scale, int scroll, const float eye[3], float world_to_ds)
{
    if (scale <= 0.0f) return 0;
    const int frame = (scroll * 5 * DUNGEON_FLAME_FRAMES / 128) % DUNGEON_FLAME_FRAMES;
    const s16 yaw = yaw_to(x, z, eye[0], eye[2]);
    return draw_at(DUNGEON_MODEL_FLAME + frame, x, y, z, 0, yaw, 0, scale, scale, scale, world_to_ds);
}

int dungeon_draw(const Player *p, const float eye[3], float world_to_ds)
{
    if (scene_model_count() == 0) return 0;
    int sent = 0;
    for (int i = 0; i < MAX_DROPS; i++) {
        const Drop *d = &drops[i];
        if (!d->active || (d->timer >= 0 && d->timer < 60 && (d->timer & 2))) continue;
        // EnItem00_DrawCollectible: a picture turned to the camera (hearts spin).
        const s16 yaw = d->kind == DROP_HEART ? d->spin : yaw_to(d->pos[0], d->pos[2], eye[0], eye[2]);
        sent += draw_at(DUNGEON_MODEL_DROP_HEART + d->kind, d->pos[0], d->pos[1] + (d->kind == DROP_HEART ? 8.6f : 9.6f),
                        d->pos[2], 0, yaw, 0, 1.0f, 1.0f, 1.0f, world_to_ds);
    }
    if (has_mouth)
        sent += draw_at(DUNGEON_MODEL_TREEMOUTH, MOUTH_X, MOUTH_Y, MOUTH_Z, 0, 0, 0, 1.0f, 1.0f, 1.0f, world_to_ds);
    for (int i = 0; i < door_count; i++) {
        const Door *d = &doors[i];
        const SceneTransition *t = d->t;
        if (!scene_room_shown(t->side_room[0]) && !scene_room_shown(t->side_room[1])) continue;
        // DoorShutter_Draw: the door's face turned towards the camera.
        s16 yaw = t->yaw;
        const s16 to_door = yaw_to(eye[0], eye[2], t->x, t->z);
        if (abs((s16)(yaw - to_door)) < 0x4000) yaw = (s16)(yaw + 0x8000);
        // DoorShutter_SetupDoor: the plain door unless it can be barred.
        sent += draw_at(door_type(d) == 0 ? DUNGEON_MODEL_DOOR1 : DUNGEON_MODEL_DOOR2, t->x, t->y + d->lift, t->z,
                        0, yaw, 0, 1.0f, 1.0f, 1.0f, world_to_ds);
        if (d->bars > 0.0f) {
            // The bars rise 130 out of the way, 12 in front of the door.
            const float s = sinf(to_rad(yaw)), c = cosf(to_rad(yaw));
            sent += draw_at(DUNGEON_MODEL_DOOR_BARS, t->x + s * 12.0f, t->y + 130.0f * (1.0f - d->bars),
                            t->z + c * 12.0f, 0, yaw, 0, 1.0f, 1.0f, 1.0f, world_to_ds);
        }
    }
    for (int i = 0; i < torch_count; i++) {
        const Torch *t = &torches[i];
        const SceneActor *a = t->a;
        if (!scene_room_shown(a->room)) continue;
        sent += draw_at(DUNGEON_MODEL_TORCH_GOLDEN + t->type, a->x, a->y, a->z, 0, a->rot_y, 0, 1.0f, 1.0f, 1.0f,
                        world_to_ds);
        if (t->lit_timer != 0) {
            // ObjSyokudai_Draw: the flame grows in and dies down.
            const int max = ((a->params >> 6) & 0xF) * 50 + 100;
            float k = 1.0f;
            if (t->lit_timer > max) k = (max - t->lit_timer + 10) / 10.0f;
            else if (t->lit_timer > 0 && t->lit_timer < 20) k = t->lit_timer / 20.0f;
            sent += draw_flame(a->x, a->y + 52.0f, a->z, k, t->scroll, eye, world_to_ds);
        }
    }
    for (int i = 0; i < web_count; i++) {
        const Web *w = &webs[i];
        const SceneActor *a = w->a;
        if (w->state == WEB_GONE || !scene_room_shown(a->room)) continue;
        sent += draw_at(w->wall ? DUNGEON_MODEL_WEB_WALL : DUNGEON_MODEL_WEB_FLOOR, a->x, a->y - w->drop, a->z,
                        a->rot_x, a->rot_y, a->rot_z, 1.0f, 1.0f, 1.0f, world_to_ds);
        if (w->state == WEB_BURNING) {
            // Flames running over the web while it burns.
            for (int k = 0; k < 3; k++) {
                const float o = (k - 1) * 40.0f;
                const float s = sinf(to_rad(a->rot_y)), c = cosf(to_rad(a->rot_y));
                const float fx = w->wall ? a->x + c * o : a->x + o;
                const float fz = w->wall ? a->z - s * o : a->z + ((k & 1) ? 40.0f : -30.0f);
                const float fy = w->wall ? a->y + 20.0f + 30.0f * (k & 1) : a->y;
                sent += draw_flame(fx, fy, fz, w->timer / 30.0f + 0.3f, step_tick / 3 + k * 5, eye, world_to_ds);
            }
        }
    }
    // Chests: the front, and the lid on its hinge (EnBox_PostLimbDraw).
    if (chest_count > 0) {
        s16 hinge[3], hinge_yaw;
        scene_chest_hinge(hinge, &hinge_yaw);
        for (int i = 0; i < chest_count; i++) {
            const Chest *c = &chests[i];
            const SceneActor *a = c->a;
            if (!scene_room_shown(a->room)) continue;
            const float k = c->big ? 0.01f : 0.005f;
            glPushMatrix();
            glTranslatef(a->x * world_to_ds, a->y * world_to_ds, a->z * world_to_ds);
            glRotateYi(a->rot_y >> 1);
            sent += scene_draw_model(c->big ? DUNGEON_MODEL_CHEST_BIG_FRONT : DUNGEON_MODEL_CHEST_SMALL_FRONT,
                                     world_to_ds);
            glTranslatef(hinge[0] * k * world_to_ds, hinge[1] * k * world_to_ds, hinge[2] * k * world_to_ds);
            glRotateYi(hinge_yaw >> 1);
            glRotateZi(scene_chest_lid_roll((int)c->frame) >> 1);
            sent += scene_draw_model(c->big ? DUNGEON_MODEL_CHEST_BIG_LID : DUNGEON_MODEL_CHEST_SMALL_LID,
                                     world_to_ds);
            glPopMatrix(1);
        }
    }
    // Switches: a floor switch squashed as it is pressed; an eye switch's eye.
    for (int i = 0; i < switch_count; i++) {
        const Switch *w = &switches[i];
        const SceneActor *a = w->a;
        if (!scene_room_shown(a->room)) continue;
        if (w->type == SWITCH_FLOOR)
            sent += draw_at(w->sub == SUB_TOGGLE ? DUNGEON_MODEL_FLOOR_SWITCH_TOGGLE : DUNGEON_MODEL_FLOOR_SWITCH_ONCE,
                            a->x, a->y, a->z, 0, a->rot_y, 0, 1.0f, w->scale_y / 0.1f, 1.0f, world_to_ds);
        else
            sent += draw_at(DUNGEON_MODEL_EYE_OPEN + w->eye, a->x, a->y, a->z, a->rot_x, a->rot_y, a->rot_z,
                            1.0f, 1.0f, 1.0f, world_to_ds);
    }
    // Platforms and push blocks.
    for (int i = 0; i < plat_count; i++) {
        const Plat *q = &plats[i];
        const SceneActor *a = q->a;
        if (!scene_room_shown(a->room)) continue;
        switch (q->kind) {
        case PLAT_LIFT:
            if (q->state != PL_GONE)
                sent += draw_at(DUNGEON_MODEL_LIFT, q->pos[0], q->pos[1], q->pos[2], 0, a->rot_y, 0, 1, 1, 1, world_to_ds);
            break;
        case PLAT_SLIDE:
            sent += draw_at(DUNGEON_MODEL_SLIDING_PLATFORM, q->pos[0], q->pos[1], q->pos[2], 0, a->rot_y, 0, 1, 1, 1,
                            world_to_ds);
            break;
        case PLAT_WATER:
            sent += draw_at(DUNGEON_MODEL_WATER_PLANE, a->x, q->pos[1], a->z, 0, 0, 0, 1, 1, 1, world_to_ds);
            break;
        case PLAT_RISE:
            if (q->state != PL_IDLE)
                sent += draw_at(DUNGEON_MODEL_RISING_PLATFORMS, q->pos[0], q->pos[1], q->pos[2], 0, a->rot_y, 0,
                                1, 1, 1, world_to_ds);
            break;
        case PLAT_LADDER:
            sent += draw_at(DUNGEON_MODEL_FALLING_LADDER, q->pos[0], q->pos[1], q->pos[2], 0, a->rot_y, 0, 1, 1, 1,
                            world_to_ds);
            break;
        case PLAT_SPIKES:
            sent += draw_at(DUNGEON_MODEL_SPIKE_LOG, q->pos[0], q->pos[1], q->pos[2], q->spin, a->rot_y, 0, 1, 1, 1,
                            world_to_ds);
            break;
        case PLAT_BLOCK:
            if (q->state != PL_GONE)
                sent += draw_at(DUNGEON_MODEL_PUSH_BLOCK, q->pos[0], q->pos[1], q->pos[2], 0, 0, 0, 1, 1, 1,
                                world_to_ds);
            break;
        }
    }
    // Seeds in flight, spinning sparkles turned to the camera.
    for (int i = 0; i < MAX_SEEDS; i++) {
        const Seed *q = &seeds[i];
        if (!q->active) continue;
        const s16 yaw = yaw_to(q->pos[0], q->pos[2], eye[0], eye[2]);
        sent += draw_at(DUNGEON_MODEL_SEED, q->pos[0], q->pos[1], q->pos[2], 0, yaw, (s16)(step_tick * 1333),
                        1.0f, 1.0f, 1.0f, world_to_ds);
    }
    // Player_DrawGetItemImpl: the item turning slowly, 14 above his hands.
    if (item_shown) {
        static const struct { int gi, model; } items[] = {
            { GI_SLINGSHOT, DUNGEON_MODEL_GI_SLINGSHOT }, { GI_DUNGEON_MAP, DUNGEON_MODEL_GI_MAP },
            { GI_COMPASS, DUNGEON_MODEL_GI_COMPASS }, { GI_RECOVERY_HEART, DUNGEON_MODEL_GI_HEART },
        };
        float h[3];
        player_hands_point(p, h);
        const float s = sinf(to_rad(p->shape_yaw)), c = cosf(to_rad(p->shape_yaw));
        for (unsigned k = 0; k < sizeof(items) / sizeof(items[0]); k++)
            if (items[k].gi == item_shown)
                sent += draw_at(items[k].model, h[0] + 3.3f * s, h[1] + 14.0f, h[2] + 3.3f * c, 0,
                                (s16)(step_tick / 3 * 1000), 0, 1.0f, 1.0f, 1.0f, world_to_ds);
    }
    // The Slingshot's sight: a small red cross in the middle of the screen,
    // on a plane just beyond the near plane (as the ocarina's staff).
    if (p->state == PS_AIM) {
        float fovy, near, far;
        scene_projection(&fovy, &near, &far);
        const float d = near * 1.05f;
        const float px = d * tanf(fovy * (3.14159265f / 360.0f)) / 96.0f;     // one screen pixel
        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();
        glLoadIdentity();
        glBindTexture(0, 0);
        glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_ID(62));
        glColor3b(255, 40, 40);
        static const float bars[2][4] = { { -6.0f, -1.0f, 6.0f, 1.0f }, { -1.0f, -6.0f, 1.0f, 6.0f } };
        for (int k = 0; k < 2; k++) {
            glBegin(GL_QUADS);
            glVertex3f(bars[k][0] * px, bars[k][1] * px, -d);
            glVertex3f(bars[k][2] * px, bars[k][1] * px, -d);
            glVertex3f(bars[k][2] * px, bars[k][3] * px, -d);
            glVertex3f(bars[k][0] * px, bars[k][3] * px, -d);
            glEnd();
        }
        glPopMatrix(1);
        sent += 4;
    }
    // Player_UpdateBurningDekuStick: the flame on the stick's tip, growing in
    // over 10 frames and burning down over the last 20.
    float tip[3];
    if (p->stick_fire > 0 && player_stick_tip(p, tip)) {
        float k = 1.0f;
        if (p->stick_fire > 200) k = (210 - p->stick_fire) / 10.0f;
        else if (p->stick_fire < 20) k = p->stick_fire / 20.0f;
        sent += draw_flame(tip[0], tip[1] - 6.0f, tip[2], k * 0.45f, step_tick / 3, eye, world_to_ds);
    }
    return sent;
}
