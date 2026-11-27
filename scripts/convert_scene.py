#!/usr/bin/env python3
"""Convert an OOT scene from a local ZeldaRET extraction into a libnds header.

Reads the room meshes, textures, collision, spawn point and lighting of one
scene from `extracted/<version>/assets/scenes/...` and writes a header for the
dsi-player-movement prototype (default: Kokiri Forest, `spot04`):

  * every room's cullable mesh chunks (bounding sphere + opaque/translucent
    triangle batches) with vertex colours or normals and texture coordinates,
  * textures as DS direct-colour (A1BGR5) images,
  * the collision mesh with a 2D grid for fast floor/wall queries,
  * the first player spawn point and the daytime environment light settings.

The generated header contains Nintendo's game data. It is gitignored and must
never be committed. This script contains no game data.

Usage:
  python scripts/convert_scene.py [--extracted extracted/ntsc-1.2]
      [--scene overworld/spot04] [--out dsi-player-movement/source/scene_model.h]
      [--preview preview.png]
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

VTX_BUFFER = 32
GRID_SHIFT = 8           # collision grid cells are 256 world units
DAY_LIGHT_SETTING = 1    # outdoor scenes: 0 dawn, 1 day, 2 dusk, 3 night
FLOOR_NY = 0.5           # normal.y above this is a floor
CEILING_NY = -0.8        # normal.y below this is a ceiling; between is a wall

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
        entry = {"name": name, "w": w, "h": h, "pixels": pixels}
        if alpha_mode == 2 and intensity:
            # DS A5I3: bits 0-2 index a grey ramp, bits 3-7 are alpha (0-31),
            # so soft edges fade out as they do with N64 blending.
            entry["fmt"] = 1
            entry["bytes"] = [((a * 31 + 127) // 255) << 3 | (r >> 5) for r, g, b, a in pixels]
        else:
            entry["fmt"] = 0
            entry["words"] = [(0x8000 if (alpha_mode == 0 or a >= 128) else 0) |
                              ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3) for r, g, b, a in pixels]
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
                    # (Scene_DrawConfigKokiriForest): 0x08/0x09 scroll the
                    # render tile (fast / slow water), 0x0A/0x0B set the
                    # environment colour to grey 128 with alpha 128 / 50.
                    seg = num(args[0]) >> 24
                    if seg in SEGMENT_SCROLL:
                        state["scroll"] = SEGMENT_SCROLL[seg]
                    elif seg in SEGMENT_ENV:
                        state["env"], state["env_a"] = (128 / 255.0,) * 3, SEGMENT_ENV[seg] / 255.0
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

    # -- rooms ---------------------------------------------------------------
    def convert_room(self, room_name, room_index):
        files = sorted(self.dir.glob(room_name + "_*_RoomShapeCullable_*_CullableEntries.inc.c"))
        if not files:
            raise SystemExit("%s: only cullable room shapes are supported so far" % room_name)
        text = read_inc(files[0])
        pat = (r"\{\s*\{\s*" + NUM + r",\s*//\s*x\s*" + NUM + r",\s*//\s*y\s*" + NUM +
               r",\s*//\s*z\s*\},\s*//\s*boundsSphereCenter\s*" + NUM +
               r",\s*//\s*boundsSphereRadius\s*(\w+),\s*//\s*opa\s*(\w+),\s*//\s*xlu")
        batches = []
        for m in re.finditer(pat, text):
            opa, xlu = m.group(5), m.group(6)
            for dl, translucent in ((opa, False), (xlu, True)):
                if dl != "NULL":
                    batches.extend(b for b in self.convert_dl(dl, translucent) if b["verts"])
            self.source_chunks += 1
        batches.extend(self.convert_props(room_name))
        # The game's chunks are large (up to ~1200 units radius); regroup the
        # room's triangles into compact clusters so the DS only sends geometry
        # that can be in view.
        for centre, radius, parts in split_into_clusters(batches):
            first = len(self.batches)
            self.batches.extend(parts)
            self.chunks.append({"c": centre, "r": radius, "first": first,
                                "count": len(parts), "room": room_index})


CLUSTER_SIZE = 800  # world units per cluster cell in x and z (child Link is ~45 tall)

# Scene_DrawConfigKokiriForest segments (see the gsSPDisplayList handler).
SEGMENT_SCROLL = {0x08: 1, 0x09: 2}   # SceneBatch.scroll: 1 fast (10/frame), 2 slow (1/frame)
SEGMENT_ENV = {0x0A: 128, 0x0B: 50}   # environment alpha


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


def parse_collision(scene_dir):
    col_file = sorted(scene_dir.glob("*_Col.inc.c"))[0]
    base = col_file.name[:-len("_Col.inc.c")]
    vtx = [tuple(num(g) for g in m.groups()) for m in re.finditer(
        r"\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\}", read_inc(scene_dir / (base + "_VtxList.inc.c")))]
    polys = []
    text = read_inc(scene_dir / (base + "_PolyList.inc.c"))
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
    surface_text = read_inc(scene_dir / (base + "_SurfaceTypes.inc.c"))
    wall_types = [int(w) for w in re.findall(r"SURFACETYPE0\([^)]*?WALL_TYPE_(\d+)", surface_text, re.S)]
    for poly in polys:
        poly["wall"] = wall_types[poly["type"]] if poly["type"] < len(wall_types) else 0
    return vtx, polys, count


def write_header(path, conv, scene, col, spawn, light):
    vtx, polys, poly_total = col
    # Vertices and batches
    vlines, blines, clines = [], [], []
    for b in conv.batches:
        b["first"] = len(vlines)
        for v in b["verts"]:
            vlines.append("    {%d, %d, %d, %d, %d, %d, %d, %d}," % (
                v["pos"][0], v["pos"][1], v["pos"][2], to_t16(v["u"]), to_t16(v["v"]),
                v["c"][0], v["c"][1], v["c"][2]))
        alpha = sum(b["alphas"]) / len(b["alphas"]) if b["alphas"] else 1.0
        a31 = 31 if b["kind"] in (KIND_OPAQUE, KIND_CUTOUT) else max(1, min(30, round(alpha * 31)))
        blines.append("    {%2d, 0x%05X, %d, %d, %d, %2d, %3d, %3d, %3d, %5d, %5d, %d}," % (
            b["tex"], b["flags"], b["kind"], b["cull"], 1 if b["lit"] else 0, a31,
            b["rgb"][0], b["rgb"][1], b["rgb"][2], b["first"], len(b["verts"]), b["scroll"]))
    for c in conv.chunks:
        clines.append("    {%d, %d, %d, %d, %d, %d, %d}," % (c["c"] + (c["r"], c["first"], c["count"], c["room"])))
    # Textures
    ttext, ttable = [], []
    for i, t in enumerate(conv.texture_data):
        if t["fmt"] == 1:
            data, ctype, fmt = t["bytes"], "u8", "0x%02X"
        else:
            data, ctype, fmt = t["words"], "u16", "0x%04X"
        rows = ["    " + ", ".join(fmt % w for w in data[k:k + 16]) + "," for k in range(0, len(data), 16)]
        ttext.append("static const %s scene_tex_%d[%d] __attribute__((aligned(4))) = { // %s\n%s\n};" % (
            ctype, i, len(data), t["name"], "\n".join(rows)))
        ttable.append("    {scene_tex_%d, %d, %d, %d}," % (i, t["w"], t["h"], t["fmt"]))
    # Grey ramp palette for A5I3 textures (BGR555).
    ramp = ", ".join("0x%04X" % ((g << 10) | (g << 5) | g) for g in (round(i * 31 / 7) for i in range(8)))
    # Collision grid
    xs = [v[0] for v in vtx]; zs = [v[2] for v in vtx]
    minx, minz = min(xs) - 1, min(zs) - 1
    gw = ((max(xs) - minx) >> GRID_SHIFT) + 1
    gh = ((max(zs) - minz) >> GRID_SHIFT) + 1
    cells = [[] for _ in range(gw * gh)]
    for i, p in enumerate(polys):
        px = [vtx[k][0] for k in p["v"]]; pz = [vtx[k][2] for k in p["v"]]
        for gz in range((min(pz) - minz) >> GRID_SHIFT, ((max(pz) - minz) >> GRID_SHIFT) + 1):
            for gx in range((min(px) - minx) >> GRID_SHIFT, ((max(px) - minx) >> GRID_SHIFT) + 1):
                cells[gz * gw + gx].append(i)
    starts, flat = [], []
    for c in cells:
        starts.append(len(flat))
        flat.extend(c)
    starts.append(len(flat))
    if len(flat) > 65535 or len(polys) > 65535:
        raise SystemExit("collision grid too large for u16 indices")
    pv = ["    {%d, %d, %d}," % v for v in vtx]
    pp = ["    {{%d, %d, %d}, %d, %d, %d, %d, %d, %d}," % (p["v"] + p["ns"] + (p["dist"], p["wall"], 1 if p["nocam"] else 0))
          for p in polys]

    def rows(vals, per=24):
        return "\n".join("    " + ", ".join(str(x) for x in vals[k:k + per]) + "," for k in range(0, len(vals), per))
    text = """// GENERATED by scripts/convert_scene.py from a local ZeldaRET extraction (%s).
// Contains Nintendo game data: DO NOT COMMIT OR DISTRIBUTE.
#ifndef SCENE_MODEL_H
#define SCENE_MODEL_H

#define SCENE_NAME "%s"
#define SCENE_CHUNK_COUNT %d
#define SCENE_BATCH_COUNT %d
#define SCENE_VERTEX_COUNT %d
#define SCENE_TEXTURE_COUNT %d
#define SCENE_TRI_COUNT %d

// Player spawn (entrance 0): world units and binary-angle yaw.
#define SCENE_SPAWN_X %d
#define SCENE_SPAWN_Y %d
#define SCENE_SPAWN_Z %d
#define SCENE_SPAWN_YAW %d

// Environment light setting %d (daytime): colours 0-255, directions s8.
static const u8 scene_ambient_color[3] = { %d, %d, %d };
static const s8 scene_light1_dir[3] = { %d, %d, %d };
static const u8 scene_light1_color[3] = { %d, %d, %d };
static const s8 scene_light2_dir[3] = { %d, %d, %d };
static const u8 scene_light2_color[3] = { %d, %d, %d };
static const u8 scene_fog_color[3] = { %d, %d, %d };

%s

// Grey ramp used by every A5I3 (format 1) texture.
static const u16 scene_a5i3_palette[8] __attribute__((aligned(4))) = { %s };

static const SceneTexture scene_textures[SCENE_TEXTURE_COUNT] = {
    // pixels, width, height, format (0 direct A1BGR5, 1 A5I3)
%s
};

static const SceneVertex scene_vertices[SCENE_VERTEX_COUNT] = {
    // x, y, z (world units), u, v (t16), colour (unlit) or normal (lit)
%s
};

static const SceneBatch scene_batches[SCENE_BATCH_COUNT] = {
    // texture, wrap/flip bits, kind, cull, lit, alpha, r, g, b, first vertex, count, scroll
%s
};

static const SceneChunk scene_chunks[SCENE_CHUNK_COUNT] = {
    // centre x, y, z, radius, first batch, batch count, room
%s
};

// Collision: %d of %d polygons (entity-passable ones dropped).
#define SCENE_COL_VTX_COUNT %d
#define SCENE_COL_POLY_COUNT %d
#define SCENE_GRID_MIN_X %d
#define SCENE_GRID_MIN_Z %d
#define SCENE_GRID_SHIFT %d
#define SCENE_GRID_W %d
#define SCENE_GRID_H %d
static const s16 scene_col_vtx[SCENE_COL_VTX_COUNT][3] = {
%s
};
static const SceneColPoly scene_col_polys[SCENE_COL_POLY_COUNT] = {
    // vertex indices, normal (x32767), plane distance, wall type (2 ladder, 4 vines)
%s
};
static const u16 scene_grid_start[SCENE_GRID_W * SCENE_GRID_H + 1] = {
%s
};
static const u16 scene_grid_polys[%d] = {
%s
};

// Static props' collision cylinders: x, y, z, radius, height.
#define SCENE_CYLINDER_COUNT %d
static const s16 scene_cylinders[%d][5] = {
%s
};

#endif
""" % (scene, scene, len(conv.chunks), len(conv.batches), len(vlines), len(conv.texture_data), len(vlines) // 3,
       spawn[0], spawn[1], spawn[2], spawn[3], DAY_LIGHT_SETTING,
       *light["ambient"], *light["l1dir"], *light["l1col"], *light["l2dir"], *light["l2col"], *light["fog"],
       "\n\n".join(ttext), ramp, "\n".join(ttable), "\n".join(vlines), "\n".join(blines), "\n".join(clines),
       len(polys), poly_total, len(vtx), len(polys), minx, minz, GRID_SHIFT, gw, gh,
       "\n".join(pv), "\n".join(pp), rows(starts), max(1, len(flat)), rows(flat or [0]),
       len(conv.cylinders), max(1, len(conv.cylinders)),
       "\n".join("    {%d, %d, %d, %d, %d}," % c for c in conv.cylinders) or "    {0, 0, 0, 0, 0},")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    return {"grid": (gw, gh), "grid_entries": len(flat)}


def parse_spawn_and_light(scene_dir):
    entry = sorted(scene_dir.glob("*_scene_*_PlayerEntryList.inc.c"))
    entry = [e for e in entry if "AltHeaders" not in e.name][0]
    m = re.search(r"\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*pos\s*\{\s*" + NUM +
                  r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*rot", read_inc(entry))
    spawn = tuple(num(g) for g in m.groups()[:3]) + (num(m.group(5)),)
    env = [e for e in sorted(scene_dir.glob("*_scene_*_EnvLightSettingsList.inc.c")) if "AltHeaders" not in e.name][0]
    groups = re.split(r"\}\s*,\s*//\s*\d+\s*\n", read_inc(env))
    text = [g for g in groups if "ambientColor" in g][DAY_LIGHT_SETTING]

    def triple(label):
        mm = re.search(r"\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*" + label, text)
        return tuple(num(g) for g in mm.groups())
    light = {"ambient": triple("ambientColor"), "l1dir": triple("light1Dir"), "l1col": triple("light1Color"),
             "l2dir": triple("light2Dir"), "l2col": triple("light2Color"), "fog": triple("fogColor")}
    return spawn, light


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
    ap.add_argument("--scene", default="overworld/spot04")
    ap.add_argument("--out", default="dsi-player-movement/source/scene_model.h")
    ap.add_argument("--preview", help="also write a top-down PNG of the converted meshes")
    args = ap.parse_args()

    root = Path(args.extracted)
    scene_dir = root / "assets" / "scenes" / args.scene
    scene = scene_dir.name
    room_list = sorted(scene_dir.glob(scene + "_scene_*_RoomList.inc.c"))
    room_list = [r for r in room_list if "AltHeaders" not in r.name][0]
    rooms = re.findall(r"ROM_FILE\((\w+)\)", read_inc(room_list))
    conv = SceneConverter(root, scene_dir)
    for i, room in enumerate(rooms):
        conv.convert_room(room, i)
    col = parse_collision(scene_dir)
    spawn, light = parse_spawn_and_light(scene_dir)
    info = write_header(Path(args.out), conv, scene, col, spawn, light)
    for w in sorted(conv.warnings):
        print("warning:", w, file=sys.stderr)
    kinds = {}
    for b in conv.batches:
        kinds[b["kind"]] = kinds.get(b["kind"], 0) + len(b["verts"]) // 3
    print("%s: %d rooms, %d chunks split into %d clusters, %d batches, %d triangles "
          "(opaque %d, cutout %d, translucent %d, decal %d)" % (
        scene, len(rooms), conv.source_chunks, len(conv.chunks), len(conv.batches), sum(kinds.values()),
        kinds.get(0, 0), kinds.get(1, 0), kinds.get(2, 0), kinds.get(3, 0)))
    for r in range(len(rooms)):
        print("  room %d: %d triangles" % (r, sum(len(b["verts"]) // 3 for c in conv.chunks if c["room"] == r
                                                for b in conv.batches[c["first"]:c["first"] + c["count"]])))
    print("textures: %d (%d bytes of VRAM)" % (len(conv.texture_data), sum(t["w"] * t["h"] * (1 if t["fmt"] == 1 else 2) for t in conv.texture_data)))
    print("collision: %d polygons of %d, grid %dx%d, %d cell entries" % (
        len(col[1]), col[2], info["grid"][0], info["grid"][1], info["grid_entries"]))
    print("spawn: (%d, %d, %d) yaw 0x%04X" % (spawn[0], spawn[1], spawn[2], spawn[3] & 0xFFFF))
    print("props: %d baked in, %d collision cylinders; scrolling batches: %d" % (
        conv.prop_count, len(conv.cylinders), sum(1 for b in conv.batches if b["scroll"])))
    print("wrote", args.out)
    if args.preview:
        write_preview(args.preview, conv, spawn)
        print("wrote", args.preview)


if __name__ == "__main__":
    main()
