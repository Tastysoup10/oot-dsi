// SPDX-License-Identifier: CC0-1.0
// The pause menu (OOT's "kaleido scope") for the DSi prototype: Select Item,
// Map, Quest Status and Equipment, arranged around a box that turns when
// the page changes, drawn in 3D over a still of the game.
//
// An independent reimplementation of the behaviour documented by the ZeldaRET
// decompilation (z_kaleido_scope.c, z_kaleido_item.c, z_kaleido_equipment.c,
// z_kaleido_map.c, z_kaleido_setup.c). No game code is included. The textures
// are generated locally from the user's own ROM extraction by
// scripts/convert_pause.py into source/pause_model.h (gitignored); without
// that file START does nothing.
//
// While the menu is open it borrows the texture VRAM of the scene, the
// people, the enemies and the Deku Nut, which are uploaded again when it
// closes; Link's textures stay (he is drawn on the Equipment page).
#ifndef OOT_DSI_PAUSE_H
#define OOT_DSI_PAUSE_H

#include <nds.h>
#include "player.h"

// A texture of the menu.
typedef struct {
    const u32 *data;
    const u16 *palette;
    u16 palette_size;
    u8 format;          // PAUSE_FMT_*
    u16 width, height;  // texture size (powers of two)
    u16 used_w, used_h; // the image inside it
} PauseTexture;

enum { PAUSE_FMT_DIRECT, PAUSE_FMT_I4, PAUSE_FMT_PAL256, PAUSE_FMT_A3I5, PAUSE_FMT_PAL16 };

int pause_available(void);
int pause_active(void);
// The menu is on screen (not just waiting for the still to be captured).
int pause_showing(void);

// START in the game: begin opening (the still is captured from the frame on
// screen now). in_room: a pre-rendered room (its background stays instead).
void pause_open(int in_room);

// One frame while open: input, animation, and loading. Returns 1 while the
// menu is still open; 0 once it has closed and the game textures are back.
int pause_update(Player *p, u16 held, u16 down);

// Draw the menu (after the caller loaded no other geometry this frame).
void pause_draw(const Player *p);

#endif
