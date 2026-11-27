#!/usr/bin/env python3
"""Convert child Link from a local ZeldaRET extraction into a libnds C header.

Reads the assets produced by `make setup VERSION=ntsc-1.2` in zeldaret/oot
(the `extracted/<version>/` folder) and writes a header for the
dsi-player-movement prototype:

  * the 21-limb skeleton (joint positions, child/sibling links),
  * every triangle of the 18 limbs' display lists, with the limb matrix each
    vertex was loaded under (Link's mesh is skinned across limbs),
  * one flat colour per material, approximated from the texture's average
    texel and the N64 colour-combiner inputs.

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
# Player sets these segments at runtime; use the default face.
SEGMENT_TEXTURES = {0x08: "gLinkChildEyesOpenTex", 0x09: "gLinkChildMouthClosedTex"}
# z_player.c sets the environment colour to the tunic colour (Kokiri green).
DEFAULT_ENV = (30, 105, 27)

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
        x, y, z, s, t, a, b, c, alpha = (num(g) for g in m.groups())
        out.append((x, y, z, s, t, a, b, c, alpha))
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


def split_args(s):
    return [a.strip() for a in s.split(",")]


def parse_dl(text):
    """Return a list of (macro, [args]) for each command in a display list."""
    cmds = []
    for m in re.finditer(r"(gs\w+)\(([^;]*?)\)\s*,\s*$", text, re.M):
        cmds.append((m.group(1), split_args(" ".join(m.group(2).split()))))
    return cmds


# --------------------------------------------------------------------------
# PNG decoding (8-bit greyscale/RGB/palette/RGBA, non-interlaced)
# --------------------------------------------------------------------------

def png_average(path):
    data = path.read_bytes()
    pos, idat, plte, trns = 8, b"", None, None
    w = h = ctype = depth = 0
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
    rows = []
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
        rows.append(line)
        prev = line
    tot = [0.0, 0.0, 0.0]
    weight = 0.0
    for line in rows:
        for x in range(w):
            px = line[x * bpp:(x + 1) * bpp]
            if ctype == 0:
                r = g = b = px[0]; al = 255
            elif ctype == 2:
                r, g, b = px; al = 255
            elif ctype == 3:
                k = px[0]
                r, g, b = plte[k * 3:k * 3 + 3]
                al = trns[k] if trns and k < len(trns) else 255
            elif ctype == 4:
                r = g = b = px[0]; al = px[1]
            else:
                r, g, b, al = px
            wgt = al / 255.0
            tot[0] += r * wgt; tot[1] += g * wgt; tot[2] += b * wgt
            weight += wgt
    if weight == 0:
        return (1.0, 1.0, 1.0)
    return tuple(c / weight / 255.0 for c in tot)


# --------------------------------------------------------------------------
# Display-list simulation
# --------------------------------------------------------------------------

class Converter:
    def __init__(self, root, lod):
        self.root = root
        self.obj = root / OBJ
        self.lod = lod
        self.vtx_cache = {}
        self.tex_cache = {}
        self.materials = {}      # key -> index
        self.material_info = []  # (rgb floats, lit, desc)
        self.tris = []           # (material, [(vtxinfo...)*3])
        self.warnings = set()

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

    def texture_color(self, name):
        if name not in self.tex_cache:
            hits = sorted(self.root.glob("assets/objects/*/" + name + ".*png"))
            if not hits:
                self.warnings.add("texture not found, using white: " + name)
                self.tex_cache[name] = (1.0, 1.0, 1.0)
            else:
                self.tex_cache[name] = png_average(hits[0])
        return self.tex_cache[name]

    def material(self, state):
        tex = state["tex"] if state["tex_on"] else None
        key = (tex, tuple(state["combine"]), state["prim"], state["env"], state["lit"])
        if key not in self.materials:
            texel = self.texture_color(tex) if tex else (1.0, 1.0, 1.0)
            rgb = evaluate_combiner(state["combine"], texel, state["prim"], state["env"])
            self.materials[key] = len(self.material_info)
            self.material_info.append((rgb, state["lit"], tex or "untextured"))
        return self.materials[key]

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
                    buf[v0 + k] = (src[start + k], state["mtx"], state["lit"])
            elif macro in ("gsSP1Triangle", "gsSP2Triangles"):
                idx = [num(a) for a in args]
                faces = [idx[0:3]] + ([idx[4:7]] if macro == "gsSP2Triangles" else [])
                mat = self.material(state)
                for f in faces:
                    verts = [buf[i] for i in f]
                    if any(v is None for v in verts):
                        raise SystemExit("%s: triangle uses unloaded vertex" % name)
                    self.tris.append((mat, verts))
            elif macro in ("gsDPLoadTextureBlock", "gsDPLoadTextureBlock_4b"):
                src = args[0]
                if src.startswith("0x"):
                    seg = num(src) >> 24
                    if seg not in SEGMENT_TEXTURES:
                        self.warnings.add("%s: unknown texture segment %s" % (name, src))
                    src = SEGMENT_TEXTURES.get(seg, src)
                state["tex"] = src
            elif macro == "gsSPTexture":
                state["tex_on"] = args[-1] == "G_ON"
            elif macro == "gsDPSetCombineLERP":
                state["combine"] = args
            elif macro == "gsDPSetCombineMode":
                state["combine"] = combine_mode(args)
            elif macro == "gsDPSetPrimColor":
                state["prim"] = tuple(num(a) for a in args[2:5])
            elif macro == "gsDPSetEnvColor":
                state["env"] = tuple(num(a) for a in args[0:3])
            elif macro == "gsSPSetGeometryMode":
                if "G_LIGHTING" in args[0]:
                    state["lit"] = True
            elif macro == "gsSPClearGeometryMode":
                if "G_LIGHTING" in args[0]:
                    state["lit"] = False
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
# Output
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
                 "prim": (255, 255, 255), "env": DEFAULT_ENV, "lit": True}
        before = len(conv.tris)
        conv.run_dl(dl, limb["mtx"], state)
        limb["tri_count"] = len(conv.tris) - before
    for t in conv.tris:
        for v in t[1]:
            if not 0 <= v[1] < dl_count:
                raise SystemExit("vertex matrix %d out of range" % v[1])
    return limbs, conv, dl_count


ANIM_DIR = "assets/misc/link_animetion"
ANIM_STRIDE = 22 * 3 + 1  # root translation + 21 limb rotations + face index
DEFAULT_ANIMS = ("wait", "walk", "run", "landing_roll")
# Player_OverrideLimbDrawGameplayCommon: child Link shares adult animations and
# scales the root translation by 0.64 so his feet reach the ground.
CHILD_ROOT_SCALE = 0.64


def load_animation(root, short):
    """Player animations: per frame, root translation then 21 limb rotations
    (s16 binary angles, 0x10000 = 360 degrees), then one face/eye value."""
    name = "gPlayerAnim_link_normal_%s_Data" % short
    text = read_inc(root / ANIM_DIR / (name + ".inc.c"))
    vals = [num(m) for m in re.findall(r"^\s*(-?0x[0-9A-Fa-f]+|-?\d+),", text, re.M)]
    if not vals or len(vals) % ANIM_STRIDE:
        raise SystemExit("%s: %d values is not a whole number of frames" % (name, len(vals)))
    vals = [v - 0x10000 if v > 0x7FFF else v for v in vals]
    return {"name": short, "frames": len(vals) // ANIM_STRIDE, "data": vals}


def s8(v):
    return v - 256 if v > 127 else v


def write_header(path, limbs, conv, dl_count, lod, version, anims):
    batches = {}
    for mat, verts in conv.tris:
        batches.setdefault(mat, []).append(verts)
    vtx_lines, batch_lines = [], []
    first = 0
    for mat in sorted(batches):
        tris = batches[mat]
        rgb, lit, desc = conv.material_info[mat]
        for verts in tris:
            for (x, y, z, s, t, a, b, c, al), m, vlit in verts:
                if vlit:
                    a, b, c = s8(a), s8(b), s8(c)
                vtx_lines.append("    {%d, %d, %d, %d, %d, %d, %d}," % (x, y, z, a, b, c, m))
        count = len(tris) * 3
        batch_lines.append("    {%3d, %3d, %3d, %d, %5d, %5d}, // %s" % (
            round(rgb[0] * 255), round(rgb[1] * 255), round(rgb[2] * 255),
            1 if lit else 0, first, count, desc))
        first += count
    limb_lines = []
    for i, l in enumerate(limbs):
        limb_lines.append("    {%d, %d, %d, %d, %d, %d}, // %2d %s (%d tris)" % (
            l["pos"][0], l["pos"][1], l["pos"][2], l["child"], l["sibling"], l["mtx"],
            i, l["name"], l.get("tri_count", 0)))
    total = len(conv.tris)
    anim_text = []
    for i, a in enumerate(anims):
        rows = []
        d = a["data"]
        for f in range(a["frames"]):
            row = d[f * ANIM_STRIDE:(f + 1) * ANIM_STRIDE]
            rows.append("    " + ", ".join(str(v) for v in row) + ",")
        anim_text.append("// index %d (LINK_ANIM_%s)\nstatic const s16 link_anim_%s_data[%d * LINK_ANIM_STRIDE] = {\n%s\n};\n" % (
            i, a["name"].upper(), a["name"], a["frames"], "\n".join(rows)))
    anim_table = "static const LinkAnim link_child_anims[LINK_CHILD_ANIM_COUNT] = {\n%s\n};\n" % "\n".join(
        "    {link_anim_%s_data, %d}," % (a["name"], a["frames"]) for a in anims)
    text = """// GENERATED by scripts/convert_link_child.py from a local ZeldaRET extraction
// (%s, %s LOD). Contains Nintendo model data: DO NOT COMMIT OR DISTRIBUTE.
#ifndef LINK_CHILD_MODEL_H
#define LINK_CHILD_MODEL_H

#define LINK_CHILD_LIMB_COUNT %d
#define LINK_CHILD_MTX_COUNT %d
#define LINK_CHILD_TRI_COUNT %d
#define LINK_CHILD_BATCH_COUNT %d

static const LinkLimb link_child_limbs[LINK_CHILD_LIMB_COUNT] = {
    // jointPos x, y, z, child, sibling, matrix slot
%s
};

static const LinkVertex link_child_vertices[LINK_CHILD_TRI_COUNT * 3] = {
    // x, y, z, normal (lit) or colour (unlit), matrix slot
%s
};

static const LinkBatch link_child_batches[LINK_CHILD_BATCH_COUNT] = {
    // r, g, b, lit, first vertex, vertex count
%s
};

// Player animations (link_animetion): LINK_ANIM_STRIDE s16 per frame.
#define LINK_CHILD_ANIM_COUNT %d
%s
%s
#endif
""" % (version, lod, len(limbs), dl_count, total, len(batch_lines),
       "\n".join(limb_lines), "\n".join(vtx_lines), "\n".join(batch_lines),
       len(anims), "\n".join(anim_text), anim_table)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


# --------------------------------------------------------------------------
# Preview (software render of the bind pose, for checking on a PC)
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


def write_preview(path, limbs, conv, anims):
    by_name = {a["name"]: a for a in anims}
    # (title, animation, frame, camera yaw)
    panels = [("wait", 0, 0.0), ("wait", 0, math.pi / 2), ("wait", 0, math.pi)]
    for name in ("walk", "run", "landing_roll"):
        if name in by_name:
            panels.append((name, 0, math.pi / 2))
            panels.append((name, by_name[name]["frames"] // 2, math.pi / 2))
    posed = []
    for name, frame, yaw in panels:
        mats = pose_matrices(limbs, by_name.get(name), frame)
        tris = []
        for mat, verts in conv.tris:
            pts = []
            for (x, y, z, s, t, a, b, c, al), m, lit in verts:
                M = mats[m]
                pts.append(tuple(M[r][0] * x + M[r][1] * y + M[r][2] * z + M[r][3] for r in range(3)))
            tris.append((conv.material_info[mat][0], pts))
        posed.append((tris, yaw))
    W, H, views = 180, 300, len(panels)
    ys = [p[1] for tris, _ in posed for _, ps in tris for p in ps]
    span = (max(ys) - min(ys)) * 1.1
    cy = (max(ys) + min(ys)) / 2
    img = bytearray(b"\x28\x2c\x38" * (W * views * H))
    light = (0.4, 0.6, 0.7)
    for v, (tris, yaw) in enumerate(posed):
        zbuf = [-1e18] * (W * H)
        cs, sn = math.cos(yaw), math.sin(yaw)
        xs = [p[0] * cs + p[2] * sn for _, ps in tris for p in ps]
        cx = (max(xs) + min(xs)) / 2
        for rgb, pts in tris:
            # rotate about Y; the camera looks down -Z at a model facing +Z.
            q = [(p[0] * cs + p[2] * sn - cx, p[1], -p[0] * sn + p[2] * cs) for p in pts]
            ux, uy, uz = (q[1][i] - q[0][i] for i in range(3))
            vx, vy, vz = (q[2][i] - q[0][i] for i in range(3))
            n = (uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx)
            ln = math.sqrt(sum(c * c for c in n)) or 1.0
            shade = 0.35 + 0.65 * abs(sum(n[i] / ln * light[i] for i in range(3)))
            col = bytes(min(255, int(c * 255 * shade)) for c in rgb)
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
                    if z > zbuf[k]:
                        zbuf[k] = z
                        o = (py * W * views + v * W + px) * 3
                        img[o:o + 3] = col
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
    ap.add_argument("--preview", help="also write a PNG render of the bind pose")
    args = ap.parse_args()

    root = Path(args.extracted)
    limbs, conv, dl_count = build(root, args.lod)
    anims = [load_animation(root, a) for a in DEFAULT_ANIMS]
    write_header(Path(args.out), limbs, conv, dl_count, args.lod, root.name, anims)
    for a in anims:
        print("animation %-5s %3d frames" % (a["name"], a["frames"]))
    for w in sorted(conv.warnings):
        print("warning:", w, file=sys.stderr)
    print("limbs: %d, matrices: %d, triangles: %d, materials: %d" % (
        len(limbs), dl_count, len(conv.tris), len(conv.material_info)))
    for l in limbs:
        if l["mtx"] >= 0:
            print("  %-30s mtx %2d  %4d tris" % (l["name"], l["mtx"], l.get("tri_count", 0)))
    print("wrote", args.out)
    if args.preview:
        write_preview(args.preview, limbs, conv, anims)
        print("wrote", args.preview)


if __name__ == "__main__":
    main()
