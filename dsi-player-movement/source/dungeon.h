// SPDX-License-Identifier: CC0-1.0
// Dungeon actors for the DSi player prototype: the Deku Tree's sliding doors
// (DoorShutter) and their bars, torches (ObjSyokudai), spider webs
// (BgYdanSp), treasure chests (EnBox), floor and eye switches (ObjSwitch),
// the Slingshot's seeds (EnArrow), the platforms (ObjLift, BgYdanHasi,
// BgYdanMaruta), push blocks (ObjOshihiki, ObjMakeoshihiki), and the Deku
// Tree's open mouth in Kokiri Forest (BgTreemouth), the way in.
//
// Their models, the torch flame and the collision meshes are converted into
// the 3D scenes' files by scripts/convert_scene.py (in this order), and their
// placements into scene_model.h. Without them nothing is placed.
#ifndef OOT_DSI_DUNGEON_H
#define OOT_DSI_DUNGEON_H

#include <nds.h>
#include "player.h"

// The scene file's actor models (convert_scene.py DUNGEON_MODELS), then
// DUNGEON_FLAME_FRAMES frames of the torch flame.
enum {
    DUNGEON_MODEL_DOOR1, DUNGEON_MODEL_DOOR2,
    DUNGEON_MODEL_TORCH_GOLDEN, DUNGEON_MODEL_TORCH_TIMED, DUNGEON_MODEL_TORCH_WOODEN,
    DUNGEON_MODEL_WEB_FLOOR, DUNGEON_MODEL_WEB_WALL,
    DUNGEON_MODEL_TREEMOUTH,
    DUNGEON_MODEL_CHEST_BIG_FRONT, DUNGEON_MODEL_CHEST_BIG_LID,
    DUNGEON_MODEL_CHEST_SMALL_FRONT, DUNGEON_MODEL_CHEST_SMALL_LID,
    DUNGEON_MODEL_FLOOR_SWITCH_ONCE, DUNGEON_MODEL_FLOOR_SWITCH_TOGGLE,
    DUNGEON_MODEL_EYE_OPEN, DUNGEON_MODEL_EYE_HALF, DUNGEON_MODEL_EYE_CLOSED,
    DUNGEON_MODEL_DOOR_BARS,
    DUNGEON_MODEL_GI_SLINGSHOT, DUNGEON_MODEL_GI_MAP, DUNGEON_MODEL_GI_COMPASS, DUNGEON_MODEL_GI_HEART,
    DUNGEON_MODEL_SEED,
    DUNGEON_MODEL_LIFT, DUNGEON_MODEL_SLIDING_PLATFORM, DUNGEON_MODEL_RISING_PLATFORMS, DUNGEON_MODEL_WATER_PLANE,
    DUNGEON_MODEL_FALLING_LADDER, DUNGEON_MODEL_SPIKE_LOG, DUNGEON_MODEL_PUSH_BLOCK,
    DUNGEON_MODEL_DROP_HEART, DUNGEON_MODEL_DROP_NUTS, DUNGEON_MODEL_DROP_SEEDS, DUNGEON_MODEL_DROP_STICK,
    DUNGEON_MODEL_HEART_CONTAINER_BORDER, DUNGEON_MODEL_HEART_CONTAINER,
    DUNGEON_MODEL_FLAME,
};
#define DUNGEON_FLAME_FRAMES 8

// Collision meshes (convert_scene.py DUNGEON_COLLISION).
enum {
    DUNGEON_COL_WEB_FLOOR, DUNGEON_COL_WEB_WALL, DUNGEON_COL_TREEMOUTH,
    DUNGEON_COL_CHEST_BIG, DUNGEON_COL_CHEST_SMALL, DUNGEON_COL_FLOOR_SWITCH,
    DUNGEON_COL_LIFT, DUNGEON_COL_SLIDING_PLATFORM, DUNGEON_COL_RISING_PLATFORMS, DUNGEON_COL_FALLING_LADDER,
    DUNGEON_COL_PUSH_BLOCK,
};

// Place the current scene's actors (after scene_load). Switch and treasure
// flags are kept while Link stays in the same dungeon, as the game keeps them.
void dungeon_set_scene(int scene);

// Before player_update: A next to a sliding door or in front of a chest
// opens it (and is taken from `down`); a long fall onto a floor web breaks
// it. Returns the new `down`.
u16 dungeon_input(Player *p, u16 down);

// After player_update, once per 60 Hz step.
void dungeon_update(Player *p);

// What A would do (for the bottom screen): 0 nothing, 1 open a door, 2 open
// a chest.
int dungeon_prompt(void);

// The dungeon map and compass found in this dungeon.
int dungeon_has_map(void);
int dungeon_has_compass(void);

// A line about the platforms for the bottom screen (tests).
void dungeon_debug(char *out, int size);

// Collectibles (EnItem00): a recovery heart, 5 Deku Nuts, 5 Deku Seeds, a Deku Stick.
enum { DROP_HEART, DROP_NUTS, DROP_SEEDS, DROP_STICK };
void dungeon_spawn_drop(int kind, float x, float y, float z);
// Room clear flags (Flags_GetClear / Flags_SetClear), kept for the visit.
int dungeon_room_cleared(int room);
void dungeon_set_room_cleared(int room);
void dungeon_test_set_flag(int flag);   // tests: set a switch flag (before placing the actors again)

// Draw the shown rooms' actors, the flying seeds, the item Link holds up and
// the Slingshot's sight, and the flame on a burning Deku Stick. The
// modelview matrix holds the camera (DS units). Returns the triangles sent.
int dungeon_draw(const Player *p, const float eye[3], float world_to_ds);

#endif
