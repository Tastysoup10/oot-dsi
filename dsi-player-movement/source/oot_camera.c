// SPDX-License-Identifier: CC0-1.0
// OOT-style follow camera. See oot_camera.h.
//
// Values come from the decompilation's documentation of the NORMAL0 camera
// setting (sSetNormal0ModeNormalData), the camera registers' defaults
// (sOREGInit) and child Link's camera height (Player_GetHeight = 44).
#include <math.h>
#include "oot_camera.h"

#define PI 3.14159265358979323846f

// Player_GetHeight for child Link, and the y normalisation Camera_Normal1
// applies: 1 + R_CAM_YOFFSET_NORM - R_CAM_YOFFSET_NORM * (68 / height).
#define PLAYER_HEIGHT   44.0f
#define YOFFSET_NORM    (-0.10f)
#define Y_NORMAL        (1.0f + YOFFSET_NORM - YOFFSET_NORM * (68.0f / PLAYER_HEIGHT))
#define DATA_SCALE      (Y_NORMAL * PLAYER_HEIGHT * 0.01f)

// NORMAL0: yOffset -20, eyeDist 200, eyeDistNext 300, pitchTarget 10 deg,
// yawUpdateRateTarget 12, maxYawUpdate 35 %, atLerpStepScale 60 %.
#define Y_OFFSET        (-20.0f * DATA_SCALE)
#define DIST_MIN        (200.0f * DATA_SCALE)
#define DIST_MAX        (300.0f * DATA_SCALE)
#define PITCH_TARGET    1820          // CAM_DEG_TO_BINANG(10)
#define YAW_RATE_TARGET 12.0f
#define MAX_YAW_UPDATE  0.35f
#define AT_LERP_MAX     0.60f

// Camera register defaults (sOREGInit).
#define XZ_OFFSET_UPDATE_RATE    0.05f   // OREG(2)
#define Y_OFFSET_UPDATE_RATE     0.05f   // OREG(3)
#define R_UPDATE_RATE_INV        20.0f   // OREG(6)
#define PITCH_UPDATE_RATE_INV    16.0f   // OREG(7)
#define SPEED_RATIO_SCALE        1.50f   // OREG(8)
#define STEP_SCALE_XZ            0.50f   // OREG(25)
#define STEP_SCALE_Y             0.20f   // OREG(26)
#define AT_LERP_MIN              0.12f   // OREG(41)
#define AT_LERP_FAC              1.10f   // OREG(42)
#define MAX_PITCH                14500.0f // OREG(5)
#define STILL_YAW_FACTOR         0.30f   // OREG(48)
#define YAW_ACCEL_FACTOR         0.70f   // OREG(49)
#define SWING_TIMER_DELAY        20      // OREG(50)
#define SWING_TIMER_RAMP         20      // OREG(51)
#define RUN_SPEED_LIMIT          5.5f    // func_8002DCE4: R_RUN_SPEED_LIMIT / 100

typedef struct { float r; s16 pitch, yaw; } Geo;

static s16 to_binang(float rad) { return (s16)(int)(rad * (32768.0f / PI)); }
static float from_binang(s16 a) { return a * (PI / 32768.0f); }

// OLib_Vec3fDiffToVecGeo: pitch is elevation above the horizontal.
static Geo geo_diff(const float *from, const float *to)
{
    const float dx = to[0] - from[0], dy = to[1] - from[1], dz = to[2] - from[2];
    const float xz = sqrtf(dx * dx + dz * dz);
    Geo g = { sqrtf(dx * dx + dy * dy + dz * dz), to_binang(atan2f(dy, xz)), to_binang(atan2f(dx, dz)) };
    return g;
}

static void add_geo(const float *base, Geo g, float *out)
{
    const float p = from_binang(g.pitch), y = from_binang(g.yaw);
    out[0] = base[0] + g.r * cosf(p) * sinf(y);
    out[1] = base[1] + g.r * sinf(p);
    out[2] = base[2] + g.r * cosf(p) * cosf(y);
}

static float lerp_ceil_f(float target, float cur, float step, float min_diff)
{
    const float diff = target - cur;
    return fabsf(diff) >= min_diff ? cur + diff * step : target;
}

static s16 lerp_ceil_s(s16 target, s16 cur, float step, s16 min_diff)
{
    const s16 diff = target - cur;
    if ((diff < 0 ? -diff : diff) >= min_diff)
        return (s16)(cur + (s16)(diff * step + 0.5f));
    return target;
}

static float interpolate_curve(float a, float b)
{
    const float t = 0.4f;
    const float abs_b = fabsf(b);
    if (a < abs_b)
        return 1.0f;
    if (a * (1.0f - t) > abs_b)
        return (b * b * (1.0f - t)) / ((a * (1.0f - t)) * (a * (1.0f - t)));
    return 1.0f - ((a - abs_b) * (a - abs_b) * t) / ((0.4f * a) * (0.4f * a));
}

void oot_camera_init(OotCamera *c, float x, float y, float z, s16 yaw)
{
    c->to_at[0] = 0.0f; c->to_at[1] = PLAYER_HEIGHT + Y_OFFSET; c->to_at[2] = 0.0f;
    c->at[0] = x; c->at[1] = y + c->to_at[1]; c->at[2] = z;
    const Geo g = { DIST_MAX, PITCH_TARGET, (s16)(yaw + 0x8000) };
    add_geo(c->at, g, c->eye);
    for (int i = 0; i < 3; i++) {
        c->prev_at[i] = c->at[i];
        c->prev_eye[i] = c->eye[i];
    }
    c->dist = DIST_MAX;
    c->yaw_rate_inv = 100.0f;          // Camera_Init
    c->pitch_rate_inv = PITCH_UPDATE_RATE_INV;
    c->r_rate_inv = R_UPDATE_RATE_INV;
    c->xz_offset_rate = XZ_OFFSET_UPDATE_RATE;
    c->y_offset_rate = Y_OFFSET_UPDATE_RATE;
    c->at_lerp_scale = AT_LERP_MAX;
    c->swing_update_rate = YAW_RATE_TARGET;
    c->prev_xz_speed = 0.0f;
    c->last_player_x = x;
    c->last_player_z = z;
    c->start_swing_timer = SWING_TIMER_DELAY + SWING_TIMER_RAMP;
    c->swing_yaw_target = g.yaw;
    c->centering = 0;
}

// Camera_CalcDefaultYaw: turn behind the player while they move; strongly
// when they run across or away from the view, barely when running at it.
static s16 calc_default_yaw(const OotCamera *c, s16 cur, s16 target, float xz_speed,
                            float speed_ratio, float accel)
{
    const s16 ang_delta = target - (s16)(cur - 0x7FFF);
    const float speed_t = xz_speed > 0.001f ? (s16)(ang_delta - 0x7FFF) / 32767.0f : STILL_YAW_FACTOR;
    const float upd_speed = interpolate_curve(MAX_YAW_UPDATE, speed_t);
    float velocity = upd_speed + (1.0f - upd_speed) * accel;
    if (velocity < 0.0f) velocity = 0.0f;
    const float vel_factor = interpolate_curve(0.5f, speed_ratio);
    return cur + (s16)(ang_delta * velocity * vel_factor * (1.0f / c->yaw_rate_inv));
}

// Camera_CalcDefaultPitch: ease towards the target pitch.
static s16 calc_default_pitch(const OotCamera *c, s16 cur, s16 target)
{
    const s16 abs_cur = cur < 0 ? -cur : cur;
    float step;
    if ((target < 0 ? -target : target) < abs_cur) {
        step = (1.0f / c->pitch_rate_inv) * 3.0f;
    } else {
        const float t = abs_cur * (1.0f / MAX_PITCH);
        step = (1.0f / c->pitch_rate_inv) * interpolate_curve(0.8f, 1.0f - t);
    }
    return lerp_ceil_s(target, cur, step, 10);
}

void oot_camera_update(OotCamera *c, float x, float y, float z, s16 shape_yaw, int recenter)
{
    for (int i = 0; i < 3; i++) {
        c->prev_at[i] = c->at[i];
        c->prev_eye[i] = c->eye[i];
    }

    // Camera_Update: player speed over this frame.
    const float mx = x - c->last_player_x, mz = z - c->last_player_z;
    const float xz_speed = sqrtf(mx * mx + mz * mz);
    c->last_player_x = x;
    c->last_player_z = z;
    float speed_ratio = xz_speed / (RUN_SPEED_LIMIT * SPEED_RATIO_SCALE);
    if (speed_ratio > 1.0f) speed_ratio = 1.0f;

    const Geo at_eye = geo_diff(c->at, c->eye);   // at -> eye (== eyeNext)

    // Standing still: after a delay, start swinging back behind the player.
    if (xz_speed > 0.001f) {
        c->start_swing_timer = SWING_TIMER_DELAY + SWING_TIMER_RAMP;
    } else if (c->start_swing_timer > 0) {
        if (c->start_swing_timer > SWING_TIMER_DELAY)
            c->swing_yaw_target = at_eye.yaw +
                (s16)((s16)(shape_yaw - 0x7FFF) - at_eye.yaw) / c->start_swing_timer;
        c->start_swing_timer--;
    }

    const float step_xz = speed_ratio * STEP_SCALE_XZ;
    const float step_y = speed_ratio * STEP_SCALE_Y;
    float accel = (xz_speed - c->prev_xz_speed) * 0.333333f;
    if (accel > 1.0f) accel = 1.0f;
    if (accel > -1.0f) accel = -1.0f;    // as in the game: effectively always -1
    c->prev_xz_speed = xz_speed;

    c->yaw_rate_inv = lerp_ceil_f(c->swing_update_rate - c->swing_update_rate * YAW_ACCEL_FACTOR * accel,
                                  c->yaw_rate_inv, step_xz, 0.1f);
    c->pitch_rate_inv = lerp_ceil_f(PITCH_UPDATE_RATE_INV, c->pitch_rate_inv, step_y, 0.1f);
    c->xz_offset_rate = lerp_ceil_f(XZ_OFFSET_UPDATE_RATE, c->xz_offset_rate, step_xz, 0.1f);
    c->y_offset_rate = lerp_ceil_f(Y_OFFSET_UPDATE_RATE, c->y_offset_rate, step_y, 0.1f);

    // Camera_CalcAtDefault: the look-at point eases towards the player's head.
    c->to_at[0] = lerp_ceil_f(0.0f, c->to_at[0], c->xz_offset_rate, 0.1f);
    c->to_at[1] = lerp_ceil_f(PLAYER_HEIGHT + Y_OFFSET, c->to_at[1], c->y_offset_rate, 0.1f);
    c->to_at[2] = lerp_ceil_f(0.0f, c->to_at[2], c->xz_offset_rate, 0.1f);
    const float at_target[3] = { x + c->to_at[0], y + c->to_at[1], z + c->to_at[2] };
    for (int i = 0; i < 3; i++)
        c->at[i] = lerp_ceil_f(at_target[i], c->at[i], c->at_lerp_scale, 0.2f);

    // Camera_ClampDist: elastic distance between the minimum and maximum.
    Geo adj = geo_diff(c->at, c->eye);
    float dist_target, r_target;
    if (adj.r < DIST_MIN) { dist_target = DIST_MIN; r_target = R_UPDATE_RATE_INV; }
    else if (adj.r > DIST_MAX) { dist_target = DIST_MAX; r_target = R_UPDATE_RATE_INV; }
    else { dist_target = adj.r; r_target = 1.0f; }
    c->r_rate_inv = lerp_ceil_f(r_target, c->r_rate_inv, STEP_SCALE_XZ, 0.1f);
    c->dist = adj.r = lerp_ceil_f(dist_target, c->dist, 1.0f / c->r_rate_inv, 0.2f);

    if (recenter)
        c->centering = 10;
    if (c->centering > 0) {
        // L: swing behind Link quickly (parallel camera with nothing targeted).
        c->centering--;
        adj.yaw = lerp_ceil_s((s16)(shape_yaw + 0x8000), at_eye.yaw, 0.35f, 10);
        adj.pitch = calc_default_pitch(c, at_eye.pitch, PITCH_TARGET);
    } else if (c->start_swing_timer <= 0) {
        adj.pitch = at_eye.pitch;
        adj.yaw = lerp_ceil_s(c->swing_yaw_target, at_eye.yaw, 1.0f / c->yaw_rate_inv, 10);
    } else {
        adj.yaw = calc_default_yaw(c, at_eye.yaw, shape_yaw, xz_speed, speed_ratio, accel);
        adj.pitch = calc_default_pitch(c, at_eye.pitch, PITCH_TARGET);
    }
    if (adj.pitch > 0x38A4) adj.pitch = 0x38A4;
    if (adj.pitch < -0x3C8C) adj.pitch = -0x3C8C;
    add_geo(c->at, adj, c->eye);

    c->swing_yaw_target = shape_yaw - 0x7FFF;
    if (c->start_swing_timer <= 0)
        c->swing_update_rate = c->yaw_rate_inv = YAW_RATE_TARGET * 2.0f;

    // Camera_ClampLERPScale
    if (c->at_lerp_scale < AT_LERP_MIN) c->at_lerp_scale = AT_LERP_MIN;
    else if (c->at_lerp_scale >= AT_LERP_MAX) c->at_lerp_scale = AT_LERP_MAX;
    else c->at_lerp_scale *= AT_LERP_FAC;
}

void oot_camera_view(const OotCamera *c, float t, float eye[3], float at[3])
{
    for (int i = 0; i < 3; i++) {
        eye[i] = c->prev_eye[i] + (c->eye[i] - c->prev_eye[i]) * t;
        at[i] = c->prev_at[i] + (c->at[i] - c->prev_at[i]) * t;
    }
}

s16 oot_camera_input_yaw(const OotCamera *c)
{
    return to_binang(atan2f(c->at[0] - c->eye[0], c->at[2] - c->eye[2]));
}
