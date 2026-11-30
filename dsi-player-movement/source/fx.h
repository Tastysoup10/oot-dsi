// SPDX-License-Identifier: CC0-1.0
// Hit effects for the DSi player prototype: the game's soft-sprite effects
// EffectSsHitMark (the burst where a blow lands), EffectSsDeadDb (the blue
// flame an enemy dies in) and EffectSsDust (the dust of a roll or a landing).
// Textures from fx_model.h (scripts/convert_fx.py).
#ifndef OOT_DSI_FX_H
#define OOT_DSI_FX_H

#include <nds.h>
#include "player.h"

enum { FX_HIT_WHITE, FX_HIT_METAL };

int fx_init(void);
void fx_textures_unload(void);
int fx_textures_load(void);
void fx_clear(void);

// EffectSsHitMark_SpawnFixedScale at (x, y, z).
void fx_hit(int kind, float x, float y, float z);
// Where Link's weapon meets a cylinder (bottom centre c, height h): halfway
// between the blade and the cylinder's middle, as the collision system does.
void fx_hit_weapon(int kind, const PlayerWeapon *w, const float c[3], float h);
// An enemy dies: its sound and the blue flame (EffectSsDeadDb as EnSt).
void fx_enemy_death(float x, float y, float z);
// Dust puffs at Link's feet (func_800286CC): a landing or a roll.
void fx_dust(float x, float y, float z, int count);

// Once per 60 Hz step; the effects change once per 20 Hz game frame.
void fx_step(void);
int fx_draw(const float eye[3]);
// Tests: effects spawned so far, live now, textures loaded.
void fx_stats(int *spawned, int *live, int *loaded);

#endif
