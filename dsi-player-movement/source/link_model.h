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
    s16 u, v;           // texture coordinates, t16 (texels * 16)
    s16 mtx;            // matrix slot this vertex is transformed by
} LinkVertex;

typedef struct {
    u8 r, g, b, lit;    // colour multiplied with the texture (or used alone)
    s16 texture;        // index into the texture table, -1 = untextured
    s16 face_slot;      // 0 = fixed texture, 1 = eyes, 2 = mouth (swapped per frame)
    u32 tex_flags;      // GL_TEXTURE_WRAP_S/T and GL_TEXTURE_FLIP_S/T bits
    u16 first, count;   // range in the vertex array
} LinkBatch;

typedef struct {
    const u16 *pixels;  // direct colour, bit 15 = opaque, BGR555
    u16 width, height;
} LinkTexture;

typedef struct {
    const s16 *data;
    u16 frames;
} LinkAnim;

// Returns 1 when the generated model header was present at build time.
int link_model_available(void);

// Ambient light level (0-255 per channel) applied to Link's materials; the
// DS lights 0 and 1 provide the directional light. Default 128.
void link_model_set_ambient(u8 r, u8 g, u8 b);

// Upload Link's textures. Call once after glInit(), with a VRAM bank mapped
// for textures (e.g. vramSetBankA(VRAM_A_TEXTURE)) and GL_TEXTURE_2D enabled.
// Returns 0 if texture memory ran out.
int link_model_init(void);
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
// eyes: PLAYER_EYES_* (0 open .. 7 wincing); mouth: PLAYER_MOUTH_* (0 closed .. 3 smile).
void link_model_draw(const s16 pose[LINK_ANIM_STRIDE], int eyes, int mouth);

// Face blinking as in Player_UpdateCommon / FaceChange_UpdateBlinking(20, 80, 6).
typedef struct {
    s16 timer;
} LinkBlink;
// Advance one 20 Hz game frame; returns the blink face (0 open, 1 half, 2 closed).
int link_blink_update(LinkBlink *blink);
// Eye and mouth indices for a pose: the animation's face byte wins; where it
// gives none, the blink face is used (sPlayerFaces neutral faces).
void link_model_face(const s16 pose[LINK_ANIM_STRIDE], int blink_face, int *eyes, int *mouth);

#endif
