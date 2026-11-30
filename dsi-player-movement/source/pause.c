// SPDX-License-Identifier: CC0-1.0
// The pause menu. See pause.h.
//
// Geometry is in the game's pause units (a page is 240x160, as on the
// N64's 320x240 screen) divided by 64 for the DS's fixed-point vertices.
#include <math.h>
#include "pause.h"
#include "link_model.h"
#include "scene.h"
#include "npc.h"
#include "enemy.h"
#include "boss.h"
#include "sfx.h"
#include "fx.h"
#include "projectile.h"
#include "ocarina.h"

#if __has_include("pause_model.h")
#include "pause_model.h"
#define PAUSE_PRESENT 1
#else
#define PAUSE_PRESENT 0
#endif

#if PAUSE_PRESENT

#define PI 3.14159265358979323846f
#define U (1.0f / 64.0f)        // pause units to DS units

// PauseMenuPage
enum { PAGE_ITEM, PAGE_MAP, PAGE_QUEST, PAGE_EQUIP, PAGE_COUNT };

// include/pause.h: the direction of each page from the centre.
static const s8 page_dir_x[PAGE_COUNT] = { 0, 1, 0, -1 };
static const s8 page_dir_z[PAGE_COUNT] = { -1, 0, 1, 0 };
#define EYE_DIST 64.0f              // PAUSE_EYE_DIST
#define DEPTH_OFFSET 93.55f         // R_PAUSE_DEPTH_OFFSET / 100
#define PAGE_SCALE 0.78f
#define PAGE_Y_ORIGIN_1 80          // PAUSE_PAGES_Y_ORIGIN_1_LOWER: the pages pivot on their lower edge
#define PAGE_Y_ORIGIN_2 (-80 * 0.78f)
#define PAGE_SWITCH_STEPS 16        // PAGE_SWITCH_NSTEPS
#define UI_ANIM_FRAMES 8            // R_PAUSE_UI_ANIMS_DURATION
#define PITCH_CLOSED 160.0f         // page pitch when folded away (hundredths of a radian)

// Next page to the right / left (sPageSwitchNextPageIndex).
static const u8 page_right[PAGE_COUNT] = { PAGE_MAP, PAGE_QUEST, PAGE_EQUIP, PAGE_ITEM };
static const u8 page_left[PAGE_COUNT] = { PAGE_EQUIP, PAGE_ITEM, PAGE_MAP, PAGE_QUEST };

// sPageBgColor*: the left-to-right gradient of each page (column edges).
static const u8 page_color[PAGE_COUNT][3][4] = {
    { { 10, 70, 70, 10 }, { 50, 100, 100, 50 }, { 80, 130, 130, 80 } },   // VTX_PAGE_ITEM
    { { 80, 140, 140, 80 }, { 40, 60, 60, 40 }, { 30, 60, 60, 30 } },     // VTX_PAGE_MAP_WORLD
    { { 80, 120, 120, 80 }, { 80, 120, 120, 80 }, { 50, 70, 70, 50 } },   // VTX_PAGE_QUEST
    { { 10, 90, 90, 10 }, { 50, 100, 100, 50 }, { 40, 60, 60, 40 } },     // VTX_PAGE_EQUIP
};

// Item grid (ITEM_GRID_*): 6 x 4 cells of 32, icons 28 with a margin of 2.
#define ITEM_COLS 6
#define ITEM_ROWS 4
#define CELL 32
#define QUAD 28
#define MARGIN 2
// The item in each InventorySlot this prototype has (-1: empty).
static const s8 item_slots[ITEM_COLS * ITEM_ROWS] = {
    ITEM_DEKU_STICK, ITEM_DEKU_NUT, -1, -1, -1, -1,
    ITEM_SLINGSHOT, ITEM_OCARINA, -1, -1, -1, -1,   // SLOT_SLINGSHOT 6, SLOT_OCARINA 7
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};
// Icons and names: the items', then the equipment's, then the ocarina's
// (convert_pause.py's order).
static int pause_index(int item) { return item == ITEM_OCARINA ? 6 : item == ITEM_SLINGSHOT ? 7 : item; }
static int item_icon(int item) { return PT_ICON_FIRST + pause_index(item); }
static int item_name(int item) { return PT_NAME_FIRST + pause_index(item); }
#define STICK_MAX 10
#define NUT_MAX 20

// Equipment grid: columns at sEquipColumnsX, one row per equip type.
static const s16 equip_cols[4] = { -114, 12, 44, 76 };
enum { EQ_SWORD, EQ_SHIELD, EQ_TUNIC, EQ_BOOTS };
// The equipment this prototype has, in the first column after the upgrades.
#define EQUIP_ICON(row) (PT_ICON_FIRST + 2 + (row))
#define EQUIP_NAME(row) (PT_NAME_FIRST + 2 + (row))

// World map (KaleidoScope_DrawWorldMap): clouds over the areas not visited
// yet (all of them: Kokiri Forest has none), the Kokiri Forest point.
static const s16 cloud_quads[16][4] = {     // x, y, width, height
    { 47, 15, 32, 24 }, { -49, 40, 112, 72 }, { -17, 11, 32, 13 }, { -15, 45, 48, 22 },
    { -9, 52, 32, 19 }, { 24, 37, 32, 20 }, { 43, 36, 32, 19 }, { 14, 57, 48, 27 },
    { 9, 54, 32, 14 }, { 38, 33, 64, 26 }, { 82, 31, 32, 22 }, { 71, 45, 48, 21 },
    { -76, 32, 48, 49 }, { -87, 42, 48, 32 }, { -108, 49, 48, 45 }, { -54, -10, 64, 60 },
};
#define KOKIRI_FOREST_POINT_X 74
#define KOKIRI_FOREST_POINT_Y (-9)

typedef enum { ST_OFF, ST_CAPTURE, ST_OPENING, ST_MAIN, ST_SWITCHING, ST_CLOSING } State;

static State state;
static int in_room, captured, failed;
static int page;                    // pageIndex
static int next_page, switch_dir;   // during a page switch (and the opening scroll)
static int switch_timer;            // pageSwitchTimer / 4
static float eye_x, eye_z;          // pauseCtx->eye
static float pitch;                 // the pages' pitch (all equal)
static int alpha;                   // pauseCtx->alpha 0-255
static int cursor[PAGE_COUNT];      // cursor slot per page (item: 0-23, equip: row*4 + col)
static int tick;                    // 60 Hz frames; the menu runs at 30 Hz (R_UPDATE_RATE 2)
static int repeat_timer;
static int texture_names[PAUSE_TEXTURE_COUNT];
static int link_frame;

int pause_available(void) { return 1; }
int pause_active(void) { return state != ST_OFF; }
int pause_showing(void) { return state != ST_OFF && state != ST_CAPTURE; }

// ---- Textures -------------------------------------------------------------------

static int upload_textures(void)
{
    glGenTextures(PAUSE_TEXTURE_COUNT, texture_names);
    for (int i = 0; i < PAUSE_TEXTURE_COUNT; i++) {
        const PauseTexture *t = &pause_textures[i];
        static const GL_TEXTURE_TYPE_ENUM types[] = { GL_RGBA, GL_RGB16, GL_RGB256, GL_RGB32_A3, GL_RGB16 };
        glBindTexture(0, texture_names[i]);
        const int param = TEXGEN_TEXCOORD | (t->format == PAUSE_FMT_I4 ? GL_TEXTURE_COLOR0_TRANSPARENT : 0);
        if (!glTexImage2D(0, 0, types[t->format], t->width, t->height, 0, param, t->data)) return 0;
        if (t->palette && !glColorTableEXT(0, 0, t->palette_size, 0, 0, t->palette)) return 0;
    }
    glBindTexture(0, 0);
    return 1;
}

static void game_textures_unload(void)
{
    scene_textures_unload();
    npc_textures_unload();
    enemy_textures_unload();
    boss_textures_unload();
    fx_textures_unload();
    projectiles_textures_unload();
    ocarina_textures_unload();
}

static void game_textures_load(void)
{
    scene_textures_load();
    npc_textures_load();
    enemy_textures_load();
    boss_textures_load();
    fx_textures_load();
    projectiles_init();
    ocarina_textures_load();
}

// ---- Opening and closing ---------------------------------------------------------

void pause_open(int room)
{
    if (state != ST_OFF) return;
    in_room = room;
    captured = 0;
    failed = 0;
    if (!room) {
        // Capture the 3D frame being shown into VRAM C (it is free outside
        // the pre-rendered rooms).
        vramSetBankC(VRAM_C_LCD);
        REG_DISPCAPCNT = DCAP_BANK(DCAP_BANK_VRAM_C) | DCAP_SIZE(DCAP_SIZE_256x192) |
                         DCAP_SRC_A(DCAP_SRC_A_3DONLY) | DCAP_MODE(DCAP_MODE_A) | DCAP_ENABLE;
        captured = 1;
    }
    state = ST_CAPTURE;
    sfx_play(SFX_MENU_OPEN, 110, 64);
}

// KaleidoSetup_Update: open on the page to the right of Select Item and
// scroll left onto it, while the pages fold up.
static void begin_opening(void)
{
    page = PAGE_MAP;
    next_page = PAGE_ITEM;
    switch_dir = -1;
    eye_x = EYE_DIST * -page_dir_x[PAGE_MAP];
    eye_z = EYE_DIST * -page_dir_z[PAGE_MAP];
    switch_timer = 0;
    pitch = PITCH_CLOSED;
    alpha = 0;
    state = ST_OPENING;
}

static void finish_closing(void)
{
    glDeleteTextures(PAUSE_TEXTURE_COUNT, texture_names);
    glLockVRAMBank(VRAM_C);
    glLockVRAMBank(VRAM_D);
    game_textures_load();
    glUnlockVRAMBank(VRAM_C);
    glUnlockVRAMBank(VRAM_D);
    scene_hide_still();
    state = ST_OFF;
}

// ---- Page switching (KaleidoScope_SetupPageSwitch / UpdatePageSwitch) -------------

static void setup_switch(int dir)
{
    sfx_play(SFX_CURSOR, 100, 64);    // NA_SE_SY_WIN_SCROLL_LEFT/RIGHT are close to it
    next_page = dir > 0 ? page_right[page] : page_left[page];
    switch_dir = dir;
    switch_timer = 0;
    state = ST_SWITCHING;
}

// One 30 Hz step of the eye moving straight from this page's viewpoint to
// the next one's (sPageSwitchEyeDx / Dz). Returns 1 when it arrives.
static int step_switch(void)
{
    eye_x += -EYE_DIST * (page_dir_x[next_page] - page_dir_x[page]) / PAGE_SWITCH_STEPS;
    eye_z += -EYE_DIST * (page_dir_z[next_page] - page_dir_z[page]) / PAGE_SWITCH_STEPS;
    if (++switch_timer < PAGE_SWITCH_STEPS) return 0;
    page = next_page;
    eye_x = EYE_DIST * -page_dir_x[page];
    eye_z = EYE_DIST * -page_dir_z[page];
    return 1;
}

// ---- Cursor ------------------------------------------------------------------------

static int item_owned(int slot, const Player *p)
{
    return item_slots[slot] >= 0 && p->have[item_slots[slot]];
}

static int equip_owned(int row, int col, const Player *p)
{
    if (col != 1) return 0;                 // upgrades and the adult equipment: none yet
    return row != EQ_SHIELD || p->has_shield;
}

// KaleidoScope_DrawItemSelect's cursor rule: moving left or right looks along
// the row for the next item; up and down along the column.
static void move_item_cursor(int dx, int dy, const Player *p)
{
    int x = cursor[PAGE_ITEM] % ITEM_COLS, y = cursor[PAGE_ITEM] / ITEM_COLS;
    for (int n = 0; n < ITEM_COLS * ITEM_ROWS; n++) {
        x += dx;
        y += dy;
        if (x < 0 || x >= ITEM_COLS || y < 0 || y >= ITEM_ROWS) return;
        if (item_owned(y * ITEM_COLS + x, p)) {
            cursor[PAGE_ITEM] = y * ITEM_COLS + x;
            return;
        }
    }
}

static void move_equip_cursor(int dx, int dy, const Player *p)
{
    int x = cursor[PAGE_EQUIP] % 4, y = cursor[PAGE_EQUIP] / 4;
    for (int n = 0; n < 4; n++) {
        x += dx;
        y += dy;
        if (x < 0 || x > 3 || y < 0 || y > 3) return;
        if (equip_owned(y, x, p)) {
            cursor[PAGE_EQUIP] = y * 4 + x;
            return;
        }
    }
}

static void handle_input(Player *p, u16 held, u16 down)
{
    if (down & KEY_START) {
        // Close: the pages fold away (PAUSE_STATE_CLOSING).
        sfx_play(SFX_MENU_CLOSE, 110, 64);
        state = ST_CLOSING;
        return;
    }
    if (down & KEY_R) { setup_switch(1); return; }
    if (down & KEY_L) { setup_switch(-1); return; }

    // The D-pad, with the stick's repeat delays.
    int dx = 0, dy = 0;
    const u16 dirs = KEY_LEFT | KEY_RIGHT | KEY_UP | KEY_DOWN;
    u16 pressed = down & dirs;
    if (held & dirs) {
        if (pressed) repeat_timer = 10;
        else if (--repeat_timer <= 0) { pressed = held & dirs; repeat_timer = 4; }
    }
    if (pressed & KEY_LEFT) dx = -1;
    if (pressed & KEY_RIGHT) dx = 1;
    if (pressed & KEY_UP) dy = -1;
    if (pressed & KEY_DOWN) dy = 1;

    if (page == PAGE_ITEM) {
        const int before = cursor[PAGE_ITEM];
        if (dx || dy) move_item_cursor(dx, dy, p);
        if (cursor[PAGE_ITEM] != before) sfx_play(SFX_CURSOR, 100, 64);
        // A C button (here X) puts the item under the cursor on it.
        const int item = item_slots[cursor[PAGE_ITEM]];
        if ((down & KEY_X) && item >= 0 && p->have[item]) {
            p->item = (PlayerItem)item;
            sfx_play(SFX_DECIDE, 110, 64);
        }
    } else if (page == PAGE_EQUIP) {
        const int before = cursor[PAGE_EQUIP];
        if (dx || dy) move_equip_cursor(dx, dy, p);
        if (cursor[PAGE_EQUIP] != before) sfx_play(SFX_CURSOR, 100, 64);
    }
}

int pause_update(Player *p, u16 held, u16 down)
{
    if (state == ST_OFF) return 0;
    tick++;
    if (state == ST_CAPTURE) {
        // Wait for the capture, then swap the textures.
        if (captured && (REG_DISPCAPCNT & DCAP_ENABLE)) return 1;
        scene_show_still(captured);
        game_textures_unload();
        glLockVRAMBank(VRAM_C);
        glLockVRAMBank(VRAM_D);
        const int ok = upload_textures();
        glUnlockVRAMBank(VRAM_C);
        glUnlockVRAMBank(VRAM_D);
        if (!ok) {
            failed = 1;
            finish_closing();
            return 0;
        }
        cursor[PAGE_ITEM] = 0;
        cursor[PAGE_EQUIP] = 1;
        begin_opening();
        return 1;
    }
    if (state == ST_MAIN) handle_input(p, held, down);
    if (tick & 1) return 1;     // the rest runs at 30 Hz

    if (state == ST_OPENING) {
        // PAUSE_STATE_OPENING_1 / _2.
        if (pitch > 0.0f) {
            pitch -= PITCH_CLOSED / UI_ANIM_FRAMES;
            if (pitch < 0.0f) pitch = 0.0f;
        }
        alpha += 255 / (UI_ANIM_FRAMES + 8);
        if (alpha > 255) alpha = 255;
        if (step_switch()) {
            alpha = 255;
            state = ST_MAIN;
        }
    } else if (state == ST_SWITCHING) {
        if (step_switch()) state = ST_MAIN;
    } else if (state == ST_CLOSING) {
        pitch += PITCH_CLOSED / UI_ANIM_FRAMES;
        alpha -= 255 / UI_ANIM_FRAMES;
        if (alpha < 0) alpha = 0;
        if (pitch >= PITCH_CLOSED) {
            finish_closing();
            return 0;
        }
    }
    link_frame++;
    return 1;
}

// ---- Drawing -------------------------------------------------------------------------

static inline void vtx(float x, float y, float z)
{
    glVertex3v16(floattov16(x * U), floattov16(y * U), floattov16(z * U));
}

// A textured quad, top-left (x, y), going right and down, in page units. The
// texture's used image is stretched over it.
static void quad(int tex, float x, float y, float w, float h, float z, u8 r, u8 g, u8 b)
{
    const PauseTexture *t = &pause_textures[tex];
    glBindTexture(0, texture_names[tex]);
    glColor3b(r, g, b);
    const int tw = t->used_w << 4, th = t->used_h << 4;
    glBegin(GL_QUADS);
    glTexCoord2t16(0, 0); vtx(x, y, z);
    glTexCoord2t16(0, th); vtx(x, y - h, z);
    glTexCoord2t16(tw, th); vtx(x + w, y - h, z);
    glTexCoord2t16(tw, 0); vtx(x + w, y, z);
    glEnd();
}

static void poly_fmt(int a, int id)
{
    const int a5 = a >> 3;
    glPolyFmt(POLY_ALPHA(a5 < 1 ? 1 : a5) | POLY_CULL_NONE | POLY_ID(id));
}

// KaleidoScope_DrawPageSections: the 240x160 background in its three
// columns, each shaded from its left to its right edge colour.
static void draw_page_bg(int pg)
{
    poly_fmt(alpha, 1);
    const u8 (*c)[4] = page_color[pg];
    const int tex = pg == PAGE_ITEM ? PT_PAGE_ITEM : pg == PAGE_MAP ? PT_PAGE_MAP :
                    pg == PAGE_QUEST ? PT_PAGE_QUEST : PT_PAGE_EQUIP;
    for (int part = 0; part < 2; part++) {
        glBindTexture(0, texture_names[tex + part]);
        const float y0 = part ? 80 - 128 + PAGE_Y_ORIGIN_1 : 80 + PAGE_Y_ORIGIN_1;
        const float h = part ? 32 : 128;
        glBegin(GL_QUADS);
        for (int col = 0; col < 3; col++) {
            const float x0 = -120 + col * 80;
            const int u0 = (col * 80) << 4, u1 = ((col + 1) * 80) << 4, v1 = (int)h << 4;
            glColor3b(c[0][col], c[1][col], c[2][col]);
            glTexCoord2t16(u0, 0); vtx(x0, y0, 0);
            glTexCoord2t16(u0, v1); vtx(x0, y0 - h, 0);
            glColor3b(c[0][col + 1], c[1][col + 1], c[2][col + 1]);
            glTexCoord2t16(u1, v1); vtx(x0 + 80, y0 - h, 0);
            glTexCoord2t16(u1, 0); vtx(x0 + 80, y0, 0);
        }
        glEnd();
    }
}

// KaleidoScope_DrawCursor: four corner pieces around (x, y) (the slot's
// top left), sized by the offsets of KaleidoScope_UpdateCursorVtx.
static void draw_cursor(float x, float y, int tl_x, int tl_y, int right, int bottom, u8 r, u8 g, u8 b)
{
    const float cx = x + tl_x, cy = y + tl_y;
    poly_fmt(alpha, 3);
    quad(PT_CURSOR_FIRST + 0, cx, cy, 16, 16, 2, r, g, b);
    quad(PT_CURSOR_FIRST + 1, cx + right, cy, 16, 16, 2, r, g, b);
    quad(PT_CURSOR_FIRST + 2, cx, cy - bottom, 16, 16, 2, r, g, b);
    quad(PT_CURSOR_FIRST + 3, cx + right, cy - bottom, 16, 16, 2, r, g, b);
}

static float item_x(int slot) { return -ITEM_COLS * CELL / 2 + (slot % ITEM_COLS) * CELL + MARGIN; }
static float item_y(int slot) { return ITEM_ROWS * CELL / 2 - 6 - (slot / ITEM_COLS) * CELL - MARGIN + PAGE_Y_ORIGIN_1; }

// KaleidoScope_DrawAmmoCount: grey when empty, green when full.
static void draw_ammo(int slot, int ammo, int max)
{
    u8 r = 255, g = 255, b = 255;
    if (ammo == 0) r = g = b = 100;
    else if (ammo == max) { r = 120; g = 255; b = 0; }
    const float x = item_x(slot), y = item_y(slot) - 22;
    if (ammo >= 10) quad(PT_DIGIT_FIRST + ammo / 10, x, y, 8, 8, 1, r, g, b);
    quad(PT_DIGIT_FIRST + ammo % 10, x + 6, y, 8, 8, 1, r, g, b);
}

static void draw_item_page(const Player *p, int active)
{
    poly_fmt(alpha, 2);
    for (int s = 0; s < ITEM_COLS * ITEM_ROWS; s++) {
        const int item = item_slots[s];
        if (item < 0 || !p->have[item]) continue;
        // The item under the cursor is drawn a little larger.
        const int big = active && cursor[PAGE_ITEM] == s ? 2 : 0;
        quad(item_icon(item), item_x(s) - big, item_y(s) + big, QUAD + 2 * big, QUAD + 2 * big, 1,
             255, 255, 255);
        if (item != ITEM_OCARINA)
            draw_ammo(s, p->ammo[item], item == ITEM_DEKU_STICK ? STICK_MAX
                                        : item == ITEM_SLINGSHOT ? SEEDS_MAX : NUT_MAX);
        if (p->item == item)    // ITEM_QUAD_GRID_SELECTED_C_*: the item on the C button
            quad(PT_OUTLINE, item_x(s) - 2, item_y(s) + 2, 32, 32, 1, 255, 255, 255);
    }
    if (active && state == ST_MAIN) {
        const int s = cursor[PAGE_ITEM];
        draw_cursor(item_x(s), item_y(s), -1, 1, 14, 14, 255, 255, 0);
    }
}

static void draw_equip_page(const Player *p, int active)
{
    poly_fmt(alpha, 2);
    for (int row = 0; row < 4; row++) {
        const float y = 4 * CELL / 2 - 6 - row * CELL - MARGIN + PAGE_Y_ORIGIN_1;
        for (int col = 0; col < 4; col++) {
            if (!equip_owned(row, col, p)) continue;
            const float x = equip_cols[col] + MARGIN;
            quad(EQUIP_ICON(row), x, y, QUAD, QUAD, 1, 255, 255, 255);
            quad(PT_OUTLINE, x - 2, y + 2, 32, 32, 1, 255, 255, 255);    // EQUIP_QUAD_SELECTED_*
        }
    }
    if (active && state == ST_MAIN) {
        const int c = cursor[PAGE_EQUIP];
        const float x = equip_cols[c % 4] + MARGIN;
        const float y = 4 * CELL / 2 - 6 - (c / 4) * CELL - MARGIN + PAGE_Y_ORIGIN_1;
        draw_cursor(x, y, -1, 1, 14, 14, 0, 50, 255);
    }
}

// Link, standing, in the 64x112 frame the game renders him into
// (EQUIP_QUAD_PLAYER: x -64..0, y 50..-62).
static void draw_equip_link(const Player *p)
{
    s16 pose[LINK_ANIM_STRIDE];
    link_model_sample(LINK_ANIM_WAIT, (link_frame * 256) % (link_model_anim_frames(LINK_ANIM_WAIT) << 8), pose);
    glPushMatrix();
    glTranslatef(-32 * U, (-62 + PAGE_Y_ORIGIN_1) * U, 8 * U);
    // Model units (4096 per DS unit) to the frame: about 100 pause units tall.
    glScalef(1.45f, 1.45f, 1.45f);
    link_model_set_damage_tint(0);
    link_model_set_root_pitch(0);
    link_model_draw(pose, 0, 0, player_link_groups(p), 1, NULL);
    glPopMatrix(1);
}

static void draw_map_page(int active)
{
    poly_fmt(alpha, 2);
    // The world map image (216x128, from y 58).
    quad(PT_WORLD_MAP, -108, 58 + PAGE_Y_ORIGIN_1, 216, 128, 1, 255, 255, 255);
    // Clouds over every area not visited yet.
    poly_fmt(alpha, 4);
    for (int i = 0; i < 16; i++) {
        const s16 *c = cloud_quads[i];
        quad(PT_CLOUD_FIRST + i, c[0], c[1] + PAGE_Y_ORIGIN_1, c[2], c[3], 2, 235, 235, 235);
    }
    // Kokiri Forest's point, pulsing, and where Link is.
    poly_fmt(alpha, 5);
    const int pulse = (tick >> 2) & 7;
    const u8 blue = (u8)(pulse < 4 ? 155 + pulse * 25 : 255 - (pulse - 4) * 25);
    quad(PT_MAP_DOT, KOKIRI_FOREST_POINT_X, KOKIRI_FOREST_POINT_Y + PAGE_Y_ORIGIN_1, 8, 8, 3, 0, 0, blue);
    quad(PT_AREA_BOX, 19, -32 + PAGE_Y_ORIGIN_1, 80, 32, 2, 255, 255, 255);
    quad(PT_CURRENT_POSITION, 28, -26 + PAGE_Y_ORIGIN_1, 64, 8, 3, 255, 255, 255);
    if (active && state == ST_MAIN)
        draw_cursor(KOKIRI_FOREST_POINT_X, KOKIRI_FOREST_POINT_Y + PAGE_Y_ORIGIN_1, -6, 6, 4, 4, 255, 255, 255);
}

// The page at its place on the box (KaleidoScope_DrawPages).
static void page_matrix(int pg)
{
    glTranslatef(page_dir_x[pg] * DEPTH_OFFSET * U, PAGE_Y_ORIGIN_2 * U, page_dir_z[pg] * DEPTH_OFFSET * U);
    glScalef(PAGE_SCALE, PAGE_SCALE, PAGE_SCALE);
    const int a = (int)(pitch / 100.0f * (16384.0f / PI));
    switch (pg) {
    case PAGE_ITEM: glRotateXi(-a); break;
    case PAGE_QUEST: glRotateXi(a); glRotateYi(16384); break;
    case PAGE_MAP: glRotateZi(-a); glRotateYi(-8192); break;
    case PAGE_EQUIP: glRotateZi(a); glRotateYi(8192); break;
    }
}

// The info panel along the bottom (UI_OVERLAY_QUAD_INFO_BG_*) with the name
// of what the cursor is on, in screen space (320x240, origin at the centre).
static void draw_info_panel(const Player *p)
{
    int name = -1;
    if (page == PAGE_ITEM && item_owned(cursor[PAGE_ITEM], p))
        name = item_name(item_slots[cursor[PAGE_ITEM]]);
    else if (page == PAGE_EQUIP && equip_owned(cursor[PAGE_EQUIP] / 4, cursor[PAGE_EQUIP] % 4, p))
        name = EQUIP_NAME(cursor[PAGE_EQUIP] / 4);
    else if (page == PAGE_MAP)
        name = PT_KOKIRI_FOREST_NAME;

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-160 * U, 160 * U, -120 * U, 120 * U, -4, 4);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    poly_fmt(alpha, 6);
    quad(PT_INFO_LEFT, -72, -76, 72, 24, 0, 200, 200, 200);
    quad(PT_INFO_RIGHT, 0, -76, 72, 24, 0, 200, 200, 200);
    if (name >= 0 && state == ST_MAIN) {
        poly_fmt(alpha, 7);
        const PauseTexture *t = &pause_textures[name];
        quad(name, -t->used_w / 2, -80, t->used_w, t->used_h, 1, 255, 255, 255);
    }
}

void pause_draw(const Player *p)
{
    if (state == ST_OFF || state == ST_CAPTURE) return;

    // The pause view (View_Init: 60 degree field of view, 4:3 like the DS),
    // looking at the centre of the box from `eye`.
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(60.0f, 256.0f / 192.0f, 10.0f * U, 40.0f);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    gluLookAt(eye_x * U, 0.0f, eye_z * U, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    glLight(0, RGB15(31, 31, 31), 0, floattov10(-0.5f), floattov10(-0.85f));
    glLight(1, RGB15(10, 10, 10), floattov10(0.6f), floattov10(0.3f), floattov10(0.7f));
    glMaterialf(GL_EMISSION, 0);

    for (int pg = 0; pg < PAGE_COUNT; pg++) {
        glPushMatrix();
        page_matrix(pg);
        draw_page_bg(pg);
        const int active = pg == page;
        if (pg == PAGE_ITEM) draw_item_page(p, active);
        else if (pg == PAGE_EQUIP) { draw_equip_page(p, active); draw_equip_link(p); }
        else if (pg == PAGE_MAP) draw_map_page(active);
        glPopMatrix(1);
    }
    glBindTexture(0, 0);
    draw_info_panel(p);
    glBindTexture(0, 0);
}

#else   // no generated pause menu

int pause_available(void) { return 0; }
int pause_active(void) { return 0; }
int pause_showing(void) { return 0; }
void pause_open(int in_room) { (void)in_room; }
int pause_update(Player *p, u16 held, u16 down) { (void)p; (void)held; (void)down; return 0; }
void pause_draw(const Player *p) { (void)p; }

#endif
