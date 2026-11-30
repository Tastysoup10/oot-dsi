#!/usr/bin/env python3
"""Convert OOT scenes from a local ZeldaRET extraction for the DSi prototype.

Reads scenes from `extracted/<version>/assets/scenes/...` and writes a header
for the dsi-player-movement prototype plus one file per 3D scene for its
NitroFS (the cartridge's file system), loaded when Link enters that scene.
The default set is Kokiri Forest (`spot04`), the six buildings it leads into
and the Deku Tree (`ydan`).

For 3D scenes (Kokiri Forest, the Deku Tree: rooms of cullable meshes), in
nitrofs/scenes/<name>.bin:
  * every room's mesh chunks (bounding sphere + opaque/translucent triangle
    batches) with vertex colours or normals and texture coordinates,
  * textures in the DS's 16- and 256-colour paletted formats when they have
    few enough colours (most are colour-indexed in the game too), otherwise
    direct colour (A1BGR5),
  * the collision mesh and its grid;
and in the header, the transition actors (doors and room boundaries) that
decide which rooms are shown.

For pre-rendered scenes (the houses and the shop, `RoomShapeImageSingle`):
  * the background JPEG, scaled to 256x192, as the DS rear-plane colour,
  * the rear-plane depth: the room's depth-only geometry rasterised from the
    scene's fixed camera, as the game uses it to hide Link behind furniture,
  * the fixed camera (position, direction, field of view).

For every scene:
  * the collision mesh with a 2D grid, each polygon's wall type and exit,
  * every spawn point (position, facing, start mode),
  * the exit list, resolved to (scene, spawn) within the converted set,
  * the daytime environment light settings.

The generated header and scene files contain Nintendo's game data. They are
gitignored and must never be committed. This script contains no game data.

Usage:
  python scripts/convert_scene.py [--extracted extracted/ntsc-1.2]
      [--scenes overworld/spot04,indoors/link_home,...]
      [--out dsi-player-movement/source/scene_model.h]
      [--nitrofs dsi-player-movement/nitrofs] [--preview preview.png]
"""
import argparse
import math
import re
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from convert_link_child import (  # noqa: E402
    NUM, num, read_inc, parse_vtx, parse_dl, png_decode, combine_mode, uses_texel,
    wrap_flags, shift_factor, to_t16, DS_WRAP_S, DS_WRAP_T, DS_FLIP_S, DS_FLIP_T,
)
import scene_tools  # noqa: E402

VTX_BUFFER = 32
GRID_SHIFT = 7           # collision grid cells are 128 world units
DAY_LIGHT_SETTING = 1    # outdoor scenes: 0 dawn, 1 day, 2 dusk, 3 night (indoor ones have one)

# The scenes converted by default: Kokiri Forest, the buildings it leads to and
# the Deku Tree. NPC and enemy placements refer to scenes by index: append.
DEFAULT_SCENES = ["overworld/spot04", "indoors/link_home", "shops/kokiri_shop", "indoors/kokiri_home",
                  "indoors/kokiri_home3", "indoors/kokiri_home4", "indoors/kokiri_home5", "dungeons/ydan",
                  "dungeons/ydan_boss"]
# Entrance names (ENTR_<SCENE>_<spawn>[_<layer>]) to scene folders, from the
# decompilation's scene table.
ENTRANCE_SCENES = {
    "KOKIRI_FOREST": "overworld/spot04", "LINKS_HOUSE": "indoors/link_home", "KOKIRI_SHOP": "shops/kokiri_shop",
    "KNOW_IT_ALL_BROS_HOUSE": "indoors/kokiri_home", "TWINS_HOUSE": "indoors/kokiri_home3",
    "MIDOS_HOUSE": "indoors/kokiri_home4", "SARIAS_HOUSE": "indoors/kokiri_home5",
    "DEKU_TREE": "dungeons/ydan", "DEKU_TREE_BOSS": "dungeons/ydan_boss", "LOST_WOODS": "overworld/spot10",
}
# Pre-rendered scenes: DS units (world * OOT_TO_DS) and depth settings. The
# DS projection for them must use the same near/far (exported to the header).
OOT_TO_DS = 100.0 / 4096.0
PRERENDER_NEAR = 1.0      # DS units (~41 world units); the cameras are 150+ units away
PRERENDER_FAR = 64.0
PRERENDER_BIAS = 2.0      # world units the depth is pushed back (Link's feet on the floor)
FLOOR_NY = 0.5           # normal.y above this is a floor
CEILING_NY = -0.8        # normal.y below this is a ceiling; between is a wall

# Texture formats (SceneTexture.format)
FMT_DIRECT, FMT_A5I3, FMT_PAL256, FMT_PAL16 = 0, 1, 2, 3
TEXEL_BYTES = {FMT_DIRECT: 2, FMT_A5I3: 1, FMT_PAL256: 1, FMT_PAL16: 0.5}
DS_COLOR0_TRANSPARENT = 1 << 29
# Transition actors (SceneTransition.kind)
TRANSITION_KINDS = {"ACTOR_DOOR_SHUTTER": 0, "ACTOR_EN_HOLL": 1, "ACTOR_EN_DOOR": 2}

# ---- Actor objects --------------------------------------------------------------
# Models the actors in dungeon.c draw (dungeon.h DUNGEON_MODEL_*, same order),
# with the actors' draw scale (their init chains), whether they are
# translucent, and the actor that needs them; then FLAME_FRAMES flame frames
# (for torches). Every 3D scene's file has the same slots, as chunks of room
# MODEL_ROOM (textures kept in VRAM with the scene); a model the scene's
# actors do not use is an empty chunk.
DROP_STATE = {"combine": combine_mode(["G_CC_MODULATEIA", "G_CC_PASS2"]), "tex_on": True,
              "mode": ["G_RM_AA_ZB_TEX_EDGE", "G_RM_AA_ZB_TEX_EDGE2"]}

DUNGEON_MODELS = [
    (["gDTDungeonDoor1DL"], 1.0, False, "ACTOR_DOOR_SHUTTER"),   # DOORSHUTTER_GFX_DEKU_TREE_1
    (["gDTDungeonDoor2DL"], 1.0, False, "ACTOR_DOOR_SHUTTER"),   # DOORSHUTTER_GFX_DEKU_TREE_2
    (["gGoldenTorchDL"], 1.0, False, "ACTOR_OBJ_SYOKUDAI"),      # ObjSyokudai (scale 1)
    (["gTimedTorchDL"], 1.0, False, "ACTOR_OBJ_SYOKUDAI"),
    (["gWoodenTorchDL"], 1.0, False, "ACTOR_OBJ_SYOKUDAI"),
    (["gDTWebFloorDL"], 0.1, True, "ACTOR_BG_YDAN_SP"),          # BgYdanSp (scale 0.1)
    (["gDTWebWallDL"], 0.1, True, "ACTOR_BG_YDAN_SP"),
    (["gDekuTreeMouthDL"], 1.0, False, "ACTOR_BG_TREEMOUTH"),    # BgTreemouth (scale 1)
    # EnBox: big chests at scale 0.01, small ones 0.005 (EnBox_Init); the
    # front on the root limb, the sides and lid on the hinged limb.
    (["gTreasureChestChestFrontDL"], 0.01, False, "ACTOR_EN_BOX"),
    (["gTreasureChestChestSideAndLidDL"], 0.01, False, "ACTOR_EN_BOX"),
    (["gTreasureChestChestFrontDL"], 0.005, False, "ACTOR_EN_BOX"),
    (["gTreasureChestChestSideAndLidDL"], 0.005, False, "ACTOR_EN_BOX"),
    # ObjSwitch (scale 0.1): floor switches (once, toggle), the silver eye
    # switch with its eye open, half closed and closed (segment 0x08).
    (["gFloorSwitch1DL"], 0.1, False, "ACTOR_OBJ_SWITCH"),
    (["gFloorSwitch3DL"], 0.1, False, "ACTOR_OBJ_SWITCH"),
    (["gEyeSwitch2DL"], 0.1, False, "ACTOR_OBJ_SWITCH", {"seg_tex": {0x08: "gEyeSwitchSilverOpenTex"}}),
    (["gEyeSwitch2DL"], 0.1, False, "ACTOR_OBJ_SWITCH", {"seg_tex": {0x08: "gEyeSwitchSilverHalfTex"}}),
    (["gEyeSwitch2DL"], 0.1, False, "ACTOR_OBJ_SWITCH", {"seg_tex": {0x08: "gEyeSwitchSilverClosedTex"}}),
    (["gDoorMetalBarsDL"], 1.0, False, "ACTOR_DOOR_SHUTTER"),    # DoorShutter's bars
    # Items held up from chests (Player_DrawGetItemImpl: scale 0.2).
    (["gGiSlingshotDL"], 0.2, False, "ACTOR_EN_BOX"),
    (["gGiDungeonMapDL"], 0.2, False, "ACTOR_EN_BOX"),
    (["gGiCompassDL", "gGiCompassGlassDL"], 0.2, False, "ACTOR_EN_BOX"),
    (["gGiRecoveryHeartDL"], 0.2, False, "ACTOR_EN_BOX"),
    # A slingshot seed in flight (EnArrow_Draw: gEffSparklesDL at 0.01 x 50).
    (["gEffSparklesDL"], 0.5, True, "*"),
    # Platforms: ObjLift (scale 0.1), BgYdanHasi's sliding platform (0.15 x
    # 0.1 x 0.15), its three rising platforms and the water surface (0.1),
    # BgYdanMaruta's falling ladder and spiked log (0.1), and the push block
    # (ObjOshihiki, small: 0.1; the silver texture tinted (110, 86, 40) in the
    # Deku Tree).
    (["gCollapsingPlatformDL"], 0.1, False, "ACTOR_OBJ_LIFT"),
    (["gDTSlidingPlatformDL"], (0.15, 0.1, 0.15), False, "ACTOR_BG_YDAN_HASI"),
    (["gDTRisingPlatformsDL"], 0.1, False, "ACTOR_BG_YDAN_HASI"),
    (["gDTWaterPlaneDL"], 0.1, True, "ACTOR_BG_YDAN_HASI"),
    (["gDTFallingLadderDL"], 0.1, False, "ACTOR_BG_YDAN_MARUTA"),
    (["gDTRollingSpikeTrapDL"], 0.1, False, "ACTOR_BG_YDAN_MARUTA"),
    (["gPushBlockDL"], 0.1, False, ("ACTOR_OBJ_OSHIHIKI", "ACTOR_OBJ_MAKEOSHIHIKI"),
     {"seg_tex": {0x08: "gPushBlockSilverTex"}, "env": (110 / 255.0, 86 / 255.0, 40 / 255.0), "env_a": 1.0}),
    # Collectibles enemies drop (Gfx_SetupDL_25Opa: texture times shade, alpha cut out) (EnItem00_DrawCollectible: gItemDropDL, a
    # 500-unit square, at scale 0.02 for hearts and 0.03 for the rest).
    (["gItemDropDL"], 0.02, False, "*", {**DROP_STATE, "seg_tex": {0x08: "gDropRecoveryHeartTex"}}),
    (["gItemDropDL"], 0.03, False, "*", {**DROP_STATE, "seg_tex": {0x08: "gDropDekuNutTex"}}),
    (["gItemDropDL"], 0.03, False, "*", {**DROP_STATE, "seg_tex": {0x08: "gDropDekuSeedsTex"}}),
    (["gItemDropDL"], 0.03, False, "*", {**DROP_STATE, "seg_tex": {0x08: "gDropDekuStickTex"}}),
    # Gohma's heart container (ItemBHeart: scale 0.4).
    (["gGiHeartBorderDL"], 0.4, False, "ACTOR_BOSS_GOMA"),
    (["gGiHeartContainerDL"], 0.4, True, "ACTOR_BOSS_GOMA"),
]
FLAME_FRAMES = 8
MODEL_ROOM = 15
# Collision meshes of dynamic actors (dungeon.h DUNGEON_COL_*): object, name,
# scale, the actor that needs it.
DUNGEON_COLLISION = [("object_ydan_objects", "gDTWebFloor", 0.1, "ACTOR_BG_YDAN_SP"),
                     ("object_ydan_objects", "gDTWebWall", 0.1, "ACTOR_BG_YDAN_SP"),
                     ("object_spot04_objects", "gDekuTreeMouth", 1.0, "ACTOR_BG_TREEMOUTH"),
                     ("object_box", "gTreasureChest", 0.01, "ACTOR_EN_BOX"),
                     ("object_box", "gTreasureChest", 0.005, "ACTOR_EN_BOX"),
                     # a floor switch up: scale 0.1, 0.165 high (ObjSwitch_FloorUpInit)
                     ("gameplay_dangeon_keep", "gFloorSwitch", (0.1, 0.165, 0.1), "ACTOR_OBJ_SWITCH"),
                     ("object_d_lift", "gCollapsingPlatform", 0.1, "ACTOR_OBJ_LIFT"),
                     ("object_ydan_objects", "gDTSlidingPlatform", (0.15, 0.1, 0.15), "ACTOR_BG_YDAN_HASI"),
                     ("object_ydan_objects", "gDTRisingPlatforms", 0.1, "ACTOR_BG_YDAN_HASI"),
                     ("object_ydan_objects", "gDTFallingLadder", 0.1, "ACTOR_BG_YDAN_MARUTA"),
                     ("gameplay_dangeon_keep", "gPushBlock", 0.1, ("ACTOR_OBJ_OSHIHIKI", "ACTOR_OBJ_MAKEOSHIHIKI"))]
# Actors dungeon.c places (SceneActor.kind).
DUNGEON_ACTORS = {"ACTOR_OBJ_SYOKUDAI": 0, "ACTOR_BG_YDAN_SP": 1, "ACTOR_BG_TREEMOUTH": 2, "ACTOR_EN_BOX": 3,
                  "ACTOR_OBJ_SWITCH": 4, "ACTOR_OBJ_LIFT": 5, "ACTOR_BG_YDAN_HASI": 6, "ACTOR_BG_YDAN_MARUTA": 7,
                  "ACTOR_OBJ_OSHIHIKI": 8, "ACTOR_OBJ_MAKEOSHIHIKI": 9, "ACTOR_EN_ITEM00": 10}


def needed(need, present):
    """An actor's model or mesh is wanted: one of its actors is placed."""
    if need == "*":
        return True
    return any(n in present for n in (need if isinstance(need, tuple) else (need,)))

# Batch kinds (SceneBatch.kind)
KIND_OPAQUE, KIND_CUTOUT, KIND_TRANSLUCENT, KIND_DECAL = 0, 1, 2, 3
# Cull modes (SceneBatch.cull)
CULL_NONE, CULL_BACK, CULL_FRONT = 0, 1, 2


def render_kind(mode):
    m = " ".join(mode)
    if "OVL" in m or "DECAL" in m:
        return KIND_DECAL
    if "XLU" in m or "CLD" in m:
        return KIND_TRANSLUCENT
    if "TEX_EDGE" in m:
        return KIND_CUTOUT
    return KIND_OPAQUE


def eval_combiner(args, shade, prim, env, prim_a, env_a, shade_a):
    """Colour and alpha of a two-cycle combiner with TEXEL0/TEXEL1 = 1 (the
    DS multiplies the texture in) and SHADE = vertex colour (or 1 if lit)."""
    def col(token, combined):
        return {"TEXEL0": (1.0,) * 3, "TEXEL1": (1.0,) * 3, "SHADE": shade, "PRIMITIVE": prim,
                "ENVIRONMENT": env, "COMBINED": combined, "0": (0.0,) * 3, "1": (1.0,) * 3,
                "ENV_ALPHA": (env_a,) * 3, "PRIMITIVE_ALPHA": (prim_a,) * 3,
                "SHADE_ALPHA": (shade_a,) * 3}.get(token, (1.0,) * 3)

    def alp(token, combined):
        return {"TEXEL0": 1.0, "TEXEL1": 1.0, "SHADE": shade_a, "PRIMITIVE": prim_a,
                "ENVIRONMENT": env_a, "COMBINED": combined, "0": 0.0, "1": 1.0}.get(token, 1.0)

    c, a = (1.0, 1.0, 1.0), 1.0
    cycles = [(args[0:4], args[4:8])]
    if len(args) >= 16:
        cycles.append((args[8:12], args[12:16]))
    for ccyc, acyc in cycles:
        A, B, C, D = (col(t, c) for t in ccyc)
        c = tuple(max(0.0, min(1.0, (A[i] - B[i]) * C[i] + D[i])) for i in range(3))
        a1, a2, a3, a4 = (alp(t, a) for t in acyc)
        a = max(0.0, min(1.0, (a1 - a2) * a3 + a4))
    return c, a


class SceneConverter:
    def __init__(self, root, scene_dir):
        self.root = root
        self.dir = scene_dir
        self.vtx_cache = {}
        self.textures = {}       # (name, keep_alpha) -> index
        self.texture_data = []
        self.batches = []        # dicts, in chunk order
        self.chunks = []
        self.source_chunks = 0
        self.warnings = set()
        self.cylinders = []      # prop colliders: (x, y, z, radius, height)
        self.prop_count = 0
        self._index = None
        self.segments = SCENE_SEGMENTS.get(scene_dir.name, {})

    def find(self, name):
        """Path of an extracted .inc.c by symbol name: the scene's own files
        first, then any object (props use gameplay_keep, object_kanban...)."""
        path = self.dir / (name + ".inc.c")
        if path.exists():
            return path
        if self._index is None:
            self._index = {f.name[:-len(".inc.c")]: f for f in self.root.glob("assets/objects/*/*.inc.c")}
        if name not in self._index:
            raise SystemExit("extracted file not found: " + name)
        return self._index[name]

    def vertices(self, name):
        if name not in self.vtx_cache:
            self.vtx_cache[name] = parse_vtx(read_inc(self.find(name)))
        return self.vtx_cache[name]

    def texture(self, name, alpha_mode, tlut):
        """alpha_mode: 0 opaque, 1 cut-out (1-bit alpha), 2 soft (translucent
        material: intensity textures become A5I3 with 32 alpha levels)."""
        key = (name, alpha_mode)
        if key in self.textures:
            return self.textures[key]
        hits = sorted(self.dir.glob(name + ".*png")) or sorted(self.root.glob("assets/**/" + name + ".*png"))
        if not hits:
            self.warnings.add("texture not found, drawing untextured: " + name)
            self.textures[key] = None
            return None
        m = re.search(r"\.tlut_(\w+)\.png$", hits[0].name)
        if m and tlut and m.group(1) != tlut:
            raise SystemExit("%s is baked with %s but the display list loads %s" % (name, m.group(1), tlut))
        w, h, pixels = png_decode(hits[0])
        for d in (w, h):
            if d < 8 or d > 1024 or d & (d - 1):
                raise SystemExit("%s: %dx%d is not a DS texture size" % (name, w, h))
        intensity = re.search(r"\.ia?(4|8|16)\.png$", hits[0].name) is not None
        if re.search(r"\.i[48]\.png$", hits[0].name):
            # Intensity textures: the N64 uses the intensity as alpha too.
            pixels = [(r, g, b, r) for r, g, b, a in pixels]
        entry = {"name": name, "w": w, "h": h, "pixels": pixels, "color0": 0}
        if alpha_mode == 2 and intensity:
            # DS A5I3: bits 0-2 index a grey ramp, bits 3-7 are alpha (0-31),
            # so soft edges fade out as they do with N64 blending.
            entry["fmt"] = FMT_A5I3
            entry["bytes"] = [((a * 31 + 127) // 255) << 3 | (r >> 5) for r, g, b, a in pixels]
        else:
            # Paletted when the texture has at most 256 colours (in RGB555,
            # so this loses nothing): 1 or 1/2 byte per texel instead of 2.
            # Transparent texels become colour 0, drawn transparent.
            cols = [None if (alpha_mode != 0 and a < 128) else ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3)
                    for r, g, b, a in pixels]
            has_t = 1 if None in cols else 0
            uniq = sorted(set(c for c in cols if c is not None))
            if len(uniq) + has_t <= 256:
                index = {c: i + has_t for i, c in enumerate(uniq)}
                idx = [0 if c is None else index[c] for c in cols]
                entry["palette"] = ([0] if has_t else []) + uniq
                entry["color0"] = has_t
                if len(entry["palette"]) <= 16:
                    entry["fmt"] = FMT_PAL16
                    entry["bytes"] = [idx[i] | (idx[i + 1] << 4) for i in range(0, len(idx), 2)]
                else:
                    entry["fmt"] = FMT_PAL256
                    entry["bytes"] = idx
            else:
                entry["fmt"] = FMT_DIRECT
                entry["words"] = [(0x8000 if c is not None else 0) | (c or 0) for c in cols]
        self.textures[key] = len(self.texture_data)
        self.texture_data.append(entry)
        return self.textures[key]

    # -- display lists -----------------------------------------------------
    def convert_dl(self, names, translucent_pass, overrides=None):
        state = {"tex": None, "tex_on": False, "combine": combine_mode(["G_CC_SHADE"]),
                 "prim": (1.0, 1.0, 1.0), "prim_a": 1.0, "env": (1.0, 1.0, 1.0), "env_a": 1.0,
                 "lit": False, "texgen": False, "cull": CULL_BACK, "mode": ["G_RM_AA_ZB_OPA_SURF"],
                 "scale_s": 0xFFFF, "scale_t": 0xFFFF, "cms": "G_TX_WRAP", "cmt": "G_TX_WRAP",
                 "shift_s": 0, "shift_t": 0, "uls": 0, "ult": 0, "tlut": None, "scroll": 0, "xform": None}
        if self.segments.get("tex"):
            state["seg_tex"] = dict(self.segments["tex"])
        if translucent_pass and "xlu_env" in self.segments:
            state["env"], state["env_a"] = (128 / 255.0,) * 3, self.segments["xlu_env"] / 255.0
        state.update(overrides or {})
        buf = [None] * VTX_BUFFER
        current = {}
        for name in ([names] if isinstance(names, str) else names):
            self._run(parse_dl(read_inc(self.find(name))), buf, state, name, current)
        out = list(current.values())
        for b in out:
            if translucent_pass and b["kind"] == KIND_OPAQUE:
                b["kind"] = KIND_TRANSLUCENT
        return out

    def batch_for(self, state, current):
        kind = render_kind(state["mode"])
        tex = None
        if state["tex_on"] and state["tex"] and uses_texel(state["combine"]) and not state["texgen"]:
            alpha_mode = {KIND_OPAQUE: 0, KIND_CUTOUT: 1}.get(kind, 2)
            tex = self.texture(state["tex"], alpha_mode, state["tlut"])
        flags = (wrap_flags(state["cms"], True) | wrap_flags(state["cmt"], False)) if tex is not None else 0
        lit_rgb = None
        if state["lit"]:
            lit_rgb, _ = eval_combiner(state["combine"], (1.0,) * 3, state["prim"], state["env"],
                                       state["prim_a"], state["env_a"], 1.0)
            lit_rgb = tuple(round(c * 255) for c in lit_rgb)
        scroll = state["scroll"] if tex is not None else 0
        key = (tex, flags, kind, state["cull"], state["lit"], lit_rgb, scroll)
        if key not in current:
            current[key] = {"tex": -1 if tex is None else tex, "flags": flags, "kind": kind,
                            "cull": state["cull"], "lit": state["lit"], "rgb": lit_rgb or (255, 255, 255),
                            "scroll": scroll, "alphas": [], "verts": []}
        return current[key]

    def _run(self, cmds, buf, state, name, current):
        for macro, args in cmds:
            if macro == "gsSPVertex":
                m = re.match(r"&?(\w+)(?:\[(\w+)\])?", args[0])
                arr, start = m.group(1), num(m.group(2) or "0")
                n, v0 = num(args[1]), num(args[2])
                src = self.vertices(arr)
                for k in range(n):
                    x, y, z, s, t, a, b, c, al = src[start + k]
                    if state["xform"]:
                        (x, y, z), (a, b, c) = state["xform"](x, y, z, a, b, c, state["lit"])
                    buf[v0 + k] = {"pos": (x, y, z), "s": s * state["scale_s"] / 65536.0,
                                   "t": t * state["scale_t"] / 65536.0, "abc": (a, b, c), "al": al,
                                   "lit": state["lit"]}
            elif macro in ("gsSP1Triangle", "gsSP2Triangles"):
                idx = [num(a) for a in args]
                faces = [idx[0:3]] + ([idx[4:7]] if macro == "gsSP2Triangles" else [])
                batch = self.batch_for(state, current)
                for f in faces:
                    tri = []
                    for i in f:
                        v = buf[i]
                        if v is None:
                            raise SystemExit("%s: triangle uses unloaded vertex" % name)
                        u = (v["s"] / 32.0) * shift_factor(state["shift_s"]) - state["uls"] / 4.0
                        vv = (v["t"] / 32.0) * shift_factor(state["shift_t"]) - state["ult"] / 4.0
                        if v["lit"]:
                            c3 = tuple(x - 256 if x > 127 else x for x in v["abc"])  # normal
                            shade_a = v["al"] / 255.0
                        else:
                            shade = tuple(x / 255.0 for x in v["abc"])
                            rgb, _ = eval_combiner(state["combine"], shade, state["prim"], state["env"],
                                                   state["prim_a"], state["env_a"], v["al"] / 255.0)
                            c3 = tuple(round(x * 255) for x in rgb)
                            shade_a = v["al"] / 255.0
                        _, alpha = eval_combiner(state["combine"], (1.0,) * 3, state["prim"], state["env"],
                                                 state["prim_a"], state["env_a"], shade_a)
                        batch["alphas"].append(alpha)
                        tri.append({"pos": v["pos"], "u": u if batch["tex"] >= 0 else 0.0,
                                    "v": vv if batch["tex"] >= 0 else 0.0, "c": c3})
                    batch["verts"].extend(tri)
            elif macro in ("gsDPLoadTextureBlock", "gsDPLoadTextureBlock_4b"):
                state["tex"] = args[0]
                if args[0].startswith("0x") and (num(args[0]) >> 24) in state.get("seg_tex", {}):
                    state["tex"] = state["seg_tex"][num(args[0]) >> 24]
                rest = args[6:] if macro == "gsDPLoadTextureBlock" else args[5:]
                state["cms"], state["cmt"] = rest[0], rest[1]
                state["shift_s"] = 0 if "NOLOD" in rest[4] else num(rest[4])
                state["shift_t"] = 0 if "NOLOD" in rest[5] else num(rest[5])
                state["uls"] = state["ult"] = 0
                state["scroll"] = 0
            elif macro in ("gsDPLoadTLUT_pal256", "gsDPLoadTLUT_pal16"):
                state["tlut"] = args[-1]
            elif macro == "gsDPSetTileSize":
                if args[0] in ("G_TX_RENDERTILE", "0"):
                    state["uls"], state["ult"] = num(args[1]), num(args[2])
                    state["scroll"] = 0
            elif macro == "gsSPTexture":
                state["scale_s"], state["scale_t"] = num(args[0]), num(args[1])
                state["tex_on"] = args[-1] == "G_ON"
            elif macro == "gsDPSetCombineLERP":
                state["combine"] = args
            elif macro == "gsDPSetCombineMode":
                state["combine"] = combine_mode(args)
            elif macro == "gsDPSetRenderMode":
                state["mode"] = args
            elif macro == "gsDPSetPrimColor":
                state["prim"] = tuple(num(a) / 255.0 for a in args[2:5])
                state["prim_a"] = num(args[5]) / 255.0
            elif macro == "gsDPSetEnvColor":
                state["env"] = tuple(num(a) / 255.0 for a in args[0:3])
                state["env_a"] = num(args[3]) / 255.0
            elif macro in ("gsSPSetGeometryMode", "gsSPClearGeometryMode", "gsSPLoadGeometryMode"):
                on = macro != "gsSPClearGeometryMode"
                flags = [f.strip() for f in args[0].split("|")]
                if macro == "gsSPLoadGeometryMode":
                    state["lit"] = "G_LIGHTING" in flags
                    state["texgen"] = "G_TEXTURE_GEN" in flags
                    state["cull"] = CULL_BACK if "G_CULL_BACK" in flags else (
                        CULL_FRONT if "G_CULL_FRONT" in flags else CULL_NONE)
                    continue
                if "G_LIGHTING" in flags:
                    state["lit"] = on
                if "G_TEXTURE_GEN" in flags:
                    state["texgen"] = on
                if "G_CULL_BACK" in flags:
                    state["cull"] = CULL_BACK if on else CULL_NONE
                if "G_CULL_FRONT" in flags:
                    state["cull"] = CULL_FRONT if on else (CULL_NONE if state["cull"] == CULL_FRONT else state["cull"])
            elif macro == "gsSPDisplayList":
                if args[0].startswith("0x"):
                    # Segments the scene draw config fills in each frame
                    # (SCENE_SEGMENTS).
                    seg = num(args[0]) >> 24
                    if seg in self.segments.get("scroll", {}):
                        state["scroll"] = self.segments["scroll"][seg]
                    elif seg in self.segments.get("env", {}):
                        state["env"], state["env_a"] = (128 / 255.0,) * 3, self.segments["env"][seg] / 255.0
                    continue
                self._run(parse_dl(read_inc(self.find(args[0]))), buf, state, args[0], current)
            elif macro == "gsSPEndDisplayList":
                return

    # -- props ---------------------------------------------------------------
    def convert_props(self, room_name):
        """Bake the room's static prop actors into its geometry."""
        files = [f for f in sorted(self.dir.glob(room_name + "_*_ActorEntryList.inc.c")) if "AltHeaders" not in f.name]
        if not files:
            return []
        pat = (r"(ACTOR_\w+),\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*pos\s*\{\s*" +
               NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*rot\s*" + NUM + r",\s*//\s*params")
        out = []
        for m in re.finditer(pat, read_inc(files[0])):
            g = m.groups()
            prop = prop_for(g[0], num(g[7]) & 0xFFFF)
            if not prop:
                continue
            dls, scale, collider = prop
            pos = tuple(num(v) for v in g[1:4])
            rot = tuple(num(v) for v in g[4:7])
            # Gfx_SetupDL_25Opa: lit, back-face culled, opaque, TEXEL0 * SHADE.
            overrides = {"lit": True, "combine": combine_mode(["G_CC_MODULATEIDECALA", "G_CC_PASS2"]),
                         "xform": actor_xform(pos, rot, scale)}
            out.extend(b for b in self.convert_dl(dls, False, overrides) if b["verts"])
            if collider:
                self.cylinders.append(pos + collider)
            self.prop_count += 1
        return out

    # -- decals --------------------------------------------------------------
    def lift_decals(self, batches):
        """Raise flat overlay surfaces (the paths) DECAL_LIFT units off the
        ground they lie on. The N64 draws them in decal Z mode, which accepts
        depths within a tolerance of the ground's; the DS has no reliable
        equivalent (its "equal" test flickers where the path's and the
        ground's interpolated depths differ, and a proportional offset is too
        small near the camera), so the path gets a real geometric margin and
        is drawn with the normal depth test."""
        lifted = 0
        for b in batches:
            soft = b["tex"] >= 0 and self.texture_data[b["tex"]]["fmt"] == FMT_A5I3
            if not (b["kind"] == KIND_DECAL or (b["kind"] == KIND_TRANSLUCENT and soft)):
                continue
            vs = b["verts"]
            for i in range(0, len(vs) - 2, 3):
                a, c, d = (vs[i + k]["pos"] for k in range(3))
                e1 = [c[k] - a[k] for k in range(3)]
                e2 = [d[k] - a[k] for k in range(3)]
                n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
                ln = math.sqrt(sum(x * x for x in n)) or 1.0
                if abs(n[1]) / ln < 0.7:
                    continue        # not lying on a floor
                for k in range(3):
                    p = vs[i + k]["pos"]
                    vs[i + k]["pos"] = (p[0], p[1] + DECAL_LIFT, p[2])
                lifted += 1
        self.decals_lifted = getattr(self, "decals_lifted", 0) + lifted

    # -- rooms ---------------------------------------------------------------
    def convert_room(self, room_name, room_index):
        files = sorted(self.dir.glob(room_name + "_*_RoomShapeCullable_*_CullableEntries.inc.c"))
        if files:
            text = read_inc(files[0])
            pat = (r"\{\s*\{\s*" + NUM + r",\s*//\s*x\s*" + NUM + r",\s*//\s*y\s*" + NUM +
                   r",\s*//\s*z\s*\},\s*//\s*boundsSphereCenter\s*" + NUM +
                   r",\s*//\s*boundsSphereRadius\s*(\w+),\s*//\s*opa\s*(\w+),\s*//\s*xlu")
            entries = [(m.group(5), m.group(6)) for m in re.finditer(pat, text)]
        else:
            # ROOM_SHAPE_TYPE_NORMAL: opaque and translucent lists, no bounds
            # (the triangles are regrouped into clusters below anyway).
            files = sorted(self.dir.glob(room_name + "_*_RoomShapeNormal_*_DListsEntries.inc.c"))
            if not files:
                raise SystemExit("%s: room shape not supported" % room_name)
            entries = re.findall(r"(\w+),\s*//\s*opa\s*(\w+),\s*//\s*xlu", read_inc(files[0]))
        batches = []
        for opa, xlu in entries:
            for dl, translucent in ((opa, False), (xlu, True)):
                if dl != "NULL":
                    batches.extend(b for b in self.convert_dl(dl, translucent) if b["verts"])
            self.source_chunks += 1
        batches.extend(self.convert_props(room_name))
        self.lift_decals(batches)
        # The game's chunks are large (up to ~1200 units radius); regroup the
        # room's triangles into compact clusters so the DS only sends geometry
        # that can be in view.
        for centre, radius, parts in split_into_clusters(batches):
            first = len(self.batches)
            self.batches.extend(parts)
            self.chunks.append({"c": centre, "r": radius, "first": first,
                                "count": len(parts), "room": room_index})


def add_dungeon_models(conv, root, present):
    """Append the actors' models (and the baked torch flame) as chunks of
    room MODEL_ROOM, empty for actors not in `present`. Returns the index of
    the first one."""
    first_chunk = len(conv.chunks)

    def add_chunk(batches):
        pts = [v["pos"] for b in batches for v in b["verts"]] or [(0, 0, 0)]
        lo = [min(q[i] for q in pts) for i in range(3)]
        hi = [max(q[i] for q in pts) for i in range(3)]
        centre = tuple(int((lo[i] + hi[i]) / 2) for i in range(3))
        radius = int(max(math.sqrt(sum((q[i] - centre[i]) ** 2 for i in range(3))) for q in pts)) + 1
        first = len(conv.batches)
        conv.batches.extend(batches)
        conv.chunks.append({"c": centre, "r": radius, "first": first, "count": len(batches), "room": MODEL_ROOM})

    for entry in DUNGEON_MODELS:
        dls, scale, translucent, need = entry[:4]
        overrides = entry[4] if len(entry) > 4 else None
        sx, sy, sz = scale if isinstance(scale, tuple) else (scale,) * 3
        batches = []
        for b in (conv.convert_dl(dls, translucent, overrides) if needed(need, present) else []):
            if not b["verts"]:
                continue
            b = dict(b)
            b["verts"] = [dict(v, pos=(int(round(v["pos"][0] * sx)), int(round(v["pos"][1] * sy)),
                                       int(round(v["pos"][2] * sz)))) for v in b["verts"]]
            batches.append(b)
        add_chunk(batches)
    flames = flame_textures(root) if "ACTOR_OBJ_SYOKUDAI" in present else [None] * FLAME_FRAMES
    for frame, entry in enumerate(flames):
        if entry is None:
            add_chunk([])
            continue
        conv.texture_data.append(entry)
        tex = len(conv.texture_data) - 1
        # gEffFireVtx (8000 x 16000) at ObjSyokudai's flame scale 0.0027:
        # a quad 21.6 wide and 43.2 tall standing on its base.
        w, h = 10.8, 43.2
        corners = [((-w, 0.0), (0, 64)), ((w, h), (32, 0)), ((-w, h), (0, 0)), ((w, 0.0), (32, 64))]
        verts = [{"pos": (int(round(x * 16)) / 16.0, y, 0), "u": u, "v": t, "c": (255, 255, 255)}
                 for (x, y), (u, t) in (corners[i] for i in (0, 1, 2, 0, 3, 1))]
        for v in verts:      # positions are integers; keep the quad's shape
            v["pos"] = (int(round(v["pos"][0])), int(round(v["pos"][1])), 0)
        add_chunk([{"tex": tex, "flags": 0, "kind": KIND_TRANSLUCENT, "cull": CULL_NONE, "lit": False,
                    "alphas": [1.0], "rgb": (255, 255, 255), "verts": verts, "scroll": 0}])
    return first_chunk


def flame_textures(root):
    """ObjSyokudai's flame (gEffFire1DL): the fire shape (gEffFire2Tex) and
    the scrolling noise (gEffFire1Tex) combined as the display list's
    combiner does, I = clamp(shape + (noise - 1) / 2), drawn with colour
    (255, 255 I, 0) and alpha I. Baked into FLAME_FRAMES frames of the
    noise's scroll as A5I3 textures with a red-to-yellow palette."""
    base = root / "assets" / "objects" / "gameplay_keep"
    _, _, shape = png_decode(base / "gEffFire2Tex.i8.png")      # 32 x 64
    _, _, noise = png_decode(base / "gEffFire1Tex.i4.png")      # 32 x 128
    palette = [(round(31 * i / 7) << 5) | 31 for i in range(8)]  # R 31, G 0..31
    out = []
    for f in range(FLAME_FRAMES):
        off = f * 128 // FLAME_FRAMES
        pixels, data = [], []
        for t in range(64):
            for u in range(32):
                a = shape[t * 32 + u][0] / 255.0
                n = noise[((t + off) % 128) * 32 + u][0] / 255.0
                i = max(0.0, min(1.0, a + (n - 1.0) * 0.5))
                data.append((round(i * 31) << 3) | round(i * 7))
                pixels.append((255, int(255 * i), 0, int(255 * i)))
        out.append({"name": "flame%d" % f, "w": 32, "h": 64, "pixels": pixels, "color0": 0,
                    "fmt": FMT_A5I3, "bytes": data, "palette": palette})
    return out


def parse_object_collision(root, obj, base, scale):
    """An object's collision mesh (e.g. gDTWebFloorCol), scaled (a number,
    or x, y, z factors): (vtx, polys). Normals and plane distances are
    recomputed from the scaled triangles, facing as the original normals."""
    d = root / "assets" / "objects" / obj
    vtx, polys, _ = parse_collision(d, base)
    sx, sy, sz = scale if isinstance(scale, tuple) else (scale,) * 3
    fv = [(v[0] * sx, v[1] * sy, v[2] * sz) for v in vtx]
    vtx = [tuple(int(round(c)) for c in v) for v in fv]
    for poly in polys:
        a, b, c = (fv[j] for j in poly["v"])
        e1 = [b[i] - a[i] for i in range(3)]
        e2 = [c[i] - a[i] for i in range(3)]
        n = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]]
        ln = math.sqrt(sum(x * x for x in n)) or 1.0
        n = [x / ln for x in n]
        if sum(n[i] * poly["n"][i] for i in range(3)) < 0:
            n = [-x for x in n]
        poly["n"] = tuple(n)
        poly["ns"] = tuple(int(x * 32767) for x in n)
        poly["dist"] = int(round(-(n[0] * a[0] + n[1] * a[1] + n[2] * a[2])))
    return vtx, polys


def chest_lid(root):
    """EnBox's lid for child Link (gTreasureChestAnim_000128): the hinge
    (limb 1's joint, model units), the hinge limb's fixed yaw and its roll
    on every frame of the opening."""
    d = root / "assets" / "objects" / "object_box"
    hinge = tuple(num(v) for v in re.search(
        r"\{\s*" + NUM + r",\s*//\s*x\s*" + NUM + r",\s*//\s*y\s*" + NUM + r",\s*//\s*z\s*\},\s*//\s*jointPos",
        read_inc(d / "gTreasureChestLimbs_060047A4_StandardLimb.inc.c")).groups())
    frames = [num(v) for v in re.findall(NUM + r",\s*//\s*\d+",
                                         read_inc(d / "gTreasureChestAnim_000128_06000000_FrameData.inc.c"))]
    joints = [tuple(num(v) for v in m.groups()) for m in re.finditer(
        r"\{\s*" + NUM + r",\s*//\s*x\s*" + NUM + r",\s*//\s*y\s*" + NUM + r",\s*//\s*z\s*\}",
        read_inc(d / "gTreasureChestAnim_000128_06000108_JointIndices.inc.c"))]
    header = read_inc(d / "gTreasureChestAnim_000128.inc.c")
    count = num(re.search(NUM + r",\s*//\s*frameCount", header).group(1))
    static_max = num(re.search(NUM + r",\s*//\s*staticIndexMax", header).group(1))

    def value(index, f):
        return frames[index] if index < static_max else frames[index + f]
    # entry 0 is the root translation; entry k + 1 limb k's rotation.
    yaw = value(joints[2][1], 0)
    roll = [value(joints[3][2], f) for f in range(count)]
    return hinge, yaw, roll


def scene_actor_names(scene_dir):
    """Every actor in the main layer's rooms and transition actor list."""
    names = set()
    for f in sorted(scene_dir.glob("*ActorEntryList.inc.c")):     # rooms' and TransitionActorEntryList
        if "AltHeaders" not in f.name:
            names.update(re.findall(r"(ACTOR_\w+)", read_inc(f)))
    return names


def parse_dungeon_actors(scene_dir):
    """The main layer's actors the dungeon module handles:
    (room, kind, x, y, z, rot x, y, z, params)."""
    out = []
    for f in sorted(scene_dir.glob("*_room_*_ActorEntryList.inc.c")):
        if "AltHeaders" in f.name:
            continue
        room = int(re.search(r"_room_(\d+)_", f.name).group(1))
        for m in re.finditer(r"(ACTOR_\w+),\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM +
                             r"\s*\},\s*//\s*pos\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM +
                             r"\s*\},\s*//\s*rot\s*" + NUM + r"\s*(?:/\*[^*]*\*/)?\s*,\s*//\s*params", read_inc(f)):
            kind = DUNGEON_ACTORS.get(m.group(1))
            if kind is not None:
                out.append((room, kind) + tuple(num(g) for g in m.groups()[1:7]) + (num(m.group(8)) & 0xFFFF,))
        # ObjSwitch params are written as OBJSWITCH_PARAMS(...) /* 0x.... */.
        for m in re.finditer(r"ACTOR_OBJ_SWITCH,\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM +
                             r"\s*\},\s*//\s*pos\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM +
                             r"\s*\},\s*//\s*rot\s*OBJSWITCH_\w*\([^)]*\)\s*/\*\s*(0x[0-9A-Fa-f]+)\s*\*/", read_inc(f)):
            out.append((room, DUNGEON_ACTORS["ACTOR_OBJ_SWITCH"]) + tuple(num(g) for g in m.groups()[:6]) +
                       (num(m.group(7)) & 0xFFFF,))
    return out


CLUSTER_SIZE = 800  # world units per cluster cell in x and z (child Link is ~45 tall)
DECAL_LIFT = 3      # world units the paths are raised off the ground (see lift_decals)

# What each scene's draw config (z_scene_table.c) puts in the segments its
# display lists call or load from: "scroll" segments scroll the render tile
# (SceneBatch.scroll: 1 fast, 10 a frame; 2 slow, 1 a frame), "env" ones set
# the environment colour to grey 128 with the given alpha, "tex" ones are a
# texture, and "xlu_env" is the environment alpha set for the translucent
# pass as a whole.
SCENE_SEGMENTS = {
    # Scene_DrawConfigKokiriForest: fast and slow water, and two alphas.
    "spot04": {"scroll": {0x08: 1, 0x09: 2}, "env": {0x0A: 128, 0x0B: 50}},
    # Scene_DrawConfigDekuTree: 0x09 scrolls slowly (the water), the
    # translucent pass has environment (128, 128, 128, 128), and 0x08 is the
    # entrance texture (the daytime one).
    "ydan": {"scroll": {0x09: 2}, "tex": {0x08: "gDekuTreeDayEntranceTex"}, "xlu_env": 128},
    # Scene_DrawConfigDekuTreeBoss: 0x08 scrolls slowly.
    "ydan_boss": {"scroll": {0x08: 2}, "xlu_env": 128},
}


def prop_for(actor, params):
    """Static props: (display lists, scale, collider (radius, height) or None).
    From the actors' Init/Draw functions and collider data in the decompilation."""
    bush = (["gFieldBushDL"], 0.4, (12, 44))             # En_Kusa / Obj_Hana
    rock = (["gFieldKakeraDL"], 0.1, (10, 18))           # En_Ishi small / Obj_Hana
    if actor == "ACTOR_EN_KUSA":
        return bush if params & 3 == 0 else None
    if actor == "ACTOR_EN_ISHI":
        return rock if params & 1 == 0 else (["gSilverRockDL"], 0.4, (55, 70))
    if actor == "ACTOR_OBJ_HANA":
        return [(["gHanaDL"], 0.01, None), rock, bush, None][params & 3]
    if actor == "ACTOR_EN_KANBAN":
        return (["object_kanban_DL_000C30", "gSignRectangularDL"], 0.01, (20, 50))
    if actor == "ACTOR_EN_A_OBJ":                         # z_en_a_keep.c sDLists
        t = params & 0xFF
        return {7: (["gGrassBladesDL"], 0.01, None), 8: (["gTreeStumpDL"], 0.01, (25, 60)),
                9: (["gSignRectangularDL"], 0.01, (25, 60)),
                10: (["gSignDirectionalDL"], 0.01, (25, 60))}.get(t)
    if actor == "ACTOR_EN_GS":
        return (["gGossipStoneMaterialDL", "gGossipStoneDL"], 0.1, (21, 48))
    return None


def actor_xform(pos, rot, scale):
    """Matrix_SetTranslateRotateYXZ(pos, rot) then Matrix_Scale(scale), for
    positions; normals get the rotation only."""
    k = math.pi / 32768.0
    cy, sy = math.cos(rot[1] * k), math.sin(rot[1] * k)
    cx, sx = math.cos(rot[0] * k), math.sin(rot[0] * k)
    cz, sz = math.cos(rot[2] * k), math.sin(rot[2] * k)

    def rotate(x, y, z):
        x, y = x * cz - y * sz, x * sz + y * cz          # Rz
        y, z = y * cx - z * sx, y * sx + z * cx          # Rx
        x, z = x * cy + z * sy, -x * sy + z * cy         # Ry
        return x, y, z

    def xf(x, y, z, a, b, c, lit):
        rx, ry, rz = rotate(x * scale, y * scale, z * scale)
        p = (int(round(pos[0] + rx)), int(round(pos[1] + ry)), int(round(pos[2] + rz)))
        if lit:
            na, nb, nc = (v - 256 if v > 127 else v for v in (a, b, c))
            na, nb, nc = rotate(na, nb, nc)
            return p, tuple(int(round(max(-127, min(127, v)))) & 0xFF for v in (na, nb, nc))
        return p, (a, b, c)
    return xf


def split_into_clusters(batches):
    """Group a chunk's triangles by the grid cell of their centroid. Each
    cluster keeps the batch (material) order and gets a tight bounding sphere
    computed from its own vertices. Returns [(centre, radius, batches)]."""
    cells = {}
    for b in batches:
        vs = b["verts"]
        for k in range(0, len(vs), 3):
            tri = vs[k:k + 3]
            key = tuple(int(math.floor(sum(v["pos"][a] for v in tri) / 3.0 / CLUSTER_SIZE)) for a in (0, 2))
            parts = cells.setdefault(key, {})
            # Merge batches with identical materials within a cluster.
            mkey = (b["tex"], b["flags"], b["kind"], b["cull"], b["lit"], b["rgb"], b["scroll"])
            if mkey not in parts:
                nb = dict(b)
                nb["verts"] = []
                nb["alphas"] = []
                parts[mkey] = nb
            parts[mkey]["verts"].extend(tri)
            parts[mkey]["alphas"].extend(b["alphas"][k:k + 3])
    out = []
    for key in sorted(cells):
        parts = list(cells[key].values())
        pts = [v["pos"] for nb in parts for v in nb["verts"]]
        lo = [min(p[a] for p in pts) for a in range(3)]
        hi = [max(p[a] for p in pts) for a in range(3)]
        centre = tuple((lo[a] + hi[a]) // 2 for a in range(3))
        radius = int(math.ceil(max(math.sqrt(sum((p[a] - centre[a]) ** 2 for a in range(3))) for p in pts))) + 1
        out.append((centre, radius, parts))
    return out


def parse_collision(scene_dir, base=None):
    """A scene's collision mesh, or with `base` an object's (base + "VtxList"...)."""
    if base is None:
        col_file = sorted(scene_dir.glob("*_Col.inc.c"))[0]
        base = col_file.name[:-len("Col.inc.c")]
    vtx = [tuple(num(g) for g in m.groups()) for m in re.finditer(
        r"\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\}", read_inc(scene_dir / (base + "VtxList.inc.c")))]
    polys = []
    text = read_inc(scene_dir / (base + "PolyList.inc.c"))
    # The vertex flags may be numbers or COLPOLY_IGNORE_* names.
    pat = (r"(\d+),\s*//\s*type\s*\{\s*COLPOLY_VTX\((\d+),\s*([^)]*)\),\s*//\s*0\s*COLPOLY_VTX\((\d+),\s*([^)]*)\),"
           r"\s*//\s*1\s*COLPOLY_VTX\((\d+),\s*([^)]*)\),\s*//\s*2\s*\},\s*//\s*vtxData\s*\{\s*"
           r"COLPOLY_SNORMAL\(([-\d.]+)\),\s*//\s*x\s*COLPOLY_SNORMAL\(([-\d.]+)\),\s*//\s*y\s*"
           r"COLPOLY_SNORMAL\(([-\d.]+)\),\s*//\s*z\s*\},\s*//\s*normal\s*" + NUM + r",\s*//\s*dist")

    def ignores_entity(flags):
        flags = flags.strip()
        if re.fullmatch(r"-?(0x[0-9A-Fa-f]+|\d+)", flags):
            return bool(int(flags, 0) & 2)
        return "IGNORE_ENTITY" in flags

    matched = 0
    for m in re.finditer(pat, text):
        g = m.groups()
        matched += 1
        if ignores_entity(g[2]):  # COLPOLY_IGNORE_ENTITY: actors pass through it
            continue
        n = tuple(float(x) for x in g[7:10])
        polys.append({"v": (int(g[1]), int(g[3]), int(g[5])), "n": n, "type": int(g[0]),
                      "nocam": "IGNORE_CAMERA" in g[2] or (g[2].strip().isdigit() and int(g[2]) & 1),
                      "ns": tuple(int(x * 32767) for x in n), "dist": num(g[10])})
    count = len(re.findall(r"//\s*type", text))
    if matched != count:
        raise SystemExit("collision: parsed %d of %d polygons" % (matched, count))
    # Wall type of each surface type (SURFACETYPE0's WALL_TYPE_n): 2 = ladder,
    # 4 = climbable (vines), others as in D_80119D90.
    surface_text = read_inc(scene_dir / (base + "SurfaceTypes.inc.c"))
    wall_types = [int(w) for w in re.findall(r"SURFACETYPE0\([^)]*?WALL_TYPE_(\d+)", surface_text, re.S)]
    # Exit index (1-based into the scene's exit list; 0 = none).
    exit_index = [int(e) for e in re.findall(
        r"SURFACETYPE0\(\s*/\*\s*bgCamIndex\s*\*/\s*-?\d+,\s*/\*\s*exitIndex\s*\*/\s*(\d+)", surface_text)]
    if len(exit_index) != len(wall_types):
        raise SystemExit("surface types: %d exit indices for %d wall types" % (len(exit_index), len(wall_types)))
    for poly in polys:
        poly["wall"] = wall_types[poly["type"]] if poly["type"] < len(wall_types) else 0
        poly["exit"] = exit_index[poly["type"]] if poly["type"] < len(exit_index) else 0
    return vtx, polys, count


def parse_waterboxes(scene_dir):
    """The scene's water boxes (WaterBox): x min, surface y, z min, x length,
    z length. Disabled ones are dropped."""
    files = sorted(scene_dir.glob("*_WaterBoxes.inc.c"))
    if not files:
        return []
    text = read_inc(files[0])
    pat = (NUM + r",\s*//\s*xMin\s*" + NUM + r",\s*//\s*ySurface\s*" + NUM + r",\s*//\s*zMin\s*" +
           NUM + r",\s*//\s*xLength\s*" + NUM + r",\s*//\s*zLength\s*(WATERBOX_PROPERTIES\([^)]*\)|"
           r"-?(?:0x[0-9A-Fa-f]+|\d+))")
    found = list(re.finditer(pat, text))
    if len(found) != len(re.findall(r"//\s*xMin", text)):
        raise SystemExit("%s: could not parse every water box" % files[0])
    boxes = []
    for m in found:
        g = m.groups()
        props = g[5]
        if props.startswith("WATERBOX"):
            disabled = re.search(r"isDisabled\s*\*/\s*true", props) is not None
        else:
            disabled = bool(num(props) & (1 << 19))
        if not disabled:
            boxes.append(tuple(num(v) for v in g[:5]))
    return boxes


def rows(vals, per=24, fmt="%d"):
    return "\n".join("    " + ", ".join(fmt % x for x in vals[k:k + per]) + "," for k in range(0, len(vals), per))


def poly_box(vtx, poly):
    """Bounding box of a collision polygon: min x, y, z, max x, y, z."""
    pts = [vtx[j] for j in poly["v"]]
    return tuple(min(q[i] for q in pts) for i in range(3)) + tuple(max(q[i] for q in pts) for i in range(3))


def collision_grid(vtx, polys):
    """2D grid over x/z: (min x, min z, width, height, cell starts, polygon list)."""
    xs = [v[0] for v in vtx]
    zs = [v[2] for v in vtx]
    minx, minz = min(xs) - 1, min(zs) - 1
    gw = ((max(xs) - minx) >> GRID_SHIFT) + 1
    gh = ((max(zs) - minz) >> GRID_SHIFT) + 1
    cells = [[] for _ in range(gw * gh)]
    for i, poly in enumerate(polys):
        px = [vtx[j][0] for j in poly["v"]]
        pz = [vtx[j][2] for j in poly["v"]]
        for gz in range((min(pz) - minz) >> GRID_SHIFT, ((max(pz) - minz) >> GRID_SHIFT) + 1):
            for gx in range((min(px) - minx) >> GRID_SHIFT, ((max(px) - minx) >> GRID_SHIFT) + 1):
                cells[gz * gw + gx].append(i)
    starts, flat = [], []
    for c in cells:
        starts.append(len(flat))
        flat.extend(c)
    starts.append(len(flat))
    if len(flat) > 65535 or len(polys) > 65535 or len(vtx) > 65535:
        raise SystemExit("collision grid too large for u16 indices")
    return minx, minz, gw, gh, starts, flat


def write_scene_file(path, conv, sc):
    """A 3D scene's meshes, textures and collision as one little-endian file
    (layout: SceneFileHeader in scene.c). Returns (bytes, texture VRAM bytes,
    palette bytes)."""
    vtx, polys, _ = sc["col"]
    minx, minz, gw, gh, starts, flat = collision_grid(vtx, polys)
    palettes, pal_index = [], {}

    def palette_id(colors):
        key = tuple(colors)
        if key not in pal_index:
            pal_index[key] = len(palettes)
            palettes.append(key)
        return pal_index[key]
    ramp = [(g << 10) | (g << 5) | g for g in (round(i * 31 / 7) for i in range(8))]
    # Rooms each texture is drawn in: the game keeps textures with their
    # room, and so does the DS (only the shown rooms' are in VRAM).
    rooms_of = [0] * len(conv.texture_data)
    for c in conv.chunks:
        for b in conv.batches[c["first"]:c["first"] + c["count"]]:
            if b["tex"] >= 0:
                rooms_of[b["tex"]] |= 1 << c["room"]
    textures = []
    for t in conv.texture_data:
        if t["fmt"] == FMT_DIRECT:
            data, pal = struct.pack("<%dH" % len(t["words"]), *t["words"]), -1
        elif t["fmt"] == FMT_A5I3:
            data, pal = bytes(t["bytes"]), palette_id(t.get("palette", ramp))
        else:
            data, pal = bytes(t["bytes"]), palette_id(t["palette"])
        textures.append((data, t["w"], t["h"], t["fmt"], t["color0"], pal))

    verts, batches, first = bytearray(), bytearray(), 0
    for b in conv.batches:
        for v in b["verts"]:
            verts += struct.pack("<8h", v["pos"][0], v["pos"][1], v["pos"][2], to_t16(v["u"]), to_t16(v["v"]),
                                 v["c"][0], v["c"][1], v["c"][2])
        alpha = sum(b["alphas"]) / len(b["alphas"]) if b["alphas"] else 1.0
        a31 = 31 if b["kind"] in (KIND_OPAQUE, KIND_CUTOUT) else max(1, min(30, round(alpha * 31)))
        flags = b["flags"]
        if b["tex"] >= 0 and conv.texture_data[b["tex"]]["color0"]:
            flags |= DS_COLOR0_TRANSPARENT
        if first + len(b["verts"]) > 65535:
            raise SystemExit("too many vertices for u16 batch offsets")
        batches += struct.pack("<hxxIBBBBBBBxHHBxxx", b["tex"], flags, b["kind"], b["cull"], 1 if b["lit"] else 0,
                               a31, b["rgb"][0], b["rgb"][1], b["rgb"][2], first, len(b["verts"]), b["scroll"])
        first += len(b["verts"])
    chunks = b"".join(struct.pack("<4hHHBx", *(c["c"] + (c["r"], c["first"], c["count"], c["room"])))
                      for c in conv.chunks)
    col_vtx = b"".join(struct.pack("<3h", *v) for v in vtx)
    col_polys = b"".join(struct.pack("<3H3hhBBBx6h", *(poly["v"] + poly["ns"] + (
        poly["dist"], poly["wall"], 1 if poly["nocam"] else 0, poly["exit"]) + poly_box(vtx, poly))) for poly in polys)

    meshes = sc.get("meshes", [])
    mesh_data = []
    for mvtx, mpolys in meshes:
        mesh_data.append((len(mvtx), len(mpolys), b"".join(struct.pack("<3h", *v) for v in mvtx),
                          b"".join(struct.pack("<3H3hhBBBx6h", *(q["v"] + q["ns"] + (
                              q["dist"], q["wall"], 1 if q["nocam"] else 0, 0) + poly_box(mvtx, q))) for q in mpolys)))
    HEADER = "<4sHHHHHHIIIIIhhHHBBH9I2I"
    out = bytearray(struct.calcsize(HEADER))

    def section(data):
        while len(out) % 4:
            out.append(0)
        pos = len(out)
        out.extend(data)
        return pos
    tex_table_at = section(bytes(16 * len(textures)))
    pal_table_at = section(bytes(8 * len(palettes)))
    offsets = [tex_table_at, pal_table_at, section(verts), section(batches), section(chunks), section(col_vtx),
               section(col_polys), section(struct.pack("<%dH" % len(starts), *starts)),
               section(struct.pack("<%dH" % len(flat), *flat))]
    mesh_table_at = section(bytes(12 * len(mesh_data)))
    for i, (nv, np_, vb, pb) in enumerate(mesh_data):
        struct.pack_into("<HHII", out, mesh_table_at + 12 * i, nv, np_, section(vb), section(pb))
    for i, pal in enumerate(palettes):
        at = section(struct.pack("<%dH" % len(pal), *pal))
        struct.pack_into("<IHxx", out, pal_table_at + 8 * i, at, len(pal))
    for i, (data, w, h, fmt, color0, pal) in enumerate(textures):
        at = section(data)
        struct.pack_into("<IHHBBhHxx", out, tex_table_at + 16 * i, at, w, h, fmt, color0, pal, rooms_of[i])
    model_first = sc.get("model_first", len(conv.chunks))
    rooms = max([c["room"] for c in conv.chunks if c["room"] != MODEL_ROOM] or [0]) + 1
    if rooms > MODEL_ROOM:
        raise SystemExit("too many rooms for the texture room masks")
    struct.pack_into(HEADER, out, 0, b"OSC2", len(textures), len(palettes), len(conv.batches), len(conv.chunks),
                     len(vtx), rooms, first, first // 3, len(polys), len(starts), len(flat), minx, minz, gw, gh,
                     GRID_SHIFT, len(conv.chunks) - model_first, model_first, *offsets, mesh_table_at, len(mesh_data))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(out))
    vram = sum(int(t["w"] * t["h"] * TEXEL_BYTES[t["fmt"]]) for t in conv.texture_data)
    return len(out), vram, sum(len(p) * 2 for p in palettes)


def words(data):
    data = bytes(data) + b"\0" * (-len(data) % 4)
    return list(struct.unpack("<%dI" % (len(data) // 4), data))


def scene_section(k, sc):
    """Collision, spawns, exits and (pre-rendered) background of scene k.
    Returns (arrays text, SceneDef initialiser, stats)."""
    vtx, polys, poly_total = sc["col"]
    minx, minz, gw, gh, starts, flat = collision_grid(vtx, polys)
    in_file = "render" in sc      # a 3D scene: its collision is in its NitroFS file
    pp = ["    {{%d, %d, %d}, %d, %d, %d, %d, %d, %d, %d, 0, {%d, %d, %d}, {%d, %d, %d}}," % (
        poly["v"] + poly["ns"] + (poly["dist"], poly["wall"], 1 if poly["nocam"] else 0, poly["exit"]) +
        poly_box(vtx, poly)) for poly in polys]
    cyl = sc["cylinders"]
    pre = "s%d_" % k
    text = "// ---- Scene %d: %s ----\n" % (k, sc["name"])
    if not in_file:
        text += """// Collision: %d of %d polygons (entity-passable ones dropped).
static const s16 %scol_vtx[%d][3] = {
%s
};
static const SceneColPoly %scol_polys[%d] = {
    // vertex indices, normal (x32767), plane distance, wall type (2 ladder, 4 vines), ignored by camera, exit
%s
};
static const u16 %sgrid_start[%d] = {
%s
};
static const u16 %sgrid_polys[%d] = {
%s
};
""" % (len(polys), poly_total, pre, len(vtx), "\n".join("    {%d, %d, %d}," % v for v in vtx),
           pre, len(polys), "\n".join(pp), pre, len(starts), rows(starts), pre, max(1, len(flat)), rows(flat or [0]))
    trans = sc.get("transitions", [])
    acts = sc.get("actors", [])
    text += """// Static props' collision cylinders: x, y, z, radius, height.
static const s16 %scylinders[%d][5] = {
%s
};
static const SceneSpawn %sspawns[%d] = {
    // x, y, z, yaw, start mode (13 idle, 14/15 walk in), room
%s
};
static const SceneActor %sactors[%d] = {
    // room, kind (0 torch, 1 web, 2 Deku Tree mouth, 3 chest, 4 switch, 5 falling platform,
    // 6 BgYdanHasi, 7 BgYdanMaruta, 8 push block, 9 push block spawner), x, y, z, rot x, y, z, params
%s
};
static const SceneTransition %stransitions[%d] = {
    // front room, back room, kind (0 sliding door, 1 room boundary, 2 door), x, y, z, yaw, params
%s
};
static const SceneExit %sexits[%d] = {
    // target scene, spawn (-1: a scene that is not converted)
%s
};
static const SceneWaterBox %swater[%d] = {
    // x min, surface y, z min, x length, z length
%s
};
""" % (pre, max(1, len(cyl)), "\n".join("    {%d, %d, %d, %d, %d}," % c for c in cyl) or "    {0, 0, 0, 0, 0},",
       pre, len(sc["spawns"]), "\n".join("    {%d, %d, %d, %d, %d, %d}," % sp for sp in sc["spawns"]),
       pre, max(1, len(acts)), "\n".join("    {%d, %d, %d, %d, %d, %d, %d, %d, 0x%04X}," % a for a in acts)
       or "    {0, 0, 0, 0, 0, 0, 0, 0, 0},",
       pre, max(1, len(trans)), "\n".join("    {{%d, %d}, %d, %d, %d, %d, %d, 0x%04X}," % t for t in trans)
       or "    {{0, 0}, 0, 0, 0, 0, 0, 0},",
       pre, max(1, len(sc["exits"])),
       "\n".join("    {%d, %d}, // %s" % e for e in sc["exits"]) or "    {-1, 0},",
       pre, max(1, len(sc["water"])),
       "\n".join("    {%d, %d, %d, %d, %d}," % w for w in sc["water"]) or "    {0, 0, 0, 0, 0},")
    stats = {"grid": (gw, gh), "entries": len(flat)}
    bg = sc.get("bg")
    if bg:
        color = scene_tools.lz77_compress(struct.pack("<%dH" % len(bg["color"]), *bg["color"]))
        depth = scene_tools.lz77_compress(struct.pack("<%dH" % len(bg["depth"]), *bg["depth"]))
        if scene_tools.lz77_decompress(depth) != struct.pack("<%dH" % len(bg["depth"]), *bg["depth"]):
            raise SystemExit("LZ77 round trip failed")
        text += """// Background (rear plane): RGB555 colour and Z-buffer depth, 256x192, LZ77.
static const u32 %sbg_color[%d] = {
%s
};
static const u32 %sbg_depth[%d] = {
%s
};
""" % (pre, len(color) // 4, rows(words(color), 8, "0x%08X"), pre, len(depth) // 4, rows(words(depth), 8, "0x%08X"))
        stats["bg_bytes"] = len(color) + len(depth)
    light = sc["light"]
    cam = ""
    if bg:
        cam = (", .bg_color = %sbg_color, .bg_depth = %sbg_depth,\n      .cam_eye = {%.2ff, %.2ff, %.2ff}, "
               ".cam_at = {%.2ff, %.2ff, %.2ff}, .cam_fovy = %.2ff") % ((pre, pre) + tuple(bg["eye"]) + tuple(bg["at"]) +
                                                                       (bg["fovy"],))
    if in_file:
        col = "{ 0, 0, 0, 0, 0, 0, 0, 0, 0, %scylinders, %d }" % (pre, len(cyl))
    else:
        col = "{ %scol_vtx, %scol_polys, %sgrid_start, %sgrid_polys, %d, %d, %d, %d, %d, %scylinders, %d }" % (
            pre, pre, pre, pre, minx, minz, GRID_SHIFT, gw, gh, pre, len(cyl))
    init = """    { .name = "%s", .prerendered = %d, .file = %s,
      .transitions = %stransitions, .transition_count = %d, .room_culling = %d,
      .actors = %sactors, .actor_count = %d,
      .col = %s,
      .spawns = %sspawns, .spawn_count = %d, .exits = %sexits, .exit_count = %d,
      .water = %swater, .water_count = %d,
      .ambient = {%d, %d, %d}, .light1_dir = {%d, %d, %d}, .light1_color = {%d, %d, %d},
      .light2_dir = {%d, %d, %d}, .light2_color = {%d, %d, %d}, .fog = {%d, %d, %d}%s },""" % (
        sc["name"], 1 if bg else 0, '"scenes/%s.bin"' % sc["name"] if in_file else "NULL",
        pre, len(trans), 1 if sc.get("room_culling") else 0, pre, len(acts), col,
        pre, len(sc["spawns"]), pre, len(sc["exits"]), pre, len(sc["water"]),
        *light["ambient"], *light["l1dir"], *light["l1col"], *light["l2dir"], *light["l2col"], *light["fog"], cam)
    return text, init, stats


def write_header(path, scenes, root):
    sections, inits, stats = [], [], []
    hinge, lid_yaw, lid_roll = chest_lid(root)
    for k, sc in enumerate(scenes):
        text, init, st = scene_section(k, sc)
        sections.append(text)
        inits.append(init)
        stats.append(st)
    text = """// GENERATED by scripts/convert_scene.py from a local ZeldaRET extraction (%s).
// Contains Nintendo game data: DO NOT COMMIT OR DISTRIBUTE.
#ifndef SCENE_MODEL_H
#define SCENE_MODEL_H

#define SCENE_COUNT %d
// Pre-rendered scenes' projection (DS units); the rear-plane depth was
// computed with exactly these values.
#define SCENE_PRERENDER_NEAR %.4ff
#define SCENE_PRERENDER_FAR %.4ff

// EnBox's lid (child Link's opening, gTreasureChestAnim_000128): the hinge in
// model units, the hinge limb's yaw, and its roll on each frame.
static const s16 scene_chest_hinge_[3] = { %d, %d, %d };
#define SCENE_CHEST_LID_YAW %d
#define SCENE_CHEST_LID_FRAMES %d
static const s16 scene_chest_lid[SCENE_CHEST_LID_FRAMES] = {
%s
};

%s
static const SceneDef scene_defs[SCENE_COUNT] = {
%s
};

#endif
""" % (", ".join(sc["name"] for sc in scenes), len(scenes), PRERENDER_NEAR, PRERENDER_FAR,
       hinge[0], hinge[1], hinge[2], lid_yaw, len(lid_roll), rows([(r + 32768) % 65536 - 32768 for r in lid_roll]),
       "\n".join(sections), "\n".join(inits))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    return stats


def scene_file(scene_dir, suffix):
    files = [f for f in sorted(scene_dir.glob("*_scene_*_" + suffix + ".inc.c")) if "AltHeaders" not in f.name]
    if not files:
        raise SystemExit("%s: no %s" % (scene_dir.name, suffix))
    return files[0]


def parse_spawns(scene_dir):
    """Spawn list entries -> (x, y, z, yaw, start mode) of their player entries."""
    entries = []
    for m in re.finditer(r"\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*pos\s*\{\s*" + NUM +
                         r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*rot\s*" + NUM + r",\s*//\s*params",
                         read_inc(scene_file(scene_dir, "PlayerEntryList"))):
        g = [num(v) for v in m.groups()]
        # Player params: start mode in bits 8-11 (PLAYER_START_MODE_*).
        entries.append((g[0], g[1], g[2], g[4], (g[6] >> 8) & 0xF))
    spawns = []
    for m in re.finditer(r"(\d+),\s*//\s*playerEntryIndex\s*(\d+),\s*//\s*room",
                         read_inc(scene_file(scene_dir, "SpawnList"))):
        spawns.append(entries[int(m.group(1))] + (int(m.group(2)),))
    if not spawns:
        spawns = [entries[0] + (0,)]
    return spawns


def parse_transitions(scene_dir):
    """Transition actors (doors and room boundaries between two rooms):
    (front room, back room, kind, x, y, z, yaw, params)."""
    files = [f for f in sorted(scene_dir.glob("*_scene_*_TransitionActorEntryList.inc.c")) if "AltHeaders" not in f.name]
    if not files:
        return []
    out = []
    for m in re.finditer(r"\{\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*\{\s*" + NUM + r",\s*" + NUM +
                         r"\s*\},\s*\},\s*//\s*sides\s*(ACTOR_\w+),\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM +
                         r"\s*\},\s*//\s*pos\s*" + NUM + r",\s*//\s*rotY\s*" + NUM + r",\s*//\s*params",
                         read_inc(files[0])):
        g = m.groups()
        kind = TRANSITION_KINDS.get(g[4])
        if kind is None:
            continue
        out.append((num(g[0]), num(g[2]), kind, num(g[5]), num(g[6]), num(g[7]), num(g[8]), num(g[9]) & 0xFFFF))
    return out


def parse_light(scene_dir):
    groups = re.split(r"\}\s*,\s*//\s*\d+\s*\n", read_inc(scene_file(scene_dir, "EnvLightSettingsList")))
    settings = [g for g in groups if "ambientColor" in g]
    text = settings[min(DAY_LIGHT_SETTING, len(settings) - 1)]

    def triple(label):
        mm = re.search(r"\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*" + label, text)
        return tuple(num(g) for g in mm.groups())
    return {"ambient": triple("ambientColor"), "l1dir": triple("light1Dir"), "l1col": triple("light1Color"),
            "l2dir": triple("light2Dir"), "l2col": triple("light2Color"), "fog": triple("fogColor")}


def parse_exits(scene_dir, scene_list):
    """Exit list -> [(scene index in scene_list or -1, spawn)]."""
    out = []
    for name in re.findall(r"(ENTR_\w+)", read_inc(scene_file(scene_dir, "ExitList"))):
        m = re.fullmatch(r"ENTR_(.+?)_(\d+)(?:_\d+)?", name)
        folder = ENTRANCE_SCENES.get(m.group(1)) if m else None
        target = scene_list.index(folder) if folder in scene_list else -1
        out.append((target, int(m.group(2)) if m and target >= 0 else 0, name))
    return out


def is_prerendered(scene_dir):
    return any(scene_dir.glob("*_room_*_RoomShapeImageSingle.inc.c"))


def fixed_camera(scene_dir):
    """The scene's CAM_SET_PREREND_FIXED camera (Camera_Fixed3): eye, at, fovy."""
    cams = read_inc(scene_file(scene_dir, "BgCamList"))
    data = read_inc(sorted(scene_dir.glob("*_BgCamFuncData.inc.c"))[0])
    triples = [tuple(num(v) for v in m.groups()) for m in re.finditer(
        NUM + r",\s*//\s*x\s*" + NUM + r",\s*//\s*y\s*" + NUM + r",\s*//\s*z", data)]
    for m in re.finditer(r"(CAM_SET_\w+),\s*//\s*setting\s*" + NUM + r",\s*//\s*count\s*&\w+\[(\d+)\]", cams):
        if m.group(1) == "CAM_SET_PREREND_FIXED":
            k = int(m.group(3))
            pos, rot, extra = triples[k], triples[k + 1], triples[k + 2]
            fov = extra[0]
            if fov == -1:
                fov = 6000
            if fov <= 360:
                fov *= 100
            # at = eye + VecGeo(r 150, yaw rot.y, pitch -rot.x)
            pitch = -rot[0] * math.pi / 32768
            yaw = rot[1] * math.pi / 32768
            at = (pos[0] + 150 * math.cos(pitch) * math.sin(yaw), pos[1] + 150 * math.sin(pitch),
                  pos[2] + 150 * math.cos(pitch) * math.cos(yaw))
            return pos, at, fov / 100.0
    raise SystemExit("%s: no fixed pre-rendered camera" % scene_dir.name)


def convert_prerendered(root, scene_dir, rooms):
    """Background colour (RGB555 + opaque bit) and rear-plane depth, 256x192."""
    if len(rooms) != 1:
        raise SystemExit("%s: pre-rendered scenes with several rooms are not supported" % scene_dir.name)
    room = rooms[0]
    shape = read_inc(sorted(scene_dir.glob(room + "_*_RoomShapeImageSingle.inc.c"))[0])
    entry = read_inc(sorted(scene_dir.glob(room + "_*_RoomShapeImageSingle_*_RoomShapeDListsEntry.inc.c"))[0])
    opa = re.search(r"(\w+),\s*//\s*opa", entry).group(1)
    width = num(re.search(NUM + r",\s*//\s*width", shape).group(1))
    height = num(re.search(NUM + r",\s*//\s*height", shape).group(1))
    jpg = sorted(scene_dir.glob(room + "_*_JFIF.jpg"))[0]
    w, h, px = scene_tools.decode_jpeg(jpg.read_bytes())
    if (w, h) != (width, height):
        raise SystemExit("%s: background is %dx%d, room shape says %dx%d" % (scene_dir.name, w, h, width, height))
    # Scale to 256x192 (bilinear; both are 4:3).
    color = []
    for y in range(192):
        sy = min(h - 1.001, max(0.0, (y + 0.5) * h / 192 - 0.5))
        y0 = int(sy)
        fy = sy - y0
        for x in range(256):
            sx = min(w - 1.001, max(0.0, (x + 0.5) * w / 256 - 0.5))
            x0 = int(sx)
            fx = sx - x0
            c = [0.0, 0.0, 0.0]
            for (xx, yy, wt) in ((x0, y0, (1 - fx) * (1 - fy)), (x0 + 1, y0, fx * (1 - fy)),
                                 (x0, y0 + 1, (1 - fx) * fy), (x0 + 1, y0 + 1, fx * fy)):
                p = px[yy * w + xx]
                for i in range(3):
                    c[i] += p[i] * wt
            r, g, b = (min(31, int(v / 255.0 * 31 + 0.5)) for v in c)
            color.append(0x8000 | (b << 10) | (g << 5) | r)
    # Depth: the opaque display list is depth-only geometry in world space.
    stamp = SceneConverter(root, scene_dir)
    tris = []
    for batch in stamp.convert_dl(opa, False):
        vs = [v["pos"] for v in batch["verts"]]
        tris.extend(vs[i:i + 3] for i in range(0, len(vs) - 2, 3))
    eye, at, fovy = fixed_camera(scene_dir)
    depth = scene_tools.render_depth(tris, eye, at, fovy, OOT_TO_DS, PRERENDER_NEAR, PRERENDER_FAR,
                                     PRERENDER_BIAS * OOT_TO_DS)
    return {"color": color, "depth": depth, "eye": eye, "at": at, "fovy": fovy, "tris": len(tris),
            "covered": sum(1 for d in depth if d < 0x7FFF)}


def alignment_score(color, depth, shift=0):
    """How strongly the background's edges coincide with the depth map's
    silhouette edges (shifted by `shift` pixels); used to check the camera."""
    def lum(i):
        c = color[i]
        return (c & 31) + ((c >> 5) & 31) * 2 + ((c >> 10) & 31)
    edge_sum, n = 0.0, 0
    for y in range(8, 183):
        for x in range(8, 247):
            i = y * 256 + x
            if abs(depth[i] - depth[i + 1]) > 200 or abs(depth[i] - depth[i + 256]) > 200:
                j = i + shift
                edge_sum += abs(lum(j) - lum(j + 1)) + abs(lum(j) - lum(j + 256))
                n += 1
    return edge_sum / max(1, n)


def write_preview(path, conv, spawn, size=320):
    """Top-down render of the scene (flat shaded by texture average x colour)."""
    allv = [v["pos"] for b in conv.batches for v in b["verts"]]
    minx = min(p[0] for p in allv); maxx = max(p[0] for p in allv)
    minz = min(p[2] for p in allv); maxz = max(p[2] for p in allv)
    span = max(maxx - minx, maxz - minz)
    W = H = size
    img = bytearray(b"\x30\x30\x40" * (W * H))
    zbuf = [-1e18] * (W * H)
    avg = {}
    for i, t in enumerate(conv.texture_data):
        px = t["pixels"]
        avg[i] = tuple(sum(p[k] for p in px) / len(px) / 255.0 for k in range(3))
    for b in conv.batches:
        tc = avg.get(b["tex"], (1.0, 1.0, 1.0))
        vs = b["verts"]
        for k in range(0, len(vs), 3):
            tri = vs[k:k + 3]
            col = [0.0, 0.0, 0.0]
            for v in tri:
                c = (1.0, 1.0, 1.0) if b["lit"] else tuple(x / 255.0 for x in v["c"])
                for j in range(3):
                    col[j] += c[j] * tc[j] / 3
            sp = [((v["pos"][0] - minx) / span * (W - 1), (v["pos"][2] - minz) / span * (H - 1), v["pos"][1]) for v in tri]
            (x0, y0, z0), (x1, y1, z1), (x2, y2, z2) = sp
            den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
            if abs(den) < 1e-9:
                continue
            for py in range(max(0, int(min(y0, y1, y2))), min(H - 1, int(max(y0, y1, y2)) + 1) + 1):
                for px in range(max(0, int(min(x0, x1, x2))), min(W - 1, int(max(x0, x1, x2)) + 1) + 1):
                    l0 = ((y1 - y2) * (px + .5 - x2) + (x2 - x1) * (py + .5 - y2)) / den
                    l1 = ((y2 - y0) * (px + .5 - x2) + (x0 - x2) * (py + .5 - y2)) / den
                    l2 = 1 - l0 - l1
                    if l0 < 0 or l1 < 0 or l2 < 0:
                        continue
                    h = l0 * z0 + l1 * z1 + l2 * z2
                    if h > zbuf[py * W + px]:
                        zbuf[py * W + px] = h
                        img[(py * W + px) * 3:(py * W + px) * 3 + 3] = bytes(min(255, int(c * 255)) for c in col)
    sx = int((spawn[0] - minx) / span * (W - 1)); sz = int((spawn[2] - minz) / span * (H - 1))
    for dy in range(-3, 4):
        for dx in range(-3, 4):
            if 0 <= sx + dx < W and 0 <= sz + dy < H:
                img[((sz + dy) * W + sx + dx) * 3:((sz + dy) * W + sx + dx) * 3 + 3] = b"\xff\x20\x20"
    raw = b"".join(b"\x00" + bytes(img[y * W * 3:(y + 1) * W * 3]) for y in range(H))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0))
                          + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--scenes", default=",".join(DEFAULT_SCENES),
                    help="comma-separated scene folders; the first is where Link starts")
    ap.add_argument("--out", default="dsi-player-movement/source/scene_model.h")
    ap.add_argument("--nitrofs", default="dsi-player-movement/nitrofs",
                    help="the ROM's file system directory; 3D scenes go in its scenes/ folder")
    ap.add_argument("--preview", help="also write a top-down PNG of the 3D scene's meshes")
    args = ap.parse_args()

    root = Path(args.extracted)
    folders = args.scenes.split(",")
    scenes, first_3d = [], None
    for k, folder in enumerate(folders):
        scene_dir = root / "assets" / "scenes" / folder
        name = scene_dir.name
        room_list = [r for r in sorted(scene_dir.glob(name + "_scene_*_RoomList.inc.c")) if "AltHeaders" not in r.name][0]
        rooms = re.findall(r"ROM_FILE\((\w+)\)", read_inc(room_list))
        conv = SceneConverter(root, scene_dir)
        sc = {"name": name, "col": parse_collision(scene_dir), "spawns": parse_spawns(scene_dir),
              "light": parse_light(scene_dir), "exits": parse_exits(scene_dir, folders), "cylinders": [],
              "water": parse_waterboxes(scene_dir), "transitions": parse_transitions(scene_dir),
              "room_culling": folder.startswith("dungeons/")}
        if is_prerendered(scene_dir):
            sc["bg"] = convert_prerendered(root, scene_dir, rooms)
            print("%s: pre-rendered, fixed camera fov %.2f, %d depth triangles cover %d%% of the screen, "
                  "edge alignment %.1f (shifted 3 px: %.1f)" % (
                      name, sc["bg"]["fovy"], sc["bg"]["tris"], sc["bg"]["covered"] * 100 // (256 * 192),
                      alignment_score(sc["bg"]["color"], sc["bg"]["depth"]),
                      alignment_score(sc["bg"]["color"], sc["bg"]["depth"], 3)))
        else:
            for i, room in enumerate(rooms):
                conv.convert_room(room, i)
            present = scene_actor_names(scene_dir)
            sc["model_first"] = add_dungeon_models(conv, root, present)
            sc["meshes"] = [parse_object_collision(root, o, b, k) if needed(need, present) else ([], [])
                            for o, b, k, need in DUNGEON_COLLISION]
            sc["actors"] = parse_dungeon_actors(scene_dir)
            sc["render"] = conv
            first_3d = first_3d or sc
            sc["cylinders"] = conv.cylinders
            for w in sorted(conv.warnings):
                print("warning:", w, file=sys.stderr)
            kinds = {}
            for b in conv.batches:
                kinds[b["kind"]] = kinds.get(b["kind"], 0) + len(b["verts"]) // 3
            print("%s: %d rooms, %d chunks split into %d clusters, %d batches, %d triangles "
                  "(opaque %d, cutout %d, translucent %d, decal %d)" % (
                      name, len(rooms), conv.source_chunks, len(conv.chunks), len(conv.batches),
                      sum(kinds.values()), kinds.get(0, 0), kinds.get(1, 0), kinds.get(2, 0), kinds.get(3, 0)))
            print("  path triangles lifted off the ground: %d" % getattr(conv, "decals_lifted", 0))
            size, vram, pal = write_scene_file(Path(args.nitrofs) / "scenes" / (name + ".bin"), conv, sc)
            fmts = [t["fmt"] for t in conv.texture_data]
            print("  textures: %d (%d paletted, %d direct), %d bytes of VRAM + %d of palettes; "
                  "props: %d baked in, %d collision cylinders; scrolling batches: %d; transitions: %d" % (
                      len(fmts), fmts.count(FMT_PAL16) + fmts.count(FMT_PAL256), fmts.count(FMT_DIRECT), vram, pal,
                      conv.prop_count, len(conv.cylinders), sum(1 for b in conv.batches if b["scroll"]),
                      len(sc["transitions"])))
            print("  wrote %s (%d KiB)" % (Path(args.nitrofs) / "scenes" / (name + ".bin"), size // 1024))
        exits = sc["exits"]
        used = sorted({poly["exit"] for poly in sc["col"][1] if poly["exit"]})
        print("  collision: %d polygons of %d; spawns: %d; exits used: %s" % (
            len(sc["col"][1]), sc["col"][2], len(sc["spawns"]),
            ", ".join("%d -> %s" % (e, "%s spawn %d" % (folders[exits[e - 1][0]].split("/")[-1], exits[e - 1][1])
                                    if e <= len(exits) and exits[e - 1][0] >= 0 else "(not converted)")
                      for e in used) or "none"))
        scenes.append(sc)
    if first_3d is None:
        raise SystemExit("no 3D scene in the set")
    stats = write_header(Path(args.out), scenes, root)
    print("backgrounds: %d KiB compressed" % (sum(st.get("bg_bytes", 0) for st in stats) // 1024))
    print("wrote", args.out)
    if args.preview:
        write_preview(args.preview, first_3d["render"], first_3d["spawns"][0])
        print("wrote", args.preview)


if __name__ == "__main__":
    main()
