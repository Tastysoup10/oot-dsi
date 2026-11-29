// SPDX-License-Identifier: CC0-1.0
// Townspeople. See npc.h.
#include <math.h>
#include <stdlib.h>
#include "npc.h"
#include "gxlist.h"
#include "scene.h"

#if __has_include("npc_model.h")
#include "npc_model.h"
#define NPC_PRESENT 1
#else
#define NPC_PRESENT 0
#endif

#if NPC_PRESENT

#define LIMB_DONE 255
#define MAX_ACTIVE 16
#define MAX_LIMBS 24
#define DRAW_DISTANCE 1600.0f    // world units
#define POLYGON_BUDGET 1950      // of the DS's 2048
#define VERTEX_BUDGET 5900       // of the DS's 6144
#define OOT_TO_DS (100.0f / 4096.0f)

typedef struct {
    const NpcPlacement *place;
    const NpcModel *model;
    float y;
    int frame_fx;               // animation frame, 24.8 fixed point
    LinkBlink blink;
    int eyes;
    float dist;
    u8 talked;
} Npc;

static int texture_names[NPC_TEXTURE_COUNT];
static u32 **batch_lists[NPC_MODEL_COUNT];
static Npc active[MAX_ACTIVE];
static int active_count, drawn_count, step_counter;
static s16 cylinders[MAX_ACTIVE][5];
static u8 ambient_r = 128, ambient_g = 128, ambient_b = 128;

_Static_assert(LINK_MTX_SLOT_BASE + 18 <= 31, "matrix stack has 31 slots");

static inline u32 pack_normal(int x, int y, int z)
{
    return (u32)((x * 4) & 0x3FF) | ((u32)((y * 4) & 0x3FF) << 10) | ((u32)((z * 4) & 0x3FF) << 20);
}

int npc_available(void) { return 1; }
int npc_active_count(void) { return active_count; }
int npc_drawn_count(void) { return drawn_count; }

void npc_set_ambient(u8 r, u8 g, u8 b)
{
    ambient_r = r;
    ambient_g = g;
    ambient_b = b;
}

int npc_textures_load(void)
{
    glGenTextures(NPC_TEXTURE_COUNT, texture_names);
    for (int i = 0; i < NPC_TEXTURE_COUNT; i++) {
        const LinkTexture *t = &npc_textures[i];
        glBindTexture(0, texture_names[i]);
        if (!glTexImage2D(0, 0, GL_RGBA, t->width, t->height, 0, TEXGEN_TEXCOORD, t->pixels))
            return 0;
    }
    glBindTexture(0, 0);
    return 1;
}

void npc_textures_unload(void)
{
    glDeleteTextures(NPC_TEXTURE_COUNT, texture_names);
}

int npc_init(void)
{
    if (!npc_textures_load()) return 0;
    // Pre-built command lists, with the per-vertex matrix restores that skin
    // each mesh across its limbs (as for Link).
    for (int m = 0; m < NPC_MODEL_COUNT; m++) {
        const NpcModel *model = &npc_models[m];
        if (model->mtx_count > 18 || model->limb_count > MAX_LIMBS) return 0;
        batch_lists[m] = malloc(sizeof(u32 *) * model->batch_count);
        if (!batch_lists[m]) return 0;
        for (int b = 0; b < model->batch_count; b++) {
            const LinkBatch *batch = &model->batches[b];
            GxList l;
            if (!gx_list_init(&l, batch->count * 7 + 4)) return 0;
            gx_cmd1(&l, GX_BEGIN_VTXS, GL_TRIANGLES);
            int current = -1;
            const LinkVertex *v = &model->vertices[batch->first];
            for (int i = 0; i < batch->count; i++, v++) {
                if (v->mtx != current) {
                    current = v->mtx;
                    gx_cmd1(&l, GX_MTX_RESTORE, LINK_MTX_SLOT_BASE + current);
                }
                if (batch->texture >= 0)
                    gx_cmd1(&l, GX_TEXCOORD, ((u32)(u16)v->v << 16) | (u16)v->u);
                if (batch->lit)
                    gx_cmd1(&l, GX_NORMAL, pack_normal(v->a, v->b, v->c));
                else
                    gx_cmd1(&l, GX_COLOR, RGB15(v->a >> 3, v->b >> 3, v->c >> 3));
                gx_vertex(&l, v->x, v->y, v->z);
            }
            batch_lists[m][b] = gx_list_finish(&l);
        }
    }
    return 1;
}

void npc_set_scene(int scene)
{
    active_count = 0;
    for (int i = 0; i < NPC_PLACEMENT_COUNT && active_count < MAX_ACTIVE; i++) {
        const NpcPlacement *p = &npc_placements[i];
        if (p->scene != scene) continue;
        Npc *n = &active[active_count];
        n->place = p;
        n->model = &npc_models[p->model];
        n->y = p->y;
        float fy;
        if (scene_floor_height(p->x, p->z, p->y + 30.0f, &fy) && fy > p->y - 60.0f)
            n->y = fy;
        // Stagger the animations so the characters do not move in step.
        n->frame_fx = (i * 37) << 8;
        n->blink.timer = (s16)(1 + i * 7);
        n->eyes = 0;
        n->talked = 0;
        s16 *c = cylinders[active_count];
        c[0] = p->x; c[1] = (s16)n->y; c[2] = p->z;
        c[3] = n->model->radius; c[4] = n->model->height;
        active_count++;
    }
    scene_set_actor_cylinders((const s16 (*)[5])cylinders, active_count);
}

void npc_update(int steps)
{
    for (int s = 0; s < steps; s++) {
        // The game advances animations once per 20 Hz frame.
        const int game_frame = (++step_counter % 3) == 0;
        for (int i = 0; i < active_count; i++) {
            Npc *n = &active[i];
            n->frame_fx += 256 / 3;
            if (game_frame) n->eyes = link_blink_update(&n->blink);
        }
    }
}

static void sample(const Npc *n, s16 *pose, int stride)
{
    const NpcAnim *a = &n->model->anims[n->place->anim];
    if (a->hold || a->frames <= 1) {
        for (int i = 0; i < stride; i++) pose[i] = a->data[i];
        return;
    }
    const int f0 = (n->frame_fx >> 8) % a->frames;
    const int f1 = (f0 + 1) % a->frames;
    const int t = n->frame_fx & 0xFF;
    const s16 *p = a->data + f0 * stride, *q = a->data + f1 * stride;
    for (int i = 0; i < 3; i++) pose[i] = p[i] + (((q[i] - p[i]) * t) >> 8);
    for (int i = 3; i < stride; i++) {
        const s16 diff = (s16)(q[i] - p[i]);
        pose[i] = (s16)(p[i] + ((diff * t) >> 8));
    }
}

// SkelAnime_DrawFlex: each limb is T(jointPos) * Rz * Ry * Rx relative to its
// parent; the root's position comes from the animation. Each limb's matrix
// goes to a stack slot for the per-vertex restores.
static void build_limb_matrices(const NpcModel *m, int limb, const s16 *pose)
{
    while (limb != LIMB_DONE) {
        const LinkLimb *l = &m->limbs[limb];
        glPushMatrix();
        if (limb == 0)
            glTranslatef32(pose[0], pose[1], pose[2]);
        else
            glTranslatef32(l->x, l->y, l->z);
        const s16 *rot = &pose[3 + limb * 3];
        glRotateZi(rot[2] >> 1);
        glRotateYi(rot[1] >> 1);
        glRotateXi(rot[0] >> 1);
        if (l->mtx >= 0) glStoreMatrix(LINK_MTX_SLOT_BASE + l->mtx);
        if (l->child != LIMB_DONE) build_limb_matrices(m, l->child, pose);
        glPopMatrix(1);
        limb = l->sibling;
    }
}

static void draw_npc(const Npc *n)
{
    const NpcModel *m = n->model;
    s16 pose[(MAX_LIMBS + 1) * 3];
    sample(n, pose, (m->limb_count + 1) * 3);
    const int model_index = (int)(m - npc_models);

    glPushMatrix();
    glTranslatef(n->place->x * OOT_TO_DS, n->y * OOT_TO_DS, n->place->z * OOT_TO_DS);
    glRotateYi(n->place->yaw >> 1);
    build_limb_matrices(m, 0, pose);
    for (int b = 0; b < m->batch_count; b++) {
        const LinkBatch *batch = &m->batches[b];
        if (batch->texture >= 0) {
            int tex = batch->texture;
            if (batch->face_slot == 1) tex = m->eyes[n->eyes < 0 ? 0 : n->eyes > 2 ? 2 : n->eyes];
            else if (batch->face_slot == 2) tex = m->mouth;
            glBindTexture(0, texture_names[tex]);
            glTexParameter(0, TEXGEN_TEXCOORD | batch->tex_flags);
        } else {
            glBindTexture(0, 0);
        }
        // Actors are drawn with back faces culled (Gfx_SetupDL_25Opa).
        u32 fmt = POLY_ALPHA(31) | POLY_CULL_BACK | POLY_FOG;
        if (batch->lit) {
            glMaterialf(GL_AMBIENT, RGB15((batch->r * ambient_r) >> 11, (batch->g * ambient_g) >> 11,
                                          (batch->b * ambient_b) >> 11));
            glMaterialf(GL_DIFFUSE, RGB15(batch->r >> 3, batch->g >> 3, batch->b >> 3));
            fmt |= POLY_FORMAT_LIGHT0 | POLY_FORMAT_LIGHT1;
        }
        glPolyFmt(fmt);
        glCallList(batch_lists[model_index][b]);
    }
    glBindTexture(0, 0);
    glPopMatrix(1);
}

// Actor_OfferTalk-style check: close enough (the cylinder plus about 40
// units) and in front of Link.
static Npc *talk_target(float x, float z, s16 facing)
{
    Npc *best = NULL;
    float best_dist = 1e9f;
    for (int i = 0; i < active_count; i++) {
        Npc *n = &active[i];
        const float dx = n->place->x - x, dz = n->place->z - z;
        const float dist = sqrtf(dx * dx + dz * dz);
        if (dist > n->model->radius + 40.0f || dist >= best_dist) continue;
        const s16 to = (s16)(atan2f(dx, dz) * (32768.0f / 3.14159265f));
        const s16 diff = (s16)(to - facing);
        if (diff > 0x2800 || diff < -0x2800) continue;
        best = n;
        best_dist = dist;
    }
    return best;
}

int npc_talk_peek(float x, float z, s16 facing)
{
    const Npc *n = talk_target(x, z, facing);
    return n ? (n->talked ? n->place->talk_repeat : n->place->talk_first) : 0;
}

int npc_talk(float x, float z, s16 facing)
{
    Npc *n = talk_target(x, z, facing);
    if (!n) return 0;
    const int id = n->talked ? n->place->talk_repeat : n->place->talk_first;
    n->talked = 1;
    return id;
}

int npc_attention_get(int i, float *x, float *y, float *z, float *focus_y, int *range)
{
    if (i < 0 || i >= active_count) return 0;
    const Npc *n = &active[i];
    *x = n->place->x;
    *y = n->y;
    *z = n->place->z;
    // actor.focus is the head limb's position; approximated as a little
    // below the top of the collision cylinder.
    *focus_y = n->y + n->model->height - 6.0f;
    *range = n->place->attention_range;
    return 1;
}

static int by_distance(const void *a, const void *b)
{
    const float d = (*(const Npc *const *)a)->dist - (*(const Npc *const *)b)->dist;
    return d < 0 ? -1 : d > 0;
}

int npc_draw(float ex, float ey, float ez, float fx, float fy, float fz)
{
    drawn_count = 0;
    if (scene_is_prerendered()) return 0;
    Npc *order[MAX_ACTIVE];
    int n = 0;
    for (int i = 0; i < active_count; i++) {
        Npc *c = &active[i];
        const float dx = c->place->x - ex, dy = c->y + 25.0f - ey, dz = c->place->z - ez;
        c->dist = sqrtf(dx * dx + dy * dy + dz * dz);
        // In front of the camera and within the 60 degree view (with margin
        // for the body's 40-unit radius).
        const float ahead = dx * fx + dy * fy + dz * fz;
        if (c->dist > DRAW_DISTANCE || ahead < -40.0f) continue;
        if (ahead < c->dist * 0.5f - 40.0f) continue;
        order[n++] = c;
    }
    qsort(order, n, sizeof(order[0]), by_distance);
    int sent = 0;
    for (int i = 0; i < n; i++) {
        // Polygon RAM used so far this frame (after the geometry engine has
        // caught up); a character's front faces are about half its triangles.
        while (GFX_STATUS & (1 << 27)) {}
        int polys = 0, verts = 0;
        glGetInt(GL_GET_POLYGON_RAM_COUNT, &polys);
        glGetInt(GL_GET_VERTEX_RAM_COUNT, &verts);
        // Vertex RAM fills too: about three vertices per front-facing
        // triangle, more where the hardware clips one at the screen edge.
        const int front = order[i]->model->tri_count * 6 / 10;
        if (polys + front > POLYGON_BUDGET || verts + front * 3 + front / 2 > VERTEX_BUDGET) break;
        draw_npc(order[i]);
        sent += order[i]->model->tri_count;
        drawn_count++;
    }
    return sent;
}

#else  // no generated characters

int npc_available(void) { return 0; }
int npc_init(void) { return 1; }
int npc_textures_load(void) { return 1; }
void npc_textures_unload(void) {}
void npc_set_scene(int scene) { (void)scene; }
void npc_set_ambient(u8 r, u8 g, u8 b) { (void)r; (void)g; (void)b; }
void npc_update(int steps) { (void)steps; }
int npc_draw(float ex, float ey, float ez, float fx, float fy, float fz)
{
    (void)ex; (void)ey; (void)ez; (void)fx; (void)fy; (void)fz;
    return 0;
}
int npc_active_count(void) { return 0; }
int npc_drawn_count(void) { return 0; }
int npc_talk_peek(float x, float z, s16 facing) { (void)x; (void)z; (void)facing; return 0; }
int npc_talk(float x, float z, s16 facing) { (void)x; (void)z; (void)facing; return 0; }
int npc_attention_get(int i, float *x, float *y, float *z, float *focus_y, int *range)
{
    (void)i; (void)x; (void)y; (void)z; (void)focus_y; (void)range;
    return 0;
}

#endif
