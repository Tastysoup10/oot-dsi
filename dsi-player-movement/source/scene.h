// SPDX-License-Identifier: CC0-1.0
// OOT scene renderer, collision and scene transitions for the DSi player
// prototype.
//
// The scene data is NOT part of this repository. It is generated locally from
// the user's own ROM extraction by scripts/convert_scene.py into
// source/scene_model.h (gitignored). Without that file the prototype builds
// and uses its flat test terrain instead.
//
// The header holds several scenes: one 3D scene (Kokiri Forest), drawn from
// its meshes, and pre-rendered ones (the houses and the shop), drawn as the
// game does: a background image with a fixed camera, plus a depth image so
// Link is hidden behind the furniture. The DS shows those with its rear-plane
// bitmap (colour in VRAM C, depth in VRAM D).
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
    u8 exit;            // 1-based index into the scene's exit list; 0 = none
} SceneColPoly;

typedef struct {
    s16 x, y, z, yaw;   // world units, binary angle
    u8 start_mode;      // PLAYER_START_MODE_*: 13 idle, 14/15 walk in
} SceneSpawn;

typedef struct {
    s8 scene;           // index into the converted scenes, -1 = not converted
    s8 spawn;
} SceneExit;

typedef struct {
    const s16 (*vtx)[3];
    const SceneColPoly *polys;
    const u16 *grid_start, *grid_polys;
    s16 min_x, min_z;
    u8 shift;
    u16 w, h;
    const s16 (*cylinders)[5];  // props: x, y, z, radius, height
    u16 cylinder_count;
} SceneCollision;

// WaterBox: an axis-aligned water volume with no bottom.
typedef struct {
    s16 x_min, y_surface, z_min, x_length, z_length;
} SceneWaterBox;

typedef struct {
    const char *name;
    u8 prerendered;
    SceneCollision col;
    const SceneSpawn *spawns;
    u8 spawn_count;
    const SceneExit *exits;
    u8 exit_count;
    u8 ambient[3];
    s8 light1_dir[3];
    u8 light1_color[3];
    s8 light2_dir[3];
    u8 light2_color[3];
    u8 fog[3];
    const u32 *bg_color, *bg_depth;    // pre-rendered: LZ77 rear-plane colour and depth
    float cam_eye[3], cam_at[3], cam_fovy;  // pre-rendered: fixed camera
    const SceneWaterBox *water;
    u8 water_count;
} SceneDef;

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

// Upload the 3D scene's textures (needs texture VRAM and a texture palette
// bank, e.g. vramSetBankE(VRAM_E_TEX_PALETTE), mapped and GL_TEXTURE_2D
// enabled; VRAM banks C and D must not be mapped as texture yet, they are
// used for pre-rendered backgrounds), then load the first scene.
int scene_init(void);

// Make scene `index` current. For a pre-rendered scene this decompresses its
// background into VRAM C/D and turns on the rear-plane bitmap; for the 3D
// scene it turns it off. Returns 0 on failure.
int scene_load(int index);
int scene_current(void);
int scene_is_prerendered(void);

// Spawn point `index` of the current scene (world units, binary-angle yaw,
// PLAYER_START_MODE_*).
void scene_spawn(int index, float *x, float *y, float *z, s16 *yaw, int *start_mode);

// Pre-rendered scenes: the fixed camera (world units) and the projection the
// background's depth was computed with (field of view in degrees, DS units).
void scene_fixed_camera(float eye[3], float at[3]);
void scene_projection(float *fovy, float *near, float *far);

// Exit under or against a cylinder at (x, y, z): the floor polygon beneath
// the feet and walls within `radius` at `wall_y` above them, as the game
// checks Link's floor and wall polygons. Returns 1 and the target scene and
// spawn if one is touched (target scene -1: leads to a scene not converted).
int scene_exit_at(float x, float y, float z, float radius, float wall_y, int *scene, int *spawn);

// Hardware fog in the sky colour, from about 1000 world units to the far
// plane (3D scene); off in pre-rendered scenes.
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

// Water surface at (x, z) (WaterBox_GetSurfaceImpl: the first water box
// containing the point). Returns 0 if there is no water there.
int scene_water_surface(float x, float z, float *surface_y);

// Highest floor at (x, z) whose height is <= y_top. Returns 0 if none.
int scene_floor_height(float x, float z, float y_top, float *floor_y);

// Moving actors' collision cylinders (x, y, z, radius, height), pushed out
// of in scene_push_walls like the static props'. The array must stay valid.
void scene_set_actor_cylinders(const s16 (*cylinders)[5], int count);

// Push a vertical cylinder (centre x/z, checked at height y) out of walls.
// If touched is not NULL it receives the closest wall touched.
void scene_push_walls(float *x, float *z, float y, float radius, SceneWall *touched);

#endif
