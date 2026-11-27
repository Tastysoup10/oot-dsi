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
#include "music.h"

#if __has_include("music_model.h")
#include "music_model.h"
#define MUSIC_PRESENT 1
#else
#define MUSIC_PRESENT 0
#endif

#if MUSIC_PRESENT

#define MAX_VOICES 16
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
    const MusicInstrument *ins = &music_instruments[e->instrument];
    const int semi = e->value;
    const int si = semi <= ins->range_lo ? ins->sample_low
                 : semi >= ins->range_hi ? ins->sample_high : ins->sample_normal;
    const MusicSample *s = &music_samples[si];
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
    v->envelope = &music_envelopes[ins->envelope];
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

void music_start(void)
{
    soundEnable();
    for (int i = 0; i < MAX_VOICES; i++) voice_stop(&voices[i]);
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
        int vol = (int)(127.0f * MIX_GAIN * v->gain * v->env * (seq_volume / 127.0f) * (ch_volume[v->channel] / 127.0f));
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
            if (MUSIC_LOOP_START_TICK >= 0 && song_tick >= (u32)MUSIC_LOOP_END_TICK) {
                // Loop: jump back to the loop start (the sequence's own jump).
                const u32 len = MUSIC_LOOP_END_TICK - MUSIC_LOOP_START_TICK;
                tick_fx -= len << 16;
                loops_done_ticks += len;
                next_event = MUSIC_LOOP_FIRST_EVENT;
                continue;
            }
            if (next_event >= MUSIC_EVENT_COUNT || music_events[next_event].tick > song_tick)
                break;
            run_event(&music_events[next_event++]);
        }
        update_voices();
    }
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
void music_update(int frames) { (void)frames; }
int music_voices_active(void) { return 0; }

#endif
