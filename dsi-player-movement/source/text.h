// SPDX-License-Identifier: CC0-1.0
// Dialogue text box for the DSi prototype.
//
// The messages are NOT part of this repository. They are generated locally
// from the user's own ROM extraction by scripts/convert_text.py into
// source/text_model.h (gitignored). Without that file nothing is shown.
//
// The box is drawn on the top screen like the game's: a translucent box over
// the 3D (a 3D quad) with the text on a 2D layer in front (main engine BG1,
// VRAM F). Text is typed out, A skips or advances; page breaks, colours,
// follow-on messages, timed breaks and two/three-way choices are supported.
#ifndef OOT_DSI_TEXT_H
#define OOT_DSI_TEXT_H

#include <nds.h>

typedef struct {
    u16 id;
    u8 box;             // 0 black, 1 wooden (signs), 2 blue
    u32 offset;         // into text_data
} TextMessage;

typedef struct {
    u8 scene;
    s16 x, y, z, yaw;
    u16 message;
} TextSign;

int text_available(void);
// Set up the top-screen text layer (maps VRAM F as main background).
void text_init(void);
// Open message `id`. Returns 0 if it is not in the converted set.
int text_start(int id);
int text_active(void);
// Once per frame with the buttons pressed this frame.
void text_update(u16 down);
// Draw the translucent box (inside the 3D frame, after everything else).
void text_draw_box(void);
// The sign Link can read: close, in front of the sign and facing it.
// Returns its message, or 0.
int text_sign_peek(int scene, float x, float z, s16 facing);
// Z-targeting: the i-th sign of `scene` (position and focus height, the sign
// plus 44 as EnKanban sets it). Signs use ATTENTION_RANGE_0. Returns 0 past
// the last one.
int text_sign_attention_get(int scene, int i, float *x, float *y, float *z, float *focus_y);

#endif
