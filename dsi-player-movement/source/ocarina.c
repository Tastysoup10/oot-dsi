// SPDX-License-Identifier: CC0-1.0
// The Fairy Ocarina. See ocarina.h.
#include <math.h>
#include "ocarina.h"
#include "music.h"
#include "pause.h"
#include "scene.h"

#if __has_include("ocarina_model.h")
#include "ocarina_model.h"
#define OCARINA_PRESENT 1
#else
#define OCARINA_PRESENT 0
#endif

enum { BTN_A, BTN_C_DOWN, BTN_C_RIGHT, BTN_C_LEFT, BTN_C_UP, BTN_COUNT, BTN_NONE = 255 };
// sButtonToPitchMap: D4, F4, A4, B4, D5 (semitones above middle C).
static const u8 button_pitch[BTN_COUNT] = { 2, 5, 9, 11, 14 };
#define PITCH_NONE 255
#define MIDDLE_C 39                 // OOT semitone of C4
#define SONG_COUNT 12
#define STAFF_NOTES 8               // sCurOcarinaSongWithoutMusicStaff

static const char *const song_names[SONG_COUNT] = {
    "Minuet of Forest", "Bolero of Fire", "Serenade of Water", "Requiem of Spirit",
    "Nocturne of Shadow", "Prelude of Light", "Saria's Song", "Epona's Song",
    "Zelda's Lullaby", "Sun's Song", "Song of Time", "Song of Storms",
};

typedef enum { OC_OFF, OC_FREE, OC_FLASH, OC_PLAYBACK, OC_DONE } OcState;

static OcState state;
static int frames;                      // in the current state
static u8 cur_pitch = PITCH_NONE, cur_button = BTN_NONE;
static int voice = -1;
static u8 played_pitch[STAFF_NOTES];    // the last notes, for recognising songs
static u8 played_count;
static u8 staff_button[STAFF_NOTES];    // what the staff shows
static u8 staff_count;
static int song = -1, last_song = -1;
static int playback_note, playback_timer;

int ocarina_active(void) { return state != OC_OFF; }
int ocarina_last_song(void) { return last_song; }
const char *ocarina_song_name(int s) { return s >= 0 && s < SONG_COUNT ? song_names[s] : ""; }

#if OCARINA_PRESENT

#define TEX_COUNT 7
#define TEX_STAFF 0
#define TEX_CLEF 1
#define TEX_BUTTON 2
static int texture_names[TEX_COUNT];
static int textures_ready;

int ocarina_textures_load(void)
{
    glGenTextures(TEX_COUNT, texture_names);
    for (int i = 0; i < TEX_COUNT; i++) {
        const PauseTexture *t = &ocarina_textures[i];
        glBindTexture(0, texture_names[i]);
        if (!glTexImage2D(0, 0, GL_RGB16, t->width, t->height, 0, TEXGEN_TEXCOORD | GL_TEXTURE_COLOR0_TRANSPARENT,
                          t->data) ||
            !glColorTableEXT(0, 0, t->palette_size, 0, 0, t->palette))
            return 0;
    }
    glBindTexture(0, 0);
    textures_ready = 1;
    return 1;
}

void ocarina_textures_unload(void)
{
    if (textures_ready) glDeleteTextures(TEX_COUNT, texture_names);
    textures_ready = 0;
}

int ocarina_init(void) { return ocarina_textures_load(); }

static void note_on(int sample, int pitch, float gain)
{
    voice = music_voice_start(&ocarina_samples[sample], &ocarina_envelopes[sample],
                              ocarina_envelopes[sample].release, MIDDLE_C + pitch, gain);
}

#else

int ocarina_init(void) { return 1; }
void ocarina_textures_unload(void) {}
int ocarina_textures_load(void) { return 1; }
static void note_on(int sample, int pitch, float gain) { (void)sample; (void)pitch; (void)gain; }

#endif

static void note_off(void)
{
    music_voice_release(voice);
    voice = -1;
}

void ocarina_start(void)
{
    state = OC_FREE;
    frames = 0;
    cur_pitch = PITCH_NONE;
    cur_button = BTN_NONE;
    played_count = staff_count = 0;
    song = -1;
    // The music carries on, quieter, while Link plays.
    music_set_duck(0.35f);
}

void ocarina_stop(void)
{
    note_off();
    state = OC_OFF;
    music_set_duck(1.0f);
}

// AudioOcarina_CheckSongsWithoutMusicStaff: does a song end the last notes?
static int find_song(void)
{
#if OCARINA_PRESENT
    for (int s = 0; s < SONG_COUNT; s++) {
        const OcarinaSong *sg = &ocarina_songs[s];
        u8 notes[20];
        int n = 0;
        for (int i = 0; i < sg->count; i++)
            if (sg->notes[i].pitch != PITCH_NONE) notes[n++] = sg->notes[i].pitch;
        if (n == 0 || played_count < n) continue;
        int j = 0;
        while (j < n && played_pitch[played_count - n + j] == notes[j]) j++;
        if (j == n) return s;
    }
#endif
    return -1;
}

static void push(u8 *list, u8 *count, u8 value)
{
    if (*count == STAFF_NOTES) {
        for (int i = 0; i < STAFF_NOTES - 1; i++) list[i] = list[i + 1];
        list[STAFF_NOTES - 1] = value;
    } else {
        list[(*count)++] = value;
    }
}

// AudioOcarina_PlayControllerInput: the note held, raised a semitone with R
// and lowered with L (the game's Z).
static void free_play(u16 held, u16 down)
{
    static const u16 keys[BTN_COUNT] = { KEY_A, KEY_DOWN, KEY_RIGHT, KEY_LEFT, KEY_UP };
    // A newly pressed button takes over; otherwise the one still held.
    u8 button = BTN_NONE;
    for (int b = 0; b < BTN_COUNT; b++)
        if (down & keys[b]) { button = (u8)b; break; }
    if (button == BTN_NONE && cur_button != BTN_NONE && (held & keys[cur_button])) button = cur_button;
    if (button == BTN_NONE)
        for (int b = 0; b < BTN_COUNT; b++)
            if (held & keys[b]) { button = (u8)b; break; }

    u8 pitch = PITCH_NONE;
    if (button != BTN_NONE) {
        pitch = button_pitch[button];
        if (held & KEY_R) pitch++;
        if (held & KEY_L) pitch--;
    }
    if (pitch == cur_pitch && button == cur_button) return;
    note_off();
    cur_pitch = pitch;
    cur_button = button;
    if (pitch == PITCH_NONE) return;

    note_on(0, pitch, 115.0f * 115.0f / (127.0f * 127.0f));     // ARRAY_5F38: velocity 115
    push(played_pitch, &played_count, pitch);
    push(staff_button, &staff_count, button);
    const int s = find_song();
    if (s >= 0) {
        // Recognised: the input stops, the notes flash, then it plays back.
        song = last_song = s;
        note_off();
        state = OC_FLASH;
        frames = 0;
    }
}

int ocarina_update(u16 held, u16 down)
{
    if (state == OC_OFF) return 0;
    frames++;
    switch (state) {
    case OC_FREE:
        if (down & KEY_B) {
            ocarina_stop();
            return 0;
        }
        free_play(held, down);
        break;
    case OC_FLASH:
        if (frames >= 40) {
            // The song's fanfare: the music stops and the notes play back.
            music_set_duck(0.0f);
            state = OC_PLAYBACK;
            frames = 0;
            playback_note = -1;
            playback_timer = 0;
            staff_count = 0;
        }
        break;
    case OC_PLAYBACK: {
#if OCARINA_PRESENT
        const OcarinaSong *sg = &ocarina_songs[song];
        if (--playback_timer <= 0) {
            note_off();
            if (++playback_note >= sg->count) {
                state = OC_DONE;
                frames = 0;
                break;
            }
            const u8 pitch = sg->notes[playback_note].pitch;
            playback_timer = sg->notes[playback_note].length;
            if (pitch != PITCH_NONE) {
                const float v = sg->notes[playback_note].volume / 127.0f;
                note_on(1, pitch, v * v);
                for (int b = 0; b < BTN_COUNT; b++)
                    if (button_pitch[b] == pitch) push(staff_button, &staff_count, (u8)b);
            }
            if (playback_timer <= 0) playback_timer = 1;
        }
#else
        state = OC_DONE;
#endif
        break;
    }
    case OC_DONE:
        if (frames >= 30) {
            ocarina_stop();
            return 0;
        }
        break;
    default:
        break;
    }
    return 1;
}

// ---- The staff (Message_DrawMain, TEXTBOX_TYPE_OCARINA) -----------------------------

#if OCARINA_PRESENT

// The game's 320x240 screen coordinates, shown on the DS's 256x192.
#define BOX_X 32
#define BOX_Y 142
#define CLEF_X 78                   // R_TEXTBOX_CLEF_XPOS / YPOS
#define CLEF_Y 166
#define NOTES_X 98                  // R_OCARINA_BUTTONS_XPOS, _XPOS_OFFSET
#define NOTES_STEP 18
static const u8 note_y[BTN_COUNT] = { 189, 184, 179, 174, 169 };   // R_OCARINA_BUTTONS_YPOS

// Screen rectangles are placed just beyond the scene's near plane, in the
// scene's own projection (as the dialogue box is), so nothing in the world
// can come in front of them.
static float plane_d, plane_hw, plane_hh;

static void rect(int tex, float x, float y, float w, float h, int mirror, float depth)
{
    const PauseTexture *t = &ocarina_textures[tex];
    glBindTexture(0, texture_names[tex]);
    const int tw = t->used_w << 4, th = t->used_h << 4;
    const int u0 = mirror ? tw : 0, u1 = mirror ? 0 : tw;
    const float d = plane_d * depth, k = depth;     // nearer planes are scaled to cover the same pixels
    const float x0 = (x / 160.0f - 1.0f) * plane_hw * k, x1 = ((x + w) / 160.0f - 1.0f) * plane_hw * k;
    const float y0 = (1.0f - y / 120.0f) * plane_hh * k, y1 = (1.0f - (y + h) / 120.0f) * plane_hh * k;
    glBegin(GL_QUADS);
    glTexCoord2t16(u0, 0); glVertex3f(x0, y0, -d);
    glTexCoord2t16(u0, th); glVertex3f(x0, y1, -d);
    glTexCoord2t16(u1, th); glVertex3f(x1, y1, -d);
    glTexCoord2t16(u1, 0); glVertex3f(x1, y0, -d);
    glEnd();
}

void ocarina_draw(void)
{
    if (state == OC_OFF || !textures_ready) return;
    float fovy, near, far;
    scene_projection(&fovy, &near, &far);
    plane_d = near * 1.05f;
    plane_hh = plane_d * tanf(fovy * (3.14159265f / 360.0f));
    plane_hw = plane_hh * (256.0f / 192.0f);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    // The staff box: the 128x64 background mirrored into 256x64. It writes
    // its depth so translucent surfaces drawn later stay behind it.
    glPolyFmt(POLY_ALPHA(22) | POLY_CULL_NONE | POLY_ID(60) | POLY_TRANS_SET_DEPTH);
    glColor3b(255, 255, 255);
    rect(TEX_STAFF, BOX_X, BOX_Y, 128, 64, 0, 1.0f);
    rect(TEX_STAFF, BOX_X + 128, BOX_Y, 128, 64, 1, 1.0f);
    glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_ID(61));
    glColor3b(255, 100, 0);
    rect(TEX_CLEF, CLEF_X, CLEF_Y, 16, 32, 0, 0.99f);

    // The notes: A blue, the C buttons yellow; flashing once a song is
    // recognised (sOcarinaButtonAPrimColors / CPrimColors).
    const int flash = state == OC_FLASH && ((frames / 6) & 1);
    for (int i = 0; i < staff_count; i++) {
        const u8 b = staff_button[i];
        if (b == BTN_A) {
            if (flash) glColor3b(100, 200, 255);
            else glColor3b(80, 150, 255);
        } else {
            if (flash) glColor3b(255, 255, 180);
            else glColor3b(255, 255, 50);
        }
        rect(TEX_BUTTON + b, NOTES_X + i * NOTES_STEP, note_y[b], 16, 16, 0, 0.99f);
    }
    glBindTexture(0, 0);
    glPopMatrix(1);
}

#else

void ocarina_draw(void) {}

#endif
