// SPDX-License-Identifier: CC0-1.0
// OOT scene renderer, collision and scene transitions for the DSi player
// prototype.
//
// The scene data is NOT part of this repository. It is generated locally from
// the user's own ROM extraction by scripts/convert_scene.py into
// source/scene_model.h and nitrofs/scenes/ (both gitignored). Without them the
// prototype builds and uses its flat test terrain instead.
//
// The header describes every scene. 3D scenes (Kokiri Forest, the Deku Tree)
// keep their meshes, textures and collision in a file on the cartridge's file
// system (NitroFS), loaded when Link enters them; in dungeons only the room
// Link is in (and one he is passing to) is drawn, and only their textures are
// in VRAM, as the game keeps textures with each room. Pre-rendered scenes
// (the houses and the shop) are drawn as the game does: a background image
// with a fixed camera, plus a depth image so Link is hidden behind the
// furniture. The DS shows those with its rear-plane bitmap (colour in VRAM C,
// depth in VRAM D).
#ifndef OOT_DSI_SCENE_H
#define OOT_DSI_SCENE_H

#include <nds.h>

// Texture formats: direct A1BGR5, A5I3 (alpha << 3 | grey index), 256 and
// 16 colours (colour 0 transparent where the texture has transparent texels).
enum { SCENE_TEX_DIRECT, SCENE_TEX_A5I3, SCENE_TEX_PAL256, SCENE_TEX_PAL16 };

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
    u8 pad;
    s16 min[3], max[3]; // bounding box, for quick rejection
} SceneColPoly;

typedef struct {
    s16 x, y, z, yaw;   // world units, binary angle
    u8 start_mode;      // PLAYER_START_MODE_*: 13 idle, 14/15 walk in
    u8 room;
} SceneSpawn;

// Transition actors: doors and invisible room boundaries between two rooms.
enum { SCENE_TRANS_SLIDING_DOOR, SCENE_TRANS_BOUNDARY, SCENE_TRANS_DOOR };
typedef struct {
    s8 side_room[2];            // sides[0]: local z < 0 (vertical boundaries: above); sides[1]: the other
    u8 kind;
    s16 x, y, z, yaw;
    u16 params;
} SceneTransition;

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

// Actors the dungeon module places (dungeon.c), from the rooms' actor lists.
enum {
    SCENE_ACTOR_TORCH, SCENE_ACTOR_WEB, SCENE_ACTOR_TREEMOUTH, SCENE_ACTOR_CHEST, SCENE_ACTOR_SWITCH,
    SCENE_ACTOR_LIFT, SCENE_ACTOR_HASI, SCENE_ACTOR_MARUTA, SCENE_ACTOR_PUSH_BLOCK, SCENE_ACTOR_PUSH_SPAWNER,
    SCENE_ACTOR_ITEM00,
};
typedef struct {
    u8 room, kind;
    s16 x, y, z, rot_x, rot_y, rot_z;   // world units, binary angles
    u16 params;
} SceneActor;

typedef struct {
    const char *name;
    u8 prerendered;
    const char *file;           // 3D scenes: NitroFS path of meshes, textures and collision
    const SceneTransition *transitions;
    u8 transition_count;
    u8 room_culling;            // draw only the current room (dungeons)
    const SceneActor *actors;
    u8 actor_count;
    SceneCollision col;         // 3D scenes: filled in from the file, except the cylinders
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
const char *scene_name_of(int index);   // any scene's folder name ("" if none)
int scene_triangle_count(void);

// Mount NitroFS and load the first scene (needs texture VRAM and a texture
// palette bank, e.g. vramSetBankE(VRAM_E_TEX_PALETTE), mapped and
// GL_TEXTURE_2D enabled; VRAM banks C and D must not be mapped as texture,
// they are used for pre-rendered backgrounds).
int scene_init(void);

// Free and re-upload the scene's textures (the pause menu borrows their
// texture VRAM while it is open).
void scene_textures_unload(void);
int scene_textures_load(void);

// The pause menu's background: a still of the last frame, captured into VRAM
// C (captured = 1; in a pre-rendered room the background stays instead), and
// back to the scene afterwards.
void scene_show_still(int captured);
void scene_hide_still(void);

// Make scene `index` current. For a pre-rendered scene this decompresses its
// background into VRAM C/D and turns on the rear-plane bitmap; a 3D scene is
// read from NitroFS (unless it is the one already loaded) and the bitmap
// turned off. Returns 0 on failure.
int scene_load(int index);
int scene_current(void);
int scene_is_prerendered(void);

// Rooms (dungeons). scene_spawn sets the room of the spawn; then call
// scene_update_rooms with Link's position every frame: crossing a room
// boundary (EnHoll) changes the current room, and the room on the other side
// is shown while he is near it. Sliding doors open a view into the next room
// with scene_set_room_open (transition index); scene_enter_room makes the
// door's other side current once Link has walked through.
void scene_update_rooms(float x, float y, float z);
void scene_set_room_open(int transition, int open);
void scene_enter_room(int room);
int scene_room(void);
int scene_room_shown(int room);     // the room is being drawn (always 1 without room culling)
int scene_transition_count(void);
const SceneTransition *scene_transition(int index);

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

// Water boxes that move (BgYdanHasi lowers room 5's water): the box under
// (x, z) (-1 if none), and setting a box's surface height.
int scene_water_box_at(float x, float z);
void scene_set_water_surface(int box, float y);

// Highest floor at (x, z) whose height is <= y_top. Returns 0 if none.
int scene_floor_height(float x, float z, float y_top, float *floor_y);

// Moving actors' collision cylinders (x, y, z, radius, height), pushed out
// of in scene_push_walls like the static props'. The array must stay valid.
// The people use the first list, the dungeon's props (torches) the second.
void scene_set_actor_cylinders(const s16 (*cylinders)[5], int count);
void scene_set_prop_cylinders(const s16 (*cylinders)[5], int count);

// Dungeon objects' models (dungeon.h DUNGEON_MODEL_*), converted into the 3D
// scene's file. scene_draw_model draws one with the current modelview
// matrix, which must map world units * world_to_ds to DS units (as for
// scene_draw); returns the triangles sent, 0 if the scene has no such model.
int scene_model_count(void);
int scene_draw_model(int model, float world_to_ds);

// Dynamic collision (DynaPoly): an actor's collision mesh (dungeon.h
// DUNGEON_COL_*) placed in the world at (x, y, z) with rotation (binary
// angles, applied Z, X, then Y as the game's actor matrices), and taking part
// in the floor, wall and camera checks while active. Returns a handle, or -1.
// They are removed when another scene loads.
int scene_dyna_add(int mesh, float x, float y, float z, s16 rot_x, s16 rot_y, s16 rot_z);
void scene_dyna_set_active(int handle, int active);
void scene_dyna_clear(void);
void scene_dyna_translate(int handle, float dx, float dy, float dz);
int scene_dyna_bounds(int handle, s16 min[3], s16 max[3]);  // 0 if no such mesh

// A model's bounding sphere (model space), for hit tests on it.
int scene_model_sphere(int model, float centre[3], float *radius);

// The treasure chest's lid (EnBox, child Link's opening animation): the hinge
// (model units), the hinge limb's yaw, and the lid's roll on frame `frame`.
// scene_chest_lid_frames is 0 without the generated scene data.
int scene_chest_lid_frames(void);
void scene_chest_hinge(s16 hinge[3], s16 *yaw);
s16 scene_chest_lid_roll(int frame);

// The current scene's placed actors (SceneDef.actors).
const SceneActor *scene_actors(int *count);

// A ladder or vines whose top is near y_top (within 30), with Link's axis at
// (x, z) less than `radius` from its plane on either side (a ladder can stand
// a little out from the edge above it). out->dist is the signed distance
// from the plane (positive on the side its normal faces). Returns 0 if none.
int scene_find_climbable(float x, float y_top, float z, float radius, SceneWall *out);

// Push a vertical cylinder (centre x/z, checked at height y) out of walls.
// If touched is not NULL it receives the closest wall touched.
void scene_push_walls(float *x, float *z, float y, float radius, SceneWall *touched);

#endif
