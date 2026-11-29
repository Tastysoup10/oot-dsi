// SPDX-License-Identifier: CC0-1.0
// The Fairy Ocarina for the DSi prototype: free play with the game's notes
// and pitch rules (AudioOcarina_PlayControllerInput), recognising the twelve
// songs from the last eight notes (AudioOcarina_CheckSongsWithoutMusicStaff),
// playing a recognised song back, and the note staff on the top screen
// (Message_DrawMain's ocarina mode). An independent reimplementation of the
// behaviour documented by the ZeldaRET decompilation; no game code is
// included.
//
// The sounds, the songs' notes and the staff's textures are generated
// locally by scripts/convert_ocarina.py into source/ocarina_model.h
// (gitignored). Without that file the ocarina is silent and has no staff.
//
// Buttons (the game's A and C buttons): A = A (D4), D-pad down = C-down (F4),
// right = C-right (A4), left = C-left (B4), up = C-up (D5); R raises the note
// a semitone and L lowers it (the game's R and Z); B puts the ocarina away.
#ifndef OOT_DSI_OCARINA_H
#define OOT_DSI_OCARINA_H

#include <nds.h>

typedef struct {
    u8 count;
    struct { u8 pitch; u16 length; u8 volume; } notes[20];
} OcarinaSong;

int ocarina_init(void);                 // upload the staff textures
void ocarina_textures_unload(void);     // while the pause menu is open...
int ocarina_textures_load(void);        // ...and back

// Start free play (Link has raised the ocarina).
void ocarina_start(void);
// One 60 Hz frame. Returns 1 while playing; 0 once it has finished (B, or a
// song has been played back).
int ocarina_update(u16 held, u16 down);
void ocarina_stop(void);
int ocarina_active(void);
// The last song recognised (0 Minuet .. 11 Storms), or -1.
int ocarina_last_song(void);
const char *ocarina_song_name(int song);

// Draw the staff (in front of everything, after the scene).
void ocarina_draw(void);

#endif
