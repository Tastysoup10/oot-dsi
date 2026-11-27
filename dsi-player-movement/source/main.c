// SPDX-License-Identifier: CC0-1.0
//
// OOT-style player movement prototype for Nintendo DS/DSi.
//
// Movement follows child Link's ground controls as documented by the ZeldaRET
// decompilation (z_player.c / z_player_lib.c): the speed curve, acceleration,
// turn rates, sharp-turn braking, walk/run animation blending and the roll.
// It is an independent reimplementation; no game code or assets are included.
// The optional Link model is generated locally (see README and link_model.h).

#include <stdio.h>
#include <math.h>
#include <nds.h>
#include "skeleton.h"
#include "link_model.h"
#include "scene.h"
#include "oot_camera.h"

#define PI 3.14159265358979323846f
#define TERRAIN_CELLS 16
#define TERRAIN_SIZE 16.0f
#define HALF_TERRAIN (TERRAIN_SIZE * 0.5f)

// ---- Units ------------------------------------------------------------------
// Positions and speeds are kept in OOT world units, angles in OOT binary angles
// (0x10000 = 360 degrees, yaw 0 faces +Z, positive turns towards +X).
// Link's model is drawn at scale 0.01, so 1 world unit = 100 model units, and
// model units are drawn as 4096 = 1.0 DS unit.
#define OOT_TO_DS (100.0f / 4096.0f)
#define HALF_TERRAIN_OOT (HALF_TERRAIN / OOT_TO_DS)

// OOT runs its game logic at 20 Hz; this prototype updates every 60 Hz vblank,
// so per-frame steps are applied in thirds.
#define DT (1.0f / 3.0f)
// Math_ScaledStepToS multiplies angle steps by R_UPDATE_RATE * 0.5 = 1.5.
#define ANGLE_STEP_SCALE 1.5f

// ---- Child Link, Kokiri boots (sBootData / Player_SetBootData) ----------------
#define RUN_SPEED_LIMIT  5.5f   // R_RUN_SPEED_LIMIT 550
#define MOVE_ACCEL       2.0f   // REG(19) 200
#define MOVE_DECEL       1.5f   // func_8083DF68
#define STOP_DECEL       8.0f   // R_DECELERATE_RATE 800
#define TURN_STEP        2000   // REG(27)
#define SHARP_TURN       0x6000 // func_8083C484: brake instead of turning
#define WALK_RUN_SPEED   3.7f   // REG(48) 370: below this, pure walk animation
#define RUN_BLEND_RATE   0.8f   // REG(37) 800
#define PHASE_BASE       0.5f   // REG(35) 500
#define PHASE_PER_SPEED  0.4f   // REG(36) 400 / REG(38) 400
#define ROLL_ANIM_SPEED  1.25f  // Player_SetupRoll
#define ROLL_END_FRAME   20.0f  // Player_Action_Roll returns to running here
#define ROLL_MIN_SPEED   3.0f
#define WALK_ANIM_FRAMES 29.0f
#define RUN_ANIM_FRAMES  20.0f

// The D-pad has no analog tilt: it acts as a full stick tilt (60), and holding
// Y acts as a partial tilt so Link walks.
#define STICK_FULL 60.0f
#define STICK_WALK 45.0f

// ---- Scene collision (when a converted scene is present) ----------------------
#define GRAVITY        -1.0f    // REG(68) -100: per 20 Hz frame
#define MAX_FALL_SPEED -20.0f
#define STEP_UP         30.0f   // floors up to this far above Link are walked onto
#define SNAP_DOWN       30.0f   // while grounded, follow floors this far below
#define WALL_RADIUS     15.0f
#define WALL_HEIGHT     22.0f   // height above the feet where walls are tested

// Crossfade length when switching between idle, moving and rolling.
#define MORPH_VBLANKS 12

typedef enum { STATE_GROUND, STATE_ROLL } PlayerState;
typedef enum { POSE_WAIT, POSE_MOVE, POSE_ROLL } PoseKind;

typedef struct {
    float x, y, z;     // world units
    float vel_y;       // world units per 20 Hz frame
    int grounded;
    float speed;       // world units per 20 Hz frame
    s16 yaw;           // movement direction (Player::yaw)
    s16 shape_yaw;     // facing direction (actor.shape.rot.y)
    PlayerState state;
    float roll_frame;
    float phase;       // walk/run cycle position in walk frames (Player::unk_868)
    float idle_frame;

    PoseKind pose_kind;
    int morph;         // vblanks of crossfade left
    s16 morph_from[LINK_ANIM_STRIDE];
    s16 pose[LINK_ANIM_STRIDE];
    SkeletonPose rig;  // placeholder rig pose when no model is available

    LinkBlink blink;
    int blink_face;
    int vblank;        // counts 60 Hz updates, for 20 Hz timers
} Player;


// ---- OOT-style helpers ------------------------------------------------------

static float step_to(float value, float target, float step)
{
    if (value < target) return (value + step > target) ? target : value + step;
    return (value - step < target) ? target : value - step;
}

// Math_AsymStepToF: different step sizes towards a higher or lower target.
static float asym_step_to(float value, float target, float incr, float decr)
{
    return step_to(value, target, target >= value ? incr : decr);
}

// Math_ScaledStepToS (the 1.5 update scale is applied by the caller).
static s16 step_angle(s16 value, s16 target, int step)
{
    const s16 diff = (s16)(target - value);
    if (diff > step) return value + step;
    if (diff < -step) return value - step;
    return target;
}

static float angle_to_rad(s16 a) { return a * (2.0f * PI / 65536.0f); }
static s16 atan2_angle(float x, float z) { return (s16)(atan2f(x, z) * (65536.0f / (2.0f * PI))); }

// Player_CalcSpeedAndYawFromControlStick, SPEED_MODE_CURVED.
static float speed_from_stick(float magnitude)
{
    float m = magnitude - 20.0f;
    if (m < 0.0f) return 0.0f;
    const float t = 1.0f - cosf(angle_to_rad((s16)(m * 450.0f)));
    float speed = (t * t * 30.0f + 7.0f) * 0.14f;
    return speed > RUN_SPEED_LIMIT ? RUN_SPEED_LIMIT : speed;
}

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
    glTranslatef(p->x * OOT_TO_DS, p->y * OOT_TO_DS, p->z * OOT_TO_DS);
    glRotateYi(p->shape_yaw >> 1); // libnds uses 32768 units per circle
    int eyes, mouth;
    link_model_face(p->pose, p->blink_face, &eyes, &mouth);
    link_model_draw(p->pose, eyes, mouth);
    glPopMatrix(1);
}

// ---- Player update ----------------------------------------------------------

static void set_pose_kind(Player *p, PoseKind kind)
{
    if (kind == p->pose_kind) return;
    for (int i = 0; i < LINK_ANIM_STRIDE; i++) p->morph_from[i] = p->pose[i];
    p->morph = MORPH_VBLANKS;
    p->pose_kind = kind;
}

static int frame_fx(float frame) { return (int)(frame * 256.0f); }

static void update_pose(Player *p)
{
    s16 target[LINK_ANIM_STRIDE];

    if (p->pose_kind == POSE_ROLL) {
        link_model_sample(LINK_ANIM_ROLL, frame_fx(p->roll_frame), target);
    } else if (p->pose_kind == POSE_MOVE) {
        // func_80841EE4: walk and run share one phase; the run animation is
        // read at phase * 20/29 and weighted in above WALK_RUN_SPEED.
        s16 run[LINK_ANIM_STRIDE];
        link_model_sample(LINK_ANIM_WALK, frame_fx(p->phase), target);
        link_model_sample(LINK_ANIM_RUN, frame_fx(p->phase * (RUN_ANIM_FRAMES / WALK_ANIM_FRAMES)), run);
        float w = RUN_BLEND_RATE * (p->speed - WALK_RUN_SPEED);
        if (w > 0.0f) link_model_blend(target, run, w >= 1.0f ? 256 : (int)(w * 256.0f), target);
    } else {
        link_model_sample(LINK_ANIM_WAIT, frame_fx(p->idle_frame), target);
    }

    if (p->morph > 0) {
        p->morph--;
        link_model_blend(target, p->morph_from, (p->morph * 256) / MORPH_VBLANKS, p->pose);
    } else {
        for (int i = 0; i < LINK_ANIM_STRIDE; i++) p->pose[i] = target[i];
    }
}

// Walls, floors and gravity against the converted scene's collision mesh.
static void update_scene_collision(Player *p, float old_x, float old_z)
{
    scene_push_walls(&p->x, &p->z, p->y + WALL_HEIGHT, WALL_RADIUS);

    float floor_y;
    if (!scene_floor_height(p->x, p->z, p->y + STEP_UP, &floor_y)) {
        // No floor here (outside the collision mesh): stay where we were.
        p->x = old_x;
        p->z = old_z;
        if (!scene_floor_height(p->x, p->z, p->y + STEP_UP, &floor_y))
            return;
    }

    if (p->grounded && floor_y >= p->y - SNAP_DOWN) {
        p->y = floor_y;            // walk up and down slopes and steps
        p->vel_y = 0.0f;
        return;
    }
    // Falling (e.g. off a ledge): Actor_UpdateVelocity with gravity.
    p->grounded = 0;
    p->vel_y += GRAVITY * DT;
    if (p->vel_y < MAX_FALL_SPEED) p->vel_y = MAX_FALL_SPEED;
    p->y += p->vel_y * DT;
    if (p->y <= floor_y) {
        p->y = floor_y;
        p->vel_y = 0.0f;
        p->grounded = 1;
    }
}

static void update_player(Player *p, s16 cam_yaw, uint16_t held, uint16_t down)
{
    // D-pad direction relative to the camera, like the control stick.
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  dx -= 1;
    if (held & KEY_RIGHT) dx += 1;
    if (held & KEY_UP)    dy += 1;
    if (held & KEY_DOWN)  dy -= 1;
    const int has_input = dx != 0 || dy != 0;

    // Looking along +Z, screen-right is -X, hence -dx.
    const s16 yaw_target = cam_yaw + atan2_angle((float)-dx, (float)dy);
    const float speed_target = has_input ? speed_from_stick((held & KEY_Y) ? STICK_WALK : STICK_FULL) : 0.0f;
    const int turn = (int)(TURN_STEP * ANGLE_STEP_SCALE * DT);

    if (p->state == STATE_ROLL) {
        // Player_Action_Roll: keep rolling in the facing direction at 1.5x the
        // stick speed (at least 3.0) until frame 20 of the animation.
        p->roll_frame += ROLL_ANIM_SPEED * DT;
        float roll_speed = speed_target * 1.5f;
        const s16 diff = (s16)(yaw_target - p->shape_yaw);
        if (roll_speed < ROLL_MIN_SPEED || !has_input || diff > 0x2000 || diff < -0x2000)
            roll_speed = ROLL_MIN_SPEED;
        p->speed = asym_step_to(p->speed, roll_speed, MOVE_ACCEL * DT, MOVE_DECEL * DT);
        p->yaw = step_angle(p->yaw, p->shape_yaw, turn);
        if (p->roll_frame >= ROLL_END_FRAME) {
            p->state = STATE_GROUND;
            set_pose_kind(p, POSE_MOVE);
        }
    } else if ((down & KEY_A) && has_input) {
        // Player_TryRoll: A with the stick held starts a roll.
        p->state = STATE_ROLL;
        p->roll_frame = 0.0f;
        if (p->speed == 0.0f) p->yaw = p->shape_yaw = yaw_target;
        set_pose_kind(p, POSE_ROLL);
    } else if (!has_input) {
        // Player_DecelerateToZero: stops almost at once.
        p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
    } else if (p->speed == 0.0f) {
        // Player_Action_TurnInPlace: from standing, face the input at once.
        p->yaw = p->shape_yaw = yaw_target;
        p->speed = asym_step_to(p->speed, speed_target, MOVE_ACCEL * DT, MOVE_DECEL * DT);
    } else {
        const s16 diff = (s16)(p->yaw - yaw_target);
        if (diff > SHARP_TURN || diff < -SHARP_TURN) {
            // func_8083C484: reversing direction brakes to a stop first.
            p->speed = step_to(p->speed, 0.0f, STOP_DECEL * DT);
            if (p->speed == 0.0f) p->yaw = p->shape_yaw = yaw_target;
        } else {
            // func_8083DF68: accelerate and turn towards the stick.
            p->speed = asym_step_to(p->speed, speed_target, MOVE_ACCEL * DT, MOVE_DECEL * DT);
            p->yaw = step_angle(p->yaw, yaw_target, turn);
        }
    }

    // The visible facing follows the movement direction (2000 per frame).
    p->shape_yaw = step_angle(p->shape_yaw, p->yaw, turn);

    // Actor_UpdateVelocity / Actor_UpdatePos.
    const float old_x = p->x, old_z = p->z;
    p->x += sinf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->z += cosf(angle_to_rad(p->yaw)) * p->speed * DT;
    if (scene_available()) {
        update_scene_collision(p, old_x, old_z);
    } else {
        const float limit = HALF_TERRAIN_OOT - 20.0f;
        if (p->x < -limit) p->x = -limit;
        if (p->x >  limit) p->x =  limit;
        if (p->z < -limit) p->z = -limit;
        if (p->z >  limit) p->z =  limit;
    }

    // Blinking runs on OOT's 20 Hz frame clock.
    if (++p->vblank % 3 == 0)
        p->blink_face = link_blink_update(&p->blink);

    // Animation timing.
    if (p->state == STATE_GROUND) {
        if (p->speed > 0.0f) {
            // func_8084029C: phase speed grows with movement speed.
            float rate = PHASE_BASE + PHASE_PER_SPEED * p->speed;
            if (p->speed > WALK_RUN_SPEED && RUN_BLEND_RATE * (p->speed - WALK_RUN_SPEED) >= 1.0f)
                rate = 1.2f + PHASE_PER_SPEED * (p->speed - WALK_RUN_SPEED);
            p->phase += rate * ANGLE_STEP_SCALE * DT;
            while (p->phase >= WALK_ANIM_FRAMES) p->phase -= WALK_ANIM_FRAMES;
            set_pose_kind(p, POSE_MOVE);
        } else {
            p->idle_frame += DT;
            if (p->idle_frame >= link_model_anim_frames(LINK_ANIM_WAIT)) p->idle_frame = 0.0f;
            set_pose_kind(p, POSE_WAIT);
        }
    }
    update_pose(p);

    skeleton_build_walk_pose(&p->rig, p->phase * (2.0f * PI / WALK_ANIM_FRAMES), p->speed > 0.0f);
}

int main(void)
{
    consoleDemoInit();
    videoSetMode(MODE_0_3D);
    glInit();
    glEnable(GL_ANTIALIAS);
    // Textures live in VRAM banks A and B (256 KiB): Link needs ~54 KiB and
    // Kokiri Forest ~136 KiB.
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

    Player player = { 0 };
    player.z = 100.0f;
    player.shape_yaw = player.yaw = (s16)0x8000; // facing away from the camera
    player.pose_kind = POSE_WAIT;
    update_pose(&player);
    OotCamera cam;
    const int use_link = link_model_available();
    const int use_scene = scene_available();
    player.grounded = 1;
    if (use_scene) {
        scene_spawn(&player.x, &player.y, &player.z, &player.yaw);
        player.shape_yaw = player.yaw;
        float floor_y;
        if (scene_floor_height(player.x, player.z, player.y + STEP_UP, &floor_y))
            player.y = floor_y;
        u8 ar, ag, ab;
        scene_ambient(&ar, &ag, &ab);
        link_model_set_ambient(ar, ag, ab);
        glClearColor(scene_sky_color() & 31, (scene_sky_color() >> 5) & 31,
                     (scene_sky_color() >> 10) & 31, 31);
    }
    oot_camera_init(&cam, player.x, player.y, player.z, player.shape_yaw);
    int sim_step = 0;        // 60 Hz simulation steps; the camera runs on every third (20 Hz)
    int camera_recenter = 0; // L pressed since the last camera update

    int polygons = 0, vertices = 0, sent = 0;
    // Frame timing: interval between loop starts and CPU time spent per frame.
    cpuStartTiming(0);
    u32 frame_start = cpuGetTiming();
    u32 frame_us = 16715, work_us = 0;
    u32 phase_us[4] = { 0 }; // update, text, scene, Link

    // The help text never changes: print it once. Only the status lines below
    // it are rewritten, a few times a second and with integer formatting
    // (clearing and reprinting everything each frame cost ~6 ms on a DS).
    consoleClear();
    printf("OOT DSi - PLAYER TEST\n");
    printf("--------------------------------");
    printf("D-PAD: move (camera-relative)\n");
    printf("Y + D-PAD: walk\n");
    printf("A while moving: roll\n");
    printf("L: center camera\n");
    printf("START: exit\n");
    int frame_counter = 0;

    while (1) {
        swiWaitForVBlank();
        const u32 now = cpuGetTiming();
        frame_us = timerTicks2usec(now - frame_start);
        frame_start = now;
        scanKeys();
        uint16_t held = keysHeld();
        uint16_t down = keysDown();
#ifdef AUTOPLAY_TEST
        // Scripted input for emulator screenshots (make DEFINES=-DAUTOPLAY_TEST):
        // stand for 1 s, run up for 3 s, run right for 1.5 s, then stand.
        static int autoplay_frame;
        autoplay_frame++;
        held = autoplay_frame > 60 && autoplay_frame <= 240 ? KEY_UP
             : autoplay_frame > 240 && autoplay_frame <= 330 ? KEY_RIGHT : 0;
        down = 0;
#endif
        if (held & KEY_START) break;

        // Fixed 60 Hz simulation steps: if the last frame took longer than one
        // vblank, catch up so speed, turning and animation stay correct.
        int steps = (int)((frame_us + 8357) / 16715);
        if (steps < 1) steps = 1;
        if (steps > 4) steps = 4;
        if (down & KEY_L) camera_recenter = 1;
        for (int i = 0; i < steps; i++) {
            update_player(&player, oot_camera_input_yaw(&cam), held, i == 0 ? down : 0);
            // OOT's camera runs once per 20 Hz game frame.
            if (++sim_step % 3 == 0) {
                oot_camera_update(&cam, player.x, player.y, player.z, player.shape_yaw, camera_recenter);
                camera_recenter = 0;
            }
        }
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
                STATUS(14, "%s %s", textures_ok ? "Link" : "TEXTURE UPLOAD FAILED",
                       player.state == STATE_ROLL ? "roll" : player.speed == 0.0f ? "wait"
                       : player.speed > WALK_RUN_SPEED ? "run" : "walk");
            else
                STATUS(14, "Placeholder (no Link model)");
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
        gluLookAt(eye[0] * OOT_TO_DS, eye[1] * OOT_TO_DS, eye[2] * OOT_TO_DS,
                  at[0] * OOT_TO_DS, at[1] * OOT_TO_DS, at[2] * OOT_TO_DS,
                  0.0f, 1.0f, 0.0f);
        // Lights are set after the camera so their directions are in world space.
        if (use_scene) {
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
        // Polygon/vertex RAM use this frame (the DS caps them at 2048/6144).
        const u32 t_end = cpuGetTiming();
        work_us = timerTicks2usec(t_end - frame_start);
        phase_us[0] = timerTicks2usec(t_update - frame_start);
        phase_us[1] = timerTicks2usec(t_text - t_update);
        phase_us[2] = timerTicks2usec(t_scene - t_text);
        phase_us[3] = timerTicks2usec(t_end - t_scene);
        glGetInt(GL_GET_POLYGON_RAM_COUNT, &polygons);
        glGetInt(GL_GET_VERTEX_RAM_COUNT, &vertices);
        // W-buffering gives better depth precision for this 3D scene.
        glFlush(GL_WBUFFERING);
    }

    return 0;
}
