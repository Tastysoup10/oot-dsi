#!/usr/bin/env python3
"""Convert child Link from a local ZeldaRET extraction into a libnds C header.

Reads the assets produced by `make setup VERSION=ntsc-1.2` in zeldaret/oot
(the `extracted/<version>/` folder) and writes a header for the
dsi-player-movement prototype:

  * the 21-limb skeleton (joint positions, child/sibling links),
  * every triangle of the 18 limbs' display lists, with the limb matrix each
    vertex was loaded under (Link's mesh is skinned across limbs),
  * textures as DS direct-colour (A1BGR5) images, texture coordinates, and
    wrap/mirror modes,
  * per-material colours from the N64 colour combiner (primitive and
    environment colours), which the DS multiplies with the texture,
  * the Kokiri Sword and Deku Shield display lists that Player swaps in,
  * the player animations in DEFAULT_ANIMS.

The generated header contains Nintendo's model data. It is gitignored and
must never be committed. This script itself contains no game data.

Usage:
  python scripts/convert_link_child.py [--extracted extracted/ntsc-1.2]
      [--out dsi-player-movement/source/link_child_model.h]
      [--lod near|far] [--preview preview.png]

Standard library only (Python 3.8+).
"""
import argparse
import math
import re
import struct
import sys
import zlib
from pathlib import Path

OBJ = "assets/objects/object_link_child"
LIMB_DONE = 255
VTX_BUFFER = 32
MTX_SEGMENT = 0x0D000000
MTX_SIZE = 0x40
# Player sets segments 0x08 (eyes) and 0x09 (mouth) at runtime from the face
# index (Player_DrawImpl). These are the child textures in sEyeTextures and
# sMouthTextures order; the converter exports all of them so the DS can swap.
EYE_TEXTURES = ["gLinkChildEyes%sTex" % n for n in
                ("Open", "Half", "Closed", "Right", "Left", "Wide", "Down", "Wincing")]
MOUTH_TEXTURES = ["gLinkChildMouth%sTex" % n for n in ("Closed", "Half", "Open", "Smile")]
SEGMENT_TEXTURES = {0x08: EYE_TEXTURES[0], 0x09: MOUTH_TEXTURES[0]}
FACE_SLOTS = {0x08: 1, 0x09: 2}  # LinkBatch.face_slot: 1 = eyes, 2 = mouth
# z_player.c sets the environment colour to the tunic colour (Kokiri green).
DEFAULT_ENV = (30, 105, 27)

# DS TEXIMAGE_PARAM bits (libnds GL_TEXTURE_PARAM_ENUM).
DS_WRAP_S, DS_WRAP_T, DS_FLIP_S, DS_FLIP_T = 1 << 16, 1 << 17, 1 << 18, 1 << 19

ANIM_DIR = "assets/misc/link_animetion"
ANIM_STRIDE = 22 * 3 + 1  # root translation + 21 limb rotations + face index
# Exported animations, in the order of the LINK_ANIM_* enum in link_model.h.
DEFAULT_ANIMS = (
    "link_normal_wait", "link_normal_walk", "link_normal_run", "link_normal_landing_roll",
    # jumping and falling
    "link_normal_run_jump", "link_normal_jump", "link_normal_fall", "link_normal_landing",
    "link_normal_short_landing",
    # ledges
    "link_normal_100step_up", "link_normal_150step_up", "link_normal_250jump_start",
    "link_normal_jump_climb_hold", "link_normal_jump_climb_up",
    # ladders (child versions) and vines
    "clink_normal_climb_startA", "clink_normal_climb_upL", "clink_normal_climb_upR",
    "clink_normal_climb_endAL", "clink_normal_climb_endBR",
    "link_normal_Fclimb_startA", "link_normal_Fclimb_upL", "link_normal_Fclimb_upR",
    "link_normal_Fclimb_sideL", "link_normal_Fclimb_sideR",
    # Z-targeting with nothing targeted
    "link_normal_side_walk", "link_normal_back_walk",
    # Kokiri Sword
    "link_fighter_normal_kiru", "link_fighter_normal_kiru_end",
    "link_fighter_normal_kiru_finsh", "link_fighter_normal_kiru_finsh_end",
    # Z-targeting: side hops and the backflip, with their landings (D_80853D4C)
    "link_fighter_Lside_jump", "link_fighter_Lside_jump_end",
    "link_fighter_backturn_jump", "link_fighter_backturn_jump_end",
    "link_fighter_Rside_jump", "link_fighter_Rside_jump_end",
    # Z-targeting movement with the sword sheathed (PLAYER_ANIMTYPE_DEFAULT):
    # side walk, the side run's left/right pair, and running backwards
    "link_normal_side_walk_free", "link_normal_side_walkL_free", "link_normal_side_walkR_free",
    "link_normal_back_run", "link_normal_back_brake", "link_normal_back_brake_end",
    # Deku Shield: standing guard (PLAYER_ANIMGROUP_defense / _wait / _end for
    # PLAYER_ANIMTYPE_2), the stab from behind the shield, and the upper-body
    # guard while Z-targeting (D_808543A4 / D_808543AC)
    "link_normal_defense", "link_normal_defense_wait", "link_normal_defense_end",
    "link_normal_defense_kiru", "link_anchor_waitR2defense", "link_anchor_waitL2defense",
    # landing from a running jump before falling below the take-off height
    "link_normal_run_jump_end",
    # dropping from a ledge (func_80837B9C), and hanging after the jump-grab
    "link_normal_landing_wait", "link_normal_jump_climb_wait",
    # the side run's left/right pair with the sword or shield in hand
    # (PLAYER_ANIMGROUP_side_walkL / R for PLAYER_ANIMTYPE_1 and _2)
    "link_anchor_side_walkL", "link_anchor_side_walkR",
    # taking damage (D_808544B0: small and large hits, from the front and
    # behind, normal and locked onto an enemy), knockdowns, and dying
    "link_normal_front_shit", "link_normal_front_shitR", "link_normal_back_shit", "link_normal_back_shitR",
    "link_normal_front_hit", "link_anchor_front_hitR", "link_normal_back_hit", "link_anchor_back_hitR",
    "link_normal_front_downA", "link_normal_back_downA", "link_normal_front_downB", "link_normal_back_downB",
    "link_normal_front_down_wake", "link_normal_back_down_wake", "link_derth_rebirth",
    # an attack bouncing off the Deku Shield (D_808543C4 standing, D_808543B4
    # / D_808543BC upper-body while Z-targeting)
    "link_normal_defense_hit", "link_anchor_defense_hit",
    # the jump attack (PLAYER_MWA_JUMPSLASH_START / _FINISH)
    "link_fighter_Lpower_jump_kiru", "link_fighter_Lpower_jump_kiru_hit", "link_fighter_power_jump_kiru_end",
    # swimming
    "link_swimer_swim_wait", "link_swimer_swim", "link_swimer_wait2swim_wait", "link_swimer_land2swim_wait",
    "link_swimer_swim_deep_start", "link_swimer_swim_deep_end", "link_swimer_swim_15step_up",
    "link_swimer_swim_hit", "link_swimer_swim_down",
    # holding a Deku Stick (PLAYER_MODELGROUP_10 uses PLAYER_ANIMTYPE_3)
    "link_fighter_wait_long", "link_fighter_walk_long", "link_fighter_run_long",
    "link_fighter_side_walk_long", "link_fighter_side_walkL_long", "link_fighter_side_walkR_long",
    # throwing a Deku Nut (func_8083C61C)
    "link_normal_light_bom", "link_normal_light_bom_end",
    # playing the ocarina (Player_Action_8084E3C4)
    "link_normal_okarina_start", "link_normal_okarina_swing", "link_normal_okarina_end",
    "clink_demo_Tbox_open", "link_demo_get_itemA",
)

# Display groups (LinkBatch.group): the DS draws group 0 always and chooses
# one display list per hand and for the back, as Player does by swapping limb
# display lists (sPlayerDListGroups).
(GROUP_ALWAYS, GROUP_LEFT_HAND, GROUP_LEFT_FIST_SWORD, GROUP_BACK_SWORD, GROUP_BACK_EMPTY,
 GROUP_RIGHT_HAND, GROUP_RIGHT_FIST_SHIELD, GROUP_BACK_SHIELD_SWORD,
 GROUP_LEFT_FIST_STICK, GROUP_RIGHT_FIST, GROUP_RIGHT_HAND_OCARINA) = range(11)
LIMB_GROUPS = {"gLinkChildLeftHandLimb": GROUP_LEFT_HAND, "gLinkChildBackLimb": GROUP_BACK_SWORD,
               "gLinkChildRightHandLimb": GROUP_RIGHT_HAND}
EXTRA_DLS = [  # (limb, display list, group)
    # the sword drawn: Kokiri Sword in the left fist, empty sheath on the back
    ("gLinkChildLeftHandLimb", "gLinkChildLeftFistAndKokiriSword%sDL", GROUP_LEFT_FIST_SWORD),
    ("gLinkChildBackLimb", "gLinkChildBackKokiriSheath%sDL", GROUP_BACK_EMPTY),
    # Deku Shield in the right fist (PLAYER_MODELTYPE_RH_SHIELD), or on the
    # back over the sheathed sword (PLAYER_MODELTYPE_BACK_SHIELD_SWORD_IN_SHEATH)
    ("gLinkChildRightHandLimb", "gLinkChildRightFistAndDekuShield%sDL", GROUP_RIGHT_FIST_SHIELD),
    ("gLinkChildBackLimb", "gLinkChildBackDekuShieldKokiriSwordInSheath%sDL", GROUP_BACK_SHIELD_SWORD),
    # holding a Deku Stick (PLAYER_MODELGROUP_10): both fists closed, the
    # stick in the left one
    ("gLinkChildLeftHandLimb", "gLinkChildLeftFist%sDL", GROUP_LEFT_FIST_STICK),
    ("gLinkChildRightHandLimb", "gLinkChildRightHandClosed%sDL", GROUP_RIGHT_FIST),
    # the Fairy Ocarina in the right hand (PLAYER_MODELTYPE_RH_OCARINA)
    ("gLinkChildRightHandLimb", "gLinkChildRightHandHoldingFairyOcarina%sDL", GROUP_RIGHT_HAND_OCARINA),
]
# Display lists Player_PostLimbDrawGameplay draws on a limb with an extra
# transform: (limb, display list, group, translation, rotation x/y/z).
# The Deku Stick: Matrix_Translate(-428.26, 267.2, -33.82) then
# Matrix_RotateZYX(-0x8000, 0, 0x4000) (the full-length, unbroken stick).
ATTACHED_DLS = [
    ("gLinkChildLeftHandLimb", "gLinkChildLinkDekuStickDL", GROUP_LEFT_FIST_STICK,
     (-428.26, 267.2, -33.82), (-0x8000, 0, 0x4000)),
]
# Player_OverrideLimbDrawGameplayCommon: child Link shares adult animations and
# scales the root translation by 0.64 so his feet reach the ground.
CHILD_ROOT_SCALE = 0.64

NUM = r"(-?(?:0x[0-9A-Fa-f]+|\d+))"


def num(s):
    return int(s, 0)


# --------------------------------------------------------------------------
# Parsing
# --------------------------------------------------------------------------

def read_inc(path):
    if not path.exists():
        raise SystemExit("missing extracted file: %s" % path)
    return path.read_text()


def parse_vtx(text):
    out = []
    for m in re.finditer(r"VTX\(\s*" + r",\s*".join([NUM] * 9) + r"\s*\)", text):
        out.append(tuple(num(g) for g in m.groups()))
    if not out:
        raise SystemExit("no VTX entries parsed")
    return out


def parse_limb(text):
    pos = re.search(r"\{\s*" + NUM + r",\s*//\s*x\s*" + NUM + r",\s*//\s*y\s*" + NUM +
                    r",\s*//\s*z\s*\},\s*//\s*jointPos", text)
    child = re.search(r"/\*\s*(\d+)\s*\*/[^,]*,\s*//\s*child", text)
    sibling = re.search(r"/\*\s*(\d+)\s*\*/[^,]*,\s*//\s*sibling", text)
    dls = re.search(r"\{\s*(\w+),\s*//\s*0\s*(\w+),\s*//\s*1\s*\},\s*//\s*dLists", text)
    if not (pos and child and sibling and dls):
        raise SystemExit("could not parse limb:\n" + text)
    return {
        "pos": tuple(num(g) for g in pos.groups()),
        "child": int(child.group(1)),
        "sibling": int(sibling.group(1)),
        "dl": {"near": dls.group(1), "far": dls.group(2)},
    }


def parse_dl(text):
    """Return a list of (macro, [args]) for each command in a display list."""
    cmds = []
    for m in re.finditer(r"(gs\w+)\(([^;]*?)\)\s*,\s*$", text, re.M):
        cmds.append((m.group(1), [a.strip() for a in " ".join(m.group(2).split()).split(",")]))
    return cmds


# --------------------------------------------------------------------------
# PNG decoding (8-bit greyscale/RGB/palette/grey+alpha/RGBA, non-interlaced)
# --------------------------------------------------------------------------

def png_decode(path):
    """Return (width, height, [(r, g, b, a), ...]) in row-major order."""
    data = path.read_bytes()
    pos, idat, plte, trns = 8, b"", None, None
    w = h = ctype = 0
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or interlace:
                raise SystemExit("unsupported PNG layout: %s" % path)
        elif kind == b"PLTE":
            plte = body
        elif kind == b"tRNS":
            trns = body
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    bpp = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    raw = zlib.decompress(idat)
    stride = w * bpp
    prev = bytearray(stride)
    pixels = []
    i = 0
    for _ in range(h):
        f = raw[i]
        line = bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 255
        prev = line
        for x in range(w):
            px = line[x * bpp:(x + 1) * bpp]
            if ctype == 0:
                pixels.append((px[0], px[0], px[0], 255))
            elif ctype == 2:
                pixels.append((px[0], px[1], px[2], 255))
            elif ctype == 3:
                k = px[0]
                r, g, b = plte[k * 3:k * 3 + 3]
                pixels.append((r, g, b, trns[k] if trns and k < len(trns) else 255))
            elif ctype == 4:
                pixels.append((px[0], px[0], px[0], px[1]))
            else:
                pixels.append(tuple(px))
    return w, h, pixels


def average_colour(pixels):
    tot, weight = [0.0, 0.0, 0.0], 0.0
    for r, g, b, a in pixels:
        wgt = a / 255.0
        tot[0] += r * wgt; tot[1] += g * wgt; tot[2] += b * wgt
        weight += wgt
    if weight == 0:
        return (1.0, 1.0, 1.0)
    return tuple(c / weight / 255.0 for c in tot)


# --------------------------------------------------------------------------
# Display-list simulation
# --------------------------------------------------------------------------

def wrap_flags(cm, s_axis):
    """N64 tile clamp/mirror flags to DS TEXIMAGE_PARAM wrap/flip bits."""
    wrap, flip = (DS_WRAP_S, DS_FLIP_S) if s_axis else (DS_WRAP_T, DS_FLIP_T)
    tokens = [t.strip() for t in cm.split("|")]
    if "G_TX_MIRROR" in tokens:
        return wrap | flip  # mirrored repeat; identical to N64 inside the tile
    if "G_TX_CLAMP" in tokens:
        return 0
    return wrap


def shift_factor(shift):
    # G_TX shift: 1..10 divide the coordinate by 2^n, 11..15 multiply by 2^(16-n).
    if shift == 0:
        return 1.0
    return 1.0 / (1 << shift) if shift <= 10 else float(1 << (16 - shift))


class Converter:
    def __init__(self, root, lod):
        self.root = root
        self.obj = root / OBJ
        self.lod = lod
        self.vtx_cache = {}
        self.textures = {}       # name -> index
        self.texture_data = []   # dicts: name, w, h, pixels
        self.materials = {}      # key -> index
        self.material_info = []  # (rgb floats, lit, texture index, ds flags, description)
        self.tris = []           # (material, [vertex dict]*3)
        self.warnings = set()
        self.group = GROUP_ALWAYS

    # -- assets ------------------------------------------------------------
    def vertices(self, name):
        if name not in self.vtx_cache:
            path = self.obj / (name + ".inc.c")
            if not path.exists():
                hits = list(self.root.glob("assets/objects/*/" + name + ".inc.c"))
                if not hits:
                    raise SystemExit("vertex array not found: " + name)
                path = hits[0]
            self.vtx_cache[name] = parse_vtx(read_inc(path))
        return self.vtx_cache[name]

    def texture_pngs(self, name):
        """PNG files extracted for a texture name, in any object (cached: a
        glob over every object folder is slow, and materials repeat)."""
        cache = self.__dict__.setdefault("png_cache", {})
        if name not in cache:
            cache[name] = sorted(self.root.glob("assets/objects/*/" + name + ".*png"))
        return cache[name]

    def texture(self, name):
        """Index of a texture, decoding it on first use; None if not found."""
        if name not in self.textures:
            hits = self.texture_pngs(name)
            if not hits:
                self.warnings.add("texture not found, drawing untextured: " + name)
                self.textures[name] = None
            else:
                w, h, pixels = png_decode(hits[0])
                for d in (w, h):
                    if d < 8 or d > 1024 or d & (d - 1):
                        raise SystemExit("%s: %dx%d is not a DS texture size" % (name, w, h))
                self.textures[name] = len(self.texture_data)
                self.texture_data.append({"name": name, "w": w, "h": h, "pixels": pixels})
        return self.textures[name]

    def material(self, state):
        tex = None
        if state["tex_on"] and state["tex"] and uses_texel(state["combine"]):
            if state["texgen"]:
                # Environment-mapped highlights have no direct DS equivalent;
                # keep them as a flat colour from the texture's average.
                self.warnings.add("texture-gen material drawn as a flat colour: " + state["tex"])
            else:
                tex = self.texture(state["tex"])
                # PNGs of CI textures are baked with the extractor's palette;
                # make sure that is the palette this display list loads.
                hits = self.texture_pngs(state["tex"])
                m = re.search(r"\.tlut_(\w+)\.png$", hits[0].name) if hits else None
                if m and state["tlut"] and m.group(1) != state["tlut"]:
                    raise SystemExit("%s is baked with %s but the display list loads %s" % (
                        state["tex"], m.group(1), state["tlut"]))
        if tex is not None:
            texel = (1.0, 1.0, 1.0)  # the DS multiplies the texture in
            flags = wrap_flags(state["cms"], True) | wrap_flags(state["cmt"], False)
            desc = state["tex"]
        else:
            flags = 0
            if state["tex_on"] and state["tex"]:
                t = self.texture(state["tex"])
                texel = average_colour(self.texture_data[t]["pixels"]) if t is not None else (1.0, 1.0, 1.0)
                desc = state["tex"] + " (flat)"
            else:
                texel = (1.0, 1.0, 1.0)
                desc = "untextured"
        rgb = evaluate_combiner(state["combine"], texel, state["prim"], state["env"])
        slot = state["face_slot"] if tex is not None else 0
        key = (tex, flags, tuple(round(c, 4) for c in rgb), state["lit"], slot)
        if key not in self.materials:
            self.materials[key] = len(self.material_info)
            self.material_info.append((rgb, state["lit"], -1 if tex is None else tex, flags, desc, slot))
        return self.materials[key], tex

    # -- display lists -----------------------------------------------------
    def run_dl(self, name, own_mtx, state):
        text = read_inc(self.obj / (name + ".inc.c"))
        buf = [None] * VTX_BUFFER
        state["mtx"] = own_mtx
        self._run(parse_dl(text), buf, state, name)

    def _run(self, cmds, buf, state, name):
        for macro, args in cmds:
            if macro == "gsSPMatrix":
                addr = num(args[0])
                if addr >> 24 != 0x0D:
                    raise SystemExit("%s: unexpected matrix %s" % (name, args[0]))
                state["mtx"] = (addr - MTX_SEGMENT) // MTX_SIZE
            elif macro == "gsSPVertex":
                m = re.match(r"&?(\w+)(?:\[(\w+)\])?", args[0])
                arr, start = m.group(1), num(m.group(2) or "0")
                n, v0 = num(args[1]), num(args[2])
                src = self.vertices(arr)
                for k in range(n):
                    x, y, z, s, t, a, b, c, al = src[start + k]
                    if state.get("xform"):
                        # An attached display list: bake its transform into
                        # the vertices (and lit normals) of the limb it hangs on.
                        m = state["xform"]
                        x, y, z = (int(round(m[r][0] * x + m[r][1] * y + m[r][2] * z + m[r][3]))
                                   for r in range(3))
                        if state["lit"]:
                            n = [s8(a), s8(b), s8(c)]
                            a, b, c = (max(-128, min(127, int(round(m[r][0] * n[0] + m[r][1] * n[1]
                                                                    + m[r][2] * n[2])))) & 0xFF
                                       for r in range(3))
                    # The RSP scales texture coordinates by gsSPTexture at load time.
                    buf[v0 + k] = {"pos": (x, y, z), "s": s * state["scale_s"] / 65536.0,
                                   "t": t * state["scale_t"] / 65536.0, "nrm": (a, b, c),
                                   "mtx": state["mtx"], "lit": state["lit"]}
            elif macro in ("gsSP1Triangle", "gsSP2Triangles"):
                idx = [num(a) for a in args]
                faces = [idx[0:3]] + ([idx[4:7]] if macro == "gsSP2Triangles" else [])
                mat, tex = self.material(state)
                for f in faces:
                    verts = []
                    for i in f:
                        v = buf[i]
                        if v is None:
                            raise SystemExit("%s: triangle uses unloaded vertex" % name)
                        v = dict(v)
                        # Texels = s/32 after tile shift, relative to the tile origin.
                        v["u"] = (v["s"] / 32.0) * shift_factor(state["shift_s"]) - state["uls"] / 4.0
                        v["v"] = (v["t"] / 32.0) * shift_factor(state["shift_t"]) - state["ult"] / 4.0
                        verts.append(v)
                    self.tris.append((mat, verts, self.group))
            elif macro in ("gsDPLoadTextureBlock", "gsDPLoadTextureBlock_4b"):
                src = args[0]
                if src.startswith("0x"):
                    seg = num(src) >> 24
                    if seg not in SEGMENT_TEXTURES:
                        self.warnings.add("%s: unknown texture segment %s" % (name, src))
                    src = SEGMENT_TEXTURES.get(seg, src)
                    state["face_slot"] = FACE_SLOTS.get(seg, 0)
                else:
                    state["face_slot"] = 0
                state["tex"] = src
                # (timg, fmt, [siz,] w, h, pal, cms, cmt, masks, maskt, shifts, shiftt)
                rest = args[6:] if macro == "gsDPLoadTextureBlock" else args[5:]
                state["cms"], state["cmt"] = rest[0], rest[1]
                state["shift_s"] = 0 if "NOLOD" in rest[4] else num(rest[4])
                state["shift_t"] = 0 if "NOLOD" in rest[5] else num(rest[5])
                state["uls"] = state["ult"] = 0
            elif macro in ("gsDPLoadTLUT_pal256", "gsDPLoadTLUT_pal16"):
                state["tlut"] = args[-1]
            elif macro == "gsDPSetTileSize":
                state["uls"], state["ult"] = num(args[1]), num(args[2])
            elif macro == "gsSPTexture":
                state["scale_s"], state["scale_t"] = num(args[0]), num(args[1])
                state["tex_on"] = args[-1] == "G_ON"
            elif macro == "gsDPSetCombineLERP":
                state["combine"] = args
            elif macro == "gsDPSetCombineMode":
                state["combine"] = combine_mode(args)
            elif macro == "gsDPSetPrimColor":
                state["prim"] = tuple(num(a) for a in args[2:5])
            elif macro == "gsDPSetEnvColor":
                state["env"] = tuple(num(a) for a in args[0:3])
            elif macro in ("gsSPSetGeometryMode", "gsSPClearGeometryMode"):
                on = macro == "gsSPSetGeometryMode"
                flags = [f.strip() for f in args[0].split("|")]
                if "G_LIGHTING" in flags:
                    state["lit"] = on
                if "G_TEXTURE_GEN" in flags:
                    state["texgen"] = on
            elif macro == "gsSPDisplayList":
                if args[0].startswith("0x"):
                    continue  # runtime-supplied (Player sets segment 0x0C)
                sub = self.obj / (args[0] + ".inc.c")
                self._run(parse_dl(read_inc(sub)), buf, state, args[0])
            elif macro == "gsSPEndDisplayList":
                return


def combine_mode(args):
    known = {
        "G_CC_MODULATEIDECALA": ["TEXEL0", "0", "SHADE", "0", "0", "0", "0", "TEXEL0"],
        "G_CC_MODULATEIA": ["TEXEL0", "0", "SHADE", "0", "TEXEL0", "0", "SHADE", "0"],
        "G_CC_MODULATEIA_PRIM2": ["COMBINED", "0", "PRIMITIVE", "0", "COMBINED", "0", "PRIMITIVE", "0"],
        "G_CC_PASS2": ["0", "0", "0", "COMBINED", "0", "0", "0", "COMBINED"],
        "G_CC_SHADE": ["0", "0", "0", "SHADE", "0", "0", "0", "SHADE"],
        "G_CC_PRIMITIVE": ["0", "0", "0", "PRIMITIVE", "0", "0", "0", "PRIMITIVE"],
    }
    c1 = known.get(args[0], known["G_CC_MODULATEIA"])
    c2 = known.get(args[1], known["G_CC_PASS2"]) if len(args) > 1 else known["G_CC_PASS2"]
    return c1 + c2


def uses_texel(args):
    colour = args[0:4] + (args[8:12] if len(args) >= 12 else [])
    return any(t in ("TEXEL0", "TEXEL1") for t in colour)


def evaluate_combiner(args, texel, prim, env):
    """Evaluate the colour half of a two-cycle (a-b)*c+d combiner.
    SHADE is treated as 1: the DS lighting hardware supplies shading."""
    prim = tuple(c / 255.0 for c in prim)
    env = tuple(c / 255.0 for c in env)

    def value(token, combined):
        return {
            "TEXEL0": texel, "TEXEL1": texel, "SHADE": (1.0,) * 3,
            "PRIMITIVE": prim, "ENVIRONMENT": env, "COMBINED": combined,
            "0": (0.0,) * 3, "1": (1.0,) * 3,
        }.get(token, (1.0,) * 3)

    combined = (1.0, 1.0, 1.0)
    for cycle in (args[0:4], args[8:12] if len(args) >= 12 else None):
        if cycle is None:
            break
        a, b, c, d = (value(t, combined) for t in cycle)
        combined = tuple(max(0.0, min(1.0, (a[i] - b[i]) * c[i] + d[i])) for i in range(3))
    return combined


# --------------------------------------------------------------------------
# Build
# --------------------------------------------------------------------------

def build(root, lod):
    obj = root / OBJ
    names = re.findall(r"&(\w+)", read_inc(obj / "gLinkChildLimbs.inc.c"))
    if len(names) != 21:
        raise SystemExit("expected 21 limbs, found %d" % len(names))
    limbs = []
    for n in names:
        limb = parse_limb(read_inc(obj / (n + ".inc.c")))
        limb["name"] = n
        limbs.append(limb)

    # Matrices are allocated, in limb order, to limbs that have a display list.
    mtx = 0
    for limb in limbs:
        if limb["dl"]["near"] != "NULL" or limb["dl"]["far"] != "NULL":
            limb["mtx"] = mtx
            mtx += 1
        else:
            limb["mtx"] = -1
    skel = read_inc(obj / "gLinkChildSkel.inc.c")
    dl_count = int(re.search(r"(\d+),\s*//\s*dListCount", skel).group(1))
    if mtx != dl_count:
        raise SystemExit("matrix count %d != dListCount %d" % (mtx, dl_count))

    conv = Converter(root, lod)
    for limb in limbs:
        dl = limb["dl"][lod]
        if dl == "NULL":
            continue
        state = {"tex": None, "tex_on": False, "combine": combine_mode(["G_CC_SHADE"]),
                 "prim": (255, 255, 255), "env": DEFAULT_ENV, "lit": True, "texgen": False,
                 "scale_s": 0xFFFF, "scale_t": 0xFFFF, "cms": "G_TX_CLAMP", "cmt": "G_TX_CLAMP",
                 "shift_s": 0, "shift_t": 0, "uls": 0, "ult": 0, "tlut": None, "face_slot": 0}
        before = len(conv.tris)
        conv.group = LIMB_GROUPS.get(limb["name"], GROUP_ALWAYS)
        conv.run_dl(dl, limb["mtx"], state)
        limb["tri_count"] = len(conv.tris) - before
    # Alternative limb display lists (sword drawn), drawn with the same matrix.
    by_name = {l["name"]: l for l in limbs}
    for limb_name, dl_pattern, group in EXTRA_DLS:
        state = {"tex": None, "tex_on": False, "combine": combine_mode(["G_CC_SHADE"]),
                 "prim": (255, 255, 255), "env": DEFAULT_ENV, "lit": True, "texgen": False,
                 "scale_s": 0xFFFF, "scale_t": 0xFFFF, "cms": "G_TX_CLAMP", "cmt": "G_TX_CLAMP",
                 "shift_s": 0, "shift_t": 0, "uls": 0, "ult": 0, "tlut": None, "face_slot": 0}
        conv.group = group
        conv.run_dl(dl_pattern % ("Near" if lod == "near" else "Far"), by_name[limb_name]["mtx"], state)
    for limb_name, dl, group, pos, rot in ATTACHED_DLS:
        state = {"tex": None, "tex_on": False, "combine": combine_mode(["G_CC_SHADE"]),
                 "prim": (255, 255, 255), "env": DEFAULT_ENV, "lit": True, "texgen": False,
                 "scale_s": 0xFFFF, "scale_t": 0xFFFF, "cms": "G_TX_CLAMP", "cmt": "G_TX_CLAMP",
                 "shift_s": 0, "shift_t": 0, "uls": 0, "ult": 0, "tlut": None, "face_slot": 0,
                 "xform": mat_translate_rotate_zyx(pos, rot)}
        conv.group = group
        conv.run_dl(dl, by_name[limb_name]["mtx"], state)
    conv.group = GROUP_ALWAYS
    for _, verts, _g in conv.tris:
        for v in verts:
            if not 0 <= v["mtx"] < dl_count:
                raise SystemExit("vertex matrix %d out of range" % v["mtx"])
    # Every face texture must exist and share the default's size, so the
    # texture coordinates fit whichever one is bound.
    conv.eye_textures = [conv.texture(n) for n in EYE_TEXTURES]
    conv.mouth_textures = [conv.texture(n) for n in MOUTH_TEXTURES]
    for group in (conv.eye_textures, conv.mouth_textures):
        if None in group:
            raise SystemExit("face texture missing")
        if len({(conv.texture_data[i]["w"], conv.texture_data[i]["h"]) for i in group}) != 1:
            raise SystemExit("face textures differ in size")
    return limbs, conv, dl_count


def load_animation(root, short):
    """Player animations: per frame, root translation then 21 limb rotations
    (s16 binary angles, 0x10000 = 360 degrees), then one face/eye value."""
    name = "gPlayerAnim_%s_Data" % short
    text = read_inc(root / ANIM_DIR / (name + ".inc.c"))
    vals = [num(m) for m in re.findall(r"^\s*(-?0x[0-9A-Fa-f]+|-?\d+),", text, re.M)]
    if not vals or len(vals) % ANIM_STRIDE:
        raise SystemExit("%s: %d values is not a whole number of frames" % (name, len(vals)))
    vals = [v - 0x10000 if v > 0x7FFF else v for v in vals]
    return {"name": short, "frames": len(vals) // ANIM_STRIDE, "data": vals}


# --------------------------------------------------------------------------
# Output
# --------------------------------------------------------------------------

def s8(v):
    return v - 256 if v > 127 else v


def to_t16(texels):
    v = int(round(texels * 16))
    if not -32768 <= v <= 32767:
        raise SystemExit("texture coordinate out of DS range: %r" % texels)
    return v


def ds_pixel(r, g, b):
    # Direct-colour texel: bit 15 = opaque, then BGR555. Link's render modes are
    # all opaque, so N64 texel alpha is ignored here as it is on the N64.
    return 0x8000 | ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3)


def write_header(path, limbs, conv, dl_count, lod, version, anims):
    batches = {}
    for mat, verts, group in conv.tris:
        batches.setdefault((mat, group), []).append(verts)
    vtx_lines, batch_lines = [], []
    first = 0
    for key in sorted(batches, key=lambda k: (k[1], k[0])):
        mat, group = key
        tris = batches[key]
        rgb, lit, tex, flags, desc, slot = conv.material_info[mat]
        for verts in tris:
            for v in verts:
                a, b, c = v["nrm"]
                if v["lit"]:
                    a, b, c = s8(a), s8(b), s8(c)
                u, t = (to_t16(v["u"]), to_t16(v["v"])) if tex >= 0 else (0, 0)
                vtx_lines.append("    {%d, %d, %d, %d, %d, %d, %d, %d, %d}," % (
                    v["pos"][0], v["pos"][1], v["pos"][2], a, b, c, u, t, v["mtx"]))
        count = len(tris) * 3
        batch_lines.append("    {%3d, %3d, %3d, %d, %2d, %d, 0x%05X, %5d, %5d, %d}, // %s" % (
            round(rgb[0] * 255), round(rgb[1] * 255), round(rgb[2] * 255),
            1 if lit else 0, tex, slot, flags, first, count, group, desc))
        first += count
    limb_lines = []
    for i, l in enumerate(limbs):
        limb_lines.append("    {%d, %d, %d, %d, %d, %d}, // %2d %s (%d tris)" % (
            l["pos"][0], l["pos"][1], l["pos"][2], l["child"], l["sibling"], l["mtx"],
            i, l["name"], l.get("tri_count", 0)))
    tex_text, tex_table = [], []
    for i, t in enumerate(conv.texture_data):
        words = [ds_pixel(r, g, b) for r, g, b, a in t["pixels"]]
        rows = ["    " + ", ".join("0x%04X" % w for w in words[k:k + 16]) + ","
                for k in range(0, len(words), 16)]
        tex_text.append("static const u16 link_tex_%d[%d] __attribute__((aligned(4))) = { // %s\n%s\n};" % (
            i, len(words), t["name"], "\n".join(rows)))
        tex_table.append("    {link_tex_%d, %d, %d}, // %s" % (i, t["w"], t["h"], t["name"]))
    anim_text = []
    for i, a in enumerate(anims):
        d = a["data"]
        rows = ["    " + ", ".join(str(v) for v in d[f * ANIM_STRIDE:(f + 1) * ANIM_STRIDE]) + ","
                for f in range(a["frames"])]
        anim_text.append("// index %d (LINK_ANIM_%s)\nstatic const s16 link_anim_%s_data[%d * LINK_ANIM_STRIDE] = {\n%s\n};\n" % (
            i, a["name"].upper(), a["name"], a["frames"], "\n".join(rows)))
    anim_table = "static const LinkAnim link_child_anims[LINK_CHILD_ANIM_COUNT] = {\n%s\n};\n" % "\n".join(
        "    {link_anim_%s_data, %d}," % (a["name"], a["frames"]) for a in anims)
    total = len(conv.tris)
    text = """// GENERATED by scripts/convert_link_child.py from a local ZeldaRET extraction
// (%s, %s LOD). Contains Nintendo model data: DO NOT COMMIT OR DISTRIBUTE.
#ifndef LINK_CHILD_MODEL_H
#define LINK_CHILD_MODEL_H

#define LINK_CHILD_LIMB_COUNT %d
#define LINK_CHILD_MTX_COUNT %d
#define LINK_CHILD_TRI_COUNT %d
#define LINK_CHILD_BATCH_COUNT %d
#define LINK_CHILD_TEXTURE_COUNT %d

static const LinkLimb link_child_limbs[LINK_CHILD_LIMB_COUNT] = {
    // jointPos x, y, z, child, sibling, matrix slot
%s
};

static const LinkVertex link_child_vertices[LINK_CHILD_TRI_COUNT * 3] = {
    // x, y, z, normal (lit) or colour (unlit), u, v (t16 texels), matrix slot
%s
};

// Direct-colour (A1BGR5) textures.
%s

static const LinkTexture link_child_textures[LINK_CHILD_TEXTURE_COUNT] = {
%s
};

static const LinkBatch link_child_batches[LINK_CHILD_BATCH_COUNT] = {
    // r, g, b, lit, texture (-1 = none), face slot (1 eyes, 2 mouth), DS wrap/flip bits,
    // first vertex, vertex count, display group
%s
};

// Face textures in sEyeTextures / sMouthTextures order (indices into link_child_textures).
static const s8 link_child_eye_textures[8] = { %s };
static const s8 link_child_mouth_textures[4] = { %s };

// Player animations (link_animetion): LINK_ANIM_STRIDE s16 per frame.
#define LINK_CHILD_ANIM_COUNT %d
%s
%s
#endif
""" % (version, lod, len(limbs), dl_count, total, len(batch_lines), len(conv.texture_data),
       "\n".join(limb_lines), "\n".join(vtx_lines), "\n\n".join(tex_text), "\n".join(tex_table),
       "\n".join(batch_lines), ", ".join(map(str, conv.eye_textures)),
       ", ".join(map(str, conv.mouth_textures)), len(anims), "\n".join(anim_text), anim_table)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


# --------------------------------------------------------------------------
# Preview (software render of posed frames, for checking on a PC)
# --------------------------------------------------------------------------

def mat_mul(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def mat_translate_rotate_zyx(pos, rot):
    """OoT Matrix_TranslateRotateZYX: T * Rz * Ry * Rx (column vectors)."""
    def rz(a):
        c, s = math.cos(a), math.sin(a)
        return [[c, -s, 0, 0], [s, c, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]]

    def ry(a):
        c, s = math.cos(a), math.sin(a)
        return [[c, 0, s, 0], [0, 1, 0, 0], [-s, 0, c, 0], [0, 0, 0, 1]]

    def rx(a):
        c, s = math.cos(a), math.sin(a)
        return [[1, 0, 0, 0], [0, c, -s, 0], [0, s, c, 0], [0, 0, 0, 1]]
    k = 2 * math.pi / 0x10000
    t = [[1, 0, 0, pos[0]], [0, 1, 0, pos[1]], [0, 0, 1, pos[2]], [0, 0, 0, 1]]
    return mat_mul(mat_mul(mat_mul(t, rz(rot[2] * k)), ry(rot[1] * k)), rx(rot[0] * k))


def pose_matrices(limbs, anim, frame):
    """World matrix for each matrix slot, mirroring SkelAnime_DrawFlex:
    the root limb takes its position from the animation; every limb takes
    rotation (x, y, z) from the frame data."""
    d = anim["data"][frame * ANIM_STRIDE:(frame + 1) * ANIM_STRIDE] if anim else [0] * ANIM_STRIDE
    out = {}

    def walk(i, parent):
        while i != LIMB_DONE:
            l = limbs[i]
            pos = [v * CHILD_ROOT_SCALE for v in d[0:3]] if i == 0 and anim else l["pos"]
            rot = d[3 + i * 3:6 + i * 3]
            m = mat_mul(parent, mat_translate_rotate_zyx(pos, rot))
            if l["mtx"] >= 0:
                out[l["mtx"]] = m
            if l["child"] != LIMB_DONE:
                walk(l["child"], m)
            i = l["sibling"]
    walk(0, [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]])
    return out


def sample_texture(t, flags, u, v):
    """Nearest-texel lookup with DS clamp / repeat / mirrored-repeat rules."""
    def coord(c, size, wrap, flip):
        i = int(math.floor(c))
        if not wrap:
            return min(max(i, 0), size - 1)
        if flip:
            period = i // size
            i %= size
            return size - 1 - i if period & 1 else i
        return i % size
    x = coord(u, t["w"], flags & DS_WRAP_S, flags & DS_FLIP_S)
    y = coord(v, t["h"], flags & DS_WRAP_T, flags & DS_FLIP_T)
    return t["pixels"][y * t["w"] + x]


def write_preview(path, limbs, conv, anims, textured=True):
    by_name = {a["name"]: a for a in anims}
    # (animation, frame, camera yaw, display groups)
    sheathed = (GROUP_ALWAYS, GROUP_LEFT_HAND, GROUP_RIGHT_HAND, GROUP_BACK_SHIELD_SWORD)
    guarding = (GROUP_ALWAYS, GROUP_LEFT_HAND, GROUP_RIGHT_FIST_SHIELD, GROUP_BACK_SWORD)
    panels = [("link_normal_wait", 0, 0.0, sheathed), ("link_normal_wait", 0, math.pi / 2, sheathed),
              ("link_normal_wait", 0, math.pi, sheathed)]
    for name in ("link_normal_walk", "link_normal_run", "link_normal_landing_roll"):
        if name in by_name:
            panels.append((name, 0, math.pi / 2, sheathed))
            panels.append((name, by_name[name]["frames"] // 2, math.pi / 2, sheathed))
    if "link_normal_defense_wait" in by_name:   # the shield raised
        panels.append(("link_normal_defense_wait", 0, 0.0, guarding))
        panels.append(("link_normal_defense_wait", 0, math.pi / 2, guarding))
    posed = []
    for name, frame, yaw, groups in panels:
        mats = pose_matrices(limbs, by_name.get(name), frame)
        tris = []
        for mat, verts, group in conv.tris:
            if group not in groups:
                continue
            pts = []
            for v in verts:
                M = mats[v["mtx"]]
                x, y, z = v["pos"]
                pts.append(tuple(M[r][0] * x + M[r][1] * y + M[r][2] * z + M[r][3] for r in range(3)))
            tris.append((conv.material_info[mat], pts, [(v.get("u", 0), v.get("v", 0)) for v in verts]))
        posed.append((tris, yaw))
    W, H, views = 180, 300, len(panels)
    ys = [p[1] for tris, _ in posed for _, ps, _ in tris for p in ps]
    span = (max(ys) - min(ys)) * 1.1
    cy = (max(ys) + min(ys)) / 2
    img = bytearray(b"\x28\x2c\x38" * (W * views * H))
    light = (0.4, 0.6, 0.7)
    for v, (tris, yaw) in enumerate(posed):
        zbuf = [-1e18] * (W * H)
        cs, sn = math.cos(yaw), math.sin(yaw)
        xs = [p[0] * cs + p[2] * sn for _, ps, _ in tris for p in ps]
        cx = (max(xs) + min(xs)) / 2
        for (rgb, lit, tex, flags, desc, slot), pts, uvs in tris:
            # rotate about Y; the camera looks down -Z at a model facing +Z.
            q = [(p[0] * cs + p[2] * sn - cx, p[1], -p[0] * sn + p[2] * cs) for p in pts]
            ux, uy, uz = (q[1][i] - q[0][i] for i in range(3))
            vx, vy, vz = (q[2][i] - q[0][i] for i in range(3))
            n = (uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx)
            ln = math.sqrt(sum(c * c for c in n)) or 1.0
            shade = 0.35 + 0.65 * abs(sum(n[i] / ln * light[i] for i in range(3)))
            t = conv.texture_data[tex] if (textured and tex >= 0) else None
            sp = [((p[0] / span) * H + W / 2, (0.5 - (p[1] - cy) / span) * H, p[2]) for p in q]
            minx = max(0, int(min(p[0] for p in sp))); maxx = min(W - 1, int(max(p[0] for p in sp)) + 1)
            miny = max(0, int(min(p[1] for p in sp))); maxy = min(H - 1, int(max(p[1] for p in sp)) + 1)
            (x0, y0, z0), (x1, y1, z1), (x2, y2, z2) = sp
            den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
            if abs(den) < 1e-9:
                continue
            for py in range(miny, maxy + 1):
                for px in range(minx, maxx + 1):
                    fx, fy = px + 0.5, py + 0.5
                    l0 = ((y1 - y2) * (fx - x2) + (x2 - x1) * (fy - y2)) / den
                    l1 = ((y2 - y0) * (fx - x2) + (x0 - x2) * (fy - y2)) / den
                    l2 = 1 - l0 - l1
                    if l0 < 0 or l1 < 0 or l2 < 0:
                        continue
                    z = l0 * z0 + l1 * z1 + l2 * z2
                    k = py * W + px
                    if z <= zbuf[k]:
                        continue
                    zbuf[k] = z
                    if t is not None:
                        u = l0 * uvs[0][0] + l1 * uvs[1][0] + l2 * uvs[2][0]
                        vv = l0 * uvs[0][1] + l1 * uvs[1][1] + l2 * uvs[2][1]
                        tr, tg, tb, _ = sample_texture(t, flags, u, vv)
                        base = (rgb[0] * tr / 255.0, rgb[1] * tg / 255.0, rgb[2] * tb / 255.0)
                    else:
                        base = rgb
                    o = (py * W * views + v * W + px) * 3
                    img[o:o + 3] = bytes(min(255, int(c * 255 * shade)) for c in base)
    raw = b"".join(b"\x00" + bytes(img[y * W * views * 3:(y + 1) * W * views * 3]) for y in range(H))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W * views, H, 8, 2, 0, 0, 0)) \
        + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    Path(path).write_bytes(png)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--out", default="dsi-player-movement/source/link_child_model.h")
    ap.add_argument("--lod", choices=("near", "far"), default="near")
    ap.add_argument("--preview", help="also write a PNG render of posed frames")
    args = ap.parse_args()

    root = Path(args.extracted)
    limbs, conv, dl_count = build(root, args.lod)
    anims = [load_animation(root, a) for a in DEFAULT_ANIMS]
    write_header(Path(args.out), limbs, conv, dl_count, args.lod, root.name, anims)
    for w in sorted(conv.warnings):
        print("warning:", w, file=sys.stderr)
    for a in anims:
        print("animation %-12s %3d frames" % (a["name"], a["frames"]))
    tex_bytes = sum(t["w"] * t["h"] * 2 for t in conv.texture_data)
    print("limbs: %d, matrices: %d, triangles: %d, materials: %d, textures: %d (%d bytes of VRAM)" % (
        len(limbs), dl_count, len(conv.tris), len(conv.material_info), len(conv.texture_data), tex_bytes))
    for l in limbs:
        if l["mtx"] >= 0:
            print("  %-30s mtx %2d  %4d tris" % (l["name"], l["mtx"], l.get("tri_count", 0)))
    print("wrote", args.out)
    if args.preview:
        write_preview(args.preview, limbs, conv, anims)
        print("wrote", args.preview)


if __name__ == "__main__":
    main()
