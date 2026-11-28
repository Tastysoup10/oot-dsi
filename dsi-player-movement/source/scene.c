// SPDX-License-Identifier: CC0-1.0
// OOT scene renderer and collision. See scene.h.
#include <math.h>
#include <stdlib.h>
#include "scene.h"
#include "gxlist.h"

#if __has_include("scene_model.h")
#include "scene_model.h"
#define SCENE_PRESENT 1
#else
#define SCENE_PRESENT 0
#endif

#if SCENE_PRESENT

static int texture_names[SCENE_TEXTURE_COUNT];
static u32 *batch_lists[SCENE_BATCH_COUNT];  // packed geometry commands per batch
static int current = SCENE_RENDER_INDEX;
static const s16 (*actor_cylinders)[5];
static int actor_cylinder_count;

void scene_set_actor_cylinders(const s16 (*cylinders)[5], int count)
{
    actor_cylinders = cylinders;
    actor_cylinder_count = count;
}

static void push_cylinder(const s16 *c, float *px, float *pz, float y, float radius)
{
    if (y < c[1] - 10 || y - 22 > c[1] + c[4]) return;
    const float dx = *px - c[0], dz = *pz - c[2];
    const float dist = sqrtf(dx * dx + dz * dz), min = c[3] + radius;
    if (dist >= min || dist < 0.01f) return;
    *px = c[0] + dx / dist * min;
    *pz = c[2] + dz / dist * min;
}
static const SceneDef *cur = &scene_defs[SCENE_RENDER_INDEX];
#define COL (cur->col)

static inline u32 pack_normal(int x, int y, int z);

// Pre-build each batch's vertex stream as a packed command list, so drawing
// it is one DMA transfer instead of thousands of register writes.
static int build_batch_lists(void)
{
    for (int i = 0; i < SCENE_BATCH_COUNT; i++) {
        const SceneBatch *b = &scene_batches[i];
        GxList l;
        if (!gx_list_init(&l, b->count * 6 + 4))
            return 0;
        gx_cmd1(&l, GX_BEGIN_VTXS, GL_TRIANGLES);
        const SceneVertex *v = &scene_vertices[b->first];
        for (int k = 0; k < b->count; k++, v++) {
            if (b->texture >= 0)
                gx_cmd1(&l, GX_TEXCOORD, ((u32)(u16)v->v << 16) | (u16)v->u);
            if (b->lit)
                gx_cmd1(&l, GX_NORMAL, pack_normal(v->r, v->g, v->b));
            else
                gx_cmd1(&l, GX_COLOR, RGB15(v->r >> 3, v->g >> 3, v->b >> 3));
            gx_vertex(&l, v->x, v->y, v->z);
        }
        batch_lists[i] = gx_list_finish(&l);
    }
    return 1;
}

int scene_available(void) { return 1; }
const char *scene_name(void) { return cur->name; }
int scene_triangle_count(void) { return cur->prerendered ? 0 : SCENE_TRI_COUNT; }
int scene_current(void) { return current; }
int scene_is_prerendered(void) { return cur->prerendered; }

int scene_init(void)
{
    glGenTextures(SCENE_TEXTURE_COUNT, texture_names);
    for (int i = 0; i < SCENE_TEXTURE_COUNT; i++) {
        const SceneTexture *t = &scene_textures[i];
        glBindTexture(0, texture_names[i]);
        if (t->format == SCENE_TEX_A5I3) {
            // 5-bit alpha per texel for soft-edged translucent surfaces.
            if (!glTexImage2D(0, 0, GL_RGB8_A5, t->width, t->height, 0, TEXGEN_TEXCOORD, t->pixels) ||
                !glColorTableEXT(0, 0, 8, 0, 0, scene_a5i3_palette))
                return 0;
        } else if (!glTexImage2D(0, 0, GL_RGBA, t->width, t->height, 0, TEXGEN_TEXCOORD, t->pixels)) {
            // GL_RGBA keeps our alpha bit (GL_RGB would force every texel opaque).
            return 0;
        }
    }
    glBindTexture(0, 0);
    return build_batch_lists() && scene_load(0);
}

// Pre-rendered background: decompress colour and depth (LZ77, BIOS) into a
// RAM buffer and copy them to VRAM C and D, then map those as texture slots 2
// and 3, where the 3D engine reads its rear-plane bitmap (256x256, the first
// 192 rows used). Clearing to it gives every pixel the background's colour
// and depth, so Link is hidden wherever the room is in front of him.
#define BG_BYTES (256 * 192 * 2)

static int load_background(const SceneDef *d)
{
    u16 *buf = malloc(BG_BYTES);
    if (!buf) return 0;
    vramSetBankC(VRAM_C_LCD);
    vramSetBankD(VRAM_D_LCD);
    swiDecompressLZSSWram(d->bg_color, buf);
    DC_FlushRange(buf, BG_BYTES);
    dmaCopy(buf, VRAM_C, BG_BYTES);
    swiDecompressLZSSWram(d->bg_depth, buf);
    DC_FlushRange(buf, BG_BYTES);
    dmaCopy(buf, VRAM_D, BG_BYTES);
    free(buf);
    vramSetBankC(VRAM_C_TEXTURE_SLOT2);
    vramSetBankD(VRAM_D_TEXTURE_SLOT3);
    return 1;
}

int scene_load(int index)
{
    if (index < 0 || index >= SCENE_COUNT) return 0;
    const SceneDef *d = &scene_defs[index];
    if (d->prerendered) {
        if (!load_background(d)) return 0;
        GFX_CLRIMAGE_OFFSET = 0;
        glEnable(GL_CLEAR_BMP);
    } else {
        glDisable(GL_CLEAR_BMP);
    }
    cur = d;
    current = index;
    return 1;
}

void scene_spawn(int index, float *x, float *y, float *z, s16 *yaw, int *start_mode)
{
    if (index < 0 || index >= cur->spawn_count) index = 0;
    const SceneSpawn *sp = &cur->spawns[index];
    *x = sp->x;
    *y = sp->y;
    *z = sp->z;
    *yaw = sp->yaw;
    if (start_mode) *start_mode = sp->start_mode;
}

void scene_fixed_camera(float eye[3], float at[3])
{
    for (int i = 0; i < 3; i++) {
        eye[i] = cur->cam_eye[i];
        at[i] = cur->cam_at[i];
    }
}

void scene_projection(float *fovy, float *near, float *far)
{
    if (cur->prerendered) {
        *fovy = cur->cam_fovy;
        *near = SCENE_PRERENDER_NEAR;
        *far = SCENE_PRERENDER_FAR;
    } else {
        *fovy = 60.0f;      // the far plane is about 5800 world units, as OOT's outdoor scenes
        *near = 0.1f;
        *far = 145.0f;
    }
}

static inline rgb to_rgb15(const u8 c[3]) { return RGB15(c[0] >> 3, c[1] >> 3, c[2] >> 3); }

rgb scene_sky_color(void) { return to_rgb15(cur->fog); }

void scene_ambient(u8 *r, u8 *g, u8 *b)
{
    *r = cur->ambient[0];
    *g = cur->ambient[1];
    *b = cur->ambient[2];
}

// OOT light directions point towards the light; DS light vectors point the
// way the light travels. s8 (127 = 1.0) to v10 (512 = 1.0).
static inline v10 light_component(s8 d) { return (v10)(-d * 4); }

void scene_apply_lights(void)
{
    glLight(0, to_rgb15(cur->light1_color), light_component(cur->light1_dir[0]),
            light_component(cur->light1_dir[1]), light_component(cur->light1_dir[2]));
    glLight(1, to_rgb15(cur->light2_color), light_component(cur->light2_dir[0]),
            light_component(cur->light2_dir[1]), light_component(cur->light2_dir[2]));
}

static inline u32 pack_normal(int x, int y, int z)
{
    return (u32)((x * 4) & 0x3FF) | ((u32)((y * 4) & 0x3FF) << 10) |
           ((u32)((z * 4) & 0x3FF) << 20);
}

static u32 game_frames;

void scene_set_frame(u32 frames) { game_frames = frames; }

void scene_setup_fog(void)
{
    // W-buffered depth reaches the fog unit as roughly 8 per DS unit
    // (W is 20.12, the fog compares depth >> 9). Each of the 32 table entries
    // covers 0x400 >> FOG_SHIFT of those: with shift 5 that is 32, i.e. 4 DS
    // units (~164 world units), so the table spans ~5200 world units.
    if (cur->prerendered) {
        glDisable(GL_FOG);
        return;
    }
    const rgb fog = scene_sky_color();
    glEnable(GL_FOG);
    glFogShift(5);
    glFogOffset(195);                 // ~1000 world units from the camera
    glFogColor(fog & 31, (fog >> 5) & 31, (fog >> 10) & 31, 31);
    for (int i = 0; i < 32; i++)
        glFogDensity(i, i * 110 / 31);
}

// Scene_DrawConfigKokiriForest scrolls the render tile of segments 0x08/0x09
// by (127 - frames % 128, frames * speed % 128) in 10.2 texel units. Texture
// coordinates go through the texture matrix, whose translation is applied
// x 1/16 to 1.11.4 coordinates: one texel is 1 << 16.
static void set_texture_scroll(int scroll)
{
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    if (scroll) {
        const int uls = 127 - (int)(game_frames % 128);
        const int ult = (int)((game_frames * (scroll == 1 ? 10 : 1)) % 128);
        glTranslatef32(-(uls << 14), -(ult << 14), 0);   // -(uls / 4) texels
    }
    glMatrixMode(GL_MODELVIEW);
}

static void draw_batch(const SceneBatch *b)
{
    u32 fmt = POLY_RENDER_FAR_POLYS | POLY_FOG;
    fmt |= b->cull == SCENE_CULL_BACK ? POLY_CULL_BACK
         : b->cull == SCENE_CULL_FRONT ? POLY_CULL_FRONT : POLY_CULL_NONE;
    if (b->kind == SCENE_KIND_TRANSLUCENT || b->kind == SCENE_KIND_DECAL)
        fmt |= POLY_ALPHA(b->alpha) | POLY_ID(1);
    else
        fmt |= POLY_ALPHA(31);
    // Decals (N64 decal Z mode: the paths) use the normal depth test: the
    // converter lifts them off the ground (convert_scene.py, lift_decals).
    if (b->lit) {
        fmt |= POLY_FORMAT_LIGHT0 | POLY_FORMAT_LIGHT1;
        glMaterialf(GL_DIFFUSE, RGB15(b->r >> 3, b->g >> 3, b->b >> 3));
        glMaterialf(GL_AMBIENT, RGB15((b->r * cur->ambient[0]) >> 11,
                                      (b->g * cur->ambient[1]) >> 11,
                                      (b->b * cur->ambient[2]) >> 11));
    }
    glPolyFmt(fmt);

    const int textured = b->texture >= 0;
    if (textured) {
        glBindTexture(0, texture_names[b->texture]);
        glTexParameter(0, TEXGEN_TEXCOORD | b->tex_flags);
    } else {
        glBindTexture(0, 0);
    }

    if (b->scroll) set_texture_scroll(b->scroll);
    glCallList(batch_lists[b - scene_batches]);
    if (b->scroll) set_texture_scroll(0);
}

// View-frustum culling of clusters. The DS hardware already discards
// triangles that are off screen or facing away before they reach polygon RAM,
// but it still has to receive and transform them first; testing one bounding
// sphere per cluster on the CPU avoids sending whole groups that cannot be seen.
#define FAR_DISTANCE 5800.0f       // the scene's zFar (matches the projection)
#define TAN_HALF_VFOV 0.57735f     // gluPerspective(60, 256/192, ...)
#define TAN_HALF_HFOV 0.76980f     // TAN_HALF_VFOV * 256 / 192
#define INV_NORM_V    0.86603f     // 1 / sqrt(1 + TAN_HALF_VFOV^2)
#define INV_NORM_H    0.79235f     // 1 / sqrt(1 + TAN_HALF_HFOV^2)

typedef struct {
    float ex, ey, ez;              // eye
    float fx, fy, fz;              // forward
    float rx, rz;                  // right (horizontal)
    float ux, uy, uz;              // up
} Frustum;

static void make_frustum(Frustum *f, float ex, float ey, float ez, float fx, float fy, float fz)
{
    f->ex = ex; f->ey = ey; f->ez = ez;
    f->fx = fx; f->fy = fy; f->fz = fz;
    // right = forward x world-up, up = right x forward
    float rl = sqrtf(fx * fx + fz * fz);
    if (rl < 0.0001f) rl = 0.0001f;
    f->rx = -fz / rl;
    f->rz = fx / rl;
    f->ux = -f->rz * fy;
    f->uy = f->rz * fx - f->rx * fz;
    f->uz = f->rx * fy;
}

static int sphere_visible(const Frustum *f, float cx, float cy, float cz, float r)
{
    const float dx = cx - f->ex, dy = cy - f->ey, dz = cz - f->ez;
    const float z = dx * f->fx + dy * f->fy + dz * f->fz;   // depth along the view
    if (z < -r || z - r > FAR_DISTANCE)
        return 0;
    const float x = dx * f->rx + dz * f->rz;                // right of the view axis
    if ((fabsf(x) - z * TAN_HALF_HFOV) * INV_NORM_H > r)
        return 0;
    const float y = dx * f->ux + dy * f->uy + dz * f->uz;   // above the view axis
    if ((fabsf(y) - z * TAN_HALF_VFOV) * INV_NORM_V > r)
        return 0;
    return 1;
}

int scene_draw(float ex, float ey, float ez, float fx, float fy, float fz, float world_to_ds)
{
    if (cur->prerendered) return 0;   // the background is the rear plane
    static u8 visible[SCENE_CHUNK_COUNT];
    Frustum frustum;
    make_frustum(&frustum, ex, ey, ez, fx, fy, fz);
    int sent = 0;
    for (int i = 0; i < SCENE_CHUNK_COUNT; i++) {
        const SceneChunk *c = &scene_chunks[i];
        visible[i] = sphere_visible(&frustum, c->x, c->y, c->z, c->radius);
    }

    glPushMatrix();
    // Vertices are raw world units sent as v16 (4096 = 1.0), so scale by
    // 4096 * world_to_ds to land in DS units.
    const int s = (int)(world_to_ds * 4096.0f * 4096.0f);
    glScalef32(s, s, s);

    // Opaque and cut-out geometry first, then translucent and decals.
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < SCENE_CHUNK_COUNT; i++) {
            if (!visible[i]) continue;
            const SceneChunk *c = &scene_chunks[i];
            for (int k = 0; k < c->batch_count; k++) {
                const SceneBatch *b = &scene_batches[c->first_batch + k];
                const int late = b->kind == SCENE_KIND_TRANSLUCENT || b->kind == SCENE_KIND_DECAL;
                if (late == pass) {
                    draw_batch(b);
                    sent += b->count / 3;
                }
            }
        }
    }
    glBindTexture(0, 0);
    glPopMatrix(1);
    return sent;
}

// ---- Collision ----------------------------------------------------------------

#define NORMAL_ONE 32767
#define FLOOR_NY   16384   // normal.y > 0.5: floor
#define CEILING_NY -26214  // normal.y < -0.8: ceiling

static int cell_index(int x, int z)
{
    const int gx = (x - COL.min_x) >> COL.shift;
    const int gz = (z - COL.min_z) >> COL.shift;
    if (gx < 0 || gz < 0 || gx >= COL.w || gz >= COL.h)
        return -1;
    return gz * COL.w + gx;
}

static inline s64 edge(int ax, int az, int bx, int bz, int px, int pz)
{
    return (s64)(bx - ax) * (pz - az) - (s64)(bz - az) * (px - ax);
}

static int inside_xz(const SceneColPoly *p, int x, int z)
{
    const s16 *a = COL.vtx[p->v[0]], *b = COL.vtx[p->v[1]], *c = COL.vtx[p->v[2]];
    const s64 e0 = edge(a[0], a[2], b[0], b[2], x, z);
    const s64 e1 = edge(b[0], b[2], c[0], c[2], x, z);
    const s64 e2 = edge(c[0], c[2], a[0], a[2], x, z);
    return (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
}

int scene_water_surface(float x, float z, float *surface_y)
{
    for (int i = 0; i < cur->water_count; i++) {
        const SceneWaterBox *w = &cur->water[i];
        if (x >= w->x_min && x <= w->x_min + w->x_length && z >= w->z_min && z <= w->z_min + w->z_length) {
            *surface_y = w->y_surface;
            return 1;
        }
    }
    return 0;
}

int scene_floor_height(float fx, float fz, float y_top, float *floor_y)
{
    const int x = (int)fx, z = (int)fz;
    const int cell = cell_index(x, z);
    if (cell < 0) return 0;
    int found = 0;
    float best = -1.0e9f;
    for (int k = COL.grid_start[cell]; k < COL.grid_start[cell + 1]; k++) {
        const SceneColPoly *p = &COL.polys[COL.grid_polys[k]];
        if (p->ny <= FLOOR_NY || !inside_xz(p, x, z))
            continue;
        // n . p + dist = 0  =>  y = -(nx x + nz z + dist) / ny
        const float y = -((float)p->nx * fx + (float)p->nz * fz + (float)p->dist * NORMAL_ONE) / p->ny;
        if (y <= y_top && y > best) {
            best = y;
            found = 1;
        }
    }
    if (found) *floor_y = best;
    return found;
}

// Is the point (already on the wall's plane) within the triangle? Project onto
// the plane perpendicular to the normal's largest horizontal axis.
static int inside_wall(const SceneColPoly *p, float x, float y, float z)
{
    const s16 *a = COL.vtx[p->v[0]], *b = COL.vtx[p->v[1]], *c = COL.vtx[p->v[2]];
    const int use_z = abs(p->nx) > abs(p->nz); // drop x, test in (z, y)
    const float pu = use_z ? z : x;
    const float au = use_z ? a[2] : a[0], bu = use_z ? b[2] : b[0], cu = use_z ? c[2] : c[0];
    const float e0 = (bu - au) * (y - a[1]) - (b[1] - a[1]) * (pu - au);
    const float e1 = (cu - bu) * (y - b[1]) - (c[1] - b[1]) * (pu - bu);
    const float e2 = (au - cu) * (y - c[1]) - (a[1] - c[1]) * (pu - cu);
    return (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
}

void scene_push_walls(float *px, float *pz, float y, float radius, SceneWall *touched)
{
    if (touched) touched->hit = 0;
    // Gather the polygons of every grid cell the cylinder touches.
    u16 seen[256];
    int nseen = 0;
    for (int dz = -1; dz <= 1; dz += 2) {
        for (int dx = -1; dx <= 1; dx += 2) {
            const int cell = cell_index((int)(*px + dx * radius), (int)(*pz + dz * radius));
            if (cell < 0) continue;
            for (int k = COL.grid_start[cell]; k < COL.grid_start[cell + 1]; k++) {
                const u16 idx = COL.grid_polys[k];
                int dup = 0;
                for (int s = 0; s < nseen; s++)
                    if (seen[s] == idx) { dup = 1; break; }
                if (dup || nseen >= 256) continue;
                seen[nseen++] = idx;

                const SceneColPoly *p = &COL.polys[idx];
                if (p->ny > FLOOR_NY || p->ny < CEILING_NY)
                    continue; // not a wall
                const float nx = p->nx / (float)NORMAL_ONE, ny = p->ny / (float)NORMAL_ONE;
                const float nz = p->nz / (float)NORMAL_ONE;
                const float d = nx * *px + ny * y + nz * *pz + p->dist;
                if (d < 0.0f || d >= radius)
                    continue; // behind the wall, or not touching it
                if (!inside_wall(p, *px - nx * d, y - ny * d, *pz - nz * d))
                    continue;
                const float hl = sqrtf(nx * nx + nz * nz);
                if (hl < 0.01f) continue;
                if (touched && (!touched->hit || d < touched->dist)) {
                    const s16 *a = COL.vtx[p->v[0]], *b = COL.vtx[p->v[1]];
                    const s16 *c = COL.vtx[p->v[2]];
                    touched->hit = 1;
                    touched->nx = nx / hl;
                    touched->nz = nz / hl;
                    touched->dist = d;
                    touched->wall_type = p->wall_type;
                    const float lox = a[0] < b[0] ? (a[0] < c[0] ? a[0] : c[0]) : (b[0] < c[0] ? b[0] : c[0]);
                    const float hix = a[0] > b[0] ? (a[0] > c[0] ? a[0] : c[0]) : (b[0] > c[0] ? b[0] : c[0]);
                    const float loz = a[2] < b[2] ? (a[2] < c[2] ? a[2] : c[2]) : (b[2] < c[2] ? b[2] : c[2]);
                    const float hiz = a[2] > b[2] ? (a[2] > c[2] ? a[2] : c[2]) : (b[2] > c[2] ? b[2] : c[2]);
                    touched->centre_x = (lox + hix) * 0.5f;
                    touched->centre_z = (loz + hiz) * 0.5f;
                    touched->min_y = a[1] < b[1] ? (a[1] < c[1] ? a[1] : c[1]) : (b[1] < c[1] ? b[1] : c[1]);
                    touched->max_y = a[1] > b[1] ? (a[1] > c[1] ? a[1] : c[1]) : (b[1] > c[1] ? b[1] : c[1]);
                }
                *px += nx / hl * (radius - d);
                *pz += nz / hl * (radius - d);
            }
        }
    }
    // Props' collision cylinders (bushes, rocks, signs...): push out sideways
    // when the heights overlap (y is checked WALL_HEIGHT above the feet).
    for (int i = 0; i < COL.cylinder_count; i++)
        push_cylinder(COL.cylinders[i], px, pz, y, radius);
    for (int i = 0; i < actor_cylinder_count; i++)
        push_cylinder(actor_cylinders[i], px, pz, y, radius);
}

int scene_exit_at(float x, float y, float z, float radius, float wall_y, int *scene, int *spawn)
{
    int exit = 0;
    // The floor polygon under the feet (within a few units).
    const int cell = cell_index((int)x, (int)z);
    if (cell >= 0) {
        float best = -1.0e9f;
        int best_exit = 0;
        for (int k = COL.grid_start[cell]; k < COL.grid_start[cell + 1]; k++) {
            const SceneColPoly *p = &COL.polys[COL.grid_polys[k]];
            if (p->ny <= FLOOR_NY || !inside_xz(p, (int)x, (int)z)) continue;
            const float fy = -((float)p->nx * x + (float)p->nz * z + (float)p->dist * NORMAL_ONE) / p->ny;
            if (fy <= y + 5.0f && fy > best) {
                best = fy;
                best_exit = p->exit;
            }
        }
        if (best > y - 5.0f) exit = best_exit;
    }
    // Walls touching the cylinder at wall height.
    if (!exit) {
        const float wy = y + wall_y;
        for (int dz = -1; dz <= 1 && !exit; dz += 2) {
            for (int dx = -1; dx <= 1 && !exit; dx += 2) {
                const int c = cell_index((int)(x + dx * radius), (int)(z + dz * radius));
                if (c < 0) continue;
                for (int k = COL.grid_start[c]; k < COL.grid_start[c + 1]; k++) {
                    const SceneColPoly *p = &COL.polys[COL.grid_polys[k]];
                    if (!p->exit || p->ny > FLOOR_NY || p->ny < CEILING_NY) continue;
                    const float nx = p->nx / (float)NORMAL_ONE, ny = p->ny / (float)NORMAL_ONE;
                    const float nz = p->nz / (float)NORMAL_ONE;
                    const float d = nx * x + ny * wy + nz * z + p->dist;
                    if (d < -1.0f || d > radius + 1.0f) continue;
                    if (!inside_wall(p, x - nx * d, wy - ny * d, z - nz * d)) continue;
                    exit = p->exit;
                    break;
                }
            }
        }
    }
    if (!exit || exit > cur->exit_count) return 0;
    *scene = cur->exits[exit - 1].scene;
    *spawn = cur->exits[exit - 1].spawn;
    return 1;
}

int scene_camera_clip(const float at[3], float eye[3])
{
    const float d[3] = { eye[0] - at[0], eye[1] - at[1], eye[2] - at[2] };
    float best = 1.0f;
    // Grid cells covered by the segment's bounding box (it is short).
    const int x0 = (int)fminf(at[0], eye[0]), x1 = (int)fmaxf(at[0], eye[0]);
    const int z0 = (int)fminf(at[2], eye[2]), z1 = (int)fmaxf(at[2], eye[2]);
    for (int cz = z0; cz <= z1 + 255; cz += 256) {
        for (int cx = x0; cx <= x1 + 255; cx += 256) {
            const int cell = cell_index(cx > x1 ? x1 : cx, cz > z1 ? z1 : cz);
            if (cell < 0) continue;
            for (int k = COL.grid_start[cell]; k < COL.grid_start[cell + 1]; k++) {
                const SceneColPoly *p = &COL.polys[COL.grid_polys[k]];
                if (p->ignore_camera) continue;
                // Moller-Trumbore segment / triangle test.
                const s16 *a = COL.vtx[p->v[0]], *b = COL.vtx[p->v[1]], *c = COL.vtx[p->v[2]];
                const float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
                const float e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
                const float pv[3] = { d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0] };
                const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
                if (fabsf(det) < 1e-6f) continue;
                const float inv = 1.0f / det;
                const float tv[3] = { at[0] - a[0], at[1] - a[1], at[2] - a[2] };
                const float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
                if (u < 0.0f || u > 1.0f) continue;
                const float qv[3] = { tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0] };
                const float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * inv;
                if (v < 0.0f || u + v > 1.0f) continue;
                const float t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv;
                if (t > 0.0f && t < best) best = t;
            }
        }
    }
    if (best >= 1.0f) return 0;
    // Stop a little in front of the wall (8 units), but not inside the head.
    const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float t = best - 8.0f / (len > 1.0f ? len : 1.0f);
    if (t < 0.1f) t = 0.1f;
    for (int i = 0; i < 3; i++) eye[i] = at[i] + d[i] * t;
    return 1;
}

#else  // no generated scene

int scene_available(void) { return 0; }
const char *scene_name(void) { return ""; }
int scene_triangle_count(void) { return 0; }
int scene_init(void) { return 1; }
void scene_set_actor_cylinders(const s16 (*cylinders)[5], int count) { (void)cylinders; (void)count; }
int scene_load(int index) { (void)index; return 0; }
int scene_current(void) { return 0; }
int scene_is_prerendered(void) { return 0; }
void scene_spawn(int index, float *x, float *y, float *z, s16 *yaw, int *start_mode)
{
    (void)index;
    *x = *y = *z = 0.0f;
    *yaw = 0;
    if (start_mode) *start_mode = 13;
}
void scene_fixed_camera(float eye[3], float at[3])
{
    for (int i = 0; i < 3; i++) eye[i] = at[i] = 0.0f;
}
void scene_projection(float *fovy, float *near, float *far) { *fovy = 60.0f; *near = 0.1f; *far = 145.0f; }
int scene_exit_at(float x, float y, float z, float radius, float wall_y, int *scene, int *spawn)
{
    (void)x; (void)y; (void)z; (void)radius; (void)wall_y; (void)scene; (void)spawn;
    return 0;
}
void scene_apply_lights(void) {}
void scene_setup_fog(void) {}
void scene_set_frame(u32 game_frames) { (void)game_frames; }
rgb scene_sky_color(void) { return RGB15(4, 6, 12); }
void scene_ambient(u8 *r, u8 *g, u8 *b) { *r = *g = *b = 128; }
int scene_draw(float ex, float ey, float ez, float fx, float fy, float fz, float w)
{
    (void)ex; (void)ey; (void)ez; (void)fx; (void)fy; (void)fz; (void)w;
    return 0;
}
int scene_floor_height(float x, float z, float y_top, float *floor_y)
{
    (void)x; (void)z; (void)y_top; (void)floor_y;
    return 0;
}
int scene_water_surface(float x, float z, float *surface_y)
{
    (void)x; (void)z; (void)surface_y;
    return 0;
}
int scene_camera_clip(const float at[3], float eye[3]) { (void)at; (void)eye; return 0; }
void scene_push_walls(float *x, float *z, float y, float radius, SceneWall *touched)
{
    (void)x; (void)z; (void)y; (void)radius;
    if (touched) touched->hit = 0;
}

#endif
