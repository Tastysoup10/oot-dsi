// SPDX-License-Identifier: CC0-1.0
// Skinned, animated child Link renderer. See link_model.h.
#include <math.h>
#include <stdlib.h>
#include "link_model.h"
#include "gxlist.h"

#if __has_include("link_child_model.h")
#include "link_child_model.h"
#define LINK_MODEL_PRESENT 1
#else
#define LINK_MODEL_PRESENT 0
#endif

static u8 ambient_r = 128, ambient_g = 128, ambient_b = 128;

static int damage_tint;
static s16 root_pitch_next;
void link_model_set_root_pitch(s16 pitch) { root_pitch_next = pitch; }
void link_model_set_damage_tint(int red) { damage_tint = red < 0 ? 0 : red > 31 ? 31 : red; }

void link_model_set_ambient(u8 r, u8 g, u8 b)
{
    ambient_r = r;
    ambient_g = g;
    ambient_b = b;
}

int link_blink_update(LinkBlink *blink)
{
    enum { INTERVAL_BASE = 20, INTERVAL_RANGE = 80, DURATION = 6 };
    // DECR(timer) == 0: reset to Rand_S16Offset(base, range).
    if (blink->timer == 0 || --blink->timer == 0)
        blink->timer = INTERVAL_BASE + (rand() % INTERVAL_RANGE);
    if (blink->timer - DURATION > 0)
        return 0;                       // eyes open
    if (blink->timer - DURATION > -2 || blink->timer < 2)
        return 1;                       // half closed (2 frames each way)
    return 2;                           // closed
}

void link_model_face(const s16 pose[LINK_ANIM_STRIDE], int blink_face, int *eyes, int *mouth)
{
    // Player_DrawImpl: jointTable[22].x holds (mouth + 1) << 4 | (eyes + 1).
    const int face = pose[LINK_ANIM_STRIDE - 1];
    *eyes = (face & 0xF) - 1;
    *mouth = ((face >> 4) & 0xF) - 1;
    // sPlayerFaces[0..2]: open/half/closed eyes, closed mouth.
    if (*eyes < 0 || *eyes > 7) *eyes = blink_face;
    if (*mouth < 0 || *mouth > 3) *mouth = 0;
}

void link_model_blend(const s16 *a, const s16 *b, int weight, s16 out[LINK_ANIM_STRIDE])
{
    for (int i = 0; i < 3; i++)
        out[i] = a[i] + (((b[i] - a[i]) * weight) >> 8);
    for (int i = 3; i < LINK_ANIM_STRIDE - 1; i++)
        out[i] = (s16)(a[i] + (((s16)(b[i] - a[i]) * weight) >> 8));
    out[LINK_ANIM_STRIDE - 1] = weight < 128 ? a[LINK_ANIM_STRIDE - 1] : b[LINK_ANIM_STRIDE - 1];
}

#if LINK_MODEL_PRESENT

#define LIMB_DONE 255

_Static_assert(LINK_CHILD_LIMB_COUNT * 3 + 4 == LINK_ANIM_STRIDE, "animation stride mismatch");
_Static_assert(LINK_CHILD_ANIM_COUNT == LINK_ANIM_COUNT, "regenerate link_child_model.h");
_Static_assert(LINK_MTX_SLOT_BASE + LINK_CHILD_MTX_COUNT <= 31, "matrix stack has 31 slots");

static int texture_names[LINK_CHILD_TEXTURE_COUNT];
static u32 *batch_lists[LINK_CHILD_BATCH_COUNT];  // packed geometry commands per batch

static inline u32 pack_normal(int x, int y, int z);

// Pre-build each batch's vertex stream, including the per-vertex matrix
// restores that skin the mesh across limbs, as a packed command list.
static int build_batch_lists(void)
{
    for (int b = 0; b < LINK_CHILD_BATCH_COUNT; b++) {
        const LinkBatch *batch = &link_child_batches[b];
        GxList l;
        if (!gx_list_init(&l, batch->count * 7 + 4))
            return 0;
        gx_cmd1(&l, GX_BEGIN_VTXS, GL_TRIANGLES);
        int current = -1;
        const LinkVertex *v = &link_child_vertices[batch->first];
        for (int i = 0; i < batch->count; i++, v++) {
            // Matrix commands are allowed between vertices; this is what
            // lets one triangle span two limbs, as on the N64.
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
        batch_lists[b] = gx_list_finish(&l);
    }
    return 1;
}

int link_model_available(void) { return 1; }
int link_model_triangle_count(void) { return LINK_CHILD_TRI_COUNT; }

int link_model_init(void)
{
    // Texture coordinates are passed through the texture matrix.
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);

    glGenTextures(LINK_CHILD_TEXTURE_COUNT, texture_names);
    for (int i = 0; i < LINK_CHILD_TEXTURE_COUNT; i++) {
        const LinkTexture *t = &link_child_textures[i];
        glBindTexture(0, texture_names[i]);
        if (!glTexImage2D(0, 0, GL_RGBA, t->width, t->height, 0, TEXGEN_TEXCOORD, t->pixels))
            return 0;
    }
    glBindTexture(0, 0);
    return build_batch_lists();
}

int link_model_anim_frames(int anim)
{
    return link_child_anims[anim].frames;
}

void link_model_sample(int anim, int frame_fx, s16 pose[LINK_ANIM_STRIDE])
{
    const LinkAnim *a = &link_child_anims[anim];
    const int frames = a->frames;
    int f0 = (frame_fx >> 8) % frames;
    if (f0 < 0) f0 += frames;
    const int f1 = (f0 + 1) % frames;
    const int t = frame_fx & 0xFF;
    const s16 *p = a->data + f0 * LINK_ANIM_STRIDE;
    const s16 *q = a->data + f1 * LINK_ANIM_STRIDE;

    // Root translation: plain linear interpolation.
    for (int i = 0; i < 3; i++)
        pose[i] = p[i] + (((q[i] - p[i]) * t) >> 8);
    // Rotations: interpolate along the shortest way round the circle.
    for (int i = 3; i < LINK_ANIM_STRIDE - 1; i++) {
        const s16 diff = (s16)(q[i] - p[i]);
        pose[i] = (s16)(p[i] + ((diff * t) >> 8));
    }
    pose[LINK_ANIM_STRIDE - 1] = p[LINK_ANIM_STRIDE - 1];
}

// N64 angle (0x10000 per circle) to libnds angle (32768 per circle).
static inline int to_nds_angle(s16 a) { return a >> 1; }

// Mirrors SkelAnime_DrawFlex: each limb is T(jointPos) * Rz * Ry * Rx relative
// to its parent. The root limb's position comes from the animation. Instead of
// drawing per limb, each limb's final matrix is stored in a hardware stack
// slot so the skinned mesh can pick matrices per vertex afterwards.
static int root_adjust = 1;
static const s16 *upper_rot;
static s16 root_pitch;

static void build_limb_matrices(int limb, const s16 *pose)
{
    while (limb != LIMB_DONE) {
        const LinkLimb *l = &link_child_limbs[limb];
        glPushMatrix();
        if (limb == LINK_LIMB_UPPER && upper_rot) {
            // Player_OverrideLimbDrawGameplayCommon: upperLimbRot turns the
            // upper body about the waist (shield aiming).
            glRotateYi(to_nds_angle(upper_rot[1]));
            glRotateXi(to_nds_angle(upper_rot[0]));
            glRotateZi(to_nds_angle(upper_rot[2]));
        }
        if (limb == 0 && root_adjust)
            // Child Link shares adult animations; the game scales the root
            // translation by 0.64 (Player_OverrideLimbDrawGameplayCommon).
            glTranslatef32((pose[0] * 41) >> 6, (pose[1] * 41) >> 6, (pose[2] * 41) >> 6);
        else if (limb == 0)
            glTranslatef32(pose[0], pose[1], pose[2]);
        else
            glTranslatef32(l->x, l->y, l->z);
        if (limb == 0 && root_pitch) {
            // Player_OverrideLimbDrawGameplayCommon: swimming down or up
            // tilts the whole body about the root (unk_6C2).
            glTranslatef32(0, (int)((cosLerp(to_nds_angle(root_pitch)) - 4096) * 200 >> 12), 0);
            glRotateXi(to_nds_angle(root_pitch));
        }
        const s16 *rot = &pose[3 + limb * 3];
        glRotateZi(to_nds_angle(rot[2]));
        glRotateYi(to_nds_angle(rot[1]));
        glRotateXi(to_nds_angle(rot[0]));
        if (l->mtx >= 0)
            glStoreMatrix(LINK_MTX_SLOT_BASE + l->mtx);
        if (l->child != LIMB_DONE)
            build_limb_matrices(l->child, pose);
        glPopMatrix(1);
        limb = l->sibling;
    }
}

// ---- Limb positions on the CPU ------------------------------------------------
// The renderer builds the limb matrices on the geometry engine; collision
// needs a few of them (the sword hand, the head) on the CPU, built the same
// way: M = parent * T * Rz * Ry * Rx, the upper body turned by upper_rot
// first. The ARM9 has no FPU, so this is fixed point: rotations in 4.12
// from the libnds sine table, translations in model units.

typedef struct { s32 m[3][4]; } Mtx34;

// M = M * R about one axis: only two columns change.
static void mtx_rotate(Mtx34 *a, int axis, s16 angle)
{
    const s32 c = cosLerp(angle >> 1), s = sinLerp(angle >> 1);
    int i0, i1;                         // the columns mixed, and the sign
    s32 sa, sb;
    if (axis == 0) { i0 = 1; i1 = 2; sa = s; sb = -s; }        // Rx
    else if (axis == 1) { i0 = 0; i1 = 2; sa = -s; sb = s; }   // Ry
    else { i0 = 0; i1 = 1; sa = s; sb = -s; }                  // Rz
    for (int r = 0; r < 3; r++) {
        const s32 x = a->m[r][i0], y = a->m[r][i1];
        a->m[r][i0] = (x * c + y * sa) >> 12;
        a->m[r][i1] = (x * sb + y * c) >> 12;
    }
}

static void mtx_translate(Mtx34 *a, s32 x, s32 y, s32 z)
{
    for (int r = 0; r < 3; r++)
        a->m[r][3] += (a->m[r][0] * x + a->m[r][1] * y + a->m[r][2] * z) >> 12;
}

static u8 limb_parent[LINK_CHILD_LIMB_COUNT];
static int parents_ready;

static void find_parents(int limb, int parent)
{
    while (limb != LIMB_DONE) {
        limb_parent[limb] = (u8)parent;
        const LinkLimb *l = &link_child_limbs[limb];
        if (l->child != LIMB_DONE) find_parents(l->child, limb);
        limb = l->sibling;
    }
}

void link_model_limb_point(const s16 pose[LINK_ANIM_STRIDE], int child_root_adjust, const s16 *upper,
                           int limb, const float local[3], float out[3])
{
    if (!parents_ready) {
        find_parents(0, LIMB_DONE);
        parents_ready = 1;
    }
    int chain[LINK_CHILD_LIMB_COUNT], n = 0;
    for (int l = limb; l != LIMB_DONE && n < LINK_CHILD_LIMB_COUNT; l = limb_parent[l]) chain[n++] = l;
    Mtx34 m = { { { 4096, 0, 0, 0 }, { 0, 4096, 0, 0 }, { 0, 0, 4096, 0 } } };
    while (n-- > 0) {
        const int l = chain[n];
        const LinkLimb *lb = &link_child_limbs[l];
        if (l == LINK_LIMB_UPPER && upper) {
            mtx_rotate(&m, 1, upper[1]);
            mtx_rotate(&m, 0, upper[0]);
            mtx_rotate(&m, 2, upper[2]);
        }
        if (l == 0 && child_root_adjust)
            mtx_translate(&m, (pose[0] * 41) >> 6, (pose[1] * 41) >> 6, (pose[2] * 41) >> 6);
        else if (l == 0)
            mtx_translate(&m, pose[0], pose[1], pose[2]);
        else
            mtx_translate(&m, lb->x, lb->y, lb->z);
        const s16 *rot = &pose[3 + l * 3];
        mtx_rotate(&m, 2, rot[2]);
        mtx_rotate(&m, 1, rot[1]);
        mtx_rotate(&m, 0, rot[0]);
    }
    const s32 lx = (s32)local[0], ly = (s32)local[1], lz = (s32)local[2];
    for (int i = 0; i < 3; i++)
        out[i] = (float)(((m.m[i][0] * lx + m.m[i][1] * ly + m.m[i][2] * lz) >> 12) + m.m[i][3]);
}

static inline u32 pack_normal(int x, int y, int z)
{
    // N64 normals are s8 (127 = 1.0); v10 uses 512 = 1.0.
    return (u32)((x * 4) & 0x3FF) | ((u32)((y * 4) & 0x3FF) << 10) |
           ((u32)((z * 4) & 0x3FF) << 20);
}

void link_model_anim_root(int anim, int frame, s16 root[3])
{
    const LinkAnim *a = &link_child_anims[anim];
    if (frame < 0) frame = 0;
    if (frame >= a->frames) frame = a->frames - 1;
    const s16 *p = a->data + frame * LINK_ANIM_STRIDE;
    root[0] = p[0]; root[1] = p[1]; root[2] = p[2];
}

void link_model_draw(const s16 pose[LINK_ANIM_STRIDE], int eyes, int mouth, u32 groups,
                     int child_root_adjust, const s16 *upper)
{
    glPushMatrix();
    root_adjust = child_root_adjust;
    upper_rot = upper;
    root_pitch = root_pitch_next;
    build_limb_matrices(0, pose);

    for (int b = 0; b < LINK_CHILD_BATCH_COUNT; b++) {
        const LinkBatch *batch = &link_child_batches[b];
        if (!(groups & (1u << batch->group)))
            continue;
        const rgb diffuse = RGB15(batch->r >> 3, batch->g >> 3, batch->b >> 3);
        const int textured = batch->texture >= 0;
        if (textured) {
            // The DS multiplies the texel by the lit vertex colour, matching
            // the N64 combiner's TEXEL0 * SHADE * PRIMITIVE/ENVIRONMENT.
            int tex = batch->texture;
            if (batch->face_slot == 1) tex = link_child_eye_textures[eyes & 7];
            else if (batch->face_slot == 2) tex = link_child_mouth_textures[mouth & 3];
            glBindTexture(0, texture_names[tex]);
            glTexParameter(0, TEXGEN_TEXCOORD | batch->tex_flags);
        } else {
            glBindTexture(0, 0);
        }
        if (batch->lit) {
            glMaterialf(GL_AMBIENT, RGB15((batch->r * ambient_r) >> 11, (batch->g * ambient_g) >> 11,
                                          (batch->b * ambient_b) >> 11));
            glMaterialf(GL_DIFFUSE, diffuse);
            glMaterialf(GL_EMISSION, RGB15(damage_tint, 0, 0));
            glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_FORMAT_LIGHT0 | POLY_FORMAT_LIGHT1 | POLY_FOG);
        } else {
            glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_FOG);
        }

        glCallList(batch_lists[b]);
    }

    glBindTexture(0, 0);
    glMaterialf(GL_EMISSION, 0);
    glPopMatrix(1);
}

#else  // no generated model: the prototype keeps its placeholder rig

int link_model_available(void) { return 0; }
int link_model_init(void) { return 1; }
int link_model_triangle_count(void) { return 0; }
int link_model_anim_frames(int anim) { (void)anim; return 1; }
void link_model_sample(int anim, int frame_fx, s16 pose[LINK_ANIM_STRIDE])
{
    (void)anim; (void)frame_fx;
    for (int i = 0; i < LINK_ANIM_STRIDE; i++) pose[i] = 0;
}
void link_model_draw(const s16 pose[LINK_ANIM_STRIDE], int eyes, int mouth, u32 groups,
                     int child_root_adjust, const s16 *upper)
{
    (void)pose; (void)eyes; (void)mouth; (void)groups; (void)child_root_adjust; (void)upper;
}
void link_model_anim_root(int anim, int frame, s16 root[3])
{
    (void)anim; (void)frame;
    root[0] = root[1] = root[2] = 0;
}
void link_model_limb_point(const s16 pose[LINK_ANIM_STRIDE], int child_root_adjust, const s16 *upper,
                           int limb, const float local[3], float out[3])
{
    (void)pose; (void)child_root_adjust; (void)upper;
    // Placeholder rig: the hand about chest high, the head on top.
    out[0] = local[0];
    out[1] = (limb == LINK_LIMB_HEAD ? 3800.0f : 2500.0f) + local[1];
    out[2] = local[2] + (limb == LINK_LIMB_L_HAND ? 1000.0f : 0.0f);
}

#endif
