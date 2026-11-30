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

// A standard skeleton with its animations and the parts drawn with one matrix.
typedef struct {
    const LinkLimb *limbs;
    u8 limb_count, mtx_count;
    const LinkVertex *vertices;
    const LinkBatch *batches;
    u16 batch_count, tri_count;
    const NpcAnim *anims;
    u8 anim_count;
    const EnemyMesh *parts;
    u8 part_count;
} EnemyModel;

// Kinds of placed enemies (EnemyPlacement.kind).
enum {
    ENEMY_KIND_KAREBABA, ENEMY_KIND_DEKUBABA, ENEMY_KIND_SKULLTULA, ENEMY_KIND_SKULLWALLTULA,
    ENEMY_KIND_SCRUB, ENEMY_KIND_LARVA,
};
// Models (ENEMY_MODEL_DEKUBABA is the Deku Baba head of the Withered Deku Baba).
enum { ENEMY_MODEL_DEKUBABA, ENEMY_MODEL_SKULLTULA, ENEMY_MODEL_SCRUB, ENEMY_MODEL_LARVA, ENEMY_MODEL_COUNT };

typedef struct {
    u8 scene, kind, room;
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

// ---- The shared models, for foe.c ----
enum { ENEMY_TINT_NONE, ENEMY_TINT_RED, ENEMY_TINT_BLUE, ENEMY_TINT_GOLD };
// Link's weapon reaching a cylinder (bottom centre c, radius r, height h).
int enemy_weapon_hits(const PlayerWeapon *w, const float c[3], float r, float h);
#define ENEMY_MAX_LIMBS 30
// Frames of a model's animation; a pose ((limbs + 1) * 3 s16) on `frame`
// (wrapping round), interpolated between whole frames.
int enemy_model_frames(int model, int anim);
void enemy_model_sample(int model, int anim, float frame, s16 *pose);
// Draw the skeleton in `pose`, or a part, at the current modelview matrix
// (model units at actor scale 0.01: the caller scales by scale / 0.01).
// Returns triangles.
int enemy_model_draw(int model, const s16 *pose, int tint);
// How strongly the next draws are tinted (0-256).
void enemy_set_tint_strength(int k);
int enemy_model_draw_part(int model, int part, int tint);
// Polygon and vertex RAM have room for this many more polygons.
int enemy_room_budget_ok(int polys_needed);
// Polygons that still fit this frame.
int enemy_poly_room(void);
// The polygons drawn last frame (main.c).
void enemy_note_polygons(int polygons);
int enemy_karebaba_alive_in_room(int scene, int room);

#endif
