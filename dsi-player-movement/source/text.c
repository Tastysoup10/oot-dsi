// SPDX-License-Identifier: CC0-1.0
// Dialogue text box. See text.h; the message encoding is described in
// scripts/convert_text.py.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "text.h"
#include "sfx.h"
#include "scene.h"

#if __has_include("text_model.h")
#include "text_model.h"
#define TEXT_PRESENT 1
#else
#define TEXT_PRESENT 0
#endif

#if TEXT_PRESENT

#define COLS 30          // text columns (the box spans 1..30 of 32)
#define ROWS 4           // lines per box
#define TOP_ROW 18       // first text row on the top screen
#define CHARS_PER_FRAME 1

enum { END_WAIT, END_DELAY, END_FADE, END_CLOSE, END_NEXT, END_CHOICE };

typedef struct {
    char ch[ROWS][COLS + 1];
    u8 color[ROWS][COLS];
    u8 quick[ROWS][COLS];
    int lines;
    int total;           // characters in the box
} Box;

static PrintConsole top_console;
static const u8 *msg_start, *cursor;     // current message and read position
static Box box;
static int box_type;
static int end_kind, end_arg;            // how the current box ends
static int shown;                        // characters revealed
static int timer, blink;
static int choice, choice_count;
static int active, dirty;

int text_available(void) { return 1; }
int text_active(void) { return active; }

void text_init(void)
{
    vramSetBankF(VRAM_F_MAIN_BG_0x06000000);
    // BG1 text in front of the 3D layer (BG0). consoleInit makes the new
    // console current: keep the bottom screen's console and switch back.
    PrintConsole *bottom = consoleSelect(&top_console);
    consoleInit(&top_console, 1, BgType_Text4bpp, BgSize_T_256x256, 7, 0, true, true);
    bgSetPriority(0, 1);
    bgSetPriority(top_console.bgId, 0);
    consoleSelect(bottom);
}

static const TextMessage *find(int id)
{
    int lo = 0, hi = TEXT_MESSAGE_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (text_messages[mid].id == id) return &text_messages[mid];
        if (text_messages[mid].id < id) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

// Lay out the next box from `cursor`: wrap words at COLS, stop at a box
// break, the end, or after ROWS lines (the rest continues in another box).
static void layout_box(void)
{
    memset(&box, 0, sizeof(box));
    int row = 0, col = 0, color = 0, quick = 0;
    int word_start = -1;                 // column where the current word began
    end_kind = END_CLOSE;
    end_arg = 0;
    choice_count = 0;
    for (;;) {
        const u8 c = *cursor;
        if (c == 0) { end_kind = END_CLOSE; break; }
        cursor++;
        if (c == 0x01) { end_kind = END_WAIT; break; }
        if (c == 0x02) { color = *cursor++; continue; }
        if (c == 0x04 || c == 0x05) { choice_count = c == 0x04 ? 2 : 3; continue; }
        if (c == 0x06) {
            end_kind = END_NEXT;
            end_arg = (cursor[0] << 8) | cursor[1];
            cursor += 2;
            break;
        }
        if (c == 0x07) { end_kind = END_DELAY; end_arg = *cursor++; break; }
        if (c == 0x08) { end_kind = END_FADE; end_arg = *cursor++; continue; }
        if (c == 0x09) { quick = 1; continue; }
        if (c == 0x0B) { quick = 0; continue; }
        if (c == 0x0C) { end_kind = END_CLOSE; break; }
        if (c == 0x0A) {
            row++;
            col = 0;
            word_start = -1;
            if (row >= ROWS) { end_kind = END_WAIT; break; }
            continue;
        }
        if (col >= COLS) {
            // Wrap: move the current word to the next line.
            if (row + 1 >= ROWS) {
                cursor--;               // continue this character in a new box
                if (word_start > 0) {
                    // Give the unfinished word back as well.
                    const int back = col - word_start;
                    cursor -= back;
                    for (int k = word_start; k < COLS; k++) box.ch[row][k] = ' ';
                }
                end_kind = END_WAIT;
                break;
            }
            if (word_start > 0 && c != ' ') {
                const int len = col - word_start;
                for (int k = 0; k < len; k++) {
                    box.ch[row + 1][k] = box.ch[row][word_start + k];
                    box.color[row + 1][k] = box.color[row][word_start + k];
                    box.quick[row + 1][k] = box.quick[row][word_start + k];
                    box.ch[row][word_start + k] = ' ';
                }
                col = len;
            } else {
                col = 0;
            }
            row++;
            word_start = col > 0 ? 0 : -1;
            if (c == ' ') continue;
        }
        if (c == ' ') word_start = -1;
        else if (word_start < 0) word_start = col;
        box.ch[row][col] = (char)c;
        box.color[row][col] = (u8)color;
        box.quick[row][col] = (u8)quick;
        col++;
    }
    box.lines = col > 0 || row == 0 ? row + 1 : row;
    if (box.lines > ROWS) box.lines = ROWS;
    for (int r = 0; r < ROWS; r++)
        for (int k = 0; k < COLS; k++)
            if (box.ch[r][k] == 0) box.ch[r][k] = ' ';
    box.total = box.lines * COLS;
    // Quick text and spaces are revealed at once: start past any leading run.
    shown = 0;
    timer = 0;
    choice = 0;
    dirty = 1;
}

static void open_message(const TextMessage *m)
{
    msg_start = &text_data[m->offset];
    cursor = msg_start;
    box_type = m->box;
    layout_box();
}

int text_start(int id)
{
    const TextMessage *m = find(id);
    if (!m) return 0;
    active = 1;
    open_message(m);
    return 1;
}

static void close_box(void)
{
    active = 0;
    PrintConsole *old = consoleSelect(&top_console);
    consoleClear();
    consoleSelect(old);
}

static void render(void)
{
    static const int ansi[8] = { 37, 31, 32, 34, 36, 35, 33, 30 };
    PrintConsole *old = consoleSelect(&top_console);
    int n = 0;
    for (int r = 0; r < ROWS; r++) {
        printf("\x1b[%d;1H", TOP_ROW + r);
        int last = -1;
        for (int k = 0; k < COLS; k++, n++) {
            const char c = n < shown ? box.ch[r][k] : ' ';
            if (box.color[r][k] != last) {
                last = box.color[r][k];
                printf("\x1b[%d;1m", ansi[last & 7]);
            }
            putchar(c);
        }
    }
    // Choice cursor on the option lines (the box's last lines).
    for (int r = 0; r < ROWS; r++) {
        const int first_option = box.lines - choice_count;
        const int is_option = choice_count && r >= first_option && r < box.lines;
        printf("\x1b[%d;0H\x1b[37;1m%c", TOP_ROW + r,
               is_option && shown >= box.total && r - first_option == choice ? '>' : ' ');
    }
    // Continue / end marker.
    const int waiting = shown >= box.total && (end_kind == END_WAIT || end_kind == END_NEXT ||
                                               end_kind == END_CLOSE) && !choice_count;
    const char mark = end_kind == END_CLOSE ? '#' : 'v';
    printf("\x1b[%d;30H\x1b[32;1m%c\x1b[37;1m", TOP_ROW + ROWS, waiting && (blink & 16) ? mark : ' ');
    consoleSelect(old);
}

static void advance(void)
{
    if (end_kind == END_NEXT) {
        const TextMessage *m = find(end_arg);
        if (m) { open_message(m); return; }
        close_box();
        return;
    }
    if (end_kind == END_CLOSE || end_kind == END_FADE || *cursor == 0) {
        close_box();
        return;
    }
    layout_box();
}

void text_update(u16 down)
{
    if (!active) return;
    blink++;
    if (shown < box.total) {
        if (down & (KEY_A | KEY_B)) {
            shown = box.total;
        } else {
            // Type out; quick-text and blank cells appear at once.
            for (int k = 0; k < CHARS_PER_FRAME && shown < box.total; k++) {
                shown++;
                while (shown < box.total) {
                    const int r = shown / COLS, c = shown % COLS;
                    if (!box.quick[r][c] && box.ch[r][c] != ' ') break;
                    shown++;
                }
            }
        }
        dirty = 1;
    } else if (choice_count) {
        if (down & KEY_UP) { choice = (choice + choice_count - 1) % choice_count; dirty = 1; sfx_play(SFX_CURSOR, 100, 64); }
        if (down & KEY_DOWN) { choice = (choice + 1) % choice_count; dirty = 1; sfx_play(SFX_CURSOR, 100, 64); }
        if (down & KEY_A) { sfx_play(SFX_DECIDE, 110, 64); close_box(); return; }   // the speaker's reaction is not handled yet
    } else if (end_kind == END_DELAY || end_kind == END_FADE) {
        if (++timer >= end_arg * 3) advance();       // 20 Hz frames
    } else if (down & (KEY_A | KEY_B)) {
        sfx_play(SFX_MESSAGE, 100, 64);     // NA_SE_SY_MESSAGE_PASS
        advance();
    }
    if (!active) return;
    if (dirty || (blink & 15) == 0) {
        render();
        dirty = 0;
    }
}

void text_draw_box(void)
{
    if (!active) return;
    static const rgb colors[3] = { RGB15(0, 0, 0), RGB15(14, 9, 4), RGB15(0, 3, 12) };
    // A quad just beyond the scene's near plane, in the scene's own
    // projection: it is nearer than anything in the world, and it writes its
    // depth even though it is translucent, so translucent surfaces drawn
    // after it (the paths) cannot appear on top of it.
    float fovy, near, far;
    scene_projection(&fovy, &near, &far);
    const float d = near * 1.05f;
    const float hh = d * tanf(fovy * (3.14159265f / 360.0f));
    const float hw = hh * (256.0f / 192.0f);
    const float px0 = 4.0f, px1 = 252.0f;
    const float py0 = TOP_ROW * 8 - 6, py1 = (TOP_ROW + ROWS) * 8 + 10;
    const float x0 = (px0 / 128.0f - 1.0f) * hw, x1 = (px1 / 128.0f - 1.0f) * hw;
    const float y0 = (1.0f - py0 / 96.0f) * hh, y1 = (1.0f - py1 / 96.0f) * hh;
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glBindTexture(0, 0);
    glPolyFmt(POLY_ALPHA(box_type == 1 ? 26 : 18) | POLY_CULL_NONE | POLY_ID(62) | POLY_TRANS_SET_DEPTH);
    glColor(colors[box_type < 3 ? box_type : 0]);
    glBegin(GL_QUADS);
    glVertex3f(x0, y0, -d);
    glVertex3f(x0, y1, -d);
    glVertex3f(x1, y1, -d);
    glVertex3f(x1, y0, -d);
    glEnd();
    glPopMatrix(1);
}

int text_sign_peek(int scene, float x, float z, s16 facing)
{
    for (int i = 0; i < TEXT_SIGN_COUNT; i++) {
        const TextSign *s = &text_signs[i];
        if (s->scene != scene) continue;
        const float dx = s->x - x, dz = s->z - z;
        const float dist = sqrtf(dx * dx + dz * dz);
        if (dist > 60.0f || dist < 1.0f) continue;
        // Link faces the sign...
        const s16 to_sign = (s16)(atan2f(dx, dz) * (32768.0f / 3.14159265f));
        const s16 diff = (s16)(to_sign - facing);
        if (diff > 0x2800 || diff < -0x2800) continue;
        // ...from its front.
        const float fx = sinf(s->yaw * (3.14159265f / 32768.0f)), fz = cosf(s->yaw * (3.14159265f / 32768.0f));
        if (-(dx * fx + dz * fz) < 0.0f) continue;
        return s->message;
    }
    return 0;
}

int text_sign_attention_get(int scene, int i, float *x, float *y, float *z, float *focus_y)
{
    for (int k = 0; k < TEXT_SIGN_COUNT; k++) {
        const TextSign *s = &text_signs[k];
        if (s->scene != scene) continue;
        if (i-- > 0) continue;
        *x = s->x;
        *y = s->y;
        *z = s->z;
        *focus_y = s->y + 44.0f;    // EnKanban: focus.pos.y += 44
        return 1;
    }
    return 0;
}

#else  // no generated text

int text_available(void) { return 0; }
void text_init(void) {}
int text_start(int id) { (void)id; return 0; }
int text_active(void) { return 0; }
void text_update(u16 down) { (void)down; }
void text_draw_box(void) {}
int text_sign_peek(int scene, float x, float z, s16 facing)
{
    (void)scene; (void)x; (void)z; (void)facing;
    return 0;
}
int text_sign_attention_get(int scene, int i, float *x, float *y, float *z, float *focus_y)
{
    (void)scene; (void)i; (void)x; (void)y; (void)z; (void)focus_y;
    return 0;
}

#endif
