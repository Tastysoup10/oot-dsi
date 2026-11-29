// SPDX-License-Identifier: CC0-1.0
// Z-targeting. See attention.h.
#include <math.h>
#include "attention.h"
#include "npc.h"
#include "enemy.h"
#include "text.h"

#define PI 3.14159265358979323846f
#define OOT_TO_DS (100.0f / 4096.0f)

// sAttentionRanges: { range, lock-on leash range } per ATTENTION_RANGE_*.
static const float attention_ranges[10][2] = {
    { 70, 140 }, { 170, 255 }, { 280, 5600 }, { 350, 525 }, { 700, 1050 },
    { 1000, 1500 }, { 100, 105.36842f }, { 140, 163.33333f }, { 240, 576 }, { 280, 280000 },
};

static int abs_s16(s16 v) { return v < 0 ? -v : v; }
static s16 yaw_to(float dx, float dz) { return (s16)(atan2f(dx, dz) * (32768.0f / PI)); }

static int same_actor(const AttnActor *a, const AttnActor *b)
{
    return a->kind != ATTN_NONE && a->kind == b->kind && a->index == b->index;
}

// ---- View projection (Actor_ProjectPos) -------------------------------------

typedef struct { float eye[3], f[3], r[3], u[3], tan_y, tan_x; } View;

static void view_init(View *v, const float eye[3], const float at[3], float fovy)
{
    float f[3] = { at[0] - eye[0], at[1] - eye[1], at[2] - eye[2] };
    const float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (int i = 0; i < 3; i++) { f[i] /= fl; v->f[i] = f[i]; v->eye[i] = eye[i]; }
    // right = forward x up, up' = right x forward (as gluLookAt)
    float r[3] = { -f[2], 0.0f, f[0] };
    const float rl = sqrtf(r[0] * r[0] + r[2] * r[2]);
    r[0] /= rl; r[2] /= rl;
    v->r[0] = r[0]; v->r[1] = 0.0f; v->r[2] = r[2];
    v->u[0] = r[1] * f[2] - r[2] * f[1];
    v->u[1] = r[2] * f[0] - r[0] * f[2];
    v->u[2] = r[0] * f[1] - r[1] * f[0];
    v->tan_y = tanf(fovy * (PI / 360.0f));
    v->tan_x = v->tan_y * (256.0f / 192.0f);
}

// Normalised device coordinates (-1..1, y up) and view depth of a point.
static void view_project(const View *v, float x, float y, float z, float *nx, float *ny, float *depth)
{
    const float d[3] = { x - v->eye[0], y - v->eye[1], z - v->eye[2] };
    const float zc = d[0] * v->f[0] + d[1] * v->f[1] + d[2] * v->f[2];
    const float xc = d[0] * v->r[0] + d[1] * v->r[1] + d[2] * v->r[2];
    const float yc = d[0] * v->u[0] + d[1] * v->u[1] + d[2] * v->u[2];
    *depth = zc;
    const float w = zc > 0.01f ? zc : 0.01f;
    *nx = xc / (w * v->tan_x);
    *ny = yc / (w * v->tan_y);
}

// Attention_ActorOnScreen: within the screen plus 20 pixels left and right
// and 160 above and below (on OOT's 320x240 screen).
static int on_screen(const View *v, const AttnActor *t)
{
    float nx, ny, depth;
    view_project(v, t->x, t->focus_y, t->z, &nx, &ny, &depth);
    if (depth <= 0.0f) return 0;
    const float sx = (nx + 1.0f) * 160.0f, sy = (1.0f - ny) * 120.0f;
    return sx > -20.0f && sx < 340.0f && sy > -160.0f && sy < 400.0f;
}

// ---- Finding actors (Attention_FindActor) ------------------------------------

// Candidates in sAttentionCategorySearchOrder: enemies, then townspeople,
// then the scene's signs. A candidate with range -1 cannot be targeted now.
static int get_candidate(int scene, int i, AttnActor *t)
{
    float x, y, z, fy;
    int range;
    if (enemy_attention_get(i, &x, &y, &z, &fy, &range)) {
        *t = (AttnActor){ ATTN_ENEMY, i, x, y, z, fy, range };
        return 1;
    }
    int e = 0;
    while (enemy_attention_get(e, &x, &y, &z, &fy, &range)) e++;
    i -= e;
    if (npc_attention_get(i, &x, &y, &z, &fy, &range)) {
        *t = (AttnActor){ ATTN_NPC, i, x, y, z, fy, range };
        return 1;
    }
    int n = 0;
    while (npc_attention_get(n, &x, &y, &z, &fy, &range)) n++;
    if (text_sign_attention_get(scene, i - n, &x, &y, &z, &fy)) {
        *t = (AttnActor){ ATTN_SIGN, i - n, x, y, z, fy, 0 };   // EnKanban: ATTENTION_RANGE_0
        return 1;
    }
    return 0;
}

static float dist_sq(const Player *p, const AttnActor *t)
{
    const float dx = t->x - p->x, dy = t->y - p->y, dz = t->z - p->z;
    return dx * dx + dy * dy + dz * dz;
}

// Attention_WeightedDistToPlayerSq. Returns a negative value for "out".
static float weighted_dist_sq(const Player *p, const AttnActor *t, int locked)
{
    const int yaw = abs_s16((s16)(yaw_to(t->x - p->x, t->z - p->z) - p->shape_yaw));
    const float d = dist_sq(p, t);
    if (locked) {
        // Locked on: anything in the front half, nearer counting for more
        // the more Link faces it.
        if (yaw > 0x4000) return -1.0f;
        return d - d * 0.8f * ((0x4000 - yaw) * (1.0f / 0x8000));
    }
    if (yaw > 0x2AAA) return -1.0f;   // within about 60 degrees of Link's facing
    return d;
}

static void find_actor(const Attention *a, const Player *p, int scene, const View *v, AttnActor *out)
{
    out->kind = ATTN_NONE;
    float best = 1e30f;
    AttnActor t;
    for (int i = 0; get_candidate(scene, i, &t); i++) {
        if (t.range < 0 || same_actor(&t, &a->focus)) continue;
        const float d = weighted_dist_sq(p, &t, a->focus.kind != ATTN_NONE);
        if (d < 0.0f || d >= best) continue;
        const float range = attention_ranges[t.range][0];
        if (d >= range * range || !on_screen(v, &t)) continue;
        best = d;
        *out = t;
    }
}

// Keep the focus actor's position current (characters are placed once, but
// this keeps it right if they move later).
static void refresh(int scene, AttnActor *t)
{
    if (t->kind == ATTN_NONE) return;
    AttnActor c;
    for (int i = 0; get_candidate(scene, i, &c); i++) {
        if (same_actor(&c, t)) {
            if (c.range < 0) break;     // no longer targetable
            *t = c;
            return;
        }
    }
    t->kind = ATTN_NONE;
}

// Attention_ShouldReleaseLockOn: the leash. The distance is scaled by
// range / leash and compared with the range, so the lock holds out to
// sqrt(range * leash).
static int should_release(const Player *p, const AttnActor *t)
{
    const float *r = attention_ranges[t->range];
    return !(dist_sq(p, t) * (r[0] / r[1]) < r[0] * r[0]);
}

// ---- Update ---------------------------------------------------------------------

void attention_reset(Attention *a)
{
    *a = (Attention){ 0 };
    a->reticle_radius = 500.0f;
}

void attention_update(Attention *a, const Player *p, int scene, int z_held, int z_pressed,
                      s16 stick_world_yaw, int stick_active,
                      const float eye[3], const float at[3], float fovy, int enabled)
{
    View v;
    view_init(&v, eye, at, fovy);
    a->frames++;
    refresh(scene, &a->focus);

    // Attention_Update: the next actor Z would lock onto (the arrow). Holding
    // back while locked on hides it.
    const int stick_back = stick_active &&
        ((u16)((s16)(stick_world_yaw - p->shape_yaw) + 0x2000) >> 14) == 2;
    if (!enabled || (a->focus.kind != ATTN_NONE && stick_back))
        a->hover.kind = ATTN_NONE;
    else
        find_actor(a, p, scene, &v, &a->hover);

    // Player_UpdateZTargeting.
    if (!z_held) a->forced_release = 0;
    if (!enabled) {
        a->z_timer = 0;
    } else if (z_held) {
        // Held: the timer counts down to 5 and stays there.
        if (a->z_timer <= 5) a->z_timer = 5;
        else a->z_timer--;
    } else if (a->parallel) {
        a->z_timer = 0;
    } else if (a->z_timer != 0) {
        // Released while locked on: the lock-on lasts 5 more frames, so a
        // quick second press switches to the next target.
        a->z_timer--;
    }
    // For 10 frames after locking on, the leash is ignored.
    const int ignore_leash = a->z_timer >= 6;

    if (a->z_timer != 0) {
        if (z_pressed) {
            if (a->hover.kind != ATTN_NONE) {
                if (!same_actor(&a->hover, &a->focus)) {
                    a->focus = a->hover;
                    a->z_timer = 15;
                }
                a->forced_release = 0;
            } else if (!a->parallel && !a->forced_release) {
                a->parallel = 1;            // Player_SetParallel
            }
        }
        if (a->focus.kind != ATTN_NONE && !ignore_leash && should_release(p, &a->focus)) {
            a->focus.kind = ATTN_NONE;      // Player_ReleaseLockOn
            a->forced_release = 1;
        }
        if (a->focus.kind != ATTN_NONE) {
            a->parallel = 0;
        } else if (!a->parallel) {
            a->focus.kind = ATTN_NONE;      // Player_ClearZTargeting
        }
    } else {
        a->focus.kind = ATTN_NONE;
        a->parallel = 0;
    }

    // The reticle. It is released (but not the lock-on) if the actor is off
    // screen before it has finished zooming in.
    int show = a->focus.kind != ATTN_NONE;
    if (show && a->reticle_spin == 0) {
        float nx, ny, depth;
        view_project(&v, a->focus.x, a->focus.focus_y, a->focus.z, &nx, &ny, &depth);
        if (depth <= 0.0f || fabsf(nx) >= 1.0f || fabsf(ny) >= 1.0f) show = 0;
    }
    if (show) {
        if (!same_actor(&a->focus, &a->reticle)) {
            // Attention_InitReticle: start wide and zoom in.
            a->reticle_radius = 500.0f;
            a->reticle_spin = 0;
            a->reticle_alpha = 255;
        }
        a->reticle = a->focus;
        a->reticle_color_kind = a->focus.kind;
        a->reticle_pos[0] = a->focus.x;
        a->reticle_pos[1] = a->focus.focus_y;
        a->reticle_pos[2] = a->focus.z;
        if (a->reticle_spin == 0) {
            float step = (500.0f - a->reticle_radius) * 3.0f;
            step = step < 30.0f ? 30.0f : step > 100.0f ? 100.0f : step;
            a->reticle_radius -= step;
            if (a->reticle_radius <= 80.0f) {
                a->reticle_radius = 80.0f;
                a->reticle_spin++;
            }
        } else {
            // Zoomed in: spin around the actor.
            a->reticle_spin = (a->reticle_spin + 3) | 0x80;
            a->reticle_radius = 120.0f;
        }
    } else {
        // Released: fade out while expanding.
        a->reticle.kind = ATTN_NONE;
        a->reticle_spin = 0;
        a->reticle_radius += 80.0f;
        if (a->reticle_radius > 500.0f) a->reticle_radius = 500.0f;
        a->reticle_alpha -= 120;
        if (a->reticle_alpha < 0) a->reticle_alpha = 0;
    }
}

int attention_player_mode(const Attention *a, float focus[3])
{
    if (a->focus.kind != ATTN_NONE) {
        focus[0] = a->focus.x;
        focus[1] = a->focus.focus_y;
        focus[2] = a->focus.z;
        return 2;
    }
    return a->parallel ? 1 : 0;
}

int attention_camera_target(const Attention *a, float target[3])
{
    if (a->focus.kind == ATTN_NONE) return 0;
    target[0] = a->focus.x;
    target[1] = a->focus.focus_y;
    target[2] = a->focus.z;
    return 1;
}

// ---- Drawing ---------------------------------------------------------------------

// sAttentionColors primary colour by actor category: people (ACTORCAT_NPC)
// are blue, enemies (ACTORCAT_ENEMY) yellow, signs (ACTORCAT_PROP) green.
static rgb kind_color(int kind)
{
    if (kind == ATTN_ENEMY) return RGB15(31, 31, 0);
    return kind == ATTN_NPC ? RGB15(150 >> 3, 150 >> 3, 255 >> 3) : RGB15(0, 255 >> 3, 0);
}

static void vtx_world(float x, float y, float z)
{
    glVertex3f(x * OOT_TO_DS, y * OOT_TO_DS, z * OOT_TO_DS);
}

// The arrow above the next target: a down-pointing wedge 17 units above its
// focus point, about 14 wide and 18 tall, turning 3000 binary-angle units a
// frame (as the game's arrow does).
static void draw_arrow(const Attention *a)
{
    const AttnActor *t = &a->hover;
    const float yaw = ((a->frames * 3000) & 0xFFFF) * (2.0f * PI / 65536.0f);
    const float c = cosf(yaw), s = sinf(yaw);
    const float bx = t->x, by = t->focus_y + 17.0f, bz = t->z;
    // Wedge corners in its own space: top edge at +-7, depth +-2.5, tip at 0.
    const float hw = 7.0f, hd = 2.5f, h = 18.0f;
    const float corners[5][3] = { { -hw, h, -hd }, { hw, h, -hd }, { hw, h, hd }, { -hw, h, hd }, { 0, 0, 0 } };
    float w[5][3];
    for (int i = 0; i < 5; i++) {
        w[i][0] = bx + corners[i][0] * c + corners[i][2] * s;
        w[i][1] = by + corners[i][1];
        w[i][2] = bz - corners[i][0] * s + corners[i][2] * c;
    }
    const rgb col = kind_color(t->kind);
    const int r = col & 31, g = (col >> 5) & 31, b = (col >> 10) & 31;
    glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_ID(60));
    glBegin(GL_TRIANGLES);
    // Front and back faces bright, the two sides darker, so it reads as solid
    // while it turns.
    static const u8 faces[4][3] = { { 0, 1, 4 }, { 2, 3, 4 }, { 1, 2, 4 }, { 3, 0, 4 } };
    for (int f = 0; f < 4; f++) {
        const int shade = f < 2 ? 31 : 20;
        glColor3b((r * shade / 31) << 3, (g * shade / 31) << 3, (b * shade / 31) << 3);
        for (int k = 0; k < 3; k++) vtx_world(w[faces[f][k]][0], w[faces[f][k]][1], w[faces[f][k]][2]);
    }
    glEnd();
    glBegin(GL_QUADS);
    glColor(col);
    for (int k = 0; k < 4; k++) vtx_world(w[k][0], w[k][1], w[k][2]);
    glEnd();
}

// The lock-on reticle: four small right-angled triangles around the target,
// corners pointing in, in screen space. They zoom in from a wide ring, then
// spin. Sizes are OOT's 320x240 screen units, drawn at the DS's 256x192.
static void draw_reticle(const Attention *a, const float eye[3], const float at[3], float fovy, float near)
{
    const int alpha = a->reticle.kind != ATTN_NONE ? 31 : a->reticle_alpha >> 3;
    if (alpha <= 0 || a->reticle_radius >= 500.0f) return;   // (DS alpha 0 would draw wireframe)
    View v;
    view_init(&v, eye, at, fovy);
    float nx, ny, depth;
    view_project(&v, a->reticle_pos[0], a->reticle_pos[1], a->reticle_pos[2], &nx, &ny, &depth);
    if (depth <= 0.0f) return;
    // While zooming in, the reticle also travels in from the screen centre.
    const float r = a->reticle_radius;
    const float scale = a->reticle.kind != ATTN_NONE ? (500.0f - r) / 420.0f : 1.0f;
    float px = 160.0f * nx * scale, py = 120.0f * ny * scale;    // OOT screen units from the centre, y up
    px = px < -320.0f ? -320.0f : px > 320.0f ? 320.0f : px;
    py = py < -240.0f ? -240.0f : py > 240.0f ? 240.0f : py;
    const float sx = r <= 120.0f ? 0.15f : (r - 120.0f) * 0.001f + 0.15f, sy = 0.15f;
    const float spin = (a->reticle_spin & 0x7F) * (PI / 64.0f);

    const float d = near * 1.05f;
    const float hh = d * tanf(fovy * (PI / 360.0f));
    const float hw = hh * (256.0f / 192.0f);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glBindTexture(0, 0);
    glPolyFmt(POLY_ALPHA(alpha) | POLY_CULL_NONE | POLY_ID(61));
    glColor(kind_color(a->reticle_color_kind));
    glBegin(GL_TRIANGLES);
    static const float tri[3][2] = { { -31, -31 }, { 32, -31 }, { -31, 32 } };
    for (int k = 0; k < 4; k++) {
        const float ang = spin + (k + 1) * (PI / 2.0f);
        const float c = cosf(ang), s = sinf(ang);
        for (int i = 0; i < 3; i++) {
            const float lx = r + tri[i][0], ly = r + tri[i][1];
            const float ox = (lx * c - ly * s) * sx + px, oy = (lx * s + ly * c) * sy + py;
            // OOT screen units to view space at depth d (the DS shows the
            // same view, so the same fraction of the screen).
            glVertex3f(ox / 160.0f * hw, oy / 120.0f * hh, -d);
        }
    }
    glEnd();
    glPopMatrix(1);
}

void attention_draw(const Attention *a, const float eye[3], const float at[3], float fovy, float near)
{
    glBindTexture(0, 0);
    if (a->hover.kind != ATTN_NONE) draw_arrow(a);
    draw_reticle(a, eye, at, fovy, near);
}
