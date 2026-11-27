// SPDX-License-Identifier: CC0-1.0
// Skinned, animated child Link renderer for the DSi player prototype.
//
// The model data itself is NOT part of this repository. It is generated
// locally from the user's own ROM extraction by scripts/convert_link_child.py
// into source/link_child_model.h (gitignored). Without that file the
// prototype builds and falls back to its placeholder rig.
#ifndef OOT_DSI_LINK_MODEL_H
#define OOT_DSI_LINK_MODEL_H

#include <nds.h>

// One animation frame: root translation, 21 limb rotations (x, y, z as N64
// binary angles, 0x10000 = 360 degrees) and one face/eye index.
#define LINK_ANIM_STRIDE (22 * 3 + 1)

// Order must match DEFAULT_ANIMS in scripts/convert_link_child.py.
enum { LINK_ANIM_WAIT, LINK_ANIM_WALK, LINK_ANIM_RUN, LINK_ANIM_ROLL, LINK_ANIM_COUNT };

typedef struct {
    s16 x, y, z;        // joint position, model units (raw N64 values)
    u8 child, sibling;  // limb indices, 255 = none
    s8 mtx;             // matrix slot, -1 = limb has no geometry
} LinkLimb;

typedef struct {
    s16 x, y, z;        // position in the limb's space
    s16 a, b, c;        // normal (lit batches) or RGB colour (unlit)
    s16 mtx;            // matrix slot this vertex is transformed by
} LinkVertex;

typedef struct {
    u8 r, g, b, lit;
    u16 first, count;   // range in the vertex array
} LinkBatch;

typedef struct {
    const s16 *data;
    u16 frames;
} LinkAnim;

// Returns 1 when the generated model header was present at build time.
int link_model_available(void);
int link_model_triangle_count(void);
int link_model_anim_frames(int anim);

// Sample an animation at a fractional frame (frame_fx is 24.8 fixed point),
// interpolating between frames and wrapping around the loop.
void link_model_sample(int anim, int frame_fx, s16 pose[LINK_ANIM_STRIDE]);

// out = a + (b - a) * weight / 256, rotations taking the shortest way round.
// out may alias a or b.
void link_model_blend(const s16 *a, const s16 *b, int weight, s16 out[LINK_ANIM_STRIDE]);

// Draw Link in the given pose at the current modelview matrix. Model units
// are raw N64 units with 4096 = 1.0, so child Link is about 1.2 units tall.
// Uses hardware matrix stack slots LINK_MTX_SLOT_BASE..+17; callers must not
// push the matrix stack deeper than LINK_MTX_SLOT_BASE - 8 levels.
#define LINK_MTX_SLOT_BASE 12
void link_model_draw(const s16 pose[LINK_ANIM_STRIDE]);

#endif
