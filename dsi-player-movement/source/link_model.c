// SPDX-License-Identifier: CC0-1.0
// Skinned, animated child Link renderer. See link_model.h.
#include "link_model.h"

#if __has_include("link_child_model.h")
#include "link_child_model.h"
#define LINK_MODEL_PRESENT 1
#else
#define LINK_MODEL_PRESENT 0
#endif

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
        if (!glTexImage2D(0, 0, GL_RGB, t->width, t->height, 0, TEXGEN_TEXCOORD, t->pixels))
            return 0;
    }
    glBindTexture(0, 0);
    return 1;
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
static void build_limb_matrices(int limb, const s16 *pose)
{
    while (limb != LIMB_DONE) {
        const LinkLimb *l = &link_child_limbs[limb];
        glPushMatrix();
        if (limb == 0)
            // Child Link shares adult animations; the game scales the root
            // translation by 0.64 (Player_OverrideLimbDrawGameplayCommon).
            glTranslatef32((pose[0] * 41) >> 6, (pose[1] * 41) >> 6, (pose[2] * 41) >> 6);
        else
            glTranslatef32(l->x, l->y, l->z);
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

static inline u32 pack_normal(int x, int y, int z)
{
    // N64 normals are s8 (127 = 1.0); v10 uses 512 = 1.0.
    return (u32)((x * 4) & 0x3FF) | ((u32)((y * 4) & 0x3FF) << 10) |
           ((u32)((z * 4) & 0x3FF) << 20);
}

void link_model_draw(const s16 pose[LINK_ANIM_STRIDE])
{
    glPushMatrix();
    build_limb_matrices(0, pose);

    for (int b = 0; b < LINK_CHILD_BATCH_COUNT; b++) {
        const LinkBatch *batch = &link_child_batches[b];
        const rgb diffuse = RGB15(batch->r >> 3, batch->g >> 3, batch->b >> 3);
        const int textured = batch->texture >= 0;
        if (textured) {
            // The DS multiplies the texel by the lit vertex colour, matching
            // the N64 combiner's TEXEL0 * SHADE * PRIMITIVE/ENVIRONMENT.
            glBindTexture(0, texture_names[batch->texture]);
            glTexParameter(0, TEXGEN_TEXCOORD | batch->tex_flags);
        } else {
            glBindTexture(0, 0);
        }
        if (batch->lit) {
            glMaterialf(GL_AMBIENT, RGB15(batch->r >> 4, batch->g >> 4, batch->b >> 4));
            glMaterialf(GL_DIFFUSE, diffuse);
            glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | POLY_FORMAT_LIGHT0);
        } else {
            glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
        }

        int current = -1;
        const LinkVertex *v = &link_child_vertices[batch->first];
        glBegin(GL_TRIANGLES);
        for (int i = 0; i < batch->count; i++, v++) {
            // Matrix commands are allowed between vertices; this is what
            // lets one triangle span two limbs, as on the N64.
            if (v->mtx != current) {
                current = v->mtx;
                glRestoreMatrix(LINK_MTX_SLOT_BASE + current);
            }
            if (textured)
                glTexCoord2t16(v->u, v->v);
            if (batch->lit)
                glNormal(pack_normal(v->a, v->b, v->c));
            else
                glColor3b(v->a, v->b, v->c);
            glVertex3v16(v->x, v->y, v->z);
        }
        glEnd();
    }

    glBindTexture(0, 0);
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
void link_model_draw(const s16 pose[LINK_ANIM_STRIDE]) { (void)pose; }

#endif
