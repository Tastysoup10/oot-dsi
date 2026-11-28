// SPDX-License-Identifier: CC0-1.0
// Heads-up display on the top screen: the life hearts and the X button's
// item with its count, drawn as hardware sprites in front of the 3D layer
// (Interface_DrawLifeMeter, Interface_DrawItemButtons).
//
// The textures come from the user's own ROM extraction through
// scripts/convert_hud.py (source/hud_model.h, gitignored). Without that file
// nothing is drawn.
#ifndef OOT_DSI_HUD_H
#define OOT_DSI_HUD_H

#include <nds.h>
#include "player.h"

// Map VRAM G for main-screen sprites and upload the textures.
void hud_init(void);

// Lay out this frame's sprites (call once per frame, then hud_flush during
// the next vertical blank).
void hud_update(const Player *p, int visible);
void hud_flush(void);

// The Deku Nut's 32x32 texture (direct colour, bit 15 opaque), or NULL.
const u16 *hud_nut_texture(void);

#endif
