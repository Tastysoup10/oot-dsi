// SPDX-License-Identifier: CC0-1.0
// OOT scene renderer and collision for the DSi player prototype.
//
// The scene data is NOT part of this repository. It is generated locally from
// the user's own ROM extraction by scripts/convert_scene.py into
// source/scene_model.h (gitignored). Without that file the prototype builds
// and uses its flat test terrain instead.
#ifndef OOT_DSI_SCENE_H
#define OOT_DSI_SCENE_H

#include <nds.h>

enum { SCENE_TEX_DIRECT, SCENE_TEX_A5I3 };

typedef struct {
    const void *pixels; // SCENE_TEX_DIRECT: u16 A1BGR5; SCENE_TEX_A5I3: u8 alpha<<3 | grey index
    u16 width, height;
    u8 format;
} SceneTexture;

typedef struct {
    s16 x, y, z;        // world units
    s16 u, v;           // t16 texels
    s16 r, g, b;        // vertex colour (unlit) or s8 normal (lit)
} SceneVertex;

enum { SCENE_KIND_OPAQUE, SCENE_KIND_CUTOUT, SCENE_KIND_TRANSLUCENT, SCENE_KIND_DECAL };
enum { SCENE_CULL_NONE, SCENE_CULL_BACK, SCENE_CULL_FRONT };

typedef struct {
    s16 texture;        // -1 = untextured
    u32 tex_flags;      // GL_TEXTURE_WRAP/FLIP bits
    u8 kind, cull, lit, alpha;
    u8 r, g, b;         // material colour for lit batches
    u16 first, count;   // vertex range
    u8 scroll;          // 0 none, 1 fast / 2 slow texture scroll (water)
} SceneBatch;

typedef struct {
    s16 x, y, z, radius; // bounding sphere, world units
    u16 first_batch, batch_count;
    u8 room;
} SceneChunk;

typedef struct {
    u16 v[3];
    s16 nx, ny, nz;     // unit normal * 32767
    s16 dist;           // plane: n . p + dist = 0
    u8 wall_type;       // SURFACETYPE0 wall type: 2 = ladder, 4 = climbable (vines)
    u8 ignore_camera;   // COLPOLY_IGNORE_CAMERA: the camera passes through it
} SceneColPoly;

enum { SCENE_WALL_LADDER = 2, SCENE_WALL_VINES = 4 };

// The wall a cylinder touched during scene_push_walls (the closest one).
typedef struct {
    int hit;
    float nx, nz;       // horizontal unit normal, pointing out of the wall
    float dist;         // distance from the cylinder axis to the wall plane (before pushing)
    u8 wall_type;
    float centre_x, centre_z;  // middle of the wall polygon's horizontal extent
    float min_y, max_y;        // vertical extent of the wall polygon
} SceneWall;

// Returns 1 when the generated scene header was present at build time.
int scene_available(void);
const char *scene_name(void);
int scene_triangle_count(void);

// Upload textures (needs texture VRAM and a texture palette bank, e.g.
// vramSetBankE(VRAM_E_TEX_PALETTE), mapped and GL_TEXTURE_2D enabled).
int scene_init(void);

// Spawn point (world units, binary-angle yaw).
void scene_spawn(float *x, float *y, float *z, s16 *yaw);

// Hardware fog in the sky colour, from about 1000 world units to the far plane.
void scene_setup_fog(void);

// OOT's 20 Hz game-frame counter, which drives the water's texture scroll.
void scene_set_frame(u32 game_frames);

// Sky colour and lights 0/1 from the scene's daytime light settings. Call
// after loading the camera matrix so light directions are in world space.
void scene_apply_lights(void);
rgb scene_sky_color(void);
void scene_ambient(u8 *r, u8 *g, u8 *b);

// Draw the clusters whose bounding spheres intersect the view frustum. eye
// and the normalised look direction (forward) are in world units; the
// modelview matrix must map world units * world_to_ds into DS units.
// Returns the number of triangles sent to the geometry engine.
int scene_draw(float eye_x, float eye_y, float eye_z, float fwd_x, float fwd_y, float fwd_z,
                float world_to_ds);

// Camera collision (Camera_BGCheck): if the line from at to eye hits solid
// geometry, move eye in front of the hit. Returns 1 if it was moved.
int scene_camera_clip(const float at[3], float eye[3]);

// Highest floor at (x, z) whose height is <= y_top. Returns 0 if none.
int scene_floor_height(float x, float z, float y_top, float *floor_y);

// Push a vertical cylinder (centre x/z, checked at height y) out of walls.
// If touched is not NULL it receives the closest wall touched.
void scene_push_walls(float *x, float *z, float y, float radius, SceneWall *touched);

#endif
