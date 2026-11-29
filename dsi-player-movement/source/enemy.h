// SPDX-License-Identifier: CC0-1.0
// Enemies for the DSi prototype. So far the Withered Deku Baba (EnKarebaba),
// an independent reimplementation of its behaviour as documented by the
// ZeldaRET decompilation (z_en_karebaba.c). No game code is included.
//
// The models, animations and placements are NOT part of this repository.
// They are generated locally from the user's own ROM extraction by
// scripts/convert_enemies.py into source/enemy_model.h (gitignored). Without
// that file there are no enemies.
#ifndef OOT_DSI_ENEMY_H
#define OOT_DSI_ENEMY_H

#include <nds.h>
#include "npc.h"
#include "player.h"

// A mesh drawn with one matrix (its vertices use matrix slot 0).
typedef struct {
    const LinkVertex *vertices;
    const LinkBatch *batches;
    u16 batch_count, tri_count;
} EnemyMesh;

typedef struct {
    u8 scene, kind;
    s16 x, y, z, yaw;
    u16 params;
} EnemyPlacement;

int enemy_available(void);
// Upload textures and build display lists (after npc_init). 0 if out of memory.
int enemy_init(void);
// Free and re-upload the textures (while the pause menu is open).
void enemy_textures_unload(void);
int enemy_textures_load(void);
// Place the enemies of scene `scene`.
void enemy_set_scene(int scene);
void enemy_set_ambient(u8 r, u8 g, u8 b);
// One 60 Hz step, after player_update: the enemies act once per 20 Hz game
// frame, take hits from Link's weapon, hurt him, and hand him what they drop.
void enemy_step(Player *p, int has_scene);
// Draw the visible enemies, nearest first, while polygon RAM has room.
// Returns triangles sent.
int enemy_draw(float ex, float ey, float ez, float fx, float fy, float fz);
int enemy_active_count(void);

// Z-targeting: returns 0 past the last enemy. *range is -1 when enemy i can
// not be targeted right now (dying, dead, regrowing).
int enemy_attention_get(int i, float *x, float *y, float *z, float *focus_y, int *range);

#endif
