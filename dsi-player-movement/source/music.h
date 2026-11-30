// SPDX-License-Identifier: CC0-1.0
// Sequenced music player for the DSi prototype.
//
// Plays OOT music sequences converted locally by scripts/convert_music.py on
// the DS sound hardware: timed note events played with the game's instrument
// samples, envelopes and release rates. Each song is a file in the ROM's file
// system (nitrofs/music/, gitignored), loaded when it starts playing, so only
// the current scene's song is in memory; source/music_model.h (gitignored)
// says how many there are. Without them the functions do nothing.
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

// A loaded song (nitrofs/music/song<n>.bin, in MUSIC_SONG_* order).
typedef struct {
    const MusicEvent *events;
    int event_count;
    int loop_start_tick, loop_end_tick, loop_first_event;   // loop start -1: does not loop
    const MusicSample *samples;
    const MusicInstrument *instruments;
    const MusicEnvelope *envelopes;
} MusicSong;

enum { MUSIC_SONG_KOKIRI_FOREST, MUSIC_SONG_DEKU_TREE, MUSIC_SONG_BOSS };
// No music (the song is freed).
#define MUSIC_SONG_NONE (-1)

int music_available(void);
void music_start(void);
// Play song `song` (MUSIC_SONG_*) from its start, unless it is already the
// one playing: the previous song is freed and the new one read from NitroFS
// (needs nitroFSInit). The ocarina's solo voices carry on.
void music_play(int song);
// Advance by n 60 Hz frames (call once per frame with the number of frames
// that passed, so music keeps time even if the game drops a frame).
void music_update(int frames);
int music_voices_active(void);

// Notes outside the sequence (the ocarina): play `sample` at OOT semitone
// `semitone` (39 = middle C) with an envelope and release rate, at gain
// 0-1. They hold until released. Returns a handle, or -1.
int music_voice_start(const MusicSample *sample, const MusicEnvelope *envelope, int release, int semitone,
                      float gain);
void music_voice_release(int handle);
// The sequence's own voices are scaled by this (0-1), as the game lowers
// the music while the ocarina is out and stops it for a song's fanfare.
void music_set_duck(float level);

#endif
