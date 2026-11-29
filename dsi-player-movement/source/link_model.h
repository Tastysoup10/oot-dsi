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
enum {
    LINK_ANIM_WAIT, LINK_ANIM_WALK, LINK_ANIM_RUN, LINK_ANIM_ROLL,
    LINK_ANIM_RUN_JUMP, LINK_ANIM_JUMP, LINK_ANIM_FALL, LINK_ANIM_LANDING, LINK_ANIM_SHORT_LANDING,
    LINK_ANIM_STEP_UP_100, LINK_ANIM_STEP_UP_150, LINK_ANIM_JUMP_250_START,
    LINK_ANIM_JUMP_CLIMB_HOLD, LINK_ANIM_JUMP_CLIMB_UP,
    LINK_ANIM_LADDER_START, LINK_ANIM_LADDER_UP_L, LINK_ANIM_LADDER_UP_R,
    LINK_ANIM_LADDER_END_BOTTOM, LINK_ANIM_LADDER_END_TOP,
    LINK_ANIM_VINE_START, LINK_ANIM_VINE_UP_L, LINK_ANIM_VINE_UP_R,
    LINK_ANIM_VINE_SIDE_L, LINK_ANIM_VINE_SIDE_R,
    LINK_ANIM_SIDE_WALK, LINK_ANIM_BACK_WALK,
    LINK_ANIM_SLASH, LINK_ANIM_SLASH_END, LINK_ANIM_COMBO, LINK_ANIM_COMBO_END,
    LINK_ANIM_HOP_LEFT, LINK_ANIM_HOP_LEFT_END, LINK_ANIM_BACKFLIP, LINK_ANIM_BACKFLIP_END,
    LINK_ANIM_HOP_RIGHT, LINK_ANIM_HOP_RIGHT_END,
    LINK_ANIM_SIDE_WALK_FREE, LINK_ANIM_SIDE_RUN_L, LINK_ANIM_SIDE_RUN_R,
    LINK_ANIM_BACK_RUN, LINK_ANIM_BACK_BRAKE, LINK_ANIM_BACK_BRAKE_END,
    LINK_ANIM_DEFENSE, LINK_ANIM_DEFENSE_WAIT, LINK_ANIM_DEFENSE_END, LINK_ANIM_DEFENSE_STAB,
    LINK_ANIM_Z_DEFENSE_R, LINK_ANIM_Z_DEFENSE_L,
    LINK_ANIM_RUN_JUMP_END,
    LINK_ANIM_LANDING_WAIT, LINK_ANIM_JUMP_CLIMB_WAIT,
    LINK_ANIM_SIDE_RUN_L_SWORD, LINK_ANIM_SIDE_RUN_R_SWORD,
    // Taking damage: small hits (front, front locked on, back, back locked
    // on), then the large ones in the same order (D_808544B0).
    LINK_ANIM_HIT_SMALL_FRONT, LINK_ANIM_HIT_SMALL_FRONT_R, LINK_ANIM_HIT_SMALL_BACK, LINK_ANIM_HIT_SMALL_BACK_R,
    LINK_ANIM_HIT_FRONT, LINK_ANIM_HIT_FRONT_R, LINK_ANIM_HIT_BACK, LINK_ANIM_HIT_BACK_R,
    LINK_ANIM_FRONT_DOWN_A, LINK_ANIM_BACK_DOWN_A, LINK_ANIM_FRONT_DOWN_B, LINK_ANIM_BACK_DOWN_B,
    LINK_ANIM_FRONT_DOWN_WAKE, LINK_ANIM_BACK_DOWN_WAKE, LINK_ANIM_DEATH,
    LINK_ANIM_DEFENSE_HIT, LINK_ANIM_Z_DEFENSE_HIT,
    LINK_ANIM_JUMP_SLASH, LINK_ANIM_JUMP_SLASH_HIT, LINK_ANIM_JUMP_SLASH_END,
    LINK_ANIM_SWIM_WAIT, LINK_ANIM_SWIM, LINK_ANIM_WAIT_TO_SWIM, LINK_ANIM_LAND_TO_SWIM,
    LINK_ANIM_DIVE_START, LINK_ANIM_DIVE_END, LINK_ANIM_SWIM_CLIMB_OUT,
    LINK_ANIM_SWIM_HIT, LINK_ANIM_SWIM_DEATH,
    // Holding a Deku Stick (PLAYER_ANIMTYPE_3).
    LINK_ANIM_WAIT_LONG, LINK_ANIM_WALK_LONG, LINK_ANIM_RUN_LONG,
    LINK_ANIM_SIDE_WALK_LONG, LINK_ANIM_SIDE_RUN_L_LONG, LINK_ANIM_SIDE_RUN_R_LONG,
    LINK_ANIM_THROW_NUT, LINK_ANIM_THROW_NUT_END,
    LINK_ANIM_OCARINA_START, LINK_ANIM_OCARINA_PLAY, LINK_ANIM_OCARINA_END,
    LINK_ANIM_CHEST_OPEN, LINK_ANIM_GET_ITEM,
    LINK_ANIM_COUNT
};

// Display groups (LinkBatch.group). Group 0 is always drawn; the others are
// alternative limb display lists, as Player swaps them for the sword and
// shield. Draw one left hand, one right hand and one back group.
enum {
    LINK_GROUP_ALWAYS, LINK_GROUP_LEFT_HAND, LINK_GROUP_LEFT_FIST_SWORD,
    LINK_GROUP_BACK_SWORD,          // Kokiri Sword in its sheath
    LINK_GROUP_BACK_EMPTY,          // empty sheath (sword drawn)
    LINK_GROUP_RIGHT_HAND,          // open right hand
    LINK_GROUP_RIGHT_FIST_SHIELD,   // Deku Shield held in the right fist
    LINK_GROUP_BACK_SHIELD_SWORD,   // Deku Shield on the back over the sheathed sword
    LINK_GROUP_LEFT_FIST_STICK,     // left fist holding a Deku Stick
    LINK_GROUP_RIGHT_FIST,          // closed right hand
    LINK_GROUP_RIGHT_HAND_OCARINA,  // right hand holding the Fairy Ocarina
};
#define LINK_GROUP_BIT(g) (1u << LINK_GROUP_##g)

// Limb indices (PLAYER_LIMB_* - 1).
#define LINK_LIMB_UPPER 9           // first of the upper-body limbs (sUpperBodyLimbCopyMap)
#define LINK_LIMB_HEAD 10
#define LINK_LIMB_L_HAND 15
#define LINK_LIMB_R_HAND 18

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
    u8 group;           // LINK_GROUP_*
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

// Red glow while Link is hurt (the damage flicker's fog colour), 0-31.
void link_model_set_damage_tint(int red);

// Pitch of the whole body about the root for the next draw (swimming down
// or up, Player::unk_6C2), N64 binary angle.
void link_model_set_root_pitch(s16 pitch);

// Upload Link's textures. Call once after glInit(), with a VRAM bank mapped
// for textures (e.g. vramSetBankA(VRAM_A_TEXTURE)) and GL_TEXTURE_2D enabled.
// Returns 0 if texture memory ran out.
int link_model_init(void);
int link_model_triangle_count(void);
int link_model_anim_frames(int anim);

// Sample an animation at a fractional frame (frame_fx is 24.8 fixed point),
// interpolating between frames and wrapping around the loop.
void link_model_sample(int anim, int frame_fx, s16 pose[LINK_ANIM_STRIDE]);

// Root translation (model units) of an animation frame, for root motion.
void link_model_anim_root(int anim, int frame, s16 root[3]);

// out = a + (b - a) * weight / 256, rotations taking the shortest way round.
// out may alias a or b.
void link_model_blend(const s16 *a, const s16 *b, int weight, s16 out[LINK_ANIM_STRIDE]);

// Draw Link in the given pose at the current modelview matrix. Model units
// are raw N64 units with 4096 = 1.0, so child Link is about 1.2 units tall.
// Uses hardware matrix stack slots LINK_MTX_SLOT_BASE..+17; callers must not
// push the matrix stack deeper than LINK_MTX_SLOT_BASE - 8 levels.
#define LINK_MTX_SLOT_BASE 12
// eyes: PLAYER_EYES_* (0 open .. 7 wincing); mouth: PLAYER_MOUTH_* (0 closed .. 3 smile).
// groups: bit mask of LINK_GROUP_* to draw. child_root_adjust: scale the root
// translation by 0.64 (off for animations played with
// ANIM_FLAG_DISABLE_CHILD_ROOT_ADJUSTMENT, such as climbing).
// upper_rot: extra x, y, z rotation of the upper body (Player::upperLimbRot,
// applied as Ry * Rx * Rz before the limb's own transform), or NULL.
void link_model_draw(const s16 pose[LINK_ANIM_STRIDE], int eyes, int mouth, u32 groups,
                     int child_root_adjust, const s16 *upper_rot);

// A point given in limb `limb`'s space (model units), in the model's space
// (model units, Link at the origin facing +z), for a pose drawn with these
// settings. For collision: the sword hand, the head.
void link_model_limb_point(const s16 pose[LINK_ANIM_STRIDE], int child_root_adjust, const s16 *upper,
                           int limb, const float local[3], float out[3]);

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
