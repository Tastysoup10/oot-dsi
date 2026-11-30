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
#include <string.h>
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
#include "enemy.h"
#include "foe.h"
#include "pause.h"
#include "ocarina.h"
#include "dungeon.h"
#include "boss.h"
#include "sfx.h"
#include "fx.h"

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

// A scene's music (SCENE_CMD_SOUND_SETTINGS): Inside the Deku Tree in the
// dungeon, Kokiri Forest's theme everywhere else converted.
static int scene_song_of(int index)
{
    // Gohma's chamber is silent until she drops (her theme starts then).
    if (strcmp(scene_name_of(index), "ydan_boss") == 0) return MUSIC_SONG_NONE;
    return strcmp(scene_name_of(index), "ydan") == 0 ? MUSIC_SONG_DEKU_TREE : MUSIC_SONG_KOKIRI_FOREST;
}
static int scene_song(void) { return scene_song_of(scene_current()); }

// Change scene. The song changes first, so the old one's samples are freed
// before the new scene is read (memory is tight in DS mode).
static int enter_scene(int index)
{
    if (music_available()) music_play(scene_song_of(index));
    return scene_load(index);
}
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
        enemy_set_ambient(ar, ag, ab);
        enemy_set_scene(scene_current());
        boss_set_ambient(ar, ag, ab);
        boss_set_scene(scene_current());
        fx_clear();
        dungeon_set_scene(scene_current());
        if (music_available()) music_play(scene_song());
        const rgb sky = scene_sky_color();
        glClearColor(sky & 31, (sky >> 5) & 31, (sky >> 10) & 31, 31);
        scene_setup_fog();
    }
    set_projection();
    player_init(player, sx, sy, sz, syaw);
    if (keep.health_capacity > 0) {
        player->health_capacity = keep.health_capacity;
        player->health = revive ? keep.health_capacity : keep.health;
        for (int i = 0; i < ITEM_COUNT; i++) {
            player->ammo[i] = keep.ammo[i];
            player->have[i] = keep.have[i];
        }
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
//   make DEFINES=-DAUTOPLAY_TEST=12  the Deku Tree: open the second floor's door and go through
//   make DEFINES=-DAUTOPLAY_TEST=13  the Deku Tree: light a Deku Stick at a torch; with a burning
//                                     one, light an unlit torch (AUTOPLAY_SUB=1)
//   make DEFINES=-DAUTOPLAY_TEST=14  the Deku Tree: burn the web over the basement door, go through
//   make DEFINES=-DAUTOPLAY_TEST=15  the Deku Tree: drop from the third floor through the web
//   make DEFINES=-DAUTOPLAY_TEST=17  the Deku Tree: open the Slingshot's chest, read its text,
//                                     put it on X, aim and shoot
//   make DEFINES=-DAUTOPLAY_TEST=18  the Deku Tree: shoot the eye switch over the barred door
//                                     in room 4, then go through the door
//   make DEFINES=-DAUTOPLAY_TEST=19  the Deku Tree: step on the basement's floor switch (it lights
//                                     the torch that burns the web); AUTOPLAY_SUB=1: open the chest there
//   make DEFINES=-DAUTOPLAY_TEST=20  Kokiri Forest: run off Link's porch and measure the jump
//   make DEFINES=-DAUTOPLAY_TEST=23  the Deku Tree: ride room 2's falling platform down; then shoot
//                                     down the ladder above (AUTOPLAY_SUB=1)
//   make DEFINES=-DAUTOPLAY_TEST=24  the Deku Tree: the compass room's switch raises the platforms
//   make DEFINES=-DAUTOPLAY_TEST=25  the Deku Tree: room 5's sliding platform, spiked log and push block
//   make DEFINES=-DAUTOPLAY_TEST=26  the Deku Tree: push the basement's block off its ledge
//   make DEFINES=-DAUTOPLAY_TEST=27  the Deku Tree: fight a Deku Baba in the main hall
//   make DEFINES=-DAUTOPLAY_TEST=28  the Deku Tree: room 5's Skulltula drops; strike its back
//   make DEFINES=-DAUTOPLAY_TEST=29  the Deku Tree: a Gold Skulltula on room 3's bars
//   make DEFINES=-DAUTOPLAY_TEST=30  the Deku Tree: the basement's three Deku Scrubs, shield up
//   make DEFINES=-DAUTOPLAY_TEST=31  the Deku Tree: the Gohma eggs drop and hatch
//   make DEFINES=-DAUTOPLAY_TEST=33  the basement: walk south from the scrubs, down to Gohma's chamber
//   make DEFINES=-DAUTOPLAY_TEST=32  Gohma's chamber: walk in and watch her come down (AUTOPLAY_SUB=1:
//                                     shoot her red eye, then slash her; AUTOPLAY_SUB=2: she starts
//                                     on 1 health, then the heart container and the blue warp)
//   make DEFINES=-DAUTOPLAY_TEST=22  Kokiri Forest: walk off Link's porch onto the ladder below,
//                                     climb down a little and let go with A
//   make DEFINES=-DAUTOPLAY_TEST=21  the Deku Tree: run and jump the 110-unit gap on the hall's
//                                     second floor (falls short, catches the far ledge, climbs up)
//   make DEFINES=-DAUTOPLAY_TEST=16  Kokiri Forest: from in front of the Deku Tree, walk into
//                                     its mouth (the dungeon), then back out
//   make DEFINES=-DAUTOPLAY_TEST=11  the Deku Tree: start at its entrance, walk in to the
//                                     middle of the hall, fall to the basement
//   make DEFINES=-DAUTOPLAY_TEST=10  the ocarina: put it on X, raise it, play Saria's Song
//                                     and hear it played back, then a few notes and B
//   make DEFINES=-DAUTOPLAY_TEST=9   the pause menu: open it, put Deku Nuts on X, turn
//                                     through the four pages and close it
//   make DEFINES=-DAUTOPLAY_TEST=8   (Kokiri Forest) the Deku Tree's meadow: walk up to a
//                                     Withered Deku Baba, lock on and cut it down, then
//                                     pick up the Deku Stick it leaves
static const Player *autoplay_player;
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
#elif AUTOPLAY_TEST == 12
    *held = 0;
    if (frame == 90) *down = KEY_A;                            // open the door
    if (frame >= 400 && frame < 460) *held = KEY_UP;           // walk on into the room
#elif AUTOPLAY_TEST == 13
    *held = 0;
    if (frame >= 100 && frame < 150) *held = KEY_UP | KEY_Y;   // walk up to the torch
#elif AUTOPLAY_TEST == 14
    *held = 0;
    if (frame >= 100 && frame < 160) *held = KEY_UP | KEY_Y;   // walk into the web
    if (frame >= 260 && frame < 300) *held = KEY_UP | KEY_Y;   // up to the door behind it
    if (frame == 330) *down = KEY_A;                           // open it
#elif AUTOPLAY_TEST == 15
    *held = 0;
#elif AUTOPLAY_TEST == 17
    *held = 0;
    if (frame == 90) *down = KEY_A;                            // open the chest
    if (frame == 640 || frame == 690 || frame == 740 || frame == 790) *down = KEY_A;   // through the text
    if (frame == 880 || frame == 890 || frame == 900) *down = KEY_SELECT;              // Slingshot on X
    if (frame == 940) *down = KEY_X;                           // aim
    if (frame >= 960 && frame < 970) *held = KEY_UP;           // a little up
    if (frame >= 970 && frame < 1000) *held = KEY_LEFT;
    if (frame == 1010 || frame == 1060) *down = KEY_X;         // shoot twice
    if (frame == 1140) *down = KEY_B;                          // put it away
#elif AUTOPLAY_TEST == 18
    *held = 0;
    if (frame == 100) *down = KEY_X;                           // aim
    if (frame >= 110 && frame < 129) *held = KEY_UP;           // up at the eye
    if (frame == 170) *down = KEY_X;                           // shoot it
    if (frame == 260) *down = KEY_B;
    if (frame >= 300 && frame < 345) *held = KEY_LEFT;         // round to the door
    if (frame == 420) *down = KEY_A;                           // open it
#elif AUTOPLAY_TEST == 19
    *held = 0;
#if defined(AUTOPLAY_SUB) && AUTOPLAY_SUB == 1
    if (frame == 90) *down = KEY_A;                            // open the small chest
    if (frame == 640 || frame == 690 || frame == 740) *down = KEY_A;
#else
    if (frame >= 100 && frame < 160) *held = KEY_UP | KEY_Y;   // onto the switch
#endif
#elif AUTOPLAY_TEST == 21
    *held = 0;
    if (frame >= 30 && frame < 200) *held = KEY_UP;            // run at the gap
#elif AUTOPLAY_TEST == 22
    *held = 0;
    if (frame >= 40 && frame < 140) *held = KEY_UP | KEY_Y;    // walk slowly off the edge
    if (frame >= 250 && frame < 290) *held = KEY_DOWN;         // climb down a little
    if (frame == 360) *down = KEY_A;                           // let go
#elif AUTOPLAY_TEST == 23
    *held = 0;
#if defined(AUTOPLAY_SUB) && AUTOPLAY_SUB == 1
    if (frame == 60) *down = KEY_X;                            // aim up at the ladder
    if (frame >= 70 && frame < 99) *held = KEY_UP;             // 46 degrees up
    if (frame == 170) *down = KEY_X;
    if (frame == 260) *down = KEY_B;
#endif
#elif AUTOPLAY_TEST == 24
    *held = 0;
    if (frame >= 120 && frame < 175) *held = KEY_UP | KEY_Y;   // walk towards the platforms
#elif AUTOPLAY_TEST == 25
    *held = 0;
    if (frame >= 60 && frame < 700) *held = KEY_UP | KEY_Y;    // push the block south
#elif AUTOPLAY_TEST == 27
    *held = 0;
    if (frame >= 100 && frame % 40 == 0) *down = KEY_B;         // swing at it
#elif AUTOPLAY_TEST == 28
    *held = 0;
    if (frame >= 200 && frame % 12 == 0 && foe_test_back_turned(autoplay_player)) *down = KEY_B;  // at its back
#elif AUTOPLAY_TEST == 29 || AUTOPLAY_TEST == 31
    *held = 0;
    if (AUTOPLAY_TEST == 31 && frame >= 250 && frame % 25 == 0) *down = KEY_B;
#elif AUTOPLAY_TEST == 30
    *held = KEY_R;                                             // the Deku Shield up
#elif AUTOPLAY_TEST == 33
    *held = 0;
    if (frame == 40) *down = KEY_A;                            // open the door
    if (frame >= 200 && frame < 600) *held = KEY_UP;           // through it, south
#elif AUTOPLAY_TEST == 32
    *held = 0;
#if defined(AUTOPLAY_SUB) && AUTOPLAY_SUB >= 1
#if AUTOPLAY_SUB == 2
    // The ending: she starts on 1 health; once she is gone, Link is put on
    // her heart container, then (the message read) in the blue warp.
    {
        static int gone_at;
        if (frame == 2) boss_test_set_health(1);
        if (boss_test_gone()) {
            Player *q = (Player *)autoplay_player;
            if (!gone_at) gone_at = frame;
            if (frame == gone_at + 420) { q->x = 141.0f; q->z = -84.0f; }
            if (frame > gone_at + 540 && frame % 20 == 0) *down = KEY_A;   // through the message
            if (frame == gone_at + 900) { q->x = 0.0f; q->z = 0.0f; }
            return;
        }
    }
#endif
    // Aim at her whenever her eye is red and fire; sword when she is stunned.
    {
        const int red = boss_test_eye_red(), stunned = boss_test_stunned();
        const int aiming = autoplay_player->state == PS_AIM;
        if (aiming) {
            boss_test_aim(autoplay_player);
            if (red && frame % 4 == 0) *down = KEY_X;          // fire
            else if (!red && frame % 4 == 2) *down = KEY_B;    // put the Slingshot away
        } else if (red && !stunned) {
            *down = KEY_X;                                     // take aim
        } else if (stunned) {
            // Z-target her and walk up to her eye, then slash.
            *held = KEY_L;
            if (boss_test_eye_dist(autoplay_player) > 45.0f) *held |= KEY_UP;
            else if (frame % 9 == 0) *down = KEY_B;
        }
    }
#endif
#elif AUTOPLAY_TEST == 26
    *held = 0;
    if (frame >= 60 && frame < 1300) *held = KEY_UP | KEY_Y;   // push the block east along the ledge
#elif AUTOPLAY_TEST == 20
    *held = 0;
    if (frame >= 40 && frame < 160) *held = KEY_UP;            // run off the porch
#elif AUTOPLAY_TEST == 16
    *held = 0;
    if (frame >= 60 && frame < 200) *held = KEY_UP;            // into the Deku Tree's mouth
    if (frame >= 420 && frame < 640) *held = KEY_DOWN;         // turn round and walk back out
#elif AUTOPLAY_TEST == 11
    *held = 0;
    if (frame >= 120 && frame < 330) *held = KEY_UP;           // into the hall, onto the web
    if (frame >= 420 && frame < 470) *held = KEY_LEFT;         // look around the basement
#elif AUTOPLAY_TEST == 10
    // Saria's Song: C-down C-right C-left, twice (F A B F A B).
    static const u16 saria[6] = { KEY_DOWN, KEY_RIGHT, KEY_LEFT, KEY_DOWN, KEY_RIGHT, KEY_LEFT };
    *held = 0;
    if (frame == 120 || frame == 150) *down = KEY_SELECT;         // Deku Nuts, then the ocarina
    if (frame == 200) *down = KEY_X;                             // raise it
    for (int i = 0; i < 6; i++) {
        const int start = 300 + i * 16;
        if (frame >= start && frame < start + 12) *held = saria[i];
        if (frame == start) *down = saria[i];
    }
    if (frame >= 700 && frame < 740) *held = KEY_A;             // free play again: A, C-up (with R)
    if (frame == 700) *down = KEY_A;
    if (frame >= 750 && frame < 790) *held = KEY_UP | KEY_R;
    if (frame == 750) *down = KEY_UP;
    if (frame == 840) *down = KEY_B;                            // put it away
#elif AUTOPLAY_TEST == 9
    *held = 0;
    if (frame == 90 || frame == 520) *down = KEY_START;         // open, close
    if (frame == 150) *down = KEY_RIGHT;                        // cursor to the Deku Nuts
    if (frame == 180) *down = KEY_X;                            // put them on X
    if (frame == 240 || frame == 300 || frame == 360 || frame == 420) *down = KEY_R;   // next page
#elif AUTOPLAY_TEST == 8
    // Draw the sword, walk up until the plant has risen, lock on, then slash.
    *held = 0;
    if (frame == 30) *down = KEY_B;
    if (frame >= 90 && frame < 170) *held = KEY_UP | KEY_Y;
    if (frame >= 200 && frame < 420) *held |= KEY_L;
    if (frame == 200) *down = KEY_L;
    if (frame >= 220 && frame < 250) *held |= KEY_UP;
    if (frame == 260 || frame == 290 || frame == 320) *down = KEY_B;
    // Walk over to where the head landed, to pick up the stick.
    if (frame >= 480 && frame < 560) *held = KEY_UP | KEY_Y;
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
    const int textures_ok = link_model_init() && npc_init() && enemy_init() && boss_init() && fx_init() && ocarina_init() && scene_init();
    sfx_init();                 // after scene_init (NitroFS); silent without the file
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
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 8
    if (use_scene) {   // in the meadow, 160 south of the first Withered Deku Baba, facing it
        float fy = 0.0f;
        scene_floor_height(2109.0f, -157.0f, 100.0f, &fy);
        player_init(&player, 2109.0f, fy, -157.0f, (s16)0x8000);
        player.ammo[ITEM_DEKU_STICK] = 5;      // room for the stick it drops
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 11
    if (use_scene && enter_scene(7)) place_player(&player, &cam, 0, 0);   // the Deku Tree's entrance
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 12
    if (use_scene && enter_scene(7)) {   // the hall's second floor, facing the door to room 1
        place_player(&player, &cam, 0, 0);
        player_init(&player, -427.0f, 400.0f, 427.0f, (s16)-0x2000);
        scene_enter_room(0);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 13
    if (use_scene && enter_scene(7)) {
        place_player(&player, &cam, 0, 0);
#if defined(AUTOPLAY_SUB) && AUTOPLAY_SUB == 1
        // room 6, south of its east unlit torch, a burning Deku Stick in hand
        player_init(&player, -1743.0f, -760.0f, 900.0f, 0);
        player.stick_held = 1;
        player.stick_fire = 210;
#else
        // room 6 (basement), south of its lit torch, a Deku Stick in hand
        player_init(&player, -1855.0f, -760.0f, 1150.0f, 0);
        player.stick_held = 1;
#endif
        player.ammo[ITEM_DEKU_STICK] = 10;
        scene_enter_room(6);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 14
    if (use_scene && enter_scene(7)) {   // the basement, south of the web over the door to room 4
        place_player(&player, &cam, 0, 0);
        player_init(&player, -80.0f, -880.0f, 440.0f, 0);
        player.stick_held = 1;
        player.stick_fire = 210;
        player.ammo[ITEM_DEKU_STICK] = 10;
        scene_enter_room(3);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 17
    if (use_scene && enter_scene(7)) {   // room 2, in front of the big chest
        place_player(&player, &cam, 0, 0);
        player_init(&player, -1358.0f, 480.0f, 1358.0f, (s16)-0x2000);
        scene_enter_room(2);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 18
    if (use_scene && enter_scene(7)) {   // room 4, across from the eye switch, Slingshot on X
        place_player(&player, &cam, 0, 0);
        player_init(&player, -150.0f, -880.0f, 960.0f, (s16)0xC000);
        player.have[ITEM_SLINGSHOT] = 1;
        player.ammo[ITEM_SLINGSHOT] = SEEDS_MAX;
        player.item = ITEM_SLINGSHOT;
        scene_enter_room(4);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 19
    if (use_scene && enter_scene(7)) {
        place_player(&player, &cam, 0, 0);
#if defined(AUTOPLAY_SUB) && AUTOPLAY_SUB == 1
        player_init(&player, 53.0f, -845.0f, -235.0f, (s16)0x8000);    // in front of the small chest
#else
        player_init(&player, -200.0f, -845.0f, -289.0f, 0x4000);       // west of the floor switch
#endif
        scene_enter_room(3);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 21
    if (use_scene && enter_scene(7)) {   // the hall's second floor, 100 before the gap, facing it
        place_player(&player, &cam, 0, 0);
        player_init(&player, -300.0f, 400.0f, 400.0f, 0x4000);
        scene_enter_room(0);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST >= 23 && AUTOPLAY_TEST <= 31
    if (use_scene && enter_scene(7)) {
        place_player(&player, &cam, 0, 0);
        static const struct { float x, y, z; s16 yaw; int room; } at[] = {
#if defined(AUTOPLAY_SUB) && AUTOPLAY_SUB == 1
            { -1278.0f, 300.0f, 1278.0f, 0x6000, 2 },        // 23b: in the pit, facing the hanging ladder
#else
            { -1188.0f, 420.0f, 1190.0f, (s16)0xE000, 2 },  // 23: on room 2's falling platform
#endif
            { -739.0f, 820.0f, -147.0f, (s16)0xC000, 10 },  // 24: on the compass room's floor switch
            { -1365.0f, -870.0f, 1250.0f, (s16)0x8000, 5 }, // 25: north of room 5's block, facing it
            { -665.0f, -820.0f, -290.0f, 0x4000, 3 },        // 26: west of the basement's block, facing it
            { -130.0f, 0.0f, 0.0f, (s16)0xD94F, 0 },         // 27: by a Deku Baba in the main hall
            { -1360.0f, -880.0f, 1135.0f, (s16)0x8000, 5 },  // 28: under room 5's Skulltula
            { -281.0f, -820.0f, -330.0f, (s16)0x8000, 3 },   // 29: facing a Skullwalltula
            { -640.0f, -1880.0f, -650.0f, (s16)0x8000, 9 },  // 30: the three Deku Scrubs, shield up
            { -1950.0f, -760.0f, 80.0f, 0, 7 },              // 31: under the Gohma eggs
        };
        const int k = AUTOPLAY_TEST - 23;
#if defined(AUTOPLAY_SUB) && AUTOPLAY_SUB == 1
        dungeon_test_set_flag(20);          // room 2's platform has fallen (ObjLift's flag)
        place_player(&player, &cam, 0, 0);
#endif
        player_init(&player, at[k].x, at[k].y, at[k].z, at[k].yaw);
        player.have[ITEM_SLINGSHOT] = 1;
        player.ammo[ITEM_SLINGSHOT] = SEEDS_MAX;
        player.item = ITEM_SLINGSHOT;
        scene_enter_room(at[k].room);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 33
    if (use_scene && enter_scene(7)) {   // the basement scrub room, the puzzle solved
        place_player(&player, &cam, 0, 0);
        dungeon_set_room_cleared(9);
        player_init(&player, -880.0f, -1880.0f, -925.0f, (s16)0x905B);   // facing the door to room 11
        scene_enter_room(9);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 32
    if (use_scene && enter_scene(8)) {
        place_player(&player, &cam, 0, 0);
        player_init(&player, 150.0f, -640.0f, 350.0f, (s16)0xA000);   // where her encounter starts
        player.have[ITEM_SLINGSHOT] = 1;
        player.ammo[ITEM_SLINGSHOT] = SEEDS_MAX;
        player.item = ITEM_SLINGSHOT;
        scene_enter_room(1);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && (AUTOPLAY_TEST == 20 || AUTOPLAY_TEST == 22)
    if (use_scene) place_player(&player, &cam, 3, 0);     // spawn 3: Link's house porch, facing out
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 16
    if (use_scene) {    // in front of the Deku Tree, facing its mouth
        place_player(&player, &cam, 1, 0);
        player_init(&player, 3960.0f, -153.0f, -1220.0f, 0x5555);
        oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 15
    if (use_scene && enter_scene(7)) {   // 850 above the hall's web, as if jumping from the third floor
        place_player(&player, &cam, 0, 0);
        player_init(&player, 10.0f, 850.0f, 20.0f, (s16)0x8000);
        scene_enter_room(0);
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
#if defined(AUTOPLAY_TEST) && AUTOPLAY_TEST >= 12 && AUTOPLAY_TEST != 16
    arrival_walk = 0;   // placed by the test: no walking in
#endif
    int fade = 0;                 // > 0: fading out to a new scene, < 0: fading in
    int next_scene = 0, next_spawn = 0;
    int emerald_pending = 0;     // the Kokiri's Emerald message after the blue warp
    int reviving = 0;             // the fade is a Game Over: come back at the entrance
    int exit_armed = 0;           // exits work once Link has stood off them
    int talk_hint = 0;            // 1: A speaks, 2: A reads a sign
    if (music_available())
        music_play(scene_song());   // the scene's theme, from the converted sequences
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
    printf("Touch: rock  START: pause menu\n");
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
        autoplay_player = &player;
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
        if ((held & KEY_SELECT) && (down & KEY_START)) break;     // SELECT + START: exit
        // START opens the pause menu (KaleidoSetup_Update): not while talking,
        // changing scenes or dying.
        if (!pause_active() && (down & KEY_START) && pause_available() && fade == 0 && !text_active() &&
            player.state != PS_DEAD && player.state != PS_OCARINA) {
            pause_open(scene_is_prerendered());
            down &= ~KEY_START;
        }
        int frozen = 0;
        if (pause_active()) {
            if (pause_update(&player, held, down) && pause_showing()) {
                // The menu, over the still of the game. The music plays on.
                music_update(1);
                hud_update(&player, 1);
                pause_draw(&player);
                glFlush(GL_WBUFFERING);
                continue;
            }
            // The frame the still is captured from (or the menu closed on):
            // the game is drawn but does not move.
            held = 0;
            down = 0;
            frozen = 1;
            set_projection();   // the menu used its own
        }
        // The ocarina takes the buttons while Link plays it; a hit (or
        // anything else ending his ocarina action) stops it.
        if (ocarina_active()) {
            if (player.state != PS_OCARINA) {
                ocarina_stop();
            } else {
                if (!ocarina_update(held, down)) player.ocarina_done = 1;
                held = 0;
                down = 0;
            }
        }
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
        for (int i = 0; i < (frozen ? 0 : steps); i++) {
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
            player.hostile = attention.focus.kind == ATTN_ENEMY;
            player.indoors = scene_is_prerendered();
            // Doors take A before Link does; floor webs break under a long fall.
            const u16 step_down = use_scene ? dungeon_input(&player, i == 0 ? down : 0) : (i == 0 ? down : 0);
            player_update(&player, input_yaw, held, step_down, use_scene, HALF_TERRAIN_OOT - 20.0f);
            if (use_scene) {
                dungeon_update(&player);
                scene_update_rooms(player.x, player.y, player.z);
            }
            if (player.ocarina_request) {
                ocarina_start();
                player.ocarina_request = 0;
            }
            if (player.throw_request) {
                projectile_throw_nut(player.throw_pos, player.shape_yaw);
                player.throw_request = 0;
            }
            projectiles_update(&player, use_scene);
            enemy_step(&player, use_scene);
            if (use_scene) boss_step(&player);
            fx_step();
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
        if (use_scene && fade == 0 && boss_warp_taken()) {
            // DoorWarp1: Gohma's blue warp leads out to the Deku Tree, who
            // gives Link the Kokiri's Emerald (the cutscene is a message here).
            fade = FADE_FRAMES * 2;
            next_scene = 0;
            next_spawn = 1;             // in front of the Deku Tree
            emerald_pending = 1;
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
            if (reviving || enter_scene(next_scene))
                place_player(&player, &cam, next_spawn, reviving);
            if (emerald_pending) {
                emerald_pending = 0;
                player.have_emerald = 1;
                text_start(0x0080);     // You got the Kokiri's Emerald!
            }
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
                STATUS(13, "%s pos %d %d %d r%d", scene_name(), (int)player.x, (int)player.y, (int)player.z,
                       scene_room());
#if defined(AUTOPLAY_TEST) && (AUTOPLAY_TEST == 20 || AUTOPLAY_TEST == 21)
            {
                // The last jump: take-off speed and lift, distance so far / at landing.
                static float dist, drop;
                static int was_air;
                const int in_air = player.state == PS_AIR;
                if (in_air || was_air) {
                    const float dx = player.x - player.jump_x, dz = player.z - player.jump_z;
                    dist = sqrtf(dx * dx + dz * dz);
                    drop = player.jump_y - player.y;
                }
                was_air = in_air;
                STATUS(12, "jump v%d.%d s%d.%d d%d h%d", (int)player.jump_vel, (int)(player.jump_vel * 10) % 10,
                       (int)player.jump_speed, (int)(player.jump_speed * 10) % 10, (int)dist, (int)drop);
            }
#endif
#if defined(AUTOPLAY_TEST) && (AUTOPLAY_TEST == 27 || AUTOPLAY_TEST == 28 || AUTOPLAY_TEST == 32)
            {
                int pl, fl, last;
                const int ok = sfx_stats(&pl, &fl, &last);
                STATUS(13, "sfx %s %d ok %d fail last %d", ok ? "on" : "OFF", pl, fl, last);
                int fs, fl2, ft;
                fx_stats(&fs, &fl2, &ft);
                STATUS(12, "fx %d spawned %d live tex %d", fs, fl2, ft);
            }
#endif
#if defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 32
            {
                char dbg[40];
                boss_debug(dbg, sizeof(dbg));
                STATUS(12, "%s", dbg);
            }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST >= 27 && AUTOPLAY_TEST <= 31
            {
                char dbg[40];
                foe_debug(dbg, sizeof(dbg));
#if AUTOPLAY_TEST == 28
                {
                    int fs, fl2, ft;
                    fx_stats(&fs, &fl2, &ft);
                    snprintf(dbg, sizeof(dbg), "fx %d spawned %d live tex %d", fs, fl2, ft);
                }
#endif
                STATUS(12, "%s", dbg);
            }
#elif defined(AUTOPLAY_TEST) && AUTOPLAY_TEST >= 23 && AUTOPLAY_TEST <= 26
            {
                char dbg[40];
                dungeon_debug(dbg, sizeof(dbg));
                STATUS(12, "%s", dbg);
            }
#endif
#if defined(AUTOPLAY_TEST) && AUTOPLAY_TEST == 16
            STATUS(12, "x %d z %d y %d s%d", (int)player.x, (int)player.z, (int)player.y, player.state);
#endif
#if defined(AUTOPLAY_TEST) && (AUTOPLAY_TEST == 13 || AUTOPLAY_TEST == 14)
            {
                float tip[3];
                if (player_stick_tip(&player, tip))
                    STATUS(12, "tip %d %d %d fire %d", (int)tip[0], (int)tip[1], (int)tip[2], player.stick_fire);
            }
#endif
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
            if (ocarina_active())
                STATUS(19, "A/D-pad: notes  R/L: +-  B: stop");
            else if (player.state == PS_AIM)
                STATUS(19, "D-pad: aim  X: shoot  B: stop");
            else if (dungeon_prompt() == 1)
                STATUS(19, "A: open the door");
            else if (dungeon_prompt() == 2)
                STATUS(19, "A: open the chest");
            else if (ocarina_last_song() >= 0 && player.state == PS_OCARINA)
                STATUS(19, "%s", ocarina_song_name(ocarina_last_song()));
            else
                STATUS(19, "HP %d/%d  %s x%d  %s", player.health, player.health_capacity,
                       player.item == ITEM_DEKU_STICK ? "Stick" : player.item == ITEM_DEKU_NUT ? "Nuts"
                       : player.item == ITEM_SLINGSHOT ? "Seeds" : "Ocarina",
                       player.ammo[player.item], player.in_water ? "in water" : "");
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
            // Playing the ocarina, the camera turns round to face Link
            // (CAM_ITEM_TYPE_90), easing in and out.
            // Holding up an item from a chest (CAM_ITEM_TYPE_9) the camera turns
            // round the same way; while the chest opens it looks from his side.
            static float ocarina_cam;
            const int facing_cam = player.state == PS_OCARINA;
            // A chest: the camera stays on the open side, behind where Link
            // stands (the chest is in front of him); holding the item up he
            // turns round to face it (link_demo_get_itemA turns his body 180).
            const int chest_cam = player.state == PS_CHEST || player.state == PS_GET_ITEM;
            ocarina_cam += (facing_cam || chest_cam) ? 1.0f / 12.0f : -1.0f / 12.0f;
            if (ocarina_cam < 0.0f) ocarina_cam = 0.0f;
            if (ocarina_cam > 1.0f) ocarina_cam = 1.0f;
            if (ocarina_cam > 0.0f) {
                const float k = ocarina_cam * ocarina_cam * (3.0f - 2.0f * ocarina_cam);
                const float a = player.shape_yaw * (3.14159265f / 32768.0f);
                const float sa = sinf(a), ca = cosf(a);
                float fe[3] = { player.x + sa * 95.0f, player.y + 38.0f, player.z + ca * 95.0f };
                float fa[3] = { player.x, player.y + 26.0f, player.z };
                if (player.state == PS_CHEST) {
                    // Behind and above Link and a little to his side, looking
                    // over him at the lid (the look-at point stays outside the
                    // chest's collision, or the camera check pulls the eye in).
                    fe[0] = player.x - sa * 85.0f + ca * 25.0f;
                    fe[1] = player.y + 65.0f;
                    fe[2] = player.z - ca * 85.0f - sa * 25.0f;
                    fa[0] = player.x;
                    fa[1] = player.y + 35.0f;
                    fa[2] = player.z;
                } else if (player.state == PS_GET_ITEM) {
                    // In front of Link as he has turned: on the open side.
                    fe[0] = player.x - sa * 95.0f;
                    fe[2] = player.z - ca * 95.0f;
                }
                for (int k3 = 0; k3 < 3; k3++) {
                    eye[k3] += (fe[k3] - eye[k3]) * k;
                    at[k3] += (fa[k3] - at[k3]) * k;
                }
            }
            // Going through a sliding door (Camera_ChangeDoorCam): the camera
            // stays behind Link on the side he came from and watches him go
            // through; once he is past, it starts again behind him.
            static int door_cam;
            static float door_eye[3];
            if (player.state == PS_DOOR) {
                if (!door_cam) {
                    const float a = player.shape_yaw * (3.14159265f / 32768.0f);
                    door_eye[0] = player.x - sinf(a) * 110.0f;
                    door_eye[1] = player.y + 55.0f;
                    door_eye[2] = player.z - cosf(a) * 110.0f;
                    door_cam = 1;
                }
                for (int k3 = 0; k3 < 3; k3++) eye[k3] = door_eye[k3];
                at[0] = player.x;
                at[1] = player.y + 35.0f;
                at[2] = player.z;
            } else {
                if (door_cam) {
                    oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
                    oot_camera_view(&cam, 0.0f, eye, at);
                    door_cam = 0;
                }
                if (use_scene) scene_camera_clip(at, eye);   // keep the camera out of walls
            }
            // Climbing down onto a ladder from its top, the camera goes round
            // behind Link (CAM_MODE_CLIMB).
            if (player.camera_behind) {
                player.camera_behind = 0;
                oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
                oot_camera_view(&cam, 0.0f, eye, at);
            }
            // Aiming the Slingshot (CAM_MODE_AIM_CHILD): the view from Link's
            // eyes, where he aims; the camera starts again behind him after.
            static int aim_cam;
            if (player.state == PS_AIM) {
                float dir[3];
                player_aim_ray(&player, eye, dir);
                for (int k3 = 0; k3 < 3; k3++) at[k3] = eye[k3] + dir[k3] * 100.0f;
                aim_cam = 1;
            } else if (aim_cam) {
                aim_cam = 0;
                oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
            }
        }
        // Sound effects are heard from the camera.
        {
            // Health_IsCritical: one heart or less (with up to five hearts)
            // beeps the alarm with the beating heart, about every second.
            static int alarm;
            if (player.health > 0 && player.health <= 16 && player.health_capacity <= 80 && player.state != PS_DEAD) {
                if (++alarm >= 60) { alarm = 0; sfx_play(SFX_LOW_HEALTH, 90, 64); }
            } else {
                alarm = 50;
            }
        }
        sfx_set_listener(eye[0], eye[1], eye[2], (s16)(atan2f(at[0] - eye[0], at[2] - eye[2]) * (32768.0f / 3.14159265f)));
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
            sent += dungeon_draw(&player, eye, OOT_TO_DS);
            if (use_link) sent += link_model_triangle_count();
        } else {
            glLight(0, RGB15(31, 31, 31), floattov10(0.25f), floattov10(-0.75f), floattov10(-0.6f));
            glLight(1, 0, 0, floattov10(-0.99f), 0);
            glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
            draw_terrain();
        }
        const u32 t_scene = cpuGetTiming();
        if (player.state == PS_AIM)
            ;   // first person: Link is not drawn
        else if (use_link)
            draw_link(&player);
        else
            draw_placeholder(&player);
        projectiles_draw(eye, OOT_TO_DS);
        if (use_scene) {
            // Townspeople last, nearest first, while polygon RAM has room.
            float fx = at[0] - eye[0], fy = at[1] - eye[1], fz = at[2] - eye[2];
            const float len = sqrtf(fx * fx + fy * fy + fz * fz);
            sent += npc_draw(eye[0], eye[1], eye[2], fx / len, fy / len, fz / len);
            sent += enemy_draw(eye[0], eye[1], eye[2], fx / len, fy / len, fz / len);
            sent += boss_draw(eye);
            sent += fx_draw(eye);
            // The arrow over the next target and the lock-on reticle.
            attention_draw(&attention, eye, at, fovy, near_z);
        }
        text_draw_box();
        ocarina_draw();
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
        enemy_note_polygons(polygons);
        // W-buffering gives better depth precision for the 3D scene. The
        // pre-rendered rooms' background depth is in Z-buffer form.
        glFlush(scene_is_prerendered() ? 0 : GL_WBUFFERING);
    }

    return 0;
}
