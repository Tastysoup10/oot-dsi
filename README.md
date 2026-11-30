# Ocarina of Time — Nintendo DSi Port Research

An independent research and homebrew engineering project investigating whether a **native Nintendo DSi port** of *The Legend of Zelda: Ocarina of Time* is technically feasible.

This repository is separate from [ZeldaRET/oot](https://github.com/zeldaret/oot). ZeldaRET's repository is the reference for understanding the original game's reconstructed source; this repository is where DSi-specific research, experiments, and original port code will live.

> **Status: Research prototype.** This is not a playable port. The [`dsi-player-movement/`](dsi-player-movement/) prototype runs on DSi hardware: child Link, converted from your own ROM, explores Kokiri Forest with OOT's controls and camera, and the area's music plays. See [Current progress](#current-progress).

## Project principles

- Keep the ZeldaRET reference repository unchanged.
- Do not commit copyrighted game ROMs, extracted game assets, or proprietary content.
- Use a legally obtained, matching game copy only where the reference project's own build process requires it.
- Record which claims are verified, which are hypotheses, and which still need hardware testing.
- Prefer small experiments with measurable results over attempting a complete port immediately.

## Start here

1. [Project scope and constraints](docs/PROJECT_SCOPE.md)
2. [Porting roadmap](docs/PORTING_ROADMAP.md)
3. [Initial engine reconnaissance](docs/ENGINE_RECONNAISSANCE.md)
4. [Chromebook and Codespaces workflow](docs/CHROMEBOOK_WORKFLOW.md)

## Browser ROM extractor

The [`rom-tool/`](rom-tool/) page verifies the supported NTSC 1.2 ROM locally, locates its DMA filesystem, lists the present ROM files, and downloads selected files. Yaz0-compressed files are decompressed in the browser. No ROM or extracted data is uploaded.

This is the first extraction milestone, not yet a complete model exporter. The next work is to resolve the player object through the code's object table, interpret its skeleton and F3DZEX display lists, decode textures, and convert the result to a DSi-compatible animated model. Do not commit ROMs or extracted assets to this public repository.

## Browser model converter

The [`model-tool/`](model-tool/) page converts a user-supplied Wavefront OBJ mesh into a libnds C header. It runs entirely in the browser and does not upload the model. The initial converter supports geometry only (no UVs, textures, materials, or skeletal weights) and caps output at 500 triangles. The generated header exposes `draw_imported_model()`; it can be included in the player prototype after the file is placed in `dsi-player-movement/source/`.

This is a general-purpose custom-model import milestone, not an extractor for Nintendo's Link assets. The current player skeleton is still a hierarchical placeholder rig; imported meshes are not yet skinned to its bones.

## Reference project

- [ZeldaRET/oot](https://github.com/zeldaret/oot) — decompilation of Ocarina of Time.
- The reference project explains that it reconstructs the game's source code and is not itself a PC port.
- Its build process requires a prior game copy to extract assets. Do not upload ROMs or extracted assets to this repository.

## Current progress

Everything below is native DS code (not emulation), tested on DSi hardware. Game data comes only from your own ROM, converted locally:
- **Extraction**: ZeldaRET's `make setup VERSION=ntsc-1.2` extracts the ROM to `extracted/ntsc-1.2/` (gitignored).
- **Converters** in [`scripts/`](scripts/) turn the extraction into C headers. The headers are gitignored and never committed:
  - `convert_link_child.py`: child Link's skinned model, textures, face, and 53 animations
  - `convert_scene.py`: Kokiri Forest's rooms, textures, collision, props and animated water, the six pre-rendered buildings you can walk into, and the Deku Tree with its doors, torches and webs; the 3D scenes go into the ROM's file system and are loaded when entered
  - `convert_npcs.py`: the Kokiri, Mido and Saria, with their animations and placements
  - `convert_text.py`: the messages the characters and signs use
  - `convert_music.py`: Kokiri Forest's and the Deku Tree's music, by running the game's sequence data through a reimplementation of its sequence player; each song is a file in the ROM, loaded with its scene
  - `convert_hud.py`: the life hearts, item icons and digits for the heads-up display
  - `convert_enemies.py`: the Withered Deku Babas in the Deku Tree's meadow
  - `convert_pause.py`: the pause menu's pages, icons and world map
  - `convert_ocarina.py`: the Fairy Ocarina's sounds, the twelve songs and the note staff
- **The prototype** [`dsi-player-movement/`](dsi-player-movement/) contains:
  - OOT's player state machine: running, rolling, the sword, automatic jumps, ledges, ladders and vines
  - Z-targeting: lock-on with the reticle, target switching, side hops, the backflip, and strafing and back-running
  - the Deku Shield, blocking attacks with it, and the jump attack
  - health with the game's hearts, taking damage, knockdowns, fall damage, dying and coming back (test rocks stand in for enemies)
  - swimming and diving in Kokiri Forest's stream
  - the Deku Stick and Deku Nuts on the X button
  - the first enemy, the Withered Deku Baba, with the sword's hit detection and enemy Z-targeting
  - the pause menu: Select Item, Map, Quest Status and Equipment, turning around the box as in the game
  - the Fairy Ocarina: free play with the game's notes and sound, the staff, and the twelve songs recognised and played back
  - the Deku Tree, the first dungeon: all 12 rooms with room-by-room drawing and texture loading, sliding doors and their bars, torches, lighting a Deku Stick, burning and breaking the webs, treasure chests, floor and eye switches, its moving platforms and push blocks, its enemies, Gohma and the way out with the Kokiri's Emerald, and its music
  - the Fairy Slingshot, aimed in first person
  - OOT's `Camera_Normal1` camera and the `Camera_KeepOn1` lock-on camera, with camera collision
  - the townspeople, talking to them, and reading signs, with the game's text box
  - frustum culling, fog, texture scrolling and 60 fps rendering
  - a 16-channel sequenced music player

Its [README](dsi-player-movement/README.md) has the build steps and details. Without the generated headers, the prototype still builds with a placeholder rig and flat terrain, which is what CI builds.

**Not done yet**: the other items, more enemies, Navi, sound effects, more music, and other areas. The prototype README has the [full list](dsi-player-movement/README.md#not-yet-implemented).
