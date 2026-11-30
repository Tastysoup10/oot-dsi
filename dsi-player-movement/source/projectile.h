// SPDX-License-Identifier: CC0-1.0
// Things that fly: Link's Deku Nuts, and test rocks for trying out the shield
// and taking damage before there are enemies (a stand-in for an Octorok's
// rock: it flies straight at Link, bounces off the shield, and hurts him by
// half a heart).
#ifndef OOT_DSI_PROJECTILE_H
#define OOT_DSI_PROJECTILE_H

#include <nds.h>
#include "player.h"

void projectiles_init(void);       // upload the Deku Nut texture
void projectiles_textures_unload(void);   // free it (projectiles_init uploads it again)
void projectiles_reset(void);      // remove everything (changing scenes)

// A test rock aimed at Link from `dir` relative to the camera's view
// (binary angle; 0 = from the far side of Link, as seen by the camera).
void projectile_test_rock(const Player *p, s16 cam_yaw, s16 dir);

// A Deku Nut leaving Link's hand at pos, thrown towards yaw.
void projectile_throw_nut(const float pos[3], s16 yaw);

// One 60 Hz step: movement, collision, and rocks hitting Link.
void projectiles_update(Player *p, int has_scene);

// Screen flash from a Deku Nut bursting: 0 (none) to 16 (white).
int projectiles_flash(void);
// A Deku Nut burst this step: everything near enough is stunned (actorCtx.unk_02).
int projectiles_nut_burst(void);

// Draw at world scale `world_to_ds`; eye is the camera position (billboards).
void projectiles_draw(const float eye[3], float world_to_ds);

#endif
