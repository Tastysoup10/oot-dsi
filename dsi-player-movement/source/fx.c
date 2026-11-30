// SPDX-License-Identifier: CC0-1.0
// Hit effects. See fx.h.
#include <math.h>
#include <string.h>
#include "fx.h"
#include "sfx.h"

#if __has_include("fx_model.h")
#include "fx_model.h"
#define FX_PRESENT 1
#else
#define FX_PRESENT 0
#endif

#if FX_PRESENT

#define OOT_TO_DS (100.0f / 4096.0f)
#define MAX_FX 24
#define POLY_ID_FX 50

enum { K_NONE, K_HIT, K_DEATH, K_DUST };

typedef struct {
    int kind, pal, life, age, lifespan;
    float pos[3], vel[3], accel[3];
    float scale, scale_step;   // in the effect's own units
    float half_w, half_h, uv_w, uv_h;
    int bright;                // 0-31: the colour fading to black (DeadDb)
} Fx;

static Fx list[MAX_FX];
static int tex_names[FX_TEXTURE_COUNT * 2];   // the hit marks twice (white, metal)
static int step_tick, n_spawned, tex_ok;
static u32 seed = 777;

static float frand(void)
{
    seed = seed * 1103515245u + 12345u;
    return ((seed >> 16) & 0x7FFF) / 32767.0f;
}

static int upload(int name, const FxTexture *t, int pal)
{
    glBindTexture(0, name);
    if (!glTexImage2D(0, 0, GL_RGB8_A5, t->width, t->height, 0, TEXGEN_TEXCOORD, t->data)) return 0;
    return glColorTableEXT(0, 0, 8, 0, 0, fx_palettes[pal]) != 0;
}

int fx_textures_load(void)
{
    glGenTextures(FX_TEXTURE_COUNT * 2, tex_names);
    for (int i = 0; i < FX_TEXTURE_COUNT; i++) {
        int pal = i >= FX_TEX_DUST ? FX_PAL_DUST : i >= FX_TEX_DEATH ? FX_PAL_DEATH : FX_PAL_HIT;
        if (!upload(tex_names[i], &fx_textures[i], pal)) return 0;
    }
    for (int i = 0; i < FX_TEX_DEATH; i++)
        if (!upload(tex_names[FX_TEXTURE_COUNT + i], &fx_textures[i], FX_PAL_METAL)) return 0;
    glBindTexture(0, 0);
    tex_ok = 1;
    return 1;
}

void fx_textures_unload(void) { glDeleteTextures(FX_TEXTURE_COUNT * 2, tex_names); }

int fx_init(void) { return fx_textures_load(); }

void fx_clear(void) { memset(list, 0, sizeof(list)); }

static Fx *add(int kind)
{
    for (int i = 0; i < MAX_FX; i++)
        if (list[i].kind == K_NONE) {
            memset(&list[i], 0, sizeof(list[i]));
            list[i].kind = kind;
            n_spawned++;
            return &list[i];
        }
    return NULL;
}

void fx_hit(int kind, float x, float y, float z)
{
    Fx *f = add(K_HIT);
    if (!f) return;
    f->pal = kind;
    f->pos[0] = x; f->pos[1] = y; f->pos[2] = z;
    f->life = f->lifespan = 8;               // EffectSsHitMark: 8 frames, a texture each
    f->scale = 3.0f;                         // rScale 300 / 100
    f->half_w = 12.0f; f->half_h = 12.0f;    // gEffHitMarkVtx
    f->uv_w = 24.0f; f->uv_h = 24.0f;
    f->bright = 31;
}

void fx_hit_weapon(int kind, const PlayerWeapon *w, const float c[3], float h)
{
    float p[3];
    for (int k = 0; k < 3; k++) p[k] = (w->quad[0][2][k] + w->quad[0][3][k]) * 0.5f;
    fx_hit(kind, (p[0] + c[0]) * 0.5f, (p[1] + c[1] + h * 0.5f) * 0.5f, (p[2] + c[2]) * 0.5f);
}

void fx_enemy_death(float x, float y, float z)
{
    sfx_play_at(SFX_ENEMY_DIE, x, y, z);
    // EnSt_SpawnDeadEffect: EffectSsDeadDb scale 100, 9 frames, prim white,
    // env blue, the colours fading by 10 a frame.
    Fx *f = add(K_DEATH);
    if (!f) return;
    f->pos[0] = x; f->pos[1] = y; f->pos[2] = z;
    f->life = f->lifespan = 9;
    f->scale = 1.0f;
    f->half_w = 16.0f; f->half_h = 32.0f;    // gEffEnemyDeathFlameVtx
    f->uv_w = 32.0f; f->uv_h = 64.0f;
    f->bright = 31;
}

void fx_dust(float x, float y, float z, int count)
{
    for (int i = 0; i < count; i++) {
        Fx *f = add(K_DUST);
        if (!f) return;
        // func_800286CC (Player): scale 50 growing 30 a frame, 10 frames,
        // drifting up (D_808545B4 / D_808545C0).
        f->pos[0] = x + (frand() - 0.5f) * 10.0f;
        f->pos[1] = y + 3.0f;
        f->pos[2] = z + (frand() - 0.5f) * 10.0f;
        f->vel[1] = 2.0f;
        f->accel[1] = -0.2f;
        f->life = f->lifespan = 10;
        f->scale = 50.0f * 0.0025f;
        f->scale_step = 30.0f * 0.0025f;
        f->half_w = 20.0f; f->half_h = 20.0f;    // gEffDustVtx
        f->uv_w = 32.0f; f->uv_h = 32.0f;
        f->bright = 31;
    }
}

void fx_step(void)
{
#ifdef FX_TEST_SLOW
    if ((++step_tick % 24) != 0) return;   // tests: 8 times slower, to be seen in screenshots
#else
    if ((++step_tick % 3) != 0) return;
#endif
    for (int i = 0; i < MAX_FX; i++) {
        Fx *f = &list[i];
        if (f->kind == K_NONE) continue;
        f->age++;
        if (--f->life < 0) { f->kind = K_NONE; continue; }
        for (int k = 0; k < 3; k++) {
            f->vel[k] += f->accel[k];
            f->pos[k] += f->vel[k];
        }
        f->scale += f->scale_step;
        if (f->kind == K_DEATH) {
            f->bright -= 1;                  // 10 of 255 a frame, in 31sts
            if (f->bright < 0) f->bright = 0;
        }
    }
}

static int frame_texture(const Fx *f)
{
    switch (f->kind) {
    case K_HIT: {
        int t = f->age;                      // rTexIndex = 7 - life
        if (t > 7) t = 7;
        return (f->pal == FX_HIT_METAL ? FX_TEXTURE_COUNT : 0) + FX_TEX_HITMARK + t;
    }
    case K_DEATH: {
        int t = (f->age * 9) / f->lifespan;  // rTextIdx
        if (t > 9) t = 9;
        return FX_TEX_DEATH + t;
    }
    default: {
        int t = f->age;                      // EffectSsDust_Update
        if (t > 7) t = 7;
        return FX_TEX_DUST + t;
    }
    }
}

void fx_stats(int *spawned, int *live, int *loaded)
{
    int n = 0;
    for (int i = 0; i < MAX_FX; i++) n += list[i].kind != K_NONE;
    *spawned = n_spawned;
    *live = n;
    *loaded = tex_ok;
}

int fx_draw(const float eye[3])
{
    int sent = 0;
    glPushMatrix();
    for (int i = 0; i < MAX_FX; i++) {
        const Fx *f = &list[i];
        if (f->kind == K_NONE) continue;
        // A billboard: the quad in the plane facing the camera.
        float fwd[3] = { f->pos[0] - eye[0], f->pos[1] - eye[1], f->pos[2] - eye[2] };
        const float len = sqrtf(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]);
        if (len < 1.0f) continue;
        for (int k = 0; k < 3; k++) fwd[k] /= len;
        float right[3] = { fwd[2], 0.0f, -fwd[0] };     // fwd x (0, 1, 0)
        float rl = sqrtf(right[0] * right[0] + right[2] * right[2]);
        if (rl < 1e-3f) { right[0] = 1.0f; right[2] = 0.0f; rl = 1.0f; }
        right[0] /= rl; right[2] /= rl;
        const float up[3] = { right[1] * fwd[2] - right[2] * fwd[1], right[2] * fwd[0] - right[0] * fwd[2],
                              right[0] * fwd[1] - right[1] * fwd[0] };
        const float w = f->half_w * f->scale, h = f->half_h * f->scale;
        float c[4][3];
        const float sx[4] = { -1, 1, 1, -1 }, sy[4] = { 1, 1, -1, -1 };
        for (int v = 0; v < 4; v++)
            for (int k = 0; k < 3; k++) c[v][k] = (right[k] * w * sx[v] - up[k] * h * sy[v]) * OOT_TO_DS;
        glBindTexture(0, tex_names[frame_texture(f)]);
        glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_ID(POLY_ID_FX));
        const int b = f->bright;
        glColor3b(b * 255 / 31, b * 255 / 31, b * 255 / 31);
        const int u = (int)(f->uv_w * 16), vv = (int)(f->uv_h * 16);
        // Vertices are 4.12 fixed point (within 8 DS units): move to the
        // effect first and give the corners around it.
        glPushMatrix();
        glTranslatef(f->pos[0] * OOT_TO_DS, f->pos[1] * OOT_TO_DS, f->pos[2] * OOT_TO_DS);
        glBegin(GL_QUADS);
        glTexCoord2t16(0, 0);  glVertex3f(c[0][0], c[0][1], c[0][2]);
        glTexCoord2t16(u, 0);  glVertex3f(c[1][0], c[1][1], c[1][2]);
        glTexCoord2t16(u, vv); glVertex3f(c[2][0], c[2][1], c[2][2]);
        glTexCoord2t16(0, vv); glVertex3f(c[3][0], c[3][1], c[3][2]);
        glEnd();
        glPopMatrix(1);
        sent += 2;
    }
    glPopMatrix(1);
    glBindTexture(0, 0);
    return sent;
}

#else  // no generated textures: the effects are not drawn

int fx_init(void) { return 1; }
void fx_textures_unload(void) {}
int fx_textures_load(void) { return 1; }
void fx_clear(void) {}
void fx_hit(int kind, float x, float y, float z) { (void)kind; (void)x; (void)y; (void)z; }
void fx_hit_weapon(int kind, const PlayerWeapon *w, const float c[3], float h)
{
    (void)kind; (void)w; (void)c; (void)h;
}
void fx_enemy_death(float x, float y, float z) { sfx_play_at(SFX_ENEMY_DIE, x, y, z); }
void fx_dust(float x, float y, float z, int count) { (void)x; (void)y; (void)z; (void)count; }
void fx_step(void) {}
int fx_draw(const float eye[3]) { (void)eye; return 0; }
void fx_stats(int *spawned, int *live, int *loaded) { *spawned = *live = *loaded = 0; }

#endif
