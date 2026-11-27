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

// ---- Camera (an approximation of OOT's normal "follow" camera) -----------------
#define CAM_DISTANCE   170.0f   // world units behind Link
#define CAM_EYE_HEIGHT  70.0f
#define CAM_AT_HEIGHT   32.0f
#define CAM_SWING_RATE 0x0C0    // max auto-swing per vblank while running
#define CAM_CENTER_RATE 0x0C00  // recentering per vblank after pressing L

// Crossfade length when switching between idle, moving and rolling.
#define MORPH_VBLANKS 12

typedef enum { STATE_GROUND, STATE_ROLL } PlayerState;
typedef enum { POSE_WAIT, POSE_MOVE, POSE_ROLL } PoseKind;

typedef struct {
    float x, z;        // world units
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
} Player;

typedef struct {
    float x, z;        // eye position, world units
    int centering;     // vblanks of L-button recentering left
} Camera;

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
    glTranslatef(p->x * OOT_TO_DS, 0.0f, p->z * OOT_TO_DS);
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
    glTranslatef(p->x * OOT_TO_DS, 0.0f, p->z * OOT_TO_DS);
    glRotateYi(p->shape_yaw >> 1); // libnds uses 32768 units per circle
    link_model_draw(p->pose);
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

static void update_player(Player *p, const Camera *cam, uint16_t held, uint16_t down)
{
    // D-pad direction relative to the camera, like the control stick.
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  dx -= 1;
    if (held & KEY_RIGHT) dx += 1;
    if (held & KEY_UP)    dy += 1;
    if (held & KEY_DOWN)  dy -= 1;
    const int has_input = dx != 0 || dy != 0;

    const s16 cam_yaw = atan2_angle(p->x - cam->x, p->z - cam->z);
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
    p->x += sinf(angle_to_rad(p->yaw)) * p->speed * DT;
    p->z += cosf(angle_to_rad(p->yaw)) * p->speed * DT;
    const float limit = HALF_TERRAIN_OOT - 20.0f;
    if (p->x < -limit) p->x = -limit;
    if (p->x >  limit) p->x =  limit;
    if (p->z < -limit) p->z = -limit;
    if (p->z >  limit) p->z =  limit;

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

static void update_camera(Camera *cam, const Player *p, uint16_t down)
{
    // Keep a fixed distance like a leash: running towards the camera pushes
    // it back, running sideways makes it turn.
    float dx = cam->x - p->x;
    float dz = cam->z - p->z;
    s16 cam_dir = atan2_angle(dx, dz); // direction from Link to the camera

    if (down & KEY_L) cam->centering = 20;
    const s16 behind = p->shape_yaw + 0x8000;
    if (cam->centering > 0) {
        // Like Z-targeting with nothing to target: swing behind Link.
        cam->centering--;
        cam_dir = step_angle(cam_dir, behind, CAM_CENTER_RATE);
    } else if (p->speed > 0.0f) {
        // Slowly swing behind Link while he runs, but not when he runs
        // towards the camera.
        const s16 diff = (s16)(behind - cam_dir);
        if (diff < 0x6000 && diff > -0x6000)
            cam_dir = step_angle(cam_dir, behind, (int)(CAM_SWING_RATE * p->speed / RUN_SPEED_LIMIT));
    }

    cam->x = p->x + sinf(angle_to_rad(cam_dir)) * CAM_DISTANCE;
    cam->z = p->z + cosf(angle_to_rad(cam_dir)) * CAM_DISTANCE;
}

int main(void)
{
    consoleDemoInit();
    videoSetMode(MODE_0_3D);
    glInit();
    glEnable(GL_ANTIALIAS);
    // Link's textures live in VRAM bank A (128 KiB; the model needs ~19 KiB).
    vramSetBankA(VRAM_A_TEXTURE);
    glEnable(GL_TEXTURE_2D);
    const int textures_ok = link_model_init();
    glClearColor(4, 6, 12, 31);
    glClearPolyID(63);
    glClearDepth(0x7FFF);
    glViewport(0, 0, 255, 191);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(60.0f, 256.0f / 192.0f, 0.1f, 50.0f);
    glMatrixMode(GL_MODELVIEW);

    Player player = { 0 };
    player.z = 100.0f;
    player.shape_yaw = player.yaw = (s16)0x8000; // facing away from the camera
    player.pose_kind = POSE_WAIT;
    update_pose(&player);
    Camera cam = { player.x, player.z + CAM_DISTANCE, 0 };
    const int use_link = link_model_available();

    while (1) {
        swiWaitForVBlank();
        scanKeys();
        const uint16_t held = keysHeld();
        const uint16_t down = keysDown();
        if (held & KEY_START) break;

        update_player(&player, &cam, held, down);
        update_camera(&cam, &player, down);

        consoleClear();
        printf("OOT DSi - PLAYER TEST\n");
        printf("----------------------\n");
        printf("D-PAD: move (camera-relative)\n");
        printf("Y + D-PAD: walk\n");
        printf("A while moving: roll\n");
        printf("L: center camera\n");
        printf("START: exit\n\n");
        printf("Speed: %.2f\n", player.speed);
        printf("Facing: %d deg\n\n", (int)((u16)player.shape_yaw * 360 / 65536));
        if (use_link)
            printf("Model: child Link, %d tris\n%sState: %s",
                   link_model_triangle_count(),
                   textures_ok ? "" : "TEXTURE UPLOAD FAILED\n",
                   player.state == STATE_ROLL ? "roll" : player.speed == 0.0f ? "wait"
                   : player.speed > WALK_RUN_SPEED ? "run" : "walk");
        else
            printf("Model: placeholder\n(run convert_link_child.py)");

        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        gluLookAt(cam.x * OOT_TO_DS, CAM_EYE_HEIGHT * OOT_TO_DS, cam.z * OOT_TO_DS,
                  player.x * OOT_TO_DS, CAM_AT_HEIGHT * OOT_TO_DS, player.z * OOT_TO_DS,
                  0.0f, 1.0f, 0.0f);
        // Light 0 is set after the camera so its direction is in world space.
        glLight(0, RGB15(31, 31, 31), floattov10(0.25f), floattov10(-0.75f), floattov10(-0.6f));
        glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
        draw_terrain();
        if (use_link)
            draw_link(&player);
        else
            draw_placeholder(&player);
        // W-buffering gives better depth precision for this 3D scene.
        glFlush(GL_WBUFFERING);
    }

    return 0;
}
