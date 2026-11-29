// SPDX-License-Identifier: CC0-1.0
// Townspeople (non-player characters) for the DSi prototype.
//
// The models, animations and placements are NOT part of this repository.
// They are generated locally from the user's own ROM extraction by
// scripts/convert_npcs.py into source/npc_model.h (gitignored). Without that
// file the functions do nothing.
//
// Each character is a skinned skeleton drawn like Link (one hardware matrix
// per limb, restored per vertex), playing an idle animation and blinking.
// Characters are drawn nearest first while the frame's polygon RAM has room.
#ifndef OOT_DSI_NPC_H
#define OOT_DSI_NPC_H

#include <nds.h>
#include "link_model.h"

typedef struct {
    const s16 *data;    // per frame: root translation + one rotation per limb
    u16 frames;
    u8 hold;            // 1: a single still pose
} NpcAnim;

typedef struct {
    const char *name;
    const LinkLimb *limbs;
    u8 limb_count, mtx_count;
    const LinkVertex *vertices;
    const LinkBatch *batches;
    u16 batch_count, tri_count;
    const NpcAnim *anims;
    u8 anim_count;
    s16 eyes[3];        // textures for open, half-closed, closed eyes (face slot 1)
    s16 mouth;          // texture for the mouth (face slot 2)
    u8 radius, height;  // collision cylinder
} NpcModel;

typedef struct {
    u8 scene, model, anim;
    s16 x, y, z, yaw;
    u16 talk_first, talk_repeat;    // messages: the first time, and afterwards
    u8 attention_range;             // ATTENTION_RANGE_* type (Z-targeting distance)
} NpcPlacement;

int npc_available(void);
// Upload the characters' textures and build their display lists. Call after
// link_model_init(), with texture VRAM mapped. Returns 0 if memory ran out.
int npc_init(void);
// Free and re-upload the textures (while the pause menu is open).
void npc_textures_unload(void);
int npc_textures_load(void);
// Activate the characters placed in scene `scene` (stand them on the floor and
// give them collision cylinders).
void npc_set_scene(int scene);
void npc_set_ambient(u8 r, u8 g, u8 b);
// Advance animations and blinking by `steps` 60 Hz steps.
void npc_update(int steps);
// Draw the visible characters nearest first while polygon RAM has room.
// eye and fwd (normalised) are in world units. Returns triangles sent.
int npc_draw(float ex, float ey, float ez, float fx, float fy, float fz);
int npc_active_count(void);
int npc_drawn_count(void);

// The character Link can talk to: close, in front of him and facing range.
// Returns its message (and marks it as spoken to) or 0 if none; peek only
// looks without marking.
int npc_talk_peek(float x, float z, s16 facing);
int npc_talk(float x, float z, s16 facing);

// Z-targeting: the active characters' positions (feet), focus points (head
// height) and attention range types. Returns 0 if `i` is out of range.
int npc_attention_get(int i, float *x, float *y, float *z, float *focus_y, int *range);

#endif
