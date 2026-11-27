# DSi Player Movement Test

Player-controller and animation prototype for the native DSi Ocarina of Time port research.

## Controls

The controls follow child Link's ground controls in Ocarina of Time:

- D-pad: move relative to the camera (8 directions). The D-pad counts as a full stick tilt, so Link runs.
- Y + D-pad: walk (stands in for a partial stick tilt)
- A while moving: roll
- L: centre the camera behind Link (like Z-targeting with nothing to target)
- START: exit

There is no jump button, as in the original. Link only jumps by running off ledges, and this test has none.

Movement uses the decompilation's values for child Link in Kokiri boots, converted from OOT's 20 Hz logic to 60 Hz:
- speed curve from stick tilt, capped at 5.5 units per frame
- acceleration of 2.0, plus braking and turning steps
- a near-instant stop when the stick is released
- turning in place from standing
- braking before reversing direction (over 135Â°)
- walk/run animation blending above speed 3.7, with the cycle rate tied to speed
- a roll that lasts 20 animation frames at 1.25Ã— speed

The camera (`source/oot_camera.c`) reimplements the behaviour of OOT's normal field camera, `Camera_Normal1` with the `NORMAL0` setting that Kokiri Forest uses. It uses the decompilation's parameters for child Link (height 44):
- an elastic distance of 93–139 units
- a look-at point that eases towards Link's head
- a 10° pitch target
- swinging behind Link while he runs: strongly when he runs across or away from the view, barely when he runs towards it
- a slow swing back behind him after he has stood still for 2 seconds

It runs on OOT's 20 Hz frame clock with the game's camera-register rates, and is interpolated for 60 fps rendering. L swings it behind Link quickly. Camera collision with walls is not implemented yet.

## What this prototype tests

- OOT-style ground movement in OOT units and binary angles: separate movement and facing yaw, an acceleration curve, braking, and a roll state
- Camera-relative 8-way movement and a following camera
- Animation sampling with frame interpolation, walk/run blending, and crossfades between states (with the generated model)
- A hierarchical placeholder rig with procedural limb swing, used when no model has been generated
- Bounds against the edge of the test terrain

## Relationship to the OOT source

The reference source's player actor is in `src/overlays/actors/ovl_player_actor/z_player.c`. The current research target is to separate the concepts used by OOT's player updateâ€”input interpretation, facing/movement state, vertical motion, grounded state, and animation stateâ€”from its N64-specific actor, collision, animation, and graphics dependencies.

This prototype reimplements a small, independent test of those concepts. It does not copy OOT source code or include game assets.

## Optional: the real child Link model

`source/link_model.c` can draw child Link converted from your own ROM. The model is not in this repository and is never committed.

1. Extract your NTSC 1.2 ROM with ZeldaRET's `make setup VERSION=ntsc-1.2`, and place the `extracted/ntsc-1.2` folder at the root of this repository (it is gitignored).
2. From the repository root, run:
   `python scripts/convert_link_child.py --preview link_preview.png`
   This writes `source/link_child_model.h` (gitignored) with the 21-limb skeleton, 697 near-LOD triangles, 26 textures (about 54 KiB of VRAM, including every eye and mouth) with their texture coordinates and wrap modes, and the `wait`, `walk`, `run`, and `landing_roll` player animations. The preview is a PC render of the posed model, which you can use to check the conversion.
3. Build as usual. When the header exists, Link replaces the placeholder rig and plays wait/walk/run animations according to your input. Without it, the placeholder is used, so CI builds still work.

How it works: Link's mesh is skinned across limbs, so on the N64 a single triangle can use vertices from two limb matrices. The converter replays each display list's vertex buffer to record which of the 18 limb matrices transforms each vertex. On the DS, every limb matrix is built with the hardware matrix stack and stored in slots 12â€“29, and the mesh restores the right slot before each vertex.

Textures: every texture is converted to a DS direct-colour (A1BGR5) texture in VRAM bank A. This conversion is exact for N64 RGBA16 textures and for CI8 textures with RGBA16 palettes. The DS multiplies each texel by the lit vertex colour, which matches the N64 combiner's `TEXEL0 * SHADE * PRIMITIVE/ENVIRONMENT`, so the greyscale tunic textures are tinted with the tunic colour. Sampling is nearest-neighbour; the DS has no bilinear filtering.

Face: all eight eye textures and all four mouth textures are exported. Each animation frame's face byte chooses the eyes and mouth, as `Player_DrawImpl` does. Where the byte leaves the eyes unset, Link blinks on the game's timer: `FaceChange_UpdateBlinking(20, 80, 6)` on the 20 Hz frame clock.

The root translation is scaled by 0.64, as the game does for child Link. A `.nds` built with the model contains Nintendo data, so keep it local.

## Optional: Kokiri Forest

`source/scene.c` can load a whole OOT scene converted from your extraction. Generate it from the repository root:

`python scripts/convert_scene.py --preview scene_preview.png`

This writes `source/scene_model.h` (gitignored). The default scene is Kokiri Forest (`overworld/spot04`), and it contains:
- all 3 rooms: 28 cullable chunks and 2,060 triangles
- 54 textures, about 110 KiB of VRAM bank B
- the collision mesh: 1,372 solid polygons in a 256-unit grid
- the entrance-0 spawn point and the daytime light settings

The preview is a top-down render, with the spawn point marked in red.

When the header is present:
- Link spawns at entrance 0 and the flat test terrain is replaced.
- View-frustum culling: the converter regroups each room's triangles into compact clusters (800-unit cells; 76 clusters for Kokiri Forest), each with a tight bounding sphere. Every frame, each sphere is tested against the view frustum: left, right, top and bottom planes of the 60° × 77° view, plus near and far (zFar 5800). Clusters entirely outside are not sent. The DS hardware then clips individual off-screen triangles and back faces, and only what remains counts towards the 2048 polygons. The bottom screen shows the triangles sent against the total.
- Materials map to DS polygon attributes:
  - N64 back-face culling maps to DS culling.
  - Opaque surfaces and `TEX_EDGE` cut-outs (1-bit texture alpha) are drawn first, then translucent and decal (`ZB_OVL`, depth-test-equal) surfaces.
  - Intensity textures on translucent surfaces use the DS `A5I3` format, so soft edges such as the dirt paths fade out as they do on the N64.
- Unlit geometry uses the N64 vertex colours multiplied by the combiner's primitive/environment colours. Lit geometry and Link use the scene's two directional lights and ambient colour, and the sky uses the scene's fog colour.
- Collision uses integer grid lookups:
  - Floors are surfaces with normal.y > 0.5. Link follows them up 30 units and down 30 units.
  - Walls are pushed out against a 15-unit cylinder.
  - Without a floor below, Link falls under gravity (-1.0 per frame, capped at -20).
  - Polygons flagged as passable by actors are ignored.
- The bottom screen shows the hardware polygon and vertex RAM use against the DS limits of 2048 and 6144. Kokiri Forest uses about 850–1450 polygons with Link included.

Not converted yet: the skybox, fog, animated materials (the runtime-supplied segments `0x08`, `0x09` and `0x0B`), actors (Kokiri, signs, grass), water, and room loading/unloading. All rooms are always resident.

## Performance

The DS ARM9 has no FPU, so CPU time matters. Measured in melonDS in DS mode (67 MHz) in Kokiri Forest, one frame takes about 5 ms against a 16.7 ms budget:
- Every scene and Link batch is pre-built at startup as a packed geometry-command list (`source/gxlist.h`): texture coordinates, colours or normals, vertices, and Link's per-vertex matrix restores. Each list is drawn with one `glCallList` DMA instead of thousands of register writes from C.
- The bottom-screen text is printed once. Its status lines are refreshed every 6 frames with integer formatting.
- Simulation runs in fixed 60 Hz steps. If a frame ever overruns, extra steps catch up, so speed, turning and animation don't slow down with the frame rate.

The first status line shows DS/DSi mode, CPU time per frame, fps, and the number of simulation steps run that frame. The last line breaks the time down in tenths of a millisecond: update, text, scene, and Link.

## Testing in an emulator

`make DEFINES=-DAUTOPLAY_TEST` builds a ROM that plays scripted input: it stands for 1 s, runs up for 3 s, runs right for 1.5 s, then stands. This is useful for melonDS screenshots without a controller.

## Build and test

The GitHub Actions workflow builds this alongside the earlier graphics prototypes. Download the `oot-dsi-3d-test` artifact and look inside `dsi-player-movement/` for `oot_dsi_player_movement.nds`.

A successful CI build confirms compilation only. Test on actual DSi hardware to verify controls, camera tracking, jump behavior, and the procedural walk/run animation.
