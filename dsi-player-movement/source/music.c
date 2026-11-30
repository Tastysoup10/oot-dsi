// SPDX-License-Identifier: CC0-1.0
// Sequenced music player. See music.h.
//
// Timing and envelope rules follow the game's audio engine as documented by
// the ZeldaRET decompilation (seqplayer.c, effects.c, heap.c), for NTSC:
//   * 48 tatums per beat, so a sequence tempo t plays t * 48 / 60 tatums/s;
//   * the envelope runs once per audio tick, 3 ticks per 60 Hz update
//     (AudioSynth_Update -> AudioSeq_ProcessSequences -> Audio_AdsrUpdate);
//   * point delays are scaled by ticksPerUpdate / 4, so a delay unit is
//     1/240 s; levels are squared;
//   * a release rate r fades the level by 1 / (3 * scaleInv(r)) per tick,
//     i.e. 1 / scaleInv(r) per frame.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "music.h"

#if __has_include("music_model.h")
#include "music_model.h"
#define MUSIC_PRESENT 1
#else
#define MUSIC_PRESENT 0
#endif

#if MUSIC_PRESENT

#define MAX_VOICES 12        // the other 4 hardware channels are for sound effects (sfx.c)
#define CHANNELS 16
#define ENV_UNITS_PER_FRAME (240.0f / 60.0f)
// The DS mixer sums the 16 channels and its output is already at full scale
// with one full-volume channel; louder clips (heard as distortion). Kokiri
// Forest's mix peaks at about 2.7x that (convert_music.py's estimate), so all
// voices are scaled to fit.
#define MIX_GAIN 0.38f

typedef struct {
    int active;
    int sound_id;           // libnds sound handle
    int channel;            // sequence channel (for volume changes)
    float gain;             // velocity^2
    float env;              // current envelope level (0-1)
    float env_vel;          // per-frame change while fading to the next point
    float env_frames;       // frames left on the current point
    int env_point;
    const MusicEnvelope *envelope;
    float release_step;     // per-frame fade after key off
    u32 off_tick;           // key off (tatums, absolute)
    int released;
    u32 started;            // for voice stealing
    int volume;             // last hardware volume set (0-127)
    int env_done;           // envelope points exhausted
    int solo;               // outside the sequence (music_voice_start)
    u8 generation;          // tells apart the uses of this slot (handles)
} Voice;

static Voice voices[MAX_VOICES];
static u32 tick_fx;          // song position in tatums, 16.16 fixed point
static u32 loops_done_ticks; // tatums of completed loops (keeps off_tick monotonic)
static int next_event;
static int tempo = 120;
static int seq_volume = 127;
static int ch_volume[CHANNELS], ch_pan[CHANNELS];
static u32 voice_counter;
static int started;
static float duck = 1.0f;

// Song files (convert_music.py song_file): this header, then the tables at
// the given byte offsets, little-endian.
typedef struct {
    char magic[4];          // "OSQ1"
    u32 event_count;
    s32 loop_start_tick, loop_end_tick, loop_first_event;
    u32 sample_count, instrument_count, envelope_count;
    u32 events, samples, instruments, envelopes;    // offsets
} SongFileHeader;
_Static_assert(sizeof(SongFileHeader) == 48, "SongFileHeader layout");
_Static_assert(sizeof(MusicEvent) == 16, "MusicEvent layout");
_Static_assert(sizeof(MusicInstrument) == 10, "MusicInstrument layout");
_Static_assert(sizeof(MusicEnvelope) == 34, "MusicEnvelope layout");
_Static_assert(sizeof(MusicSample) == 20, "MusicSample layout");

static u8 *song_data;       // the loaded file
static MusicSong loaded;
static const MusicSong *song = &loaded;
static int song_index = -1;

static void stop_sequence_voices(void);

// Read song `index` from NitroFS into song_data. The samples' PCM offsets
// become pointers.
static int load_song(int index)
{
    free(song_data);
    song_data = NULL;
    memset(&loaded, 0, sizeof(loaded));
    char path[40];
    snprintf(path, sizeof(path), "nitro:/music/song%d.bin", index);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    song_data = malloc((size_t)size);
    const int ok = song_data && fread(song_data, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!ok || memcmp(song_data, "OSQ1", 4) != 0) {
        free(song_data);
        song_data = NULL;
        return 0;
    }
    const SongFileHeader *h = (const SongFileHeader *)song_data;
    MusicSample *samples = (MusicSample *)(song_data + h->samples);
    for (u32 i = 0; i < h->sample_count; i++)
        samples[i].pcm = (const s16 *)(song_data + (u32)(uintptr_t)samples[i].pcm);
    loaded.events = (const MusicEvent *)(song_data + h->events);
    loaded.event_count = (int)h->event_count;
    loaded.loop_start_tick = h->loop_start_tick;
    loaded.loop_end_tick = h->loop_end_tick;
    loaded.loop_first_event = h->loop_first_event;
    loaded.samples = samples;
    loaded.instruments = (const MusicInstrument *)(song_data + h->instruments);
    loaded.envelopes = (const MusicEnvelope *)(song_data + h->envelopes);
    // The ARM7 plays the samples straight from main RAM.
    DC_FlushRange(song_data, (u32)size);
    return 1;
}
// Ocarina notes are mixed louder than the sequence's (one voice).
#define SOLO_GAIN 0.7f

int music_available(void) { return 1; }

// AudioHeap_InitAdsrDecayTable divisor for a release rate.
static float release_scale_inv(int r)
{
    if (r == 0) return 0.0f;
    if (r >= 251) {
        static const float hi[5] = { 0.75f, 0.66f, 0.5f, 0.33f, 0.25f };
        return hi[r - 251];
    }
    if (r >= 128) return (float)(251 - r);
    if (r >= 16) return (float)(4 * (143 - r));
    return (float)(60 * (23 - r));
}

static u32 now_ticks(void) { return loops_done_ticks + (tick_fx >> 16); }

static void voice_stop(Voice *v)
{
    if (v->active && v->sound_id >= 0) soundKill(v->sound_id);
    v->active = 0;
}

static void env_next_point(Voice *v)
{
    if (v->env_point >= v->envelope->count) {
        v->env_vel = 0.0f;
        v->env_frames = 1.0e9f;         // hold
        v->env_done = 1;
        return;
    }
    const int delay = v->envelope->points[v->env_point][0];
    const float target = v->envelope->points[v->env_point][1] / 32767.0f;
    v->env_point++;
    float frames = delay / ENV_UNITS_PER_FRAME;
    if (frames < 1.0f) frames = 1.0f;
    v->env_vel = (target * target - v->env) / frames;
    v->env_frames = frames;
}

// The game's note allocator takes notes that are already releasing before
// playing ones; here the quietest voice is taken, releasing voices first, so
// the cut is as inaudible as possible.
static Voice *steal_voice(void)
{
    Voice *best = NULL;
    int best_score = 1 << 30;
    for (int i = 0; i < MAX_VOICES; i++) {
        Voice *v = &voices[i];
        if (!v->active) return v;
        const int score = v->volume + (v->released ? 0 : 1000);
        if (score < best_score || (score == best_score && v->started < best->started)) {
            best = v;
            best_score = score;
        }
    }
    if (best) voice_stop(best);
    return best;
}

static void start_note(const MusicEvent *e)
{
    const MusicInstrument *ins = &song->instruments[e->instrument];
    const int semi = e->value;
    const int si = semi <= ins->range_lo ? ins->sample_low
                 : semi >= ins->range_hi ? ins->sample_high : ins->sample_normal;
    const MusicSample *s = &song->samples[si];
    float freq = s->rate * powf(2.0f, (semi + 21 - s->base) / 12.0f);
    if (freq > 65535.0f) freq = 65535.0f;
    if (freq < 1.0f) return;

    // A free voice slot, or steal the least audible one.
    Voice *v = NULL;
    for (int i = 0; i < MAX_VOICES; i++)
        if (!voices[i].active) { v = &voices[i]; break; }
    if (!v) {
        v = steal_voice();
        if (!v) return;
    }

    int id;
    if (s->loop >= 0) {
        // DS looping: the loop point (in words) plays once, then the region
        // after it repeats; the length passed is that region only.
        id = soundPlaySample(s->pcm, SoundFormat_16Bit, (s->length - s->loop) * 2, (u16)freq, 0,
                             ch_pan[e->channel], true, (u16)(s->loop / 2));
    } else {
        id = soundPlaySample(s->pcm, SoundFormat_16Bit, s->length * 2, (u16)freq, 0, ch_pan[e->channel],
                             false, 0);
    }
    if (id < 0) {
        // All hardware channels busy: free the least audible voice and retry.
        Voice *old = steal_voice();
        if (!old) return;
        if (s->loop >= 0)
            id = soundPlaySample(s->pcm, SoundFormat_16Bit, (s->length - s->loop) * 2, (u16)freq, 0,
                                 ch_pan[e->channel], true, (u16)(s->loop / 2));
        else
            id = soundPlaySample(s->pcm, SoundFormat_16Bit, s->length * 2, (u16)freq, 0,
                                 ch_pan[e->channel], false, 0);
        if (id < 0) return;
    }

    v->active = 1;
    v->sound_id = id;
    v->channel = e->channel;
    v->gain = e->vel_sq / 255.0f;
    v->envelope = &song->envelopes[ins->envelope];
    v->env = 0.0f;
    v->env_point = 0;
    env_next_point(v);
    const float inv = release_scale_inv(ins->release);
    v->release_step = inv > 0.0f ? 1.0f / inv : 1.0f;
    v->off_tick = now_ticks() + e->length;
    v->released = 0;
    v->env_done = 0;
    v->volume = 0;
    v->started = voice_counter++;
    v->solo = 0;
    v->generation++;
}

static void run_event(const MusicEvent *e)
{
    switch (e->kind) {
    case MUSIC_EV_TEMPO: tempo = e->value; break;
    case MUSIC_EV_SEQVOL: seq_volume = e->value; break;
    case MUSIC_EV_CHVOL: ch_volume[e->channel] = e->value; break;
    case MUSIC_EV_CHPAN: ch_pan[e->channel] = e->value; break;
    case MUSIC_EV_NOTE: start_note(e); break;
    }
}

static void stop_sequence_voices(void)
{
    for (int i = 0; i < MAX_VOICES; i++)
        if (voices[i].active && !voices[i].solo) voice_stop(&voices[i]);
}

void music_start(void)
{
    song_index = -1;
    music_play(0);
}

void music_play(int index)
{
    if (index == MUSIC_SONG_NONE && song_index >= 0) {
        // Silence: the sequence stops and its samples are freed.
        stop_sequence_voices();
        started = 0;
        song_index = -1;
        load_song(-1);
        return;
    }
    if (index < 0 || index >= MUSIC_SONG_COUNT || index == song_index) return;
    soundEnable();
    stop_sequence_voices();
    started = 0;
    song_index = index;
    if (!load_song(index)) return;      // silent without the song file
    for (int c = 0; c < CHANNELS; c++) { ch_volume[c] = 127; ch_pan[c] = 64; }
    tick_fx = 0;
    loops_done_ticks = 0;
    next_event = 0;
    tempo = 120;
    seq_volume = 127;
    started = 1;
}

static void update_voices(void)
{
    const u32 t = now_ticks();
    for (int i = 0; i < MAX_VOICES; i++) {
        Voice *v = &voices[i];
        if (!v->active) continue;
        if (!v->released && t >= v->off_tick) v->released = 1;
        if (v->released) {
            v->env -= v->release_step;
            if (v->env <= 0.0f) { voice_stop(v); continue; }
        } else {
            v->env += v->env_vel;
            v->env_frames -= 1.0f;
            if (v->env < 0.0f) v->env = 0.0f;
            if (v->env_frames <= 0.0f) env_next_point(v);
        }
        int vol = v->solo ? (int)(127.0f * SOLO_GAIN * v->gain * v->env)
                          : (int)(127.0f * MIX_GAIN * duck * v->gain * v->env * (seq_volume / 127.0f) *
                                  (ch_volume[v->channel] / 127.0f));
        if (vol > 127) vol = 127;
        if (vol < 0) vol = 0;
        // A voice that has faded to silence for good gives its channel back
        // at once, instead of holding it through an inaudible tail.
        if (vol == 0 && (v->released || (v->env_done && v->env < 0.001f))) {
            voice_stop(v);
            continue;
        }
        if (vol != v->volume) {
            v->volume = vol;
            soundSetVolume(v->sound_id, (u8)vol);
        }
    }
}

void music_update(int frames)
{
    if (!started) return;
    for (int f = 0; f < frames; f++) {
        // tempo * 48 tatums per minute, 3600 frames per minute (16.16).
        tick_fx += (u32)tempo * 48u * 65536u / 3600u;
        while (1) {
            const u32 song_tick = tick_fx >> 16;
            if (song->loop_start_tick >= 0 && song_tick >= (u32)song->loop_end_tick) {
                // Loop: jump back to the loop start (the sequence's own jump).
                const u32 len = song->loop_end_tick - song->loop_start_tick;
                tick_fx -= len << 16;
                loops_done_ticks += len;
                next_event = song->loop_first_event;
                continue;
            }
            if (next_event >= song->event_count || song->events[next_event].tick > song_tick)
                break;
            run_event(&song->events[next_event++]);
        }
        update_voices();
    }
}

void music_set_duck(float level) { duck = level; }

int music_voice_start(const MusicSample *s, const MusicEnvelope *envelope, int release, int semitone, float gain)
{
    float freq = s->rate * powf(2.0f, (semitone + 21 - s->base) / 12.0f);
    if (freq > 65535.0f) freq = 65535.0f;
    Voice *v = NULL;
    for (int i = 0; i < MAX_VOICES; i++)
        if (!voices[i].active) { v = &voices[i]; break; }
    if (!v && !(v = steal_voice())) return -1;
    int id;
    if (s->loop >= 0)
        id = soundPlaySample(s->pcm, SoundFormat_16Bit, (s->length - s->loop) * 2, (u16)freq, 0, 64, true,
                             (u16)(s->loop / 2));
    else
        id = soundPlaySample(s->pcm, SoundFormat_16Bit, s->length * 2, (u16)freq, 0, 64, false, 0);
    if (id < 0) return -1;
    v->active = 1;
    v->sound_id = id;
    v->channel = 0;
    v->gain = gain;
    v->envelope = envelope;
    v->env = 0.0f;
    v->env_point = 0;
    env_next_point(v);
    const float inv = release_scale_inv(release);
    v->release_step = inv > 0.0f ? 1.0f / inv : 1.0f;
    v->off_tick = 0xFFFFFFFFu;
    v->released = 0;
    v->env_done = 0;
    v->volume = 0;
    v->started = voice_counter++;
    v->solo = 1;
    v->generation++;
    return (int)(v - voices) | (v->generation << 8);
}

void music_voice_release(int handle)
{
    if (handle < 0) return;
    Voice *v = &voices[handle & 0xFF];
    if (v->active && v->solo && v->generation == (u8)(handle >> 8)) v->released = 1;
}

int music_voices_active(void)
{
    int n = 0;
    for (int i = 0; i < MAX_VOICES; i++) n += voices[i].active;
    return n;
}

#else  // no generated music

int music_available(void) { return 0; }
void music_start(void) {}
void music_play(int song) { (void)song; }
void music_update(int frames) { (void)frames; }
int music_voices_active(void) { return 0; }
int music_voice_start(const MusicSample *sample, const MusicEnvelope *envelope, int release, int semitone,
                      float gain)
{
    (void)sample; (void)envelope; (void)release; (void)semitone; (void)gain;
    return -1;
}
void music_voice_release(int handle) { (void)handle; }
void music_set_duck(float level) { (void)level; }

#endif
