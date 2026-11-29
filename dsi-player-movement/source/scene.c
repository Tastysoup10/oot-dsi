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

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <filesystem.h>

// ---- 3D scene files (NitroFS) -------------------------------------------------
// Written by convert_scene.py (write_scene_file): this header, then tables and
// arrays at the given byte offsets, little-endian, 4-byte aligned.
typedef struct {
    char magic[4];                  // "OSC2"
    u16 texture_count, palette_count;
    u16 batch_count, chunk_count;
    u16 col_vtx_count, room_count;
    u32 vertex_count, tri_count, col_poly_count, grid_start_count, grid_poly_count;
    s16 grid_min_x, grid_min_z;
    u16 grid_w, grid_h;
    u8 grid_shift, model_count;
    u16 model_first;                // the dungeon objects' models: chunks from here on
    u32 textures, palettes, vertices, batches, chunks, col_vtx, col_polys, grid_start, grid_polys;
    u32 col_meshes, col_mesh_count; // dynamic actors' collision meshes (SceneFileColMesh)
} SceneFileHeader;

typedef struct {
    u32 pixels;                     // file offset
    u16 width, height;
    u8 format, color0;              // SCENE_TEX_*, colour 0 transparent
    s16 palette;                    // -1: none
    u16 rooms;                      // a bit per room the texture is drawn in
    u16 pad;
} SceneFileTexture;

typedef struct {
    u32 offset;
    u16 count, pad;
} SceneFilePalette;

_Static_assert(sizeof(SceneFileHeader) == 92, "SceneFileHeader layout");
_Static_assert(sizeof(SceneFileTexture) == 16, "SceneFileTexture layout");
_Static_assert(sizeof(SceneFilePalette) == 8, "SceneFilePalette layout");
_Static_assert(sizeof(SceneVertex) == 16, "SceneVertex layout");
_Static_assert(sizeof(SceneBatch) == 24 && offsetof(SceneBatch, first) == 16, "SceneBatch layout");
_Static_assert(sizeof(SceneChunk) == 14, "SceneChunk layout");
_Static_assert(sizeof(SceneColPoly) == 30, "SceneColPoly layout");

// The loaded 3D scene. It stays loaded while Link is in a pre-rendered room
// it leads to, so coming back out needs no reload.
static struct {
    int scene;                      // index in scene_defs, -1: none
    u8 *data;                       // the whole file
    const SceneFileHeader *h;
    const SceneFileTexture *tex;
    const SceneFilePalette *pal;
    const SceneBatch *batches;
    const SceneChunk *chunks;
    int *names;                     // texture names, 0: not in VRAM
    u32 **lists;                    // packed geometry commands per batch
    u8 *visible;                    // per chunk (scene_draw)
} L = { .scene = -1 };

static SceneDef live;               // the current scene, with its collision filled in
#define WATER_MAX 8
static SceneWaterBox water_live[WATER_MAX];   // its water boxes, whose surfaces can move

static void copy_water(void)
{
    if (live.water_count > WATER_MAX) live.water_count = WATER_MAX;
    for (int i = 0; i < live.water_count; i++) water_live[i] = live.water[i];
    live.water = water_live;
}
static const SceneDef *cur = &live;
static int current = -1;
#define COL (cur->col)

// Rooms (dungeons): the current room, the one shown beyond a nearby room
// boundary, the transitions held open (sliding doors), and the rooms whose
// textures should be in VRAM (the shown ones and the ones Link is near).
static int room_cur, room_other = -1;
static u32 open_transitions;
static u32 rooms_wanted = 0xFFFFFFFF;
static int textures_suspended;      // the pause menu has the texture VRAM

static const s16 (*actor_cylinders)[5], (*prop_cylinders)[5];
static int actor_cylinder_count, prop_cylinder_count;

void scene_set_actor_cylinders(const s16 (*cylinders)[5], int count)
{
    actor_cylinders = cylinders;
    actor_cylinder_count = count;
}

void scene_set_prop_cylinders(const s16 (*cylinders)[5], int count)
{
    prop_cylinders = cylinders;
    prop_cylinder_count = count;
}

#define MODEL_ROOM 15       // the dungeon objects' models (convert_scene.py)

static void push_cylinder(const s16 *c, float *px, float *pz, float y, float radius)
{
    if (y < c[1] - 10 || y - 22 > c[1] + c[4]) return;
    const float dx = *px - c[0], dz = *pz - c[2];
    const float dist = sqrtf(dx * dx + dz * dz), min = c[3] + radius;
    if (dist >= min || dist < 0.01f) return;
    *px = c[0] + dx / dist * min;
    *pz = c[2] + dz / dist * min;
}

static inline u32 pack_normal(int x, int y, int z);

// Pre-build each batch's vertex stream as a packed command list, so drawing
// it is one DMA transfer instead of thousands of register writes.
static int build_batch_lists(const SceneVertex *vertices)
{
    for (int i = 0; i < L.h->batch_count; i++) {
        const SceneBatch *b = &L.batches[i];
        GxList l;
        if (!gx_list_init(&l, b->count * 6 + 4))
            return 0;
        gx_cmd1(&l, GX_BEGIN_VTXS, GL_TRIANGLES);
        const SceneVertex *v = &vertices[b->first];
        for (int k = 0; k < b->count; k++, v++) {
            if (b->texture >= 0)
                gx_cmd1(&l, GX_TEXCOORD, ((u32)(u16)v->v << 16) | (u16)v->u);
            if (b->lit)
                gx_cmd1(&l, GX_NORMAL, pack_normal(v->r, v->g, v->b));
            else
                gx_cmd1(&l, GX_COLOR, RGB15(v->r >> 3, v->g >> 3, v->b >> 3));
            gx_vertex(&l, v->x, v->y, v->z);
        }
        L.lists[i] = gx_list_finish(&l);
    }
    return 1;
}

int scene_available(void) { return 1; }
const char *scene_name(void) { return cur->name; }
const char *scene_name_of(int index) { return index >= 0 && index < SCENE_COUNT ? scene_defs[index].name : ""; }
int scene_triangle_count(void) { return cur->prerendered || !L.h ? 0 : (int)L.h->tri_count; }
int scene_current(void) { return current; }
int scene_is_prerendered(void) { return cur->prerendered; }

// ---- Textures -----------------------------------------------------------------

static int upload_texture(int i)
{
    static const GL_TEXTURE_TYPE_ENUM types[] = { GL_RGBA, GL_RGB8_A5, GL_RGB256, GL_RGB16 };
    const SceneFileTexture *t = &L.tex[i];
    int name = 0;
    if (!glGenTextures(1, &name)) return 0;
    glBindTexture(0, name);
    // GL_RGBA keeps the direct textures' alpha bit (GL_RGB would make every
    // texel opaque).
    int ok = glTexImage2D(0, 0, types[t->format], t->width, t->height, 0, TEXGEN_TEXCOORD, L.data + t->pixels);
    if (ok && t->palette >= 0) {
        const SceneFilePalette *p = &L.pal[t->palette];
        // 16-colour textures get a whole 16-entry palette (the unused entries
        // are never indexed).
        const int n = t->format == SCENE_TEX_PAL16 ? 16 : p->count;
        ok = glColorTableEXT(0, 0, n, 0, 0, (const u16 *)(L.data + p->offset));
    }
    if (!ok) {
        glDeleteTextures(1, &name);
        return 0;
    }
    L.names[i] = name;
    return 1;
}

// Make VRAM hold the textures of the wanted rooms (all of them in scenes
// without room culling): free the others first, so their space is reused.
static void textures_sync(void)
{
    if (L.scene < 0 || textures_suspended) return;
    const u32 want = scene_defs[L.scene].room_culling ? rooms_wanted | (1u << MODEL_ROOM) : 0xFFFFFFFF;
    for (int i = 0; i < L.h->texture_count; i++) {
        if (L.names[i] && !(L.tex[i].rooms & want)) {
            glDeleteTextures(1, &L.names[i]);
            L.names[i] = 0;
        }
    }
    for (int i = 0; i < L.h->texture_count; i++) {
        if (!L.names[i] && (L.tex[i].rooms & want))
            upload_texture(i);
    }
    glBindTexture(0, 0);
}

static void textures_free(void)
{
    if (!L.names) return;
    for (int i = 0; i < L.h->texture_count; i++) {
        if (L.names[i]) glDeleteTextures(1, &L.names[i]);
        L.names[i] = 0;
    }
}

int scene_textures_load(void)
{
    textures_suspended = 0;
    textures_sync();
    return 1;
}

void scene_textures_unload(void)
{
    textures_free();
    textures_suspended = 1;
}

static void free_3d(void)
{
    scene_dyna_clear();
    textures_free();
    if (L.lists) {
        for (int i = 0; i < L.h->batch_count; i++) free(L.lists[i]);
    }
    free(L.lists);
    free(L.names);
    free(L.visible);
    free(L.data);
    memset(&L, 0, sizeof(L));
    L.scene = -1;
}

// Read a 3D scene's file from NitroFS and build its geometry lists.
static int load_3d(int index)
{
    if (L.scene == index) return 1;
    free_3d();
    char path[64];
    snprintf(path, sizeof(path), "nitro:/%s", scene_defs[index].file);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    L.data = malloc((size_t)size);
    const int read_ok = L.data && fread(L.data, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!read_ok || memcmp(L.data, "OSC2", 4) != 0) {
        free_3d();
        return 0;
    }
    DC_FlushRange(L.data, (u32)size);      // textures are copied to VRAM by DMA
    L.h = (const SceneFileHeader *)L.data;
    L.tex = (const SceneFileTexture *)(L.data + L.h->textures);
    L.pal = (const SceneFilePalette *)(L.data + L.h->palettes);
    L.batches = (const SceneBatch *)(L.data + L.h->batches);
    L.chunks = (const SceneChunk *)(L.data + L.h->chunks);
    L.names = calloc(L.h->texture_count ? L.h->texture_count : 1, sizeof(int));
    L.lists = calloc(L.h->batch_count ? L.h->batch_count : 1, sizeof(u32 *));
    L.visible = malloc(L.h->chunk_count ? L.h->chunk_count : 1);
    if (!L.names || !L.lists || !L.visible ||
        !build_batch_lists((const SceneVertex *)(L.data + L.h->vertices))) {
        free_3d();
        return 0;
    }
    L.scene = index;
    return 1;
}

// ---- Rooms --------------------------------------------------------------------

static u32 shown_rooms(void)
{
    u32 m = 1u << room_cur;
    if (room_other >= 0) m |= 1u << room_other;
    for (int i = 0; i < cur->transition_count; i++) {
        if (open_transitions & (1u << i)) {
            const SceneTransition *t = &cur->transitions[i];
            m |= (1u << t->side_room[0]) | (1u << t->side_room[1]);
        }
    }
    return m;
}

static void set_rooms_wanted(u32 want)
{
    want |= shown_rooms();
    if (want == rooms_wanted) return;
    rooms_wanted = want;
    textures_sync();
}

int scene_room(void) { return room_cur; }
int scene_room_shown(int room)
{
    if (cur->prerendered) return 0;
    return !cur->room_culling || (room >= 0 && room < 32 && (shown_rooms() & (1u << room)));
}
int scene_transition_count(void) { return cur->transition_count; }
const SceneTransition *scene_transition(int index) { return &cur->transitions[index]; }

void scene_set_room_open(int transition, int open)
{
    if (transition < 0 || transition >= 32) return;
    if (open) open_transitions |= 1u << transition;
    else open_transitions &= ~(1u << transition);
    set_rooms_wanted(rooms_wanted);
}

void scene_enter_room(int room)
{
    room_cur = room;
    room_other = -1;
    set_rooms_wanted(0);
}

// Room boundaries (EnHoll): crossing one makes the room on Link's side
// current, as EnHoll_HorizontalInvisible / EnHoll_VerticalInvisible do
// (Actor_WorldToActorCoords; sides[0] is local -z, or above). The room beyond
// is shown while Link is near the boundary, and its textures are loaded a
// little before; so are those beyond a sliding door Link walks up to.
#define BOUNDARY_SHOW_DEPTH   1000.0f   // horizontal: how far into the room the next one stays visible
#define VERTICAL_SHOW_Y       700.0f
#define PREFETCH_EXTRA        300.0f
#define DOOR_PREFETCH         300.0f

void scene_update_rooms(float x, float y, float z)
{
    if (cur->prerendered || !cur->room_culling) return;
    u32 want = 0;
    int other = -1;
    for (int i = 0; i < cur->transition_count; i++) {
        const SceneTransition *t = &cur->transitions[i];
        const int a = t->side_room[0], b = t->side_room[1];
        if (a != room_cur && b != room_cur) continue;
        const int beyond = a == room_cur ? b : a;
        const float dx = x - t->x, dy = y - t->y, dz = z - t->z;
        if (t->kind != SCENE_TRANS_BOUNDARY) {
            if (dx * dx + dy * dy + dz * dz < DOOR_PREFETCH * DOOR_PREFETCH)
                want |= 1u << beyond;
            continue;
        }
        const int type = (t->params >> 6) & 7;      // ENHOLL_GET_TYPE
        if (type == 1 || type == 2 || type == 5) {
            // Vertical: a cylinder (500 units for the large drop kind, else 120).
            const float radius = type == 1 ? 500.0f : 120.0f;
            const float xz = sqrtf(dx * dx + dz * dz), ady = fabsf(dy);
            if (xz < radius * 2.0f && ady < VERTICAL_SHOW_Y + PREFETCH_EXTRA)
                want |= 1u << beyond;
            if (xz < radius * 2.0f && ady < VERTICAL_SHOW_Y)
                other = beyond;
            if (xz < radius && ady > 50.0f && ady < 200.0f) {
                const int room = t->side_room[dy > 0.0f ? 0 : 1];
                if (room != room_cur) {
                    room_other = room_cur;
                    room_cur = room;
                    set_rooms_wanted(want | (1u << room_other));
                    return;
                }
            }
        } else {
            // Horizontal: a box 200 wide (100 for the narrow kinds), from
            // 50 below to 200 above the actor.
            const float s = sinLerp(t->yaw >> 1) / 4096.0f, c = cosLerp(t->yaw >> 1) / 4096.0f;
            const float lx = dx * c - dz * s, lz = dx * s + dz * c;
            const float half = (type == 0 || type == 6) ? 100.0f : 200.0f;
            if (dy <= -50.0f || dy >= 200.0f) continue;
            if (fabsf(lx) < half * 2.0f && fabsf(lz) < BOUNDARY_SHOW_DEPTH + PREFETCH_EXTRA)
                want |= 1u << beyond;
            if (fabsf(lx) < half * 2.0f && fabsf(lz) < BOUNDARY_SHOW_DEPTH)
                other = beyond;
            if (fabsf(lx) < half && fabsf(lz) > 50.0f && fabsf(lz) < 100.0f) {
                const int room = t->side_room[lz < 0.0f ? 0 : 1];
                if (room != room_cur) {
                    room_other = room_cur;
                    room_cur = room;
                    set_rooms_wanted(want | (1u << room_other));
                    return;
                }
            }
        }
    }
    room_other = other;
    set_rooms_wanted(want);
}

// ---- Scenes -------------------------------------------------------------------

static int load_background(const SceneDef *d);

int scene_init(void)
{
    if (!nitroFSInit(NULL)) return 0;      // the 3D scenes are files in the ROM
    return scene_load(0);
}

// The pause menu: show the frozen frame (captured into VRAM C) as the rear
// plane, in front of nothing (depth bitmap in D at the far plane).
void scene_show_still(int captured)
{
    // A pre-rendered room keeps its background colour in C (captured = 0);
    // either way the depth goes to the far plane so the menu is in front.
    (void)captured;
    vramSetBankD(VRAM_D_LCD);
    dmaFillHalfWords(0x7FFF, VRAM_D, 256 * 192 * 2);
    vramSetBankC(VRAM_C_TEXTURE_SLOT2);
    vramSetBankD(VRAM_D_TEXTURE_SLOT3);
    GFX_CLRIMAGE_OFFSET = 0;
    glEnable(GL_CLEAR_BMP);
}

void scene_hide_still(void)
{
    if (cur->prerendered) load_background(cur);
    else glDisable(GL_CLEAR_BMP);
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
        live = *d;
        copy_water();
    } else {
        const int fresh = L.scene != index;
        if (!load_3d(index)) return 0;
        glDisable(GL_CLEAR_BMP);
        live = *d;
        copy_water();
        live.col.vtx = (const s16 (*)[3])(L.data + L.h->col_vtx);
        live.col.polys = (const SceneColPoly *)(L.data + L.h->col_polys);
        live.col.grid_start = (const u16 *)(L.data + L.h->grid_start);
        live.col.grid_polys = (const u16 *)(L.data + L.h->grid_polys);
        live.col.min_x = L.h->grid_min_x;
        live.col.min_z = L.h->grid_min_z;
        live.col.shift = L.h->grid_shift;
        live.col.w = L.h->grid_w;
        live.col.h = L.h->grid_h;
        if (fresh) {
            room_cur = 0;
            room_other = -1;
            open_transitions = 0;
            rooms_wanted = 0;
            set_rooms_wanted(0);
            textures_sync();
        }
    }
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
    if (!cur->prerendered && cur->room_culling && sp->room != room_cur) {
        open_transitions = 0;
        scene_enter_room(sp->room);
    }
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

    const int textured = b->texture >= 0 && L.names[b->texture];
    if (textured) {
        glBindTexture(0, L.names[b->texture]);
        glTexParameter(0, TEXGEN_TEXCOORD | b->tex_flags);
    } else {
        glBindTexture(0, 0);
    }

    if (b->scroll) set_texture_scroll(b->scroll);
    glCallList(L.lists[b - L.batches]);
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
    if (cur->prerendered || !L.h) return 0;   // the background is the rear plane
    u8 *visible = L.visible;
    Frustum frustum;
    make_frustum(&frustum, ex, ey, ez, fx, fy, fz);
    int sent = 0;
    const u32 rooms = cur->room_culling ? shown_rooms() : 0xFFFFFFFF;
    const int chunk_count = L.h->chunk_count;
    for (int i = 0; i < chunk_count; i++) {
        const SceneChunk *c = &L.chunks[i];
        visible[i] = c->room != MODEL_ROOM && (rooms & (1u << c->room)) &&
                     sphere_visible(&frustum, c->x, c->y, c->z, c->radius);
    }

    glPushMatrix();
    // Vertices are raw world units sent as v16 (4096 = 1.0), so scale by
    // 4096 * world_to_ds to land in DS units.
    const int s = (int)(world_to_ds * 4096.0f * 4096.0f);
    glScalef32(s, s, s);

    // Opaque and cut-out geometry first, then translucent and decals.
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < chunk_count; i++) {
            if (!visible[i]) continue;
            const SceneChunk *c = &L.chunks[i];
            for (int k = 0; k < c->batch_count; k++) {
                const SceneBatch *b = &L.batches[c->first_batch + k];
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

const SceneActor *scene_actors(int *count)
{
    *count = cur->prerendered ? 0 : cur->actor_count;
    return cur->actors;
}

int scene_model_count(void)
{
    return (L.h && !cur->prerendered) ? L.h->model_count : 0;
}

int scene_model_sphere(int model, float centre[3], float *radius)
{
    if (model < 0 || model >= scene_model_count()) return 0;
    const SceneChunk *c = &L.chunks[L.h->model_first + model];
    centre[0] = c->x;
    centre[1] = c->y;
    centre[2] = c->z;
    *radius = c->radius;
    return c->batch_count > 0;
}

int scene_chest_lid_frames(void) { return SCENE_CHEST_LID_FRAMES; }
void scene_chest_hinge(s16 hinge[3], s16 *yaw)
{
    for (int i = 0; i < 3; i++) hinge[i] = scene_chest_hinge_[i];
    *yaw = SCENE_CHEST_LID_YAW;
}
s16 scene_chest_lid_roll(int frame)
{
    if (frame < 0) frame = 0;
    if (frame >= SCENE_CHEST_LID_FRAMES) frame = SCENE_CHEST_LID_FRAMES - 1;
    return scene_chest_lid[frame];
}

int scene_draw_model(int model, float world_to_ds)
{
    if (model < 0 || model >= scene_model_count()) return 0;
    const SceneChunk *c = &L.chunks[L.h->model_first + model];
    glPushMatrix();
    const int s = (int)(world_to_ds * 4096.0f * 4096.0f);
    glScalef32(s, s, s);
    int sent = 0;
    for (int k = 0; k < c->batch_count; k++) {
        const SceneBatch *b = &L.batches[c->first_batch + k];
        draw_batch(b);
        sent += b->count / 3;
    }
    glPopMatrix(1);
    return sent;
}

// ---- Collision ----------------------------------------------------------------

#define NORMAL_ONE 32767
#define FLOOR_NY   16384   // normal.y > 0.5: floor
#define CEILING_NY -26214  // normal.y < -0.8: ceiling

typedef const s16 (*VtxArray)[3];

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

static int inside_xz(VtxArray vtx, const SceneColPoly *p, int x, int z)
{
    const s16 *a = vtx[p->v[0]], *b = vtx[p->v[1]], *c = vtx[p->v[2]];
    const s64 e0 = edge(a[0], a[2], b[0], b[2], x, z);
    const s64 e1 = edge(b[0], b[2], c[0], c[2], x, z);
    const s64 e2 = edge(c[0], c[2], a[0], a[2], x, z);
    return (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
}

static int inside_wall(VtxArray vtx, const SceneColPoly *p, float x, float y, float z)
{
    const s16 *a = vtx[p->v[0]], *b = vtx[p->v[1]], *c = vtx[p->v[2]];
    const int use_z = abs(p->nx) > abs(p->nz); // drop x, test in (z, y)
    const float pu = use_z ? z : x;
    const float au = use_z ? a[2] : a[0], bu = use_z ? b[2] : b[0], cu = use_z ? c[2] : c[0];
    const float e0 = (bu - au) * (y - a[1]) - (b[1] - a[1]) * (pu - au);
    const float e1 = (cu - bu) * (y - b[1]) - (c[1] - b[1]) * (pu - bu);
    const float e2 = (au - cu) * (y - c[1]) - (a[1] - c[1]) * (pu - cu);
    return (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
}

// ---- Dynamic collision (DynaPoly) ----------------------------------------------

#define DYNA_MAX 32

typedef struct {
    int used, active;
    int poly_count;
    s16 (*vtx)[3];          // world space
    SceneColPoly *polys;    // world-space normals, plane distances and boxes
    s16 min[3], max[3];
} Dyna;

static Dyna dynas[DYNA_MAX];

void scene_dyna_clear(void)
{
    for (int i = 0; i < DYNA_MAX; i++) {
        free(dynas[i].vtx);
        free(dynas[i].polys);
    }
    memset(dynas, 0, sizeof(dynas));
}

typedef struct {
    u16 vtx_count, poly_count;
    u32 vtx, polys;         // file offsets
} SceneFileColMesh;
_Static_assert(sizeof(SceneFileColMesh) == 12, "SceneFileColMesh layout");

// v' = Ry Rx Rz v (the game's actor matrices, SkinMatrix_SetScaleRotateYRPTranslate)
static void rotate_zxy(const float r[3][3], const float v[3], float out[3])
{
    for (int i = 0; i < 3; i++)
        out[i] = r[i][0] * v[0] + r[i][1] * v[1] + r[i][2] * v[2];
}

int scene_dyna_add(int mesh, float x, float y, float z, s16 rot_x, s16 rot_y, s16 rot_z)
{
    if (!L.h || mesh < 0 || mesh >= (int)L.h->col_mesh_count) return -1;
    int h = 0;
    while (h < DYNA_MAX && dynas[h].used) h++;
    if (h == DYNA_MAX) return -1;
    const SceneFileColMesh *m = &((const SceneFileColMesh *)(L.data + L.h->col_meshes))[mesh];
    const s16 (*lv)[3] = (const s16 (*)[3])(L.data + m->vtx);
    const SceneColPoly *lp = (const SceneColPoly *)(L.data + m->polys);
    Dyna *d = &dynas[h];
    d->vtx = malloc(sizeof(*d->vtx) * (m->vtx_count ? m->vtx_count : 1));
    d->polys = malloc(sizeof(SceneColPoly) * (m->poly_count ? m->poly_count : 1));
    if (!d->vtx || !d->polys) {
        free(d->vtx);
        free(d->polys);
        d->vtx = NULL;
        d->polys = NULL;
        return -1;
    }
    const float k = 3.14159265f / 32768.0f;
    const float sx = sinf(rot_x * k), cx = cosf(rot_x * k), sy = sinf(rot_y * k), cy = cosf(rot_y * k);
    const float sz = sinf(rot_z * k), cz = cosf(rot_z * k);
    // Ry * Rx * Rz
    const float r[3][3] = {
        { cy * cz + sy * sx * sz, -cy * sz + sy * sx * cz, sy * cx },
        { cx * sz, cx * cz, -sx },
        { -sy * cz + cy * sx * sz, sy * sz + cy * sx * cz, cy * cx },
    };
    const float pos[3] = { x, y, z };
    for (int i = 0; i < m->vtx_count; i++) {
        const float v[3] = { lv[i][0], lv[i][1], lv[i][2] };
        float w[3];
        rotate_zxy(r, v, w);
        for (int c = 0; c < 3; c++) {
            const float f = w[c] + pos[c];
            d->vtx[i][c] = (s16)(f < 0.0f ? f - 0.5f : f + 0.5f);
        }
    }
    for (int c = 0; c < 3; c++) {
        d->min[c] = 32767;
        d->max[c] = -32768;
    }
    for (int i = 0; i < m->poly_count; i++) {
        SceneColPoly *q = &d->polys[i];
        *q = lp[i];
        const float n[3] = { lp[i].nx, lp[i].ny, lp[i].nz };
        float wn[3];
        rotate_zxy(r, n, wn);
        q->nx = (s16)wn[0];
        q->ny = (s16)wn[1];
        q->nz = (s16)wn[2];
        // n . p + dist = 0 in local space  =>  n' . p' + dist - n' . pos = 0
        q->dist = (s16)(lp[i].dist - (wn[0] * x + wn[1] * y + wn[2] * z) / NORMAL_ONE);
        for (int c = 0; c < 3; c++) {
            const s16 a = d->vtx[q->v[0]][c], b = d->vtx[q->v[1]][c], e = d->vtx[q->v[2]][c];
            q->min[c] = a < b ? (a < e ? a : e) : (b < e ? b : e);
            q->max[c] = a > b ? (a > e ? a : e) : (b > e ? b : e);
            if (q->min[c] < d->min[c]) d->min[c] = q->min[c];
            if (q->max[c] > d->max[c]) d->max[c] = q->max[c];
        }
    }
    d->poly_count = m->poly_count;
    d->used = 1;
    d->active = 1;
    return h;
}

void scene_dyna_translate(int handle, float dx, float dy, float dz)
{
    if (handle < 0 || handle >= DYNA_MAX || !dynas[handle].used) return;
    Dyna *d = &dynas[handle];
    const int ix = (int)dx, iy = (int)dy, iz = (int)dz;
    if (!ix && !iy && !iz) return;
    const s16 delta[3] = { (s16)ix, (s16)iy, (s16)iz };
    // Every vertex the polygons use (the mesh keeps no vertex count).
    int top = -1;
    for (int k = 0; k < d->poly_count; k++)
        for (int j = 0; j < 3; j++)
            if (d->polys[k].v[j] > top) top = d->polys[k].v[j];
    for (int i = 0; i <= top; i++)
        for (int c = 0; c < 3; c++) d->vtx[i][c] += delta[c];
    for (int k = 0; k < d->poly_count; k++) {
        SceneColPoly *q = &d->polys[k];
        q->dist = (s16)(q->dist - (q->nx * ix + q->ny * iy + q->nz * iz) / NORMAL_ONE);
        for (int c = 0; c < 3; c++) {
            q->min[c] += delta[c];
            q->max[c] += delta[c];
        }
    }
    for (int c = 0; c < 3; c++) {
        d->min[c] += delta[c];
        d->max[c] += delta[c];
    }
}

int scene_dyna_bounds(int handle, s16 min[3], s16 max[3])
{
    if (handle < 0 || handle >= DYNA_MAX || !dynas[handle].used) return 0;
    for (int c = 0; c < 3; c++) {
        min[c] = dynas[handle].min[c];
        max[c] = dynas[handle].max[c];
    }
    return 1;
}

void scene_dyna_set_active(int handle, int active)
{
    if (handle >= 0 && handle < DYNA_MAX && dynas[handle].used) dynas[handle].active = active;
}

// ---- Queries --------------------------------------------------------------------

int scene_water_box_at(float x, float z)
{
    for (int i = 0; i < cur->water_count; i++) {
        const SceneWaterBox *w = &cur->water[i];
        if (x >= w->x_min && x <= w->x_min + w->x_length && z >= w->z_min && z <= w->z_min + w->z_length)
            return i;
    }
    return -1;
}

void scene_set_water_surface(int box, float y)
{
    if (box >= 0 && box < live.water_count) water_live[box].y_surface = (s16)y;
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

// Floor polygon p under (x, z): its height if it is at most y_top and above
// *best (then *best is raised).
static int floor_poly(VtxArray vtx, const SceneColPoly *p, int x, int z, float fx, float fz, float y_top,
                      float *best)
{
    if (p->ny <= FLOOR_NY || p->min[1] > y_top || x < p->min[0] || x > p->max[0] ||
        z < p->min[2] || z > p->max[2] || !inside_xz(vtx, p, x, z))
        return 0;
    // n . p + dist = 0  =>  y = -(nx x + nz z + dist) / ny
    const float y = -((float)p->nx * fx + (float)p->nz * fz + (float)p->dist * NORMAL_ONE) / p->ny;
    if (y <= y_top && y > *best) {
        *best = y;
        return 1;
    }
    return 0;
}

int scene_floor_height(float fx, float fz, float y_top, float *floor_y)
{
    const int x = (int)fx, z = (int)fz;
    int found = 0;
    float best = -1.0e9f;
    const int cell = cell_index(x, z);
    if (cell >= 0) {
        for (int k = COL.grid_start[cell]; k < COL.grid_start[cell + 1]; k++)
            found |= floor_poly(COL.vtx, &COL.polys[COL.grid_polys[k]], x, z, fx, fz, y_top, &best);
    }
    if (!cur->prerendered) {
        for (int i = 0; i < DYNA_MAX; i++) {
            const Dyna *d = &dynas[i];
            if (!d->active || x < d->min[0] || x > d->max[0] || z < d->min[2] || z > d->max[2] ||
                d->min[1] > y_top) continue;
            for (int k = 0; k < d->poly_count; k++)
                found |= floor_poly((VtxArray)d->vtx, &d->polys[k], x, z, fx, fz, y_top, &best);
        }
    }
    if (found) *floor_y = best;
    return found;
}

// Push the cylinder out of wall polygon p.
static void push_wall(VtxArray vtx, const SceneColPoly *p, float *px, float *pz, float y, float radius,
                      SceneWall *touched)
{
    if (p->ny > FLOOR_NY || p->ny < CEILING_NY)
        return; // not a wall
    if (y + radius < p->min[1] || y - radius > p->max[1] ||
        *px + radius < p->min[0] || *px - radius > p->max[0] ||
        *pz + radius < p->min[2] || *pz - radius > p->max[2])
        return; // too far away
    const float nx = p->nx / (float)NORMAL_ONE, ny = p->ny / (float)NORMAL_ONE;
    const float nz = p->nz / (float)NORMAL_ONE;
    const float d = nx * *px + ny * y + nz * *pz + p->dist;
    if (d < 0.0f || d >= radius)
        return; // behind the wall, or not touching it
    if (!inside_wall(vtx, p, *px - nx * d, y - ny * d, *pz - nz * d))
        return;
    const float hl = sqrtf(nx * nx + nz * nz);
    if (hl < 0.01f) return;
    if (touched && (!touched->hit || d < touched->dist)) {
        touched->hit = 1;
        touched->nx = nx / hl;
        touched->nz = nz / hl;
        touched->dist = d;
        touched->wall_type = p->wall_type;
        touched->centre_x = (p->min[0] + p->max[0]) * 0.5f;
        touched->centre_z = (p->min[2] + p->max[2]) * 0.5f;
        touched->min_y = p->min[1];
        touched->max_y = p->max[1];
    }
    *px += nx / hl * (radius - d);
    *pz += nz / hl * (radius - d);
}

void scene_push_walls(float *px, float *pz, float y, float radius, SceneWall *touched)
{
    if (touched) touched->hit = 0;
    // The polygons of every grid cell the cylinder touches, each once (a
    // polygon spanning several cells is stamped when first seen).
    static u16 stamp[8192];
    static u16 generation;
    if (++generation == 0) {
        memset(stamp, 0, sizeof(stamp));
        generation = 1;
    }
    int last_cell = -1;
    for (int dz = -1; dz <= 1; dz += 2) {
        for (int dx = -1; dx <= 1; dx += 2) {
            const int cell = cell_index((int)(*px + dx * radius), (int)(*pz + dz * radius));
            if (cell < 0 || cell == last_cell) continue;
            last_cell = cell;
            for (int k = COL.grid_start[cell]; k < COL.grid_start[cell + 1]; k++) {
                const u16 idx = COL.grid_polys[k];
                if (idx < 8192) {
                    if (stamp[idx] == generation) continue;
                    stamp[idx] = generation;
                }
                push_wall(COL.vtx, &COL.polys[idx], px, pz, y, radius, touched);
            }
        }
    }
    if (!cur->prerendered) {
        for (int i = 0; i < DYNA_MAX; i++) {
            const Dyna *d = &dynas[i];
            if (!d->active || *px + radius < d->min[0] || *px - radius > d->max[0] ||
                *pz + radius < d->min[2] || *pz - radius > d->max[2] ||
                y + radius < d->min[1] || y - radius > d->max[1]) continue;
            for (int k = 0; k < d->poly_count; k++)
                push_wall((VtxArray)d->vtx, &d->polys[k], px, pz, y, radius, touched);
        }
    }
    // Props' collision cylinders (bushes, rocks, signs...): push out sideways
    // when the heights overlap (y is checked WALL_HEIGHT above the feet).
    for (int i = 0; i < COL.cylinder_count; i++)
        push_cylinder(COL.cylinders[i], px, pz, y, radius);
    for (int i = 0; i < actor_cylinder_count; i++)
        push_cylinder(actor_cylinders[i], px, pz, y, radius);
    for (int i = 0; i < prop_cylinder_count; i++)
        push_cylinder(prop_cylinders[i], px, pz, y, radius);
}

int scene_find_climbable(float x, float y_top, float z, float radius, SceneWall *out)
{
    int found = 0;
    float best = radius;
    const int step = 1 << COL.shift;
    for (float cz = z - radius; cz <= z + radius + step - 1; cz += step) {
        for (float cx = x - radius; cx <= x + radius + step - 1; cx += step) {
            const int cell = cell_index((int)(cx > x + radius ? x + radius : cx), (int)(cz > z + radius ? z + radius : cz));
            if (cell < 0) continue;
            for (int k = COL.grid_start[cell]; k < COL.grid_start[cell + 1]; k++) {
                const SceneColPoly *p = &COL.polys[COL.grid_polys[k]];
                if ((p->wall_type != SCENE_WALL_LADDER && p->wall_type != SCENE_WALL_VINES) ||
                    p->ny > FLOOR_NY || p->ny < CEILING_NY) continue;
                if (p->max[1] < y_top - 30.0f || p->max[1] > y_top + 30.0f) continue;
                if (x < p->min[0] - radius || x > p->max[0] + radius || z < p->min[2] - radius || z > p->max[2] + radius)
                    continue;
                const float nx = p->nx / (float)NORMAL_ONE, ny = p->ny / (float)NORMAL_ONE, nz = p->nz / (float)NORMAL_ONE;
                const float hl = sqrtf(nx * nx + nz * nz);
                if (hl < 0.01f) continue;
                const float yy = y_top - 30.0f;
                const float d = nx * x + ny * yy + nz * z + p->dist;
                if (fabsf(d) >= best) continue;
                // Beside the wall, not past its sides.
                if (!inside_wall(COL.vtx, p, x - nx * d, (yy > p->min[1] ? yy : p->min[1] + 1.0f) - ny * d, z - nz * d))
                    continue;
                best = fabsf(d);
                found = 1;
                out->hit = 1;
                out->nx = nx / hl;
                out->nz = nz / hl;
                out->dist = d / hl;
                out->wall_type = p->wall_type;
                out->centre_x = (p->min[0] + p->max[0]) * 0.5f;
                out->centre_z = (p->min[2] + p->max[2]) * 0.5f;
                out->min_y = p->min[1];
                out->max_y = p->max[1];
            }
        }
    }
    return found;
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
            if (p->ny <= FLOOR_NY || p->min[1] > y + 5.0f || !inside_xz(COL.vtx, p, (int)x, (int)z)) continue;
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
                    if (!inside_wall(COL.vtx, p, x - nx * d, wy - ny * d, z - nz * d)) continue;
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

// Segment at + t d (0 < t < 1) against polygon p (Moller-Trumbore): lowers
// *best to the first hit.
static void ray_poly(VtxArray vtx, const SceneColPoly *p, const float at[3], const float d[3], float *best)
{
    const s16 *a = vtx[p->v[0]], *b = vtx[p->v[1]], *c = vtx[p->v[2]];
    const float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
    const float e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
    const float pv[3] = { d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0] };
    const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
    if (fabsf(det) < 1e-6f) return;
    const float inv = 1.0f / det;
    const float tv[3] = { at[0] - a[0], at[1] - a[1], at[2] - a[2] };
    const float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
    if (u < 0.0f || u > 1.0f) return;
    const float qv[3] = { tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0] };
    const float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * inv;
    if (v < 0.0f || u + v > 1.0f) return;
    const float t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv;
    if (t > 0.0f && t < *best) *best = t;
}

int scene_camera_clip(const float at[3], float eye[3])
{
    const float d[3] = { eye[0] - at[0], eye[1] - at[1], eye[2] - at[2] };
    float best = 1.0f;
    // Grid cells covered by the segment's bounding box (it is short).
    const int x0 = (int)fminf(at[0], eye[0]), x1 = (int)fmaxf(at[0], eye[0]);
    const int z0 = (int)fminf(at[2], eye[2]), z1 = (int)fmaxf(at[2], eye[2]);
    const int y0 = (int)fminf(at[1], eye[1]), y1 = (int)fmaxf(at[1], eye[1]);
    const int step = 1 << COL.shift;
    for (int cz = z0; cz <= z1 + step - 1; cz += step) {
        for (int cx = x0; cx <= x1 + step - 1; cx += step) {
            const int cell = cell_index(cx > x1 ? x1 : cx, cz > z1 ? z1 : cz);
            if (cell < 0) continue;
            for (int k = COL.grid_start[cell]; k < COL.grid_start[cell + 1]; k++) {
                const SceneColPoly *p = &COL.polys[COL.grid_polys[k]];
                if (p->ignore_camera || p->max[0] < x0 || p->min[0] > x1 || p->max[1] < y0 || p->min[1] > y1 ||
                    p->max[2] < z0 || p->min[2] > z1) continue;
                ray_poly(COL.vtx, p, at, d, &best);
            }
        }
    }
    if (!cur->prerendered) {
        for (int i = 0; i < DYNA_MAX; i++) {
            const Dyna *dy = &dynas[i];
            if (!dy->active || dy->max[0] < x0 || dy->min[0] > x1 || dy->max[1] < y0 || dy->min[1] > y1 ||
                dy->max[2] < z0 || dy->min[2] > z1) continue;
            for (int k = 0; k < dy->poly_count; k++)
                ray_poly((VtxArray)dy->vtx, &dy->polys[k], at, d, &best);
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
const char *scene_name_of(int index) { (void)index; return ""; }
int scene_triangle_count(void) { return 0; }
int scene_init(void) { return 1; }
void scene_set_actor_cylinders(const s16 (*cylinders)[5], int count) { (void)cylinders; (void)count; }
int scene_load(int index) { (void)index; return 0; }
int scene_textures_load(void) { return 1; }
void scene_textures_unload(void) {}
void scene_show_still(int captured)
{
    // The flat test terrain: show the captured still the same way.
    if (!captured) return;
    vramSetBankD(VRAM_D_LCD);
    dmaFillHalfWords(0x7FFF, VRAM_D, 256 * 192 * 2);
    vramSetBankC(VRAM_C_TEXTURE_SLOT2);
    vramSetBankD(VRAM_D_TEXTURE_SLOT3);
    GFX_CLRIMAGE_OFFSET = 0;
    glEnable(GL_CLEAR_BMP);
}
void scene_hide_still(void) { glDisable(GL_CLEAR_BMP); }
int scene_current(void) { return 0; }
int scene_is_prerendered(void) { return 0; }
void scene_update_rooms(float x, float y, float z) { (void)x; (void)y; (void)z; }
void scene_set_prop_cylinders(const s16 (*cylinders)[5], int count) { (void)cylinders; (void)count; }
int scene_model_count(void) { return 0; }
int scene_draw_model(int model, float world_to_ds) { (void)model; (void)world_to_ds; return 0; }
int scene_dyna_add(int mesh, float x, float y, float z, s16 rot_x, s16 rot_y, s16 rot_z)
{
    (void)mesh; (void)x; (void)y; (void)z; (void)rot_x; (void)rot_y; (void)rot_z;
    return -1;
}
void scene_dyna_set_active(int handle, int active) { (void)handle; (void)active; }
void scene_dyna_clear(void) {}
void scene_dyna_translate(int handle, float dx, float dy, float dz) { (void)handle; (void)dx; (void)dy; (void)dz; }
int scene_dyna_bounds(int handle, s16 min[3], s16 max[3]) { (void)handle; (void)min; (void)max; return 0; }
int scene_model_sphere(int model, float centre[3], float *radius) { (void)model; (void)centre; (void)radius; return 0; }
int scene_chest_lid_frames(void) { return 0; }
void scene_chest_hinge(s16 hinge[3], s16 *yaw) { hinge[0] = hinge[1] = hinge[2] = 0; *yaw = 0; }
s16 scene_chest_lid_roll(int frame) { (void)frame; return 0; }
const SceneActor *scene_actors(int *count) { *count = 0; return NULL; }
void scene_set_room_open(int transition, int open) { (void)transition; (void)open; }
void scene_enter_room(int room) { (void)room; }
int scene_room(void) { return 0; }
int scene_room_shown(int room) { (void)room; return 1; }
int scene_transition_count(void) { return 0; }
const SceneTransition *scene_transition(int index) { (void)index; return NULL; }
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
int scene_water_box_at(float x, float z) { (void)x; (void)z; return -1; }
void scene_set_water_surface(int box, float y) { (void)box; (void)y; }
int scene_water_surface(float x, float z, float *surface_y)
{
    (void)x; (void)z; (void)surface_y;
    return 0;
}
int scene_camera_clip(const float at[3], float eye[3]) { (void)at; (void)eye; return 0; }
int scene_find_climbable(float x, float y_top, float z, float radius, SceneWall *out)
{
    (void)x; (void)y_top; (void)z; (void)radius; (void)out;
    return 0;
}
void scene_push_walls(float *x, float *z, float y, float radius, SceneWall *touched)
{
    (void)x; (void)z; (void)y; (void)radius;
    if (touched) touched->hit = 0;
}

#endif
