// SPDX-License-Identifier: CC0-1.0
// Heads-up display. See hud.h.
#include <string.h>
#include "hud.h"

#if __has_include("hud_model.h")
#include "hud_model.h"
#define HUD_PRESENT 1
#else
#define HUD_PRESENT 0
#endif

#if HUD_PRESENT

enum { HEART_FULL, HEART_3Q, HEART_HALF, HEART_1Q, HEART_EMPTY, HEART_KINDS };
enum {                  // OAM entries: lower ones are drawn in front
    OAM_HEARTS = 0,     // up to 20
    OAM_DIGITS = 20,    // two
    OAM_ICON = 22,
    OAM_BUTTON = 23,
};
enum { AFFINE_HEART, AFFINE_ICON };

// The game's 320x240 layout scaled to 256x192: hearts 10 apart from (30, 26)
// at about 10 px (here 16x16 sprites shrunk to 11 px), ten to a row.
#define HEART_X 6
#define HEART_Y 4
#define HEART_STEP 11
#define HEART_SCALE (256 * 16 / 11)
// The X button where the game's C-right button is.
#define BUTTON_X 216
#define BUTTON_Y 4
#define ICON_SCALE (256 * 32 / 24)

static u16 *heart_gfx[HEART_KINDS];
static u16 *digit_gfx[10];
static u16 *button_gfx;
static u16 *icon_gfx[ITEM_COUNT];
static int ready;

static u16 *upload(SpriteSize size, const u16 *pixels, int count)
{
    u16 *gfx = oamAllocateGfx(&oamMain, size, SpriteColorFormat_Bmp);
    if (gfx) dmaCopy(pixels, gfx, count * 2);
    return gfx;
}

void hud_init(void)
{
    vramSetBankG(VRAM_G_MAIN_SPRITE);
    oamInit(&oamMain, SpriteMapping_Bmp_1D_128, false);
    for (int i = 0; i < HEART_KINDS; i++)
        heart_gfx[i] = upload(SpriteSize_16x16, hud_hearts[i], 16 * 16);
    for (int i = 0; i < 10; i++)
        digit_gfx[i] = upload(SpriteSize_8x8, hud_digits[i], 8 * 8);
    button_gfx = upload(SpriteSize_32x32, hud_button[0], 32 * 32);
    for (int i = 0; i < ITEM_COUNT; i++)
        icon_gfx[i] = upload(SpriteSize_32x32, hud_icons[i], 32 * 32);
    oamRotateScale(&oamMain, AFFINE_HEART, 0, HEART_SCALE, HEART_SCALE);
    oamRotateScale(&oamMain, AFFINE_ICON, 0, ICON_SCALE, ICON_SCALE);
    ready = 1;
}

static void sprite(int id, int x, int y, SpriteSize size, u16 *gfx, int affine, int alpha)
{
    oamSet(&oamMain, id, x, y, 0, alpha, size, SpriteColorFormat_Bmp, gfx, affine, false, false, false,
           false, false);
}

void hud_update(const Player *p, int visible)
{
    if (!ready) return;
    oamClear(&oamMain, 0, 0);
    if (!visible) return;

    // Interface_DrawLifeMeter: full hearts, then the partly full one (more
    // than 10/16: three quarters, more than 5: half, else a quarter), then
    // empty ones.
    const int hearts = p->health_capacity / 16;
    for (int i = 0; i < hearts && i < 20; i++) {
        const int left = p->health - i * 16;
        int kind;
        if (left >= 16) kind = HEART_FULL;
        else if (left <= 0) kind = HEART_EMPTY;
        else kind = left > 10 ? HEART_3Q : left > 5 ? HEART_HALF : HEART_1Q;
        sprite(OAM_HEARTS + i, HEART_X + (i % 10) * HEART_STEP, HEART_Y + (i / 10) * HEART_STEP,
               SpriteSize_16x16, heart_gfx[kind], AFFINE_HEART, 15);
    }

    // The item button: its background, the icon, and the count.
    sprite(OAM_BUTTON, BUTTON_X, BUTTON_Y, SpriteSize_32x32, button_gfx, -1, 10);
    const int ammo = p->ammo[p->item];
    // Interface_DrawItemButtons: an item with none left is drawn dimmed.
    sprite(OAM_ICON, BUTTON_X, BUTTON_Y, SpriteSize_32x32, icon_gfx[p->item], AFFINE_ICON, ammo ? 15 : 6);
    if (p->item == ITEM_OCARINA) return;    // no count
    const int tens = ammo / 10, ones = ammo % 10;
    int x = BUTTON_X + 6;
    if (tens) {
        sprite(OAM_DIGITS, x, BUTTON_Y + 22, SpriteSize_8x8, digit_gfx[tens], -1, 15);
        x += 6;
    }
    sprite(OAM_DIGITS + 1, x, BUTTON_Y + 22, SpriteSize_8x8, digit_gfx[ones], -1, 15);
}

void hud_flush(void)
{
    if (ready) oamUpdate(&oamMain);
}

const u16 *hud_nut_texture(void) { return hud_nut[0]; }

#else

void hud_init(void) {}
void hud_update(const Player *p, int visible) { (void)p; (void)visible; }
void hud_flush(void) {}
const u16 *hud_nut_texture(void) { return NULL; }

#endif
