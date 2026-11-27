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
    glPushMatrix();
    glTranslatef(p->x * OOT_TO_DS, (p->y + p->y_visual) * OOT_TO_DS, p->z * OOT_TO_DS);
    glRotateYi(p->shape_yaw >> 1); // libnds uses 32768 units per circle
    int eyes, mouth;
    link_model_face(p->pose, p->blink_face, &eyes, &mouth);
    link_model_draw(p->pose, eyes, mouth, player_link_groups(p), p->child_root_adjust);
    glPopMatrix(1);
}

#ifdef AUTOPLAY_TEST
// Scripted input for emulator screenshots.
//   make DEFINES=-DAUTOPLAY_TEST     stand 1 s, run up 3 s, run right 1.5 s, stand
//   make DEFINES=-DAUTOPLAY_TEST=2   (Kokiri Forest) start at Link's house ladder,
//                                     climb it, slash twice, then Z-target strafe
//   make DEFINES=-DAUTOPLAY_TEST=3   slash and combo every 2 s
static void autoplay(int frame, u16 *held, u16 *down)
{
    *down = 0;
#if AUTOPLAY_TEST == 2
    *held = frame <= 560 ? KEY_UP : (frame >= 700 && frame < 800) ? (KEY_L | KEY_LEFT) : 0;
    if (frame == 600 || frame == 615) *down = KEY_B;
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
    consoleDemoInit();
    videoSetMode(MODE_0_3D);
    glInit();
    glEnable(GL_ANTIALIAS);
    // Textures live in VRAM banks A and B (256 KiB): Link needs ~54 KiB and
    // Kokiri Forest ~110 KiB.
    vramSetBankA(VRAM_A_TEXTURE);
    vramSetBankB(VRAM_B_TEXTURE);
    vramSetBankE(VRAM_E_TEX_PALETTE); // palettes for A5I3 textures
    glEnable(GL_TEXTURE_2D);
    const int textures_ok = link_model_init() && scene_init();
    glClearColor(4, 6, 12, 31);
    glClearPolyID(63);
    glClearDepth(0x7FFF);
    glViewport(0, 0, 255, 191);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    // Far plane: about 5800 world units, the zFar of OOT's outdoor scenes.
    gluPerspective(60.0f, 256.0f / 192.0f, 0.1f, 145.0f);
    glMatrixMode(GL_MODELVIEW);

    const int use_link = link_model_available();
    const int use_scene = scene_available();
    Player player;
    float sx = 0.0f, sy = 0.0f, sz = 100.0f;
    s16 syaw = (s16)0x8000;                  // facing away from the camera
    if (use_scene) {
        scene_spawn(&sx, &sy, &sz, &syaw);
        float floor_y;
        if (scene_floor_height(sx, sz, sy + 18.0f, &floor_y))
            sy = floor_y;
        u8 ar, ag, ab;
        scene_ambient(&ar, &ag, &ab);
        link_model_set_ambient(ar, ag, ab);
        const rgb sky = scene_sky_color();
        glClearColor(sky & 31, (sky >> 5) & 31, (sky >> 10) & 31, 31);
        scene_setup_fog();
    }
#if defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 2
    if (use_scene) { sx = -29.0f; sy = -80.0f; sz = 964.0f; syaw = 0; }  // facing Link's house ladder
#endif
    player_init(&player, sx, sy, sz, syaw);
    OotCamera cam;
    oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    if (music_available())
        music_start();          // Kokiri Forest's theme, from the converted sequence
    int sim_step = 0;        // 60 Hz simulation steps; the camera runs on every third (20 Hz)
    int camera_recenter = 0; // L pressed since the last camera update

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
    printf("A: roll (moving) / climb ledge\n");
    printf("B: sword (press again: combo)\n");
    printf("L: Z-target (hold) / center cam\n");
    printf("START: exit\n");
    int frame_counter = 0;

    while (1) {
        swiWaitForVBlank();
        const u32 now = cpuGetTiming();
        frame_us = timerTicks2usec(now - frame_start);
        frame_start = now;
        scanKeys();
        u16 held = keysHeld();
        u16 down = keysDown();
#ifdef AUTOPLAY_TEST
        static int autoplay_frame;
        autoplay(++autoplay_frame, &held, &down);
#endif
        if (held & KEY_START) break;

        // Fixed 60 Hz simulation steps: if the last frame took longer than one
        // vblank, catch up so speed, turning and animation stay correct.
        int steps = (int)((frame_us + 8357) / 16715);
        if (steps < 1) steps = 1;
        if (steps > 4) steps = 4;
        if (down & KEY_L) camera_recenter = 1;
        for (int i = 0; i < steps; i++) {
            player_update(&player, oot_camera_input_yaw(&cam), held, i == 0 ? down : 0,
                          use_scene, HALF_TERRAIN_OOT - 20.0f);
            // OOT's camera runs once per 20 Hz game frame. While Z-targeting
            // it stays behind Link.
            if (++sim_step % 3 == 0) {
                oot_camera_update(&cam, player.x, player.y, player.z, player.shape_yaw,
                                  camera_recenter || player.parallel);
                camera_recenter = 0;
            }
        }
        music_update(steps);
        const u32 t_update = cpuGetTiming();

        if (++frame_counter % 6 == 0) {
            char line[64];
            const int fps = (int)((1000000 + frame_us / 2) / (frame_us ? frame_us : 1));
            const int speed100 = (int)(player.speed * 100.0f);
#define STATUS(row, ...) do { snprintf(line, sizeof(line), __VA_ARGS__); \
                              printf("\x1b[%d;0H%-32s", row, line); } while (0)
            STATUS(8, "%s CPU %d.%d ms %d fps x%d", isDSiMode() ? "DSi" : "DS",
                   (int)(work_us / 1000), (int)(work_us / 100 % 10), fps, steps);
            STATUS(9, "Speed %d.%02d  Facing %d", speed100 / 100, speed100 % 100,
                   (int)((u16)player.shape_yaw * 360 / 65536));
            if (use_scene) {
                STATUS(10, "%s pos %d %d %d", scene_name(), (int)player.x, (int)player.y, (int)player.z);
                STATUS(11, "Tris sent %d of %d", sent,
                       scene_triangle_count() + (use_link ? link_model_triangle_count() : 0));
            }
            STATUS(12, "Polygons %d / 2048", polygons);
            STATUS(13, "Vertices %d / 6144", vertices);
            if (use_link)
                STATUS(14, "%s: %s  music %d", textures_ok ? "Link" : "TEXTURE UPLOAD FAILED",
                       player_state_name(&player), music_voices_active());
            else
                STATUS(14, "Placeholder: %s", player_state_name(&player));
            STATUS(15, "ms x10 upd %d txt %d scn %d lnk %d", (int)(phase_us[0] / 100),
                   (int)(phase_us[1] / 100), (int)(phase_us[2] / 100), (int)(phase_us[3] / 100));
#undef STATUS
        }
        const u32 t_text = cpuGetTiming();

        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        // Interpolate between the last two 20 Hz camera updates for smooth 60 fps.
        float eye[3], at[3];
        oot_camera_view(&cam, (sim_step % 3) / 3.0f, eye, at);
        if (use_scene) scene_camera_clip(at, eye);   // keep the camera out of walls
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
        const u32 t_end = cpuGetTiming();
        work_us = timerTicks2usec(t_end - frame_start);
        phase_us[0] = timerTicks2usec(t_update - frame_start);
        phase_us[1] = timerTicks2usec(t_text - t_update);
        phase_us[2] = timerTicks2usec(t_scene - t_text);
        phase_us[3] = timerTicks2usec(t_end - t_scene);
        // Polygon/vertex RAM use this frame (the DS caps them at 2048/6144).
        glGetInt(GL_GET_POLYGON_RAM_COUNT, &polygons);
        glGetInt(GL_GET_VERTEX_RAM_COUNT, &vertices);
        // W-buffering gives better depth precision for this 3D scene.
        glFlush(GL_WBUFFERING);
    }

    return 0;
}
