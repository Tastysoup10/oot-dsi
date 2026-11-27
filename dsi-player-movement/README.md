# DSi Player Movement Test

Player-controller and animation prototype for the native DSi Ocarina of Time port research.

## Controls

- D-pad: move in four directions
- B: run
- A: jump
- START: exit

No C-stick or shoulder buttons are used.

## What this prototype tests

- A player state with position, facing angle, vertical velocity, and grounded state
- Four-direction movement with normalized diagonal speed
- Walking and running speeds
- A basic jump arc and landing
- A third-person camera that follows the player
- A reusable `SkeletonPose` data structure for limb rotations
- A separate pose-builder module (`source/skeleton.c` / `source/skeleton.h`)
- A hierarchical placeholder rig: torso parents the head and arms; hips parent both legs
- Procedural leg and arm movement while walking or running
- Bounds against the edge of the test terrain

The player is original placeholder geometry. This milestone introduces a small hierarchical rig and separates pose calculation from rendering. It is still a prototype: it does not yet load animation clips, skin arbitrary meshes, or reproduce Ocarina of Time's animation format.

## Relationship to the OOT source

The reference source's player actor is in `src/overlays/actors/ovl_player_actor/z_player.c`. The current research target is to separate the concepts used by OOT's player update—input interpretation, facing/movement state, vertical motion, grounded state, and animation state—from its N64-specific actor, collision, animation, and graphics dependencies.

This prototype reimplements a small, independent test of those concepts. It does not copy OOT source code or include game assets.

## Optional: the real child Link model

`source/link_model.c` can draw child Link converted from your own ROM. The model is not in this repository and is never committed.

1. Extract your NTSC 1.2 ROM with ZeldaRET's `make setup VERSION=ntsc-1.2`, and place the `extracted/ntsc-1.2` folder at the root of this repository (it is gitignored).
2. From the repository root, run:
   `python scripts/convert_link_child.py --preview link_preview.png`
   This writes `source/link_child_model.h` (gitignored) with the 21-limb skeleton, 697 near-LOD triangles, flat per-material colours, and the `wait`, `walk`, and `run` player animations. The preview is a PC render of the posed model, which you can use to check the conversion.
3. Build as usual. When the header exists, Link replaces the placeholder rig and plays wait/walk/run animations according to your input. Without it, the placeholder is used, so CI builds still work.

How it works: Link's mesh is skinned across limbs, so on the N64 a single triangle can use vertices from two limb matrices. The converter replays each display list's vertex buffer to record which of the 18 limb matrices transforms each vertex. On the DS, every limb matrix is built with the hardware matrix stack and stored in slots 12–29, and the mesh restores the right slot before each vertex.

Limitations: there are no textures yet (each material uses its average texel colour times the combiner colours), the face uses default eyes and mouth, and there is no jump animation. A `.nds` built with the model contains Nintendo data, so keep it local.

## Build and test

The GitHub Actions workflow builds this alongside the earlier graphics prototypes. Download the `oot-dsi-3d-test` artifact and look inside `dsi-player-movement/` for `oot_dsi_player_movement.nds`.

A successful CI build confirms compilation only. Test on actual DSi hardware to verify controls, camera tracking, jump behavior, and the procedural walk/run animation.
