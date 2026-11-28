# DSi Player Movement Test

Player-controller and animation prototype for the native DSi Ocarina of Time port research.

## Controls

The controls follow child Link's controls in Ocarina of Time:

| Input | Action |
|---|---|
| D-pad | Move relative to the camera (8 directions; the D-pad counts as a full stick tilt, so Link runs) |
| Y + D-pad | Walk (stands in for a partial stick tilt) |
| A while moving | Roll |
| A standing still, sword or Deku Stick in hand | Put it away (after it has been out for 20 frames, as in the game) |
| A facing a character or sign | Talk or read (the bottom screen shows "A: Speak" / "A: Check") |
| A in a text box | Show the rest of the box, then go on; up/down and A pick a choice |
| A against a ledge | Climb it at once; otherwise Link climbs after pushing against it for 6 frames |
| B | Kokiri Sword slash; press again during the slash for the combo finisher. In the air (a jump or side hop) with the sword out: jump attack |
| L (hold) | Z-target. With a character or sign in range, lock onto it: Link faces it, the camera keeps both in view, and a reticle marks it. With nothing in range: the camera stays behind Link, he keeps facing forward, strafes sideways and backpedals |
| L (release and press again quickly) | Switch to the next target (the one under the arrow) |
| L + A + left/right | Side hop |
| L + A + down | Backflip |
| L + A (no direction or forward) | Jump attack with the sword or a Deku Stick in hand (outdoors); otherwise roll |
| R (hold) | Deku Shield. Standing (nothing Z-targeted): Link stops and guards; the D-pad tilts the shield, and B stabs from behind it if the sword is drawn. While Z-targeting: he guards with his upper body and keeps strafing |
| X | Use the item on X: take out the Deku Stick (then X swings it, B swaps it for the sword), or throw a Deku Nut |
| SELECT | Put the other item on X (Deku Stick / Deku Nuts) |
| A in deep water | Dive (hold A to swim further down) |
| Touch screen | Test: throw a rock at Link from the direction touched (top of the screen = beyond Link) |
| L (tap) | Centre the camera behind Link |
| START | Exit |

There is no jump button, as in the original. In Kokiri Forest (when the scene has been generated), Link also:
- jumps automatically when he runs off a ledge, and falls and lands when he walks off one
- lands in a roll after a drop of more than 80 units if the D-pad is held forward, and otherwise plays the full landing, as `Player_Action_8084411C` does
- lands from a running jump with `run_jump_end` if he hasn't fallen below where he took off (jumping a gap onto ground at the same height or higher)
- after a fall of 400 units or more without rolling, takes half a heart of damage (a whole heart from 800 up), stops the landing at frame 8 and is stuck there, shaking, for 10 game frames (20 from 800 up) before getting up (`func_80843E64`, `fallDamageStunTimer`)
- hops up ledges 18–27 units high, and pulls himself up ledges up to 71 units high
- climbs ladders and vines: push into one to grab it, then D-pad up/down (and left/right on vines), and climb off at the top or bottom
- voids out (returns to the entrance) if he falls out of the map

Values come from the decompilation's `z_player.c`, `z_player_lib.c` and child Link's `sAgeProperties`, converted from OOT's 20 Hz logic to 60 Hz. Link's animations advance 1.5 frames per 20 Hz frame at play speed 1, as `LinkAnimation_Update` does (`R_UPDATE_RATE * 0.5`):
- ground movement: speed curve and 5.5 cap, acceleration, turning, braking, walk/run blending, and the roll
- automatic jump: drop over 20, speed over 3, vertical speed 7.5 at a full run, gravity -1
- ledge heights: hop below 27, `100step_up` below 39, `150step_up` below 47, and the jump-grab from there up to 71. For the jump-grab Link crouches and jumps (`250jump_start`), catches the ledge on the way down, hangs, and climbs up when the D-pad is pressed; A lets go
- jumping: the jump animations play at 2/3 speed (`PLAYER_ANIM_ADJUSTED_SPEED`) and hold until Link falls below where he took off or touches a wall; falling uses the landing's first frame, as the game does
- ladders: 15-unit rungs, and the child ladder animations with their root motion
- the sword: the forward slash and the combo from `D_80854190`
- the Deku Shield: `Player_ActionHandler_11` and `Player_Action_80843188` (standing guard, aiming and the stab), and `func_80834758` (the upper-body guard while Z-targeting)

The code is in `source/player.c`. After every landing, including the side hops, Link slides to a stop as the game's idle action slows him down.

## What this prototype tests

- OOT-style player state machine (`source/player.c`) in OOT units and binary angles: ground movement, roll, Z-targeting, jumping and falling, ledge climbing, ladders and vines, the sword and the shield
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
   This writes `source/link_child_model.h` (gitignored) with the 21-limb skeleton, 697 near-LOD triangles, 26 textures (about 54 KiB of VRAM, including every eye and mouth) with their texture coordinates and wrap modes, and the 42 player animations listed in `DEFAULT_ANIMS` (movement, jumps, ledges, ladders and vines, the sword, and the Z-targeting moves). The preview is a PC render of the posed model, which you can use to check the conversion.
3. Build as usual. When the header exists, Link replaces the placeholder rig and plays the animation for each player state. Without it, the placeholder is used, so CI builds still work.

How it works: Link's mesh is skinned across limbs, so on the N64 a single triangle can use vertices from two limb matrices. The converter replays each display list's vertex buffer to record which of the 18 limb matrices transforms each vertex. On the DS, every limb matrix is built with the hardware matrix stack and stored in slots 12–29, and the mesh restores the right slot before each vertex.

Textures: every texture is converted to a DS direct-colour (A1BGR5) texture in VRAM bank A. This conversion is exact for N64 RGBA16 textures and for CI8 textures with RGBA16 palettes. The DS multiplies each texel by the lit vertex colour, which matches the N64 combiner's `TEXEL0 * SHADE * PRIMITIVE/ENVIRONMENT`, so the greyscale tunic textures are tinted with the tunic colour. Sampling is nearest-neighbour; the DS has no bilinear filtering.

Face: all eight eye textures and all four mouth textures are exported. Each animation frame's face byte chooses the eyes and mouth, as `Player_DrawImpl` does. Where the byte leaves the eyes unset, Link blinks on the game's timer: `FaceChange_UpdateBlinking(20, 80, 6)` on the 20 Hz frame clock.

The root translation is scaled by 0.64, as the game does for child Link. A `.nds` built with the model contains Nintendo data, so keep it local.

## Optional: Kokiri Forest

`source/scene.c` can load OOT scenes converted from your extraction. Generate them from the repository root:

`python scripts/convert_scene.py --preview scene_preview.png`

This writes `source/scene_model.h` (gitignored). By default it holds Kokiri Forest (`overworld/spot04`) and the six buildings it leads into (see [Buildings](#buildings)). Kokiri Forest contains:
- all 3 rooms: 28 chunks split into 76 cullable clusters, 2,659 triangles
- 61 textures, 125 KiB of VRAM bank B
- the collision mesh: 1,661 solid polygons in a 256-unit grid
- 42 static props (signs, rocks, fences and similar actors) baked into the room geometry, each with a collision cylinder
- the entrance-0 spawn point and the daytime light settings
- each collision polygon's wall type, so ladders and vines are recognised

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
  - Props push Link out of their collision cylinders.
- Camera collision: the camera is pulled in front of any wall between it and Link (ray–triangle tests), skipping polygons the game flags as ignored by the camera.
- Fog: DS hardware fog with the scene's fog colour, fading geometry into the sky colour with distance.
- Animated materials: the segments the game fills in at runtime are supplied by the converter and the renderer. Segments `0x08` and `0x09` scroll their textures (the water and waterfalls) with the texture matrix, and `0x0A`/`0x0B` supply the environment colours.
- The bottom screen shows the hardware polygon and vertex RAM use against the DS limits of 2048 and 6144. Kokiri Forest uses about 850–1550 polygons with Link included.

Not converted yet: the skybox (the characters are in [Optional: townspeople](#optional-townspeople)), grass and bushes that can be cut, and room loading/unloading. All rooms are always resident. The fog distance and the water's scroll direction are approximations, tuned by eye against the original.

### Buildings

Walking through a doorway in Kokiri Forest enters the building, and walking out of it returns to the forest. Six buildings are converted: Link's house, the shop, the Know-It-All Brothers', the Twins', Mido's and Saria's houses.

- **Exits** work as in `Player_HandleExitsAndVoids`:
  - Each collision polygon carries its surface type's exit number. The floor under Link or a wall he touches leads to entry `n - 1` of the scene's exit list.
  - The converter resolves the exit list's entrance names (`ENTR_LINKS_HOUSE_1`...) to a converted scene and spawn point. Exits to scenes that are not converted, such as the Lost Woods and the Deku Tree, do nothing.
  - The screen fades out while Link keeps walking, the scene loads, and it fades back in.
  - Spawns with start mode 14/15 make Link walk a few steps in, as when entering through a door.
  - An exit only works once Link has stepped off it, so arriving next to one does not send him straight back.
- **Pre-rendered rooms**: the buildings are `RoomShapeImageSingle` rooms. The game draws them as a background image with a fixed camera. It first draws the room's simple geometry for depth only, then copies the image over it, so Link is hidden behind furniture. The DS does the same with its rear-plane bitmap:
  - The background JPEG is decoded and scaled to 256×192 (`scripts/scene_tools.py`, so no image library is needed). It becomes the rear-plane colour in VRAM C.
  - The room's depth geometry is rasterised on the PC from the scene's fixed camera (`CAM_SET_PREREND_FIXED`: position, angles, field of view). This gives the DS Z-buffer value of every pixel, which becomes the rear-plane depth in VRAM D.
  - The frame is cleared to that picture and depth, so Link is drawn in front of or behind the room exactly where the game draws him.
  - These rooms use Z-buffering with a 1–64 DS-unit projection for depth precision. The forest uses W-buffering.
  - The bottom-screen text moved to VRAM H to free banks C and D.
  - Colour and depth are LZ77-compressed (decompressed by the DS BIOS): 608 KiB for all six.
  - The converter checks the camera by comparing the background's edges with the depth image's silhouettes. For every building they line up best at zero offset.
- Not converted yet: the first-person look-around camera (`CAM_SET_PREREND_PIVOT`), the people and items inside, and the shop's browsing camera.

`AUTOPLAY_TEST` is unchanged. The transitions were tested on a PC: Link was walked through every doorway and back out using the converted collision data, and each time he arrived at the right building and back at the right forest spawn.

## Optional: townspeople

`source/npc.c` draws Kokiri Forest's characters: the Kokiri children, Mido and Saria. Generate them from the repository root:

`python scripts/convert_npcs.py`

This writes `source/npc_model.h` (gitignored), with four models: a Kokiri boy, a Kokiri girl, Mido and Saria (about 415–460 triangles each). It also writes the ten characters placed in the forest's main layer while Link is a child, with the pose each starts in.

- **Models**: each is assembled as the game does it:
  - the body skeleton, and for the Kokiri the head model drawn at the head limb
  - tunic and boot colours supplied through segments 0x08/0x09
  - the primitive and environment colours carried over from one limb's display list to the next, as the N64's RDP keeps them; this is what tints the Kokiri hats
  - eye (and Saria's mouth) textures swapped per frame for blinking
  - display lists, textures and skinning go through the same code as Link
- **Animations**: read from the N64 animation format (frame data, per-joint indices and the static-value cutoff) and looped, or held still for the standing poses.
- **Collision**: each character has a cylinder that Link is pushed out of, like the props.
- **Polygon budget**: characters are culled outside the view and beyond 1600 units, back faces are culled as for N64 actors, and they are drawn nearest first while the frame's polygon RAM has room (1950 of 2048). The bottom screen shows how many are drawn.

Tested on a PC: every character stands on the floor, blocks Link when he walks into it on the same level, and has valid animation data.

Talking is covered in [Optional: talking and signs](#optional-talking-and-signs).

Not yet: turning the head and body towards Link, walking routines, the characters inside the houses, and shadows.

## Z-targeting

`source/attention.c` reimplements OOT's targeting (the "attention" system), using the townspeople and signs as targets. It needs the generated characters and dialogue (see below); without them, L only gives the Parallel mode with nothing targeted.

- **Finding a target** (`Attention_FindActor`): the nearest character or sign that is
  - within its attention range: 100 units for most characters (`ATTENTION_RANGE_6`), 170 for the Kokiri girl of type 5 (`ATTENTION_RANGE_1`), and 70 for signs (`ATTENTION_RANGE_0`)
  - within about 60° of Link's facing
  - on screen, with OOT's margins
  
  A turning arrow floats over it: blue for people, green for signs. Holding back while locked on hides it.
- **The L button** (`Player_UpdateZTargeting`, hold targeting):
  - pressing L locks onto the target under the arrow, or starts Parallel if there is none
  - after L is released, the lock-on lasts 5 more game frames, so a quick second press switches to the next target
  - the lock-on is released once Link is further than `sqrt(range × leash range)` from the target (about 103 units for most characters). The leash is ignored for the first 10 frames of a lock-on.
- **Link** turns to face the target at `Player_UpdateShapeYaw`'s rate. He moves with the game's Z-targeting movement actions and animations (linear stick speed, child Link's boot values):
  - side walk (`Player_Action_80840DE4`): 0.4× the target speed, with its animation played forwards or backwards by the side he moves to. Y + D-pad gives the side walk; the full D-pad is too fast for it.
  - side run (`Player_Action_8084193C`): above 4.9, at 0.9× the target speed, blending the left and right side-run animations.
  - in Parallel mode (nothing targeted), forward runs (`Player_Action_8084227C`), and straight back runs backwards at up to 1.5× the speed (`Player_Action_808414F8`), braking with the back-brake animations when let go at speed.
  - turning round stops him first, then he sets off the other way.
  
  Locked onto a friendly actor, the game only ever side-walks or side-runs, in any direction.
  - A with left, right or back does a side hop or a backflip (`func_8083BCD0`): 8.5 speed and 3.5 upward speed for hops, 6.0 and 5.8 for the backflip, with the fighter jump animations and their landings.
  - A with no direction or forward rolls. The game's jump attack (A while holding the sword out) is not done yet.
  - In the pre-rendered rooms there are no hops, as indoors in the game.
- **The camera** is OOT's friendly lock-on camera (`Camera_KeepOn1` with the `NORMAL0` setting's Z-target data):
  - it first swings round behind Link over 4 frames
  - it looks from Link's head part of the way towards the target, keeps 120–140 units away, and turns to keep the target within 25–45° of the centre of the view
  - its pitch depends on the distance and the target's height
- **The reticle**: four triangles converge on the target, then spin around it. When the lock-on ends, they fade out. They are drawn in screen space in front of the scene. The triangle and arrow shapes are drawn by the prototype; the game's models are not used.

Tested on DSi hardware: lock-on, switching, the side hops and backflip, the camera and the reticle. The movement actions were tested on a PC (the player, targeting and camera code run against a test character): each action is reached as in the game, and Parallel back-running brakes when released.

Circling a friendly character drifts outwards, and the lock-on is released after about a second of side-running. As far as the decompiled code shows, the game does the same: the D-pad moves Link relative to the camera, the lock-on camera lets the target sit 25–45° off the centre of the view, and friendly characters have a short leash.

Not yet:
- enemies (hostile lock-on and its camera)
- Navi
- the lock-on sounds

## The Deku Shield

Child Link carries the Deku Shield as in the game, using `gPlayerModelTypes` and `Player_SetModelsForHoldingShield`. It hangs on his back over the sheathed sword. While the sword is drawn, or while he guards, it is in his right fist.

- **Standing guard** (R with nothing Z-targeted, `Player_ActionHandler_11`): Link stops, and the guard snaps up. The game starts `link_normal_defense` on its last frame, so there is no morph. He then holds `link_normal_defense_wait`. The D-pad aims the shield as the stick does in `Player_Action_80843188`. It is rotated into Link's frame, pitching the upper body up to 3500 and turning it (`upperLimbRot`), with the game's easing. Releasing R plays `link_normal_defense_end`, and moving cancels it.
- **Shield stab**: B while guarding with the sword drawn plays `link_normal_defense_kiru` (`func_808428D8`). The guard then resumes.
- **While Z-targeting** (`func_80834758`): R raises the shield on the upper body only, so Link keeps side-walking, side-running and back-running. The pose is `link_anchor_waitR2defense` or `waitL2defense`, held on its last frame and copied onto the upper-body limbs (`sUpperBodyLimbCopyMap`). Standing still, it is copied onto the whole body. Releasing R plays it backwards. There is no sword slash while guarding.

Attacks that reach the shield from in front of it bounce off (see Health and damage). Not yet: the shield sounds, and losing the Deku Shield to fire. Link starts with the shield equipped. Set `has_shield = 0` in `player_init` to play without it.

## Health and damage

Link has three hearts (16 health units each, as `gSaveContext`). They are drawn on the top screen as hardware sprites with the game's heart textures and colours (`Interface_DrawLifeMeter`), with quarter, half and three-quarter hearts. There are no enemies yet, so attacks come from **test rocks**: touch the bottom screen and a rock flies at Link from that direction at an Octorok rock's speed, doing half a heart of damage. Hits follow `func_808382DC` and `func_80837C0C`:
- **Blocking**: if Link is guarding (standing, recoiling from a block, or with the upper-body guard while Z-targeting) and the attack reaches the side the shield faces, it bounces off. Link is pushed back (speed -18) and plays `link_normal_defense_hit`, or `link_anchor_defense_hit` on his upper body. The rock flies back the way it came.
- **Getting hurt**: health goes down and Link is intangible for 20 game frames, glowing red in the game's flicker rhythm. Running faster than 4 he only takes the damage. Otherwise he flinches (`D_808544B0`, front or back, small hits below 5 damage and large ones that throw him back at speed 23). In the air, hanging or climbing he is knocked down instead: `downA`, landing, `downB`, then getting up. He keeps facing the way he faced (the game's idle sets yaw from the facing).
- **Dying**: at 0 health Link collapses with `link_derth_rebirth` (stopping at frame 84), or sinks with `swim_down` in water. The screen fades and he comes back at the entrance with full health, as after a Game Over. Health and items carry over between scenes.

## Jump attack

`Player_ActionHandler_10` and `func_8083BA90`: with a weapon in hand (the sword or a Deku Stick), A while Z-targeting with the D-pad released or forward leaps forward (speed 5, upward 5, gravity -1.2) with `link_fighter_Lpower_jump_kiru`, steered a little in the air. On landing he brings it down (`Lpower_jump_kiru_hit`, then `power_jump_kiru_end`). B in the air during a jump or side hop (not the backflip) also starts it, more gently (`func_8083BBA0`: speed 3, upward 4.5). It needs the outdoors, as in the game.

## Swimming

The scene converter now exports each scene's water boxes; Kokiri Forest has one, over the stream and pond. The swimming follows `func_8083D53C` and the swim actions with child Link's depths:
- deeper than 32 below the surface, Link swims (`wait2swim_wait` or `land2swim_wait`, then treading water); shallower than 22 he stands up again
- buoyancy (`func_8084B000`) holds him about 29.6 deep
- speed only builds during the stroke, frames 10-20 of the cycle (`func_8084AEEC`), up to 4.4; A or B kick harder
- A dives (`swim_deep_start`), and holding A swims further down to 120. He then floats, swims back up at a pitch, and breaks the surface (`swim_deep_end`). The body pitch (`unk_6C2`) tilts the whole model about the root, as the game does
- he climbs out onto ledges up to 50 above him with `swim_15step_up`
- hit in the water he plays `swim_hit`

Kokiri Forest's water is only about 48 deep at most, so dives are short.

## Items

The X button stands in for a C button, and SELECT changes its item. The item and its count are drawn on the top screen with the game's icon, C-button background and digits.
- **Deku Stick** (10): X takes it out. Link then uses the "long weapon" stance, walk, run and side steps (`PLAYER_ANIMTYPE_3`), with the stick in his closed left fist; the converter attaches the stick with the transform `Player_PostLimbDrawGameplay` uses. X swings it (always the forward slash, combo included), B swaps it for the sword, A puts it away. A swing that reaches a wall breaks it, using one up (`func_80842AC4`).
- **Deku Nuts** (20): X throws one outdoors (`func_8083C61C`, `link_normal_light_bom`; the nut leaves his hand on frame 3). It flies in an arc and bursts in a flash when it hits the ground or a wall. The nut's flight is an approximation: the decompilation checkout this was written against does not include `EnArrow`, which flies it.

Generate the HUD textures from the repository root:

`python scripts/convert_hud.py`

This writes `source/hud_model.h` (gitignored). Without it the HUD is not drawn and the thrown nut is a plain shape.

## Optional: talking and signs

Press A in front of a character to talk, or in front of a sign to read it; the bottom screen shows "A: Speak" or "A: Check" when something is in range. Generate the dialogue from the repository root (after `convert_npcs.py`):

`python scripts/convert_text.py`

This writes `source/text_model.h` (gitignored).

- **Messages**: the English messages that the converted characters and signs use, plus every message they lead on to, read from `text/message_data.h`. That is 32 of the game's 2,075.
  - Characters: each has the message it says at the start of the game and the one after you have spoken to it once, as `EnKo_GetTextIdChild`, `EnMd_GetTextIdKokiriForest` and `EnSa_GetTextId` choose them before the story moves on.
  - Signs: they show message `0x0300 | params`, as `EnKanban` does.
- **The text box** is drawn on the top screen as in the game:
  - a translucent box (black for people, brown for signs) as a 3D quad, with the text on a 2D layer in front of the 3D (main BG1 in VRAM F)
  - text typed out; A shows the rest of the box, then goes on
  - page breaks, colours and the player's name ("Link")
  - follow-on messages, timed breaks and two/three-way choices (pick with up/down and A)
  - long lines word-wrapped to the DS font's 30 columns
- **Behaviour**: while a box is open Link stands still. A talks instead of rolling when someone is in range.

Tested on a PC with the converted messages: all 32 run to the end; each character gives its first message, then its repeat message, only when Link faces it; each sign reads from the front and not from behind.

Not yet: what happens after a choice (the speaker's reaction), item icons and sound effects in messages, the game's own font (the DS's 8×8 font is used), and characters turning to face Link.

## Optional: music

`source/music.c` plays an OOT music sequence on the DS sound hardware. Generate it from the repository root:

`python scripts/convert_music.py --preview-wav extracted/kokiri_preview.wav`

This writes `source/music_model.h` (gitignored). The default is Kokiri Forest's theme (`Sequence_60`, `NA_BGM_KOKIRI`).

- **The converter**
  - Rebuilds the sequence's bytecode from the disassembly in the extraction.
  - Runs it through a reimplementation of the game's sequence player (`seqplayer.c`): sequence, channel and layer scripts, I/O ports, calls and loops, note delay/velocity/gate and transposition.
  - Flattens the result into timed events. The loop comes from where the sequence script jumps back: an intro, then the loop repeating.
  - Exports the instruments of Soundfont 15: key-split samples, envelopes and release rates.
  - Exports the samples as 16-bit PCM with their loop points. The WAV loop end is inclusive. Loops are kept word-aligned for the DS without changing what plays, by padding before the loop or repeating an odd-length loop twice. Samples whose highest note would need more than the DS's 65,535 Hz are halved in rate.
- **On the DS**, notes are played on the 16 hardware sound channels:
  - pitch `rate * 2^((note - root)/12)`
  - the game's envelope rules: the envelope advances on every audio tick (3 per frame, 180 per second), point delays are in 1/240 s units, and levels are squared
  - release rates from `adsrDecayTable`, applied per tick
  - channel and sequence volume, and pan
  - tempo of 48 tatums per beat
- **`--preview-wav`** renders the converted song with the same rules, so it can be checked on a PC.

- **Voices**: a note gives its channel back as soon as it is silent. When all 16 channels are busy, the quietest voice is taken, preferring ones already releasing. With the correct envelope timing, Kokiri Forest peaks at 16 voices, and the few notes that are cut are nearly silent.
- **Mixing**: the DS mixer clips once the channels together exceed one full-volume channel. Kokiri Forest's mix peaks at about 2.7× that, so every voice is scaled by `MIX_GAIN` (0.38).

Tested on DSi hardware, where it sounds right. In melonDS it can sound rough; set its audio interpolation to Cubic and its bit depth to 16-bit.

Not reproduced yet: vibrato, reverb, portamento, drums (Kokiri Forest uses none), and the game's note-priority rules. Only one sequence is converted at a time, and it plays everywhere. The ROM grows to about 1.5 MB with the samples; converting them to IMA-ADPCM would shrink them about 4x.

## Performance

The DS ARM9 has no FPU, so CPU time matters. Measured in melonDS 1.1 in DS mode (67 MHz) in Kokiri Forest at the spawn point, one frame takes about 12-16 ms against a 16.7 ms budget (the previous commit measured the same, so the 5 ms recorded here earlier no longer holds), and with the camera close to Link it can exceed the budget and drop to 30 fps. DSi mode doubles the CPU clock:
- Every scene and Link batch is pre-built at startup as a packed geometry-command list (`source/gxlist.h`): texture coordinates, colours or normals, vertices, and Link's per-vertex matrix restores. Each list is drawn with one `glCallList` DMA instead of thousands of register writes from C.
- The bottom-screen text is printed once. Its status lines are refreshed every 6 frames with integer formatting.
- Simulation runs in fixed 60 Hz steps. If a frame ever overruns, extra steps catch up, so speed, turning and animation don't slow down with the frame rate.

The first status line shows DS/DSi mode, CPU time per frame, fps, and the number of simulation steps run that frame. The last line breaks the time down in tenths of a millisecond: update, text, scene, and Link.

## Testing in an emulator

`make DEFINES=-DAUTOPLAY_TEST` builds a ROM that plays scripted input, which is useful for melonDS screenshots without a controller:
- the default script stands, runs up, runs right, then stands
- `AUTOPLAY_TEST=2` climbs the ladder to Link's house, slashes twice, then Z-target strafes
- `AUTOPLAY_TEST=3` slashes and does the combo every 2 s
- `AUTOPLAY_TEST=4` guards with the Deku Shield, aims it, stabs, then guards while Z-targeting
- `AUTOPLAY_TEST=5` test rocks: a hit, a block, a hit from behind, a jump attack, a block while Z-targeting, then hits until Link dies and comes back
- `AUTOPLAY_TEST=6` walks into the stream, swims, dives, and climbs out on the far bank
- `AUTOPLAY_TEST=7` takes out a Deku Stick, swings it, puts it away, then throws two Deku Nuts

## Build and test

The GitHub Actions workflow builds this alongside the earlier graphics prototypes. Download the `oot-dsi-3d-test` artifact and look inside `dsi-player-movement/` for `oot_dsi_player_movement.nds`.

A successful CI build confirms compilation only, because CI has no game data: it builds the placeholder rig and flat terrain, without music. Build locally with the generated headers to get Link, Kokiri Forest and the music.

Tested on DSi hardware with the generated headers: the controls, camera and camera collision, Link's model, textures, face and animations, Kokiri Forest with culling, fog, water and props, the buildings, ledges and ladders, the sword, the townspeople and dialogue, Z-targeting, the music, health and damage, blocking, the jump attack, swimming, and the Deku Stick and Deku Nuts.

## Not yet implemented

- Player: the other items (slingshot, boomerang, bombs, ocarina...), lighting a Deku Stick, the spin attack, magic, and sound effects for all of the above
- Enemies, and the hostile lock-on and battle camera
- Navi, and the lock-on and other sound effects
- The skybox, cuttable grass and bushes, and room loading/unloading
- Areas beyond Kokiri Forest and its buildings, and music other than the Kokiri Forest theme
