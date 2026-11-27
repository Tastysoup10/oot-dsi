// SPDX-License-Identifier: CC0-1.0
// Sequenced music player for the DSi prototype.
//
// Plays an OOT music sequence converted locally by scripts/convert_music.py
// (source/music_model.h, gitignored) on the DS sound hardware: timed note
// events played with the game's instrument samples, envelopes and release
// rates. Without the generated header the functions do nothing.
#ifndef OOT_DSI_MUSIC_H
#define OOT_DSI_MUSIC_H

#include <nds.h>

typedef struct {
    const s16 *pcm;
    u32 length;         // samples
    u32 rate;           // Hz
    s32 base;           // MIDI note the sample plays at its own rate
    s32 loop;           // loop start (samples, even), -1 = one-shot
} MusicSample;

typedef struct {
    u8 release;         // release rate (adsrDecayTable index)
    u8 count;
    s16 points[8][2];   // delay (1/240 s units), target level (0-32767)
} MusicEnvelope;

typedef struct {
    u8 envelope, release;
    u8 sample_low, sample_normal, sample_high;
    s16 range_lo, range_hi;  // OOT semitones: <= range_lo low sample, >= range_hi high sample
} MusicInstrument;

enum { MUSIC_EV_TEMPO, MUSIC_EV_SEQVOL, MUSIC_EV_CHVOL, MUSIC_EV_CHPAN, MUSIC_EV_NOTE };

typedef struct {
    u32 tick;           // tatums (48 per beat)
    u8 kind, channel;
    s16 value;          // tempo (BPM) / volume / pan / semitone
    u8 vel_sq;          // velocity squared, 0-255
    u16 length;         // note length in tatums
    u8 instrument;
} MusicEvent;

int music_available(void);
void music_start(void);
// Advance by n 60 Hz frames (call once per frame with the number of frames
// that passed, so music keeps time even if the game drops a frame).
void music_update(int frames);
int music_voices_active(void);

#endif
