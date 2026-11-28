// SPDX-License-Identifier: CC0-1.0
//
// OOT-style player prototype for Nintendo DS/DSi.
//
// Player controls (player.c) and the camera (oot_camera.c) follow child
// Link's behaviour as documented by the ZeldaRET decompilation. They are
// independent reimplementations; no game code or assets are included. The
// optional Link model and scene are generated locally (see README).

#include <stdio.h>
#include <math.h>
#include <nds.h>
#include "skeleton.h"
#include "link_model.h"
#include "scene.h"
#include "oot_camera.h"
#include "player.h"
#include "music.h"
#include "npc.h"
#include "text.h"
#include "attention.h"
#include "hud.h"
#include "projectile.h"

#define TERRAIN_CELLS 16
#define TERRAIN_SIZE 16.0f
#define HALF_TERRAIN (TERRAIN_SIZE * 0.5f)

// Positions are kept in OOT world units. Link's model is drawn at scale 0.01
// (1 world unit = 100 model units) and model units are drawn as 4096 = 1.0
// DS unit.
#define OOT_TO_DS (100.0f / 4096.0f)
#define HALF_TERRAIN_OOT (HALF_TERRAIN / OOT_TO_DS)

// ---- Drawing ----------------------------------------------------------------

static void draw_box(float sx, float sy, float sz)
{
    const int x = floattov16(sx * 0.5f);
    const int y = floattov16(sy * 0.5f);
    const int z = floattov16(sz * 0.5f);

    glBegin(GL_QUADS);
    glVertex3v16(-x,-y,z); glVertex3v16(x,-y,z); glVertex3v16(x,y,z); glVertex3v16(-x,y,z);
    glVertex3v16(x,-y,-z); glVertex3v16(-x,-y,-z); glVertex3v16(-x,y,-z); glVertex3v16(x,y,-z);
    glVertex3v16(-x,-y,-z); glVertex3v16(-x,-y,z); glVertex3v16(-x,y,z); glVertex3v16(-x,y,-z);
    glVertex3v16(x,-y,z); glVertex3v16(x,-y,-z); glVertex3v16(x,y,-z); glVertex3v16(x,y,z);
    glVertex3v16(-x,y,z); glVertex3v16(x,y,z); glVertex3v16(x,y,-z); glVertex3v16(-x,y,-z);
    glVertex3v16(-x,-y,-z); glVertex3v16(x,-y,-z); glVertex3v16(x,-y,z); glVertex3v16(-x,-y,z);
    glEnd();
}

static void draw_terrain(void)
{
    // v16 vertex coordinates only reach +7.9998, and the terrain edge is at
    // +8.0: floattov16(8.0f) wrapped to -8.0, stretching the last row and
    // column of quads back across the whole floor where they z-fought with
    // every other cell. Draw at half size and scale up instead.
    const float cell = TERRAIN_SIZE / TERRAIN_CELLS;
    const float start = -HALF_TERRAIN;

    glPushMatrix();
    glScalef(2.0f, 1.0f, 2.0f);
    glBegin(GL_QUADS);
    for (int z = 0; z < TERRAIN_CELLS; z++) {
        for (int x = 0; x < TERRAIN_CELLS; x++) {
            if (z < 3) glColor3f(0.62f, 0.53f, 0.30f);
            else if (x > 11) glColor3f(0.28f, 0.39f, 0.19f);
            else glColor3f(0.38f, 0.58f, 0.25f);

            const int x0 = floattov16((start + x * cell) * 0.5f);
            const int x1 = floattov16((start + (x + 1) * cell) * 0.5f);
            const int z0 = floattov16((start + z * cell) * 0.5f);
            const int z1 = floattov16((start + (z + 1) * cell) * 0.5f);
            glVertex3v16(x0, 0, z0);
            glVertex3v16(x0, 0, z1);
            glVertex3v16(x1, 0, z1);
            glVertex3v16(x1, 0, z0);
        }
    }
    glEnd();
    glPopMatrix(1);
}

static void draw_placeholder(const Player *p)
{
    glPushMatrix();
    glTranslatef(p->x * OOT_TO_DS, p->y * OOT_TO_DS, p->z * OOT_TO_DS);
    glRotateY(p->shape_yaw * (360.0f / 65536.0f));

    glColor3f(0.12f, 0.42f, 0.18f);
    glPushMatrix();
    glTranslatef(0.0f, 0.62f, 0.0f);
    draw_box(0.48f, 0.72f, 0.30f);
    glPushMatrix();
    glTranslatef(0.0f, 0.48f, 0.0f);
    glColor3f(0.82f, 0.66f, 0.48f);
    draw_box(0.34f, 0.34f, 0.32f);
    glPopMatrix(1);
    glColor3f(0.12f, 0.42f, 0.18f);
    for (int side = -1; side <= 1; side += 2) {
        glPushMatrix();
        glTranslatef(side * 0.30f, 0.24f, 0.0f);
        glRotateX(side < 0 ? p->rig.left_arm : p->rig.right_arm);
        glTranslatef(0.0f, -0.20f, 0.0f);
        draw_box(0.14f, 0.40f, 0.18f);
        glPopMatrix(1);
    }
    glPopMatrix(1);

    glColor3f(0.28f, 0.20f, 0.12f);
    for (int side = -1; side <= 1; side += 2) {
        glPushMatrix();
        glTranslatef(side * 0.13f, 0.32f, 0.0f);
        glRotateX(side < 0 ? p->rig.left_leg : p->rig.right_leg);
        glTranslatef(0.0f, -0.16f, 0.0f);
        draw_box(0.16f, 0.32f, 0.20f);
        glPopMatrix(1);
    }
    glPopMatrix(1);
}

static void draw_link(const Player *p)
{
    link_model_set_damage_tint(player_damage_tint(p));
    link_model_set_root_pitch(p->swim_pitch);
    glPushMatrix();
    glTranslatef(p->x * OOT_TO_DS, (p->y + p->y_visual) * OOT_TO_DS, p->z * OOT_TO_DS);
    glRotateYi(p->shape_yaw >> 1); // libnds uses 32768 units per circle
    int eyes, mouth;
    link_model_face(p->pose, p->blink_face, &eyes, &mouth);
    link_model_draw(p->pose, eyes, mouth, player_link_groups(p), p->child_root_adjust, p->upper_rot);
    glPopMatrix(1);
}

// ---- Scenes -------------------------------------------------------------------

static void set_projection(void)
{
    float fovy, near, far;
    scene_projection(&fovy, &near, &far);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(fovy, 256.0f / 192.0f, near, far);
    glMatrixMode(GL_MODELVIEW);
}

// PLAYER_START_MODE_MOVE_FORWARD(_SLOW): Link takes a few steps in after
// arriving through a door (here 20 game frames at walking speed).
#define ARRIVAL_WALK_STEPS 60
// Scene transitions fade the top screen out and in (TRANS_TYPE_FADE_BLACK_FAST).
#define FADE_FRAMES 12

static int arrival_walk;    // 60 Hz steps of walking in left
static Attention attention; // Z-targeting
static int current_spawn;   // where Link last entered the current scene

// Put Link at spawn `spawn` of the current scene and reset the camera, lights,
// fog and projection for it. Health and items carry over; after dying
// (`revive`) Link comes back with full health, as after a Game Over.
static void place_player(Player *player, OotCamera *cam, int spawn, int revive)
{
    const Player keep = *player;
    current_spawn = spawn;
    float sx = 0.0f, sy = 0.0f, sz = 100.0f;
    s16 syaw = (s16)0x8000;                  // facing away from the camera
    int mode = 13;
    if (scene_available()) {
        scene_spawn(spawn, &sx, &sy, &sz, &syaw, &mode);
        float floor_y;
        if (scene_floor_height(sx, sz, sy + 18.0f, &floor_y))
            sy = floor_y;
        u8 ar, ag, ab;
        scene_ambient(&ar, &ag, &ab);
        link_model_set_ambient(ar, ag, ab);
        npc_set_ambient(ar, ag, ab);
        npc_set_scene(scene_current());
        const rgb sky = scene_sky_color();
        glClearColor(sky & 31, (sky >> 5) & 31, (sky >> 10) & 31, 31);
        scene_setup_fog();
    }
    set_projection();
    player_init(player, sx, sy, sz, syaw);
    if (keep.health_capacity > 0) {
        player->health_capacity = keep.health_capacity;
        player->health = revive ? keep.health_capacity : keep.health;
        for (int i = 0; i < ITEM_COUNT; i++) player->ammo[i] = keep.ammo[i];
        player->item = keep.item;
    }
    projectiles_reset();
    oot_camera_init(cam, player->x, player->y, player->z, player->shape_yaw);
    attention_reset(&attention);
    arrival_walk = (mode == 14 || mode == 15 || (mode >= 8 && mode <= 12)) ? ARRIVAL_WALK_STEPS : 0;
}

#ifdef AUTOPLAY_TEST
// Scripted input for emulator screenshots.
//   make DEFINES=-DAUTOPLAY_TEST     stand 1 s, run up 3 s, run right 1.5 s, stand
//   make DEFINES=-DAUTOPLAY_TEST=2   (Kokiri Forest) start at Link's house ladder,
//                                     climb it, slash twice, then Z-target strafe
//   make DEFINES=-DAUTOPLAY_TEST=3   slash and combo every 2 s
//   make DEFINES=-DAUTOPLAY_TEST=4   Deku Shield: guard and aim it, slash, guard and
//                                     stab, then Z-target and side-walk behind it
//   make DEFINES=-DAUTOPLAY_TEST=5   damage: test rocks from the front, blocked by the
//                                     shield, from behind, a jump attack, a block while
//                                     Z-targeting, then rocks until Link dies and revives
//   make DEFINES=-DAUTOPLAY_TEST=6   (Kokiri Forest) walk into the stream, swim, dive,
//                                     swim across and climb out on the far bank
//   make DEFINES=-DAUTOPLAY_TEST=7   items: take out a Deku Stick, swing it, put it away,
//                                     then throw Deku Nuts
static void autoplay(int frame, u16 *held, u16 *down)
{
    *down = 0;
#if AUTOPLAY_TEST == 5
    *held = 0;
    if (frame >= 150 && frame < 330) *held = KEY_R;             // guard
    if (frame == 450) *down = KEY_B;                            // draw the sword
    if (frame >= 540 && frame < 640) *held = KEY_L;             // Z-target...
    if (frame == 540 || frame == 700) *down = KEY_L;
    if (frame == 560) *down = KEY_A;                            // ...jump attack
    if (frame >= 700 && frame < 800) *held = KEY_L | (frame >= 715 ? KEY_R : 0);
#elif AUTOPLAY_TEST == 6
    *held = frame >= 60 && frame < 700 ? KEY_UP : 0;
    if (frame == 200) *down = KEY_A;                            // dive
#elif AUTOPLAY_TEST == 7
    *held = 0;
    if (frame == 60 || frame == 120 || frame == 134) *down = KEY_X;   // take out, swing, combo
    if (frame == 240) *down = KEY_A;                            // put it away
    if (frame == 300) *down = KEY_SELECT;                       // Deku Nuts
    if (frame == 360 || frame == 480) *down = KEY_X;            // throw
#elif AUTOPLAY_TEST == 2
    *held = frame <= 560 ? KEY_UP : (frame >= 700 && frame < 800) ? (KEY_L | KEY_LEFT) : 0;
    if (frame == 600 || frame == 615) *down = KEY_B;
#elif AUTOPLAY_TEST == 4
    // 1-3 s: guard, aiming up then left; 4 s: slash (draws the sword);
    // 5-6 s: guard and stab; 7-9 s: Z-target, guard and side-walk left.
    *held = 0;
    if (frame >= 60 && frame < 180) *held = KEY_R | (frame >= 90 && frame < 120 ? KEY_UP :
                                                     frame >= 140 && frame < 170 ? KEY_LEFT : 0);
    if (frame == 240) *down = KEY_B;
    if (frame >= 300 && frame < 390) *held = KEY_R;
    if (frame == 330) *down = KEY_B;
    if (frame >= 420 && frame < 560) *held = KEY_L | (frame >= 440 ? KEY_R : 0) |
                                              (frame >= 470 ? KEY_LEFT | KEY_Y : 0);
#elif AUTOPLAY_TEST == 3
    // sword: slash and combo at 2 s, then again every 2 s
    *held = 0;
    if (frame % 120 == 0 || frame % 120 == 14) *down = KEY_B;
#else
    *held = frame > 60 && frame <= 240 ? KEY_UP : frame > 240 && frame <= 330 ? KEY_RIGHT : 0;
#endif
}
#endif

int main(void)
{
    // Bottom-screen text lives in VRAM H, so banks C and D are free for the
    // pre-rendered rooms' rear-plane background (colour and depth).
    videoSetModeSub(MODE_0_2D);
    vramSetBankH(VRAM_H_SUB_BG);
    consoleInit(NULL, 0, BgType_Text4bpp, BgSize_T_256x256, 15, 0, false, true);
    videoSetMode(MODE_0_3D);
    text_init();                  // dialogue layer on the top screen (VRAM F)
    glInit();
    glEnable(GL_ANTIALIAS);
    // Textures live in VRAM banks A and B (256 KiB): Link needs ~54 KiB and
    // Kokiri Forest ~110 KiB.
    vramSetBankA(VRAM_A_TEXTURE);
    vramSetBankB(VRAM_B_TEXTURE);
    vramSetBankE(VRAM_E_TEX_PALETTE); // palettes for A5I3 textures
    glEnable(GL_TEXTURE_2D);
    const int textures_ok = link_model_init() && npc_init() && scene_init();
    glClearColor(4, 6, 12, 31);
    glClearPolyID(63);
    glClearDepth(0x7FFF);
    glViewport(0, 0, 255, 191);

    const int use_link = link_model_available();
    const int use_scene = scene_available();
    hud_init();
    projectiles_init();
    Player player = { 0 };
    OotCamera cam;
    place_player(&player, &cam, 0, 0);
#if defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 2
    if (use_scene) {   // facing Link's house ladder
        player_init(&player, -29.0f, -80.0f, 964.0f, 0);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 6
    if (use_scene) {   // on the bank of the stream, facing across it (+x)
        float fy = 0.0f;
        scene_floor_height(950.0f, -108.0f, 100.0f, &fy);
        player_init(&player, 950.0f, fy, -108.0f, 0x4000);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#endif
    int fade = 0;                 // > 0: fading out to a new scene, < 0: fading in
    int next_scene = 0, next_spawn = 0;
    int reviving = 0;             // the fade is a Game Over: come back at the entrance
    int exit_armed = 0;           // exits work once Link has stood off them
    int talk_hint = 0;            // 1: A speaks, 2: A reads a sign
    if (music_available())
        music_start();          // Kokiri Forest's theme, from the converted sequence
    int sim_step = 0;        // 60 Hz simulation steps; the camera runs on every third (20 Hz)
    int camera_recenter = 0; // L pressed since the last camera update
    int z_pressed = 0;       // L pressed since the last Z-targeting update

    int polygons = 0, vertices = 0, sent = 0;
    // Frame timing: interval between loop starts and CPU time spent per frame.
    cpuStartTiming(0);
    u32 frame_start = cpuGetTiming();
    u32 frame_us = 16715, work_us = 0;
    u32 phase_us[4] = { 0 }; // update, text, scene, Link

    // The help text never changes: print it once. Only the status lines below
    // it are rewritten, a few times a second and with integer formatting.
    consoleClear();
    printf("OOT DSi - PLAYER TEST\n");
    printf("--------------------------------");
    printf("D-PAD move  Y+D-PAD walk\n");
    printf("A: roll/climb/put sword away\n");
    printf("B: sword (press again: combo)\n");
    printf("L: Z-target  L+A+dir: side hop\n");
    printf("R: shield (D-pad aims, B stabs)\n");
    printf("L+A: jump attack (sword out)\n");
    printf("X: item  SELECT: change item\n");
    printf("Touch: test rock  START: exit\n");
    int frame_counter = 0;

    while (1) {
        swiWaitForVBlank();
        hud_flush();
        const u32 now = cpuGetTiming();
        frame_us = timerTicks2usec(now - frame_start);
        frame_start = now;
        scanKeys();
        u16 held = keysHeld();
        u16 down = keysDown();
#ifdef AUTOPLAY_TEST
        static int autoplay_frame;
        autoplay(++autoplay_frame, &held, &down);
#if AUTOPLAY_TEST == 5
        // Test rocks: 0 = from the far side of Link (his front), 0x8000 = behind.
        switch (autoplay_frame) {
        case 60: case 200: case 740: case 850: case 940: case 1030: case 1120: case 1210: case 1300:
            projectile_test_rock(&player, oot_camera_input_yaw(&cam), 0);
            break;
        case 380:   // from behind, to Link's left
            projectile_test_rock(&player, oot_camera_input_yaw(&cam), (s16)0x6000);
            break;
        }
#endif
#endif
        if (held & KEY_START) break;
        // Touching the bottom screen throws a test rock at Link from that
        // direction (the top of the screen is the far side of Link).
        if ((down & KEY_TOUCH) && fade == 0 && !text_active() && player.state != PS_DEAD) {
            touchPosition t;
            touchRead(&t);
            const s16 dir = (s16)(atan2f(-(float)(t.px - 128), (float)(96 - t.py)) * (32768.0f / 3.14159265f));
            projectile_test_rock(&player, oot_camera_input_yaw(&cam), dir);
        }

        // Fixed 60 Hz simulation steps: if the last frame took longer than one
        // vblank, catch up so speed, turning and animation stay correct.
        int steps = (int)((frame_us + 8357) / 16715);
        if (steps < 1) steps = 1;
        if (steps > 4) steps = 4;
        if (down & KEY_L) camera_recenter = z_pressed = 1;
        // Input is relative to the camera: the following camera, or a
        // pre-rendered room's fixed one.
        s16 input_yaw = oot_camera_input_yaw(&cam);
        if (scene_is_prerendered()) {
            float e[3], a[3];
            scene_fixed_camera(e, a);
            input_yaw = (s16)(atan2f(a[0] - e[0], a[2] - e[2]) * (32768.0f / 3.14159265f));
        }
        // Talking: A speaks to the character or reads the sign in front of
        // Link (instead of rolling); while a box is open Link stands still.
        int talk_id = 0;
        if (text_active()) {
            text_update(down);
            held = 0;
            down = 0;
        } else if (use_scene && fade == 0 && player.state == PS_GROUND) {
            talk_id = npc_talk_peek(player.x, player.z, player.shape_yaw);
            int is_sign = 0;
            if (!talk_id) {
                talk_id = text_sign_peek(scene_current(), player.x, player.z, player.shape_yaw);
                is_sign = talk_id != 0;
            }
            if (talk_id && (down & KEY_A)) {
                if (!is_sign) npc_talk(player.x, player.z, player.shape_yaw);
                if (text_start(talk_id)) {
                    held = 0;
                    down = 0;
                }
            }
            talk_hint = talk_id ? (is_sign ? 2 : 1) : 0;
        }
        if (fade > 0 || arrival_walk > 0) {
            // Through a doorway: Link keeps going forward while the screen
            // fades, and walks a few steps in when he arrives.
            held = KEY_UP | (fade > 0 ? 0 : KEY_Y);
            down = 0;
            input_yaw = player.shape_yaw;
        }
        // The D-pad's world direction, for the Z-targeting arrow.
        int sdx = 0, sdy = 0;
        if (held & KEY_LEFT)  sdx -= 1;
        if (held & KEY_RIGHT) sdx += 1;
        if (held & KEY_UP)    sdy += 1;
        if (held & KEY_DOWN)  sdy -= 1;
        const s16 stick_yaw = input_yaw + (s16)(atan2f((float)-sdx, (float)sdy) * (32768.0f / 3.14159265f));
        float fovy, near_z, far_z;
        scene_projection(&fovy, &near_z, &far_z);
        for (int i = 0; i < steps; i++) {
            const int game_frame = (sim_step + 1) % 3 == 0;
            if (game_frame) {
                // Z-targeting once per 20 Hz game frame (Player_UpdateZTargeting,
                // Attention_Update), not while talking or changing scenes.
                float ve[3], va[3];
                if (scene_is_prerendered()) scene_fixed_camera(ve, va);
                else for (int k = 0; k < 3; k++) { ve[k] = cam.eye[k]; va[k] = cam.at[k]; }
                attention_update(&attention, &player, scene_current(), (held & KEY_L) != 0, z_pressed,
                                 stick_yaw, sdx || sdy, ve, va, fovy,
                                 use_scene && fade == 0 && !text_active());
                z_pressed = 0;
            }
            player.ztarget = attention_player_mode(&attention, player.focus);
            player.indoors = scene_is_prerendered();
            player_update(&player, input_yaw, held, i == 0 ? down : 0,
                          use_scene, HALF_TERRAIN_OOT - 20.0f);
            if (player.throw_request) {
                projectile_throw_nut(player.throw_pos, player.shape_yaw);
                player.throw_request = 0;
            }
            projectiles_update(&player, use_scene);
            // OOT's camera runs once per 20 Hz game frame. Locked on, it keeps
            // Link and the target in view; Z with nothing targeted keeps it
            // behind Link.
            if (++sim_step % 3 == 0) {
                float target[3];
                if (attention_camera_target(&attention, target))
                    oot_camera_update_lockon(&cam, player.x, player.y, player.z, player.grounded, target,
                                             attention.focus.kind * 256 + attention.focus.index);
                else
                    oot_camera_update(&cam, player.x, player.y, player.z, player.shape_yaw,
                                      camera_recenter || player.parallel);
                camera_recenter = 0;
            }
        }
        if (arrival_walk > 0) arrival_walk -= steps;

        // Exits (Player_HandleExitsAndVoids): the floor under Link or a wall
        // he touches leads to another scene. An exit only works once Link has
        // been off it, so arriving next to one does not send him straight back.
        if (player.dead_done && fade == 0) {
            // Game Over: fade out and come back at the entrance.
            fade = FADE_FRAMES * 2;
            next_scene = scene_current();
            next_spawn = current_spawn;
            reviving = 1;
        }
        if (use_scene && fade == 0) {
            int ts, tsp;
            if (!scene_exit_at(player.x, player.y, player.z, 15.0f, 22.0f, &ts, &tsp))
                exit_armed = 1;
            else if (exit_armed && ts >= 0) {
                fade = FADE_FRAMES;
                next_scene = ts;
                next_spawn = tsp;
            }
        }
        if (fade > 0 && --fade == 0) {
            // Black: load the next scene and place Link at its spawn.
            if (reviving || scene_load(next_scene))
                place_player(&player, &cam, next_spawn, reviving);
            reviving = 0;
            exit_armed = 0;
            fade = -FADE_FRAMES;
        } else if (fade < 0) {
            fade++;
        }
        // Fades go to black; a bursting Deku Nut flashes the screen white.
        const int fade_len = reviving ? FADE_FRAMES * 2 : FADE_FRAMES;
        setBrightness(1, fade > 0 ? -16 * (fade_len - fade) / fade_len
                       : fade < 0 ? -16 * -fade / FADE_FRAMES : projectiles_flash());
        music_update(steps);
        npc_update(steps);
        const u32 t_update = cpuGetTiming();

        if (++frame_counter % 6 == 0) {
            char line[64];
            const int fps = (int)((1000000 + frame_us / 2) / (frame_us ? frame_us : 1));
            const int speed100 = (int)(player.speed * 100.0f);
#define STATUS(row, ...) do { snprintf(line, sizeof(line), __VA_ARGS__); \
                              printf("\x1b[%d;0H%-32.32s", row, line); } while (0)
            STATUS(11, "%s CPU %d.%d ms %d fps x%d", isDSiMode() ? "DSi" : "DS",
                   (int)(work_us / 1000), (int)(work_us / 100 % 10), fps, steps);
            STATUS(12, "Speed %d.%02d  Facing %d", speed100 / 100, speed100 % 100,
                   (int)((u16)player.shape_yaw * 360 / 65536));
            if (use_scene) {
                STATUS(13, "%s pos %d %d %d", scene_name(), (int)player.x, (int)player.y, (int)player.z);
                STATUS(14, "Tris sent %d  people %d/%d", sent, npc_drawn_count(), npc_active_count());
            }
            STATUS(15, "Polygons %d / 2048  %s", polygons,
                   text_active() ? "[talking]" : talk_hint == 1 ? "A: Speak" : talk_hint == 2 ? "A: Check" : "");
            STATUS(16, "Vertices %d / 6144", vertices);
            if (use_link)
                STATUS(17, "%s: %s  music %d", textures_ok ? "Link" : "TEXTURE UPLOAD FAILED",
                       player_state_name(&player), music_voices_active());
            else
                STATUS(17, "Placeholder: %s", player_state_name(&player));
            STATUS(19, "HP %d/%d  %s x%d  %s", player.health, player.health_capacity,
                   player.item == ITEM_DEKU_STICK ? "Stick" : "Nuts", player.ammo[player.item],
                   player.in_water ? "in water" : "");
            STATUS(18, "ms x10 upd %d txt %d scn %d lnk %d", (int)(phase_us[0] / 100),
                   (int)(phase_us[1] / 100), (int)(phase_us[2] / 100), (int)(phase_us[3] / 100));
#undef STATUS
        }
        const u32 t_text = cpuGetTiming();

        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        // Interpolate between the last two 20 Hz camera updates for smooth 60 fps.
        float eye[3], at[3];
        if (scene_is_prerendered()) {
            scene_fixed_camera(eye, at);             // the background's camera
        } else {
            oot_camera_view(&cam, (sim_step % 3) / 3.0f, eye, at);
            if (use_scene) scene_camera_clip(at, eye);   // keep the camera out of walls
        }
        gluLookAt(eye[0] * OOT_TO_DS, eye[1] * OOT_TO_DS, eye[2] * OOT_TO_DS,
                  at[0] * OOT_TO_DS, at[1] * OOT_TO_DS, at[2] * OOT_TO_DS,
                  0.0f, 1.0f, 0.0f);
        // Lights are set after the camera so their directions are in world space.
        if (use_scene) {
            scene_set_frame((u32)(sim_step / 3));
            scene_apply_lights();
            float fx = at[0] - eye[0], fy = at[1] - eye[1], fz = at[2] - eye[2];
            const float len = sqrtf(fx * fx + fy * fy + fz * fz);
            fx /= len; fy /= len; fz /= len;
            sent = scene_draw(eye[0], eye[1], eye[2], fx, fy, fz, OOT_TO_DS);
            if (use_link) sent += link_model_triangle_count();
        } else {
            glLight(0, RGB15(31, 31, 31), floattov10(0.25f), floattov10(-0.75f), floattov10(-0.6f));
            glLight(1, 0, 0, floattov10(-0.99f), 0);
            glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
            draw_terrain();
        }
        const u32 t_scene = cpuGetTiming();
        if (use_link)
            draw_link(&player);
        else
            draw_placeholder(&player);
        projectiles_draw(eye, OOT_TO_DS);
        if (use_scene) {
            // Townspeople last, nearest first, while polygon RAM has room.
            float fx = at[0] - eye[0], fy = at[1] - eye[1], fz = at[2] - eye[2];
            const float len = sqrtf(fx * fx + fy * fy + fz * fz);
            sent += npc_draw(eye[0], eye[1], eye[2], fx / len, fy / len, fz / len);
            // The arrow over the next target and the lock-on reticle.
            attention_draw(&attention, eye, at, fovy, near_z);
        }
        text_draw_box();
        hud_update(&player, fade == 0 && !player.dead_done);
        const u32 t_end = cpuGetTiming();
        work_us = timerTicks2usec(t_end - frame_start);
        phase_us[0] = timerTicks2usec(t_update - frame_start);
        phase_us[1] = timerTicks2usec(t_text - t_update);
        phase_us[2] = timerTicks2usec(t_scene - t_text);
        phase_us[3] = timerTicks2usec(t_end - t_scene);
        // Polygon/vertex RAM use this frame (the DS caps them at 2048/6144).
        glGetInt(GL_GET_POLYGON_RAM_COUNT, &polygons);
        glGetInt(GL_GET_VERTEX_RAM_COUNT, &vertices);
        // W-buffering gives better depth precision for the 3D scene. The
        // pre-rendered rooms' background depth is in Z-buffer form.
        glFlush(scene_is_prerendered() ? 0 : GL_WBUFFERING);
    }

    return 0;
}
