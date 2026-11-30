// SPDX-License-Identifier: CC0-1.0
// Deku Nuts and test rocks. See projectile.h.
//
// The Deku Nut's flight is an approximation: the reference checkout used for
// this prototype has the player actor but not EnArrow, which flies the nut.
#include <math.h>
#include "projectile.h"
#include "sfx.h"
#include "scene.h"
#include "hud.h"

#define PI 3.14159265358979323846f
#define DT (1.0f / 3.0f)

#define MAX_PROJECTILES 8
#define ROCK_SPEED      10.0f   // per 20 Hz frame (an Octorok's rock)
#define ROCK_START      160.0f  // distance from Link it is thrown from
#define ROCK_HEIGHT     25.0f   // flies at Link's chest
#define ROCK_RADIUS     8.0f
#define ROCK_RANGE      400.0f  // breaks after flying this far
#define ROCK_DAMAGE     8       // half a heart
#define LINK_RADIUS     12.0f   // child Link's body cylinder
#define NUT_SPEED       10.0f
#define NUT_VEL_Y       2.0f
#define NUT_GRAVITY     -1.0f
#define NUT_SIZE        5.0f
#define BURST_FRAMES    10      // 20 Hz frames the flash lasts
#define FLASH_STEPS     24      // 60 Hz steps the screen flash takes to fade

typedef enum { KIND_NONE, KIND_ROCK, KIND_NUT, KIND_BURST } Kind;

typedef struct {
    Kind kind;
    float x, y, z;
    float vx, vy, vz;           // per 20 Hz frame
    float travelled;
    int reflected;              // bounced off the shield: harmless now
    int timer;                  // 60 Hz steps
} Projectile;

static Projectile list[MAX_PROJECTILES];
static int flash, burst_now;
static int nut_texture;

void projectiles_textures_unload(void)
{
    if (nut_texture) glDeleteTextures(1, &nut_texture);
    nut_texture = 0;
}

void projectiles_init(void)
{
    const u16 *pixels = hud_nut_texture();
    if (!pixels) return;
    glGenTextures(1, &nut_texture);
    glBindTexture(0, nut_texture);
    if (!glTexImage2D(0, 0, GL_RGBA, 32, 32, 0, TEXGEN_TEXCOORD, pixels)) nut_texture = 0;
    glBindTexture(0, 0);
}

void projectiles_reset(void)
{
    for (int i = 0; i < MAX_PROJECTILES; i++) list[i].kind = KIND_NONE;
    flash = 0;
}

static Projectile *spawn(Kind kind)
{
    for (int i = 0; i < MAX_PROJECTILES; i++)
        if (list[i].kind == KIND_NONE) {
            list[i] = (Projectile){ .kind = kind };
            return &list[i];
        }
    return NULL;
}

static float angle_to_rad(s16 a) { return a * (2.0f * PI / 65536.0f); }

void projectile_test_rock(const Player *p, s16 cam_yaw, s16 dir)
{
    Projectile *r = spawn(KIND_ROCK);
    if (!r) return;
    const float a = angle_to_rad((s16)(cam_yaw + dir));
    const float sx = sinf(a), sz = cosf(a);
    r->x = p->x + sx * ROCK_START;
    r->z = p->z + sz * ROCK_START;
    r->y = p->y + ROCK_HEIGHT;
    r->vx = -sx * ROCK_SPEED;
    r->vz = -sz * ROCK_SPEED;
}

void projectile_throw_nut(const float pos[3], s16 yaw)
{
    Projectile *n = spawn(KIND_NUT);
    if (!n) return;
    n->x = pos[0]; n->y = pos[1]; n->z = pos[2];
    n->vx = sinf(angle_to_rad(yaw)) * NUT_SPEED;
    n->vz = cosf(angle_to_rad(yaw)) * NUT_SPEED;
    n->vy = NUT_VEL_Y;
}

// Did the step from (ox, oy, oz) to the projectile's position meet a wall or
// the floor?
static int hits_scene(Projectile *q, float ox, float oz, int has_scene)
{
    if (!has_scene) return q->y < 0.0f;
    float x = q->x, z = q->z;
    SceneWall w;
    scene_push_walls(&x, &z, q->y, 4.0f, &w);
    if (w.hit) {
        q->x = x; q->z = z;
        return 1;
    }
    float fy;
    if (scene_floor_height(q->x, q->z, q->y + 20.0f, &fy) && q->y <= fy) {
        q->y = fy + 1.0f;
        return 1;
    }
    (void)ox; (void)oz;
    return 0;
}

void projectiles_update(Player *p, int has_scene)
{
    if (flash > 0) flash--;
    burst_now = 0;
    for (int i = 0; i < MAX_PROJECTILES; i++) {
        Projectile *q = &list[i];
        if (q->kind == KIND_NONE) continue;
        q->timer++;
        if (q->kind == KIND_BURST) {
            if (q->timer >= BURST_FRAMES * 3) q->kind = KIND_NONE;
            continue;
        }
        const float ox = q->x, oz = q->z;
        if (q->kind == KIND_NUT) q->vy += NUT_GRAVITY * DT;
        q->x += q->vx * DT;
        q->y += q->vy * DT;
        q->z += q->vz * DT;
        q->travelled += sqrtf(q->vx * q->vx + q->vz * q->vz) * DT;

        if (q->kind == KIND_ROCK && !q->reflected) {
            // Against Link's body cylinder.
            const float dx = q->x - p->x, dz = q->z - p->z;
            if (dx * dx + dz * dz < (LINK_RADIUS + ROCK_RADIUS) * (LINK_RADIUS + ROCK_RADIUS) &&
                q->y > p->y - ROCK_RADIUS && q->y < p->body_top + ROCK_RADIUS) {
                // The rock's own position, just behind where it touched,
                // is where the hit comes from.
                const PlayerHit hit = { .damage = ROCK_DAMAGE, .x = q->x - q->vx, .z = q->z - q->vz,
                                        .blockable = 1 };
                const int r = player_hit(p, &hit);
                if (r == PLAYER_HIT_BLOCKED) {
                    // Bounced back off the shield.
                    q->vx = -q->vx;
                    q->vz = -q->vz;
                    q->reflected = 1;
                    q->travelled = 0.0f;
                } else if (r == PLAYER_HIT_DAMAGED) {
                    q->kind = KIND_NONE;
                }
                if (q->kind == KIND_NONE) continue;
            }
        }
        if (hits_scene(q, ox, oz, has_scene)) {
            if (q->kind == KIND_NUT) {
                // The nut bursts in a flash of light.
                q->kind = KIND_BURST;
                q->timer = 0;
                flash = FLASH_STEPS;
                burst_now = 1;
                sfx_play(SFX_DEKU_NUT, 127, 64);
            } else {
                q->kind = KIND_NONE;
            }
            continue;
        }
        if (q->travelled > ROCK_RANGE) q->kind = KIND_NONE;
    }
}

int projectiles_nut_burst(void) { return burst_now; }

int projectiles_flash(void)
{
    return (flash * 16 + FLASH_STEPS - 1) / FLASH_STEPS;
}

static void draw_rock(float size)
{
    // An octahedron, lit by its fixed shading.
    static const s8 v[6][3] = { {0, 1, 0}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}, {0, 0, -1}, {0, -1, 0} };
    static const u8 f[8][3] = { {0, 1, 2}, {0, 2, 3}, {0, 3, 4}, {0, 4, 1}, {5, 2, 1}, {5, 3, 2}, {5, 4, 3}, {5, 1, 4} };
    const int s = floattov16(size);
    glBegin(GL_TRIANGLES);
    for (int k = 0; k < 8; k++) {
        const int shade = k < 4 ? 20 - k * 2 : 11 - (k - 4);
        glColor3b(shade * 5, shade * 4, shade * 3);
        for (int j = 0; j < 3; j++) {
            const s8 *c = v[f[k][j]];
            glVertex3v16(c[0] * s, c[1] * s, c[2] * s);
        }
    }
    glEnd();
}

static void billboard(float half, int textured)
{
    const int h = floattov16(half);
    glBegin(GL_QUADS);
    if (textured) glTexCoord2t16(0, 32 << 4);
    glVertex3v16(-h, -h, 0);
    if (textured) glTexCoord2t16(32 << 4, 32 << 4);
    glVertex3v16(h, -h, 0);
    if (textured) glTexCoord2t16(32 << 4, 0);
    glVertex3v16(h, h, 0);
    if (textured) glTexCoord2t16(0, 0);
    glVertex3v16(-h, h, 0);
    glEnd();
}

void projectiles_draw(const float eye[3], float world_to_ds)
{
    for (int i = 0; i < MAX_PROJECTILES; i++) {
        const Projectile *q = &list[i];
        if (q->kind == KIND_NONE) continue;
        glPushMatrix();
        glTranslatef(q->x * world_to_ds, q->y * world_to_ds, q->z * world_to_ds);
        // Face the camera (yaw only).
        const float yaw = atan2f(eye[0] - q->x, eye[2] - q->z);
        glRotateYi((int)(yaw * (16384.0f / PI)));
        if (q->kind == KIND_ROCK) {
            glBindTexture(0, 0);
            glPolyFmt(POLY_ALPHA(31) | POLY_CULL_BACK | POLY_FOG);
            glRotateXi(q->timer * 300);
            draw_rock(ROCK_RADIUS * world_to_ds);
        } else if (q->kind == KIND_NUT) {
            glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_FOG);
            glColor3b(255, 255, 255);
            if (nut_texture) {
                glBindTexture(0, nut_texture);
                glTexParameter(0, TEXGEN_TEXCOORD);
                billboard(NUT_SIZE * world_to_ds, 1);
            } else {
                glBindTexture(0, 0);
                glColor3b(150, 100, 40);
                billboard(NUT_SIZE * 0.6f * world_to_ds, 0);
            }
        } else {
            // The burst: a translucent white disc swelling and fading.
            const int t = q->timer;
            const int alpha = 24 - t * 24 / (BURST_FRAMES * 3);
            glBindTexture(0, 0);
            glPolyFmt(POLY_ALPHA(alpha < 1 ? 1 : alpha) | POLY_CULL_NONE | POLY_ID(1));
            glColor3b(255, 255, 230);
            const float r = (4.0f + t * 0.8f) * world_to_ds;
            glBegin(GL_TRIANGLES);
            for (int k = 0; k < 8; k++) {
                const float a0 = k * (PI / 4.0f), a1 = (k + 1) * (PI / 4.0f);
                glVertex3f(0.0f, 0.0f, 0.0f);
                glVertex3f(cosf(a0) * r, sinf(a0) * r, 0.0f);
                glVertex3f(cosf(a1) * r, sinf(a1) * r, 0.0f);
            }
            glEnd();
        }
        glPopMatrix(1);
    }
    glBindTexture(0, 0);
}
