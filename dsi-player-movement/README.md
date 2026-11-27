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
- braking before reversing direction (over 135°)
- walk/run animation blending above speed 3.7, with the cycle rate tied to speed
- a roll that lasts 20 animation frames at 1.25× speed

The camera keeps a fixed distance behind Link and swings behind him while he runs. It is an approximation of OOT's camera, not a port of it.

## What this prototype tests

- OOT-style ground movement in OOT units and binary angles: separate movement and facing yaw, an acceleration curve, braking, and a roll state
- Camera-relative 8-way movement and a following camera
- Animation sampling with frame interpolation, walk/run blending, and crossfades between states (with the generated model)
- A hierarchical placeholder rig with procedural limb swing, used when no model has been generated
- Bounds against the edge of the test terrain

## Relationship to the OOT source

The reference source's player actor is in `src/overlays/actors/ovl_player_actor/z_player.c`. The current research target is to separate the concepts used by OOT's player update—input interpretation, facing/movement state, vertical motion, grounded state, and animation state—from its N64-specific actor, collision, animation, and graphics dependencies.

This prototype reimplements a small, independent test of those concepts. It does not copy OOT source code or include game assets.

## Optional: the real child Link model

`source/link_model.c` can draw child Link converted from your own ROM. The model is not in this repository and is never committed.

1. Extract your NTSC 1.2 ROM with ZeldaRET's `make setup VERSION=ntsc-1.2`, and place the `extracted/ntsc-1.2` folder at the root of this repository (it is gitignored).
2. From the repository root, run:
   `python scripts/convert_link_child.py --preview link_preview.png`
   This writes `source/link_child_model.h` (gitignored) with the 21-limb skeleton, 697 near-LOD triangles, 16 textures (about 19 KiB of VRAM) with their texture coordinates and wrap modes, and the `wait`, `walk`, `run`, and `landing_roll` player animations. The preview is a PC render of the posed model, which you can use to check the conversion.
3. Build as usual. When the header exists, Link replaces the placeholder rig and plays wait/walk/run animations according to your input. Without it, the placeholder is used, so CI builds still work.

How it works: Link's mesh is skinned across limbs, so on the N64 a single triangle can use vertices from two limb matrices. The converter replays each display list's vertex buffer to record which of the 18 limb matrices transforms each vertex. On the DS, every limb matrix is built with the hardware matrix stack and stored in slots 12–29, and the mesh restores the right slot before each vertex.

Textures: every texture is converted to a DS direct-colour (A1BGR5) texture in VRAM bank A. This conversion is exact for N64 RGBA16 textures and for CI8 textures with RGBA16 palettes. The DS multiplies each texel by the lit vertex colour, which matches the N64 combiner's `TEXEL0 * SHADE * PRIMITIVE/ENVIRONMENT`, so the greyscale tunic textures are tinted with the tunic colour. Sampling is nearest-neighbour; the DS has no bilinear filtering.

Limitations: the face uses default eyes and mouth, and the root translation is scaled by 0.64 as the game does for child Link. A `.nds` built with the model contains Nintendo data, so keep it local.

## Build and test

The GitHub Actions workflow builds this alongside the earlier graphics prototypes. Download the `oot-dsi-3d-test` artifact and look inside `dsi-player-movement/` for `oot_dsi_player_movement.nds`.

A successful CI build confirms compilation only. Test on actual DSi hardware to verify controls, camera tracking, jump behavior, and the procedural walk/run animation.
