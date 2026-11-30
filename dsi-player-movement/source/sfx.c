// SPDX-License-Identifier: CC0-1.0
// Sound effects. See sfx.h.
//
// nitrofs/sfx/sfx.bin (scripts/convert_sfx.py): "OSX1", the effect count and
// the variant count; per effect its first variant and how many there are;
// per variant the offset and length of its IMA-ADPCM data. The file stays in
// memory and the DS sound hardware decodes it.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sfx.h"

#define SFX_RATE 16384
#define MAX_PLAYING 4          // the music keeps the other 12 hardware channels
#define HEAR_DISTANCE 1200.0f  // world units: silent beyond
#define PI 3.14159265358979323846f

typedef struct { u16 first, count; } Entry;
typedef struct { u32 offset, length; } Variant;

static u8 *data;
static const Entry *entries;
static const Variant *variants;
static int effect_count;
static struct { int id; u32 until; } playing[MAX_PLAYING];
static float lx, ly, lz;
static s16 lyaw;
static u32 seed = 12345;
static int n_played, n_failed, last_id = -1;

// Milliseconds since boot (timer 0 and 1 are the music's and the frame clock's:
// use the vblank counter instead, 60 a second).
static volatile u32 frames;
static void count_frame(void) { frames++; }

int sfx_init(void)
{
    FILE *f = fopen("nitro:/sfx/sfx.bin", "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = malloc((size_t)size);
    const int ok = data && fread(data, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!ok || memcmp(data, "OSX1", 4) != 0) {
        free(data);
        data = NULL;
        return 0;
    }
    effect_count = *(const u16 *)(data + 4);
    const int variant_count = *(const u16 *)(data + 6);
    entries = (const Entry *)(data + 8);
    variants = (const Variant *)(data + 8 + effect_count * sizeof(Entry));
    (void)variant_count;
    for (int i = 0; i < MAX_PLAYING; i++) playing[i].id = -1;
    irqSet(IRQ_VBLANK, count_frame);
    irqEnable(IRQ_VBLANK);
    return 1;
}

void sfx_play(int id, int volume, int pan)
{
    if (!data || id < 0 || id >= effect_count || id >= SFX_COUNT || volume <= 0) return;
    const Entry *e = &entries[id];
    if (!e->count) return;
    // Link's voices: one of the recordings at random, as the game does.
    seed = seed * 1103515245u + 12345u;
    const Variant *v = &variants[e->first + (e->count > 1 ? (seed >> 16) % e->count : 0)];
    // A free slot; or stop the effect that started first.
    int slot = -1;
    u32 oldest = 0xFFFFFFFFu;
    int oldest_slot = 0;
    for (int i = 0; i < MAX_PLAYING; i++) {
        if (playing[i].id < 0 || (s32)(frames - playing[i].until) >= 0) { slot = i; break; }
        if (playing[i].until < oldest) { oldest = playing[i].until; oldest_slot = i; }
    }
    if (slot < 0) {
        slot = oldest_slot;
        soundKill(playing[slot].id);
    }
    if (volume > 127) volume = 127;
    if (pan < 0) pan = 0;
    if (pan > 127) pan = 127;
    const int sid = soundPlaySample(data + v->offset, SoundFormat_ADPCM, v->length, SFX_RATE, (u8)volume,
                                    (u8)pan, false, 0);
    last_id = id;
    if (sid < 0) {
        n_failed++;
        playing[slot].id = -1;
        return;
    }
    n_played++;
    // 4 bits a sample after the 4-byte header.
    const u32 samples = (v->length - 4) * 2;
    playing[slot].id = sid;
    playing[slot].until = frames + samples * 60 / SFX_RATE + 2;
}

int sfx_stats(int *played, int *failed, int *last)
{
    *played = n_played;
    *failed = n_failed;
    *last = last_id;
    return data != NULL;
}

void sfx_set_listener(float x, float y, float z, s16 yaw)
{
    lx = x;
    ly = y;
    lz = z;
    lyaw = yaw;
}

void sfx_play_at(int id, float x, float y, float z)
{
    const float dx = x - lx, dy = y - ly, dz = z - lz;
    const float d = sqrtf(dx * dx + dy * dy + dz * dz);
    if (d >= HEAR_DISTANCE) return;
    const float near = 1.0f - d / HEAR_DISTANCE;
    const int volume = (int)(127.0f * (0.25f + 0.75f * near * near));
    // Pan by which side of the camera it is on.
    const float a = lyaw * (PI / 32768.0f);
    const float rx = -cosf(a), rz = sinf(a);
    const float h = sqrtf(dx * dx + dz * dz);
    const float side = h > 1.0f ? (dx * rx + dz * rz) / h : 0.0f;
    sfx_play(id, volume, 64 + (int)(side * 50.0f));
}
