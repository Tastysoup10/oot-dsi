#!/usr/bin/env python3
"""Convert Kokiri Forest's townspeople from a local ZeldaRET extraction.

Reads the character skeletons, display lists, textures and animations from
`extracted/<version>/assets/objects/...` and their placements from the
scene's actor lists, and writes `dsi-player-movement/source/npc_model.h`:

  * one skinned model per character kind (Kokiri boy, Kokiri girl, Mido,
    Saria): limbs, vertices with their limb matrix, material batches,
    textures, and the face textures swapped per frame for blinking,
  * each model's idle animations, sampled from the N64 animation format
    (frame data + per-joint indices + static index cutoff) into one pose
    per frame,
  * the characters placed in the converted scenes, with the pose each
    starts in and a collision cylinder.

The generated header contains Nintendo's game data. It is gitignored and must
never be committed. This script contains no game data.

Usage:
  python scripts/convert_npcs.py [--extracted extracted/ntsc-1.2]
      [--out dsi-player-movement/source/npc_model.h]
"""
import argparse
import fnmatch
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import convert_link_child as clc  # noqa: E402
from convert_link_child import NUM, num, read_inc, parse_dl, combine_mode, ds_pixel, to_t16, s8  # noqa: E402

# Character kinds. Each describes how the game assembles the model:
#   object, skeleton         where the body comes from
#   head (limb, dl)          a limb (0-based) whose display list is replaced: EnKo draws the
#                            head model at its limb 15 (the game counts limbs from 1)
#   faces {segment: (slot, [textures])}
#                            texture segments set per frame: slot 1 = eyes (blink), 2 = mouth
#   env {segment: rgb}       segments that only set the environment colour (tunic, boots)
#   anims [(name, first frame, last frame, hold)]
#                            idle animations; hold = a single frame shown still
#   cylinder (radius, height)
KOKIRI_ANIMS = [
    ("gKokiriLiftingRockAnim", 0, -1, False),
    ("gKokiriStandUpAnim", 0, 0, True),
    ("gKokiriPunchingAnim", 0, -1, False),
    ("gKokiriBlockingAnim", 2, 14, False),
    ("gKokiriCuttingGrassAnim", 0, -1, False),
    ("gKokiriStandUpAnim", 1, 1, True),
    ("gKokiriStandUpAnim", 2, 2, True),
    ("gKokiriIdleAnim", 0, -1, False),
]
KINDS = [
    {"name": "kokiri_boy", "object": "object_km1", "skel": "gKm1Skel", "head": (14, "gKm1DL"),
     "faces": {}, "env": {0x08: (0, 130, 70), 0x09: (110, 170, 20)},
     "anims": KOKIRI_ANIMS, "anim_object": "object_os_anime", "cylinder": (20, 46)},
    {"name": "kokiri_girl", "object": "object_kw1", "skel": "gKw1Skel", "head": (14, "object_kw1_DL_002C10"),
     "faces": {0x0A: (1, ["gKw1EyeOpenTex", "gKw1EyeHalfTex", "gKw1EyeClosedTex"])},
     "env": {0x08: (70, 190, 60), 0x09: (100, 30, 0)},
     "anims": KOKIRI_ANIMS, "anim_object": "object_os_anime", "cylinder": (20, 46)},
    {"name": "mido", "object": "object_md", "skel": "gMidoSkel", "head": None,
     "faces": {0x08: (1, ["gMidoEyeOpenTex", "gMidoEyeHalfTex", "gMidoEyeClosedTex"])}, "env": {},
     "anims": [("gMidoIdleAnim", 0, -1, False)], "anim_object": "object_md", "cylinder": (36, 46)},
    {"name": "saria", "object": "object_sa", "skel": "gSariaSkel", "head": None,
     "faces": {0x08: (1, ["gSariaEyeOpenTex", "gSariaEyeHalfTex", "gSariaEyeClosedTex"]),
               0x09: (1, ["gSariaEyeOpenTex", "gSariaEyeHalfTex", "gSariaEyeClosedTex"]),
               0x0A: (2, ["gSariaMouthClosedTex"])}, "env": {},
     "anims": [("gSariaHandsBehindBackWaitAnim", 0, -1, False)], "anim_object": "object_sa", "cylinder": (20, 46)},
]
KIND_INDEX = {k["name"]: i for i, k in enumerate(KINDS)}

# Kokiri Forest while Link is a child (the main scene layer): EnKo types 0-6
# and 12 are present, and each starts in one pose (an index into
# KOKIRI_ANIMS); the body is a boy's or a girl's. Talk: the message at the
# start of the game, and the one after Link has spoken to them once
# (EnKo_GetTextIdChild, before the Kokiri Emerald).
KOKIRI_TYPES = {0: ("kokiri_boy", 0, 0x1004, 0x1004), 1: ("kokiri_girl", 1, 0x1005, 0x1006),
                2: ("kokiri_boy", 2, 0x1007, 0x1007), 3: ("kokiri_boy", 3, 0x1008, 0x1009),
                4: ("kokiri_boy", 4, 0x100A, 0x100B), 5: ("kokiri_girl", 5, 0x100C, 0x100D),
                6: ("kokiri_girl", 6, 0x100E, 0x1019), 12: ("kokiri_girl", 7, 0x10D7, 0x10D8)}
# Attention (Z-targeting) range type per character: EnKo's sInteractInfo
# (type 5 uses ATTENTION_RANGE_1, the others ATTENTION_RANGE_6); Mido and
# Saria set ATTENTION_RANGE_6.
KOKIRI_ATTENTION_RANGE = {5: 1}
DEFAULT_ATTENTION_RANGE = 6
MIDO_TALK = (0x102F, 0x1030)     # EnMd_GetTextIdKokiriForest, before the sword and shield
SARIA_TALK = (0x1001, 0x1002)    # EnSa_GetTextId: greeting, then without a fairy noticed


def all_talk_ids():
    return [t for v in KOKIRI_TYPES.values() for t in v[2:]] + list(MIDO_TALK) + list(SARIA_TALK)
SCENES = [("overworld/spot04", 0)]   # (scene folder, index in scene_model.h's scene list)


class IndexedRoot:
    """The extraction root, with `assets/objects/*/<name>` searches answered
    from a file index built once (the base converter searches every object
    folder per triangle command, which is slow with hundreds of folders)."""
    _index = None

    def __init__(self, root):
        self.root = Path(root)
        if IndexedRoot._index is None:
            IndexedRoot._index = sorted(self.root.glob("assets/objects/*/*"))

    def __truediv__(self, other):
        return self.root / other

    def glob(self, pattern):
        prefix = "assets/objects/*/"
        if not pattern.startswith(prefix):
            return self.root.glob(pattern)
        name_pat = pattern[len(prefix):]
        return [f for f in IndexedRoot._index if fnmatch.fnmatchcase(f.name, name_pat)]


class NpcConverter(clc.Converter):
    """The Link converter's display-list walker, for another object, with this
    character's runtime segments."""

    def __init__(self, root, kind):
        super().__init__(IndexedRoot(root), "near")
        self.obj = Path(root) / "assets" / "objects" / kind["object"]
        self.kind = kind
        self._globs = {}

    def _run(self, cmds, buf, state, name):
        # Segments the actor sets before drawing: face textures (handled by
        # the base class through its segment tables) and colour-only lists.
        for macro, args in cmds:
            if macro == "gsSPDisplayList" and args[0].startswith("0x"):
                seg = num(args[0]) >> 24
                if seg in self.kind["env"]:
                    state["env"] = self.kind["env"][seg]
                continue
            if macro == "gsSPEndDisplayList":
                return
            super()._run([(macro, args)], buf, state, name)


def parse_standard_limb(text):
    pos = re.search(r"\{\s*" + NUM + r",\s*//\s*x\s*" + NUM + r",\s*//\s*y\s*" + NUM +
                    r",\s*//\s*z\s*\},\s*//\s*jointPos", text)
    child = re.search(r"/\*\s*(\d+)\s*\*/[^,]*,\s*//\s*child", text)
    sibling = re.search(r"/\*\s*(\d+)\s*\*/[^,]*,\s*//\s*sibling", text)
    dl = re.search(r"(\w+),\s*//\s*dList\b", text)
    if not (pos and child and sibling and dl):
        raise SystemExit("could not parse limb:\n" + text)
    return {"pos": tuple(num(g) for g in pos.groups()), "child": int(child.group(1)),
            "sibling": int(sibling.group(1)), "dl": dl.group(1)}


def build_model(root, kind):
    obj = root / "assets" / "objects" / kind["object"]
    names = re.findall(r"&(\w+)", read_inc(obj / (kind["skel"].replace("Skel", "Limbs") + ".inc.c")))
    if not names:
        raise SystemExit("%s: no limbs" % kind["name"])
    limbs = []
    for n in names:
        limb = parse_standard_limb(read_inc(obj / (n + ".inc.c")))
        limb["name"] = n
        limbs.append(limb)
    if kind["head"]:
        limbs[kind["head"][0]]["dl"] = kind["head"][1]
    mtx = 0
    for limb in limbs:
        limb["mtx"] = mtx if limb["dl"] != "NULL" else -1
        mtx += limb["dl"] != "NULL"
    skel = read_inc(obj / (kind["skel"] + ".inc.c"))
    dl_count = int(re.search(r"(\d+),\s*//\s*dListCount", skel).group(1))
    if mtx != dl_count:
        raise SystemExit("%s: matrix count %d != dListCount %d" % (kind["name"], mtx, dl_count))

    # The base converter maps segment addresses through these module tables.
    clc.SEGMENT_TEXTURES = {seg: texs[0] for seg, (slot, texs) in kind["faces"].items()}
    clc.FACE_SLOTS = {seg: slot for seg, (slot, texs) in kind["faces"].items()}
    conv = NpcConverter(root, kind)
    # The RDP's primitive and environment colours are not reset between
    # limbs: a limb's display list sees what the limbs drawn before it set.
    # The Kokiri heads rely on this (their hat is an intensity texture times
    # ENVIRONMENT, which the body's tunic segment 0x08 last set). The limbs
    # are listed in drawing order (SkelAnime_DrawFlex's depth-first order).
    carried = {"prim": (255, 255, 255), "env": (255, 255, 255)}
    for limb in limbs:
        if limb["dl"] == "NULL":
            continue
        state = {"tex": None, "tex_on": False, "combine": combine_mode(["G_CC_SHADE"]),
                 "prim": carried["prim"], "env": carried["env"], "lit": True, "texgen": False,
                 "scale_s": 0xFFFF, "scale_t": 0xFFFF, "cms": "G_TX_CLAMP", "cmt": "G_TX_CLAMP",
                 "shift_s": 0, "shift_t": 0, "uls": 0, "ult": 0, "tlut": None, "face_slot": 0}
        before = len(conv.tris)
        conv.run_dl(limb["dl"], limb["mtx"], state)
        carried = {"prim": state["prim"], "env": state["env"]}
        limb["tri_count"] = len(conv.tris) - before
    # Face texture sets (eyes: open, half, closed; mouth).
    conv.face_sets = {1: [0, 0, 0], 2: [0]}
    for seg, (slot, texs) in kind["faces"].items():
        ids = [conv.texture(t) for t in texs]
        if None in ids:
            raise SystemExit("%s: face texture missing" % kind["name"])
        if slot == 1:
            conv.face_sets[1] = ids
        else:
            conv.face_sets[2] = ids
    return limbs, conv, dl_count


def load_animation(root, kind, name, first, last, hold, limb_count):
    """N64 AnimationHeader -> per frame: root translation + limb rotations."""
    obj = root / "assets" / "objects" / kind["anim_object"]
    head = read_inc(obj / (name + ".inc.c"))
    frames = num(re.search(NUM + r",\s*//\s*frameCount", head).group(1))
    data_name = re.search(r"(\w+),\s*//\s*frameData", head).group(1)
    idx_name = re.search(r"(\w+),\s*//\s*jointIndices", head).group(1)
    static_max = num(re.search(NUM + r",\s*//\s*staticIndexMax", head).group(1))
    data = [num(v) for v in re.findall(r"(-?0x[0-9A-Fa-f]+|-?\d+),", read_inc(obj / (data_name + ".inc.c")))]
    data = [v - 0x10000 if v > 0x7FFF else v for v in data]
    joints = [tuple(num(g) for g in m.groups()) for m in re.finditer(
        r"\{\s*" + NUM + r",\s*//\s*x\s*" + NUM + r",\s*//\s*y\s*" + NUM + r",\s*//\s*z\s*\}",
        read_inc(obj / (idx_name + ".inc.c")))]
    if len(joints) < limb_count + 1:
        raise SystemExit("%s: %d joints for %d limbs" % (name, len(joints), limb_count))
    last = frames - 1 if last < 0 else min(last, frames - 1)
    out = []
    for f in range(first, last + 1):
        for j in range(limb_count + 1):
            for idx in joints[j]:
                out.append(data[idx] if idx < static_max else data[idx + f])
    return {"name": name, "frames": last - first + 1, "data": out, "hold": hold}


def parse_placements(root, scene_folder, scene_index):
    """The characters placed in the scene's main layer (EnKo, EnMd, EnSa)."""
    scene_dir = root / "assets" / "scenes" / scene_folder
    out = []
    for f in sorted(scene_dir.glob("*_room_*_ActorEntryList.inc.c")):
        if "AltHeaders" in f.name:
            continue
        pat = (r"(ACTOR_EN_KO|ACTOR_EN_MD|ACTOR_EN_SA),\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM +
               r"\s*\},\s*//\s*pos\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*rot\s*" +
               NUM + r"[^,]*,\s*//\s*params")
        for m in re.finditer(pat, read_inc(f)):
            actor = m.group(1)
            x, y, z, _, ry, _, params = (num(g) for g in m.groups()[1:])
            params &= 0xFFFF
            attention = DEFAULT_ATTENTION_RANGE
            if actor == "ACTOR_EN_KO":
                t = params & 0xFF
                if t not in KOKIRI_TYPES:
                    continue             # not present while Link is a child
                kind, anim, first, repeat = KOKIRI_TYPES[t]
                label = "kokiri %d" % t
                attention = KOKIRI_ATTENTION_RANGE.get(t, DEFAULT_ATTENTION_RANGE)
            elif actor == "ACTOR_EN_MD":
                kind, anim, label = "mido", 0, "mido"
                first, repeat = MIDO_TALK
            else:
                kind, anim, label = "saria", 0, "saria"
                first, repeat = SARIA_TALK
            out.append({"scene": scene_index, "kind": KIND_INDEX[kind], "anim": anim, "pos": (x, y, z),
                        "yaw": ry, "label": label, "talk": (first, repeat), "attention": attention})
    return out


def write_header(path, models, placements):
    parts, model_lines = [], []
    tex_base = 0
    all_tex_lines, tex_text = [], []
    for k, (kind, limbs, conv, dl_count, anims) in enumerate(models):
        pre = "npc%d_" % k
        batches = {}
        for mat, verts, _group in conv.tris:
            batches.setdefault(mat, []).append(verts)
        vtx_lines, batch_lines = [], []
        first = 0
        for mat in sorted(batches):
            rgb, lit, tex, flags, desc, slot = conv.material_info[mat]
            for verts in batches[mat]:
                for v in verts:
                    a, b, c = v["nrm"]
                    if v["lit"]:
                        a, b, c = s8(a), s8(b), s8(c)
                    u, t = (to_t16(v["u"]), to_t16(v["v"])) if tex >= 0 else (0, 0)
                    vtx_lines.append("    {%d, %d, %d, %d, %d, %d, %d, %d, %d}," % (
                        v["pos"][0], v["pos"][1], v["pos"][2], a, b, c, u, t, v["mtx"]))
            count = len(batches[mat]) * 3
            batch_lines.append("    {%3d, %3d, %3d, %d, %2d, %d, 0x%05X, %5d, %5d, 0}, // %s" % (
                round(rgb[0] * 255), round(rgb[1] * 255), round(rgb[2] * 255), 1 if lit else 0,
                tex + tex_base if tex >= 0 else -1, slot, flags, first, count, desc))
            first += count
        for i, t in enumerate(conv.texture_data):
            words = [ds_pixel(r, g, b) for r, g, b, a in t["pixels"]]
            rows = ["    " + ", ".join("0x%04X" % w for w in words[j:j + 16]) + "," for j in range(0, len(words), 16)]
            tex_text.append("static const u16 npc_tex_%d[%d] __attribute__((aligned(4))) = { // %s\n%s\n};" % (
                tex_base + i, len(words), t["name"], "\n".join(rows)))
            all_tex_lines.append("    {npc_tex_%d, %d, %d}, // %s" % (tex_base + i, t["w"], t["h"], t["name"]))
        anim_text, anim_rows = [], []
        stride = (len(limbs) + 1) * 3
        for i, a in enumerate(anims):
            rows = ["    " + ", ".join(str(v) for v in a["data"][f * stride:(f + 1) * stride]) + ","
                    for f in range(a["frames"])]
            anim_text.append("static const s16 %sanim_%d[%d] = { // %s\n%s\n};" % (
                pre, i, a["frames"] * stride, a["name"], "\n".join(rows)))
            anim_rows.append("    {%sanim_%d, %d, %d}," % (pre, i, a["frames"], 1 if a["hold"] else 0))
        eyes = [t + tex_base for t in conv.face_sets[1]]
        mouths = [t + tex_base for t in conv.face_sets[2]]
        parts.append("""// ---- %s: %d limbs, %d triangles ----
static const LinkLimb %slimbs[%d] = {
%s
};
static const LinkVertex %svertices[%d] = {
%s
};
static const LinkBatch %sbatches[%d] = {
%s
};
%s
static const NpcAnim %sanims[%d] = {
%s
};
""" % (kind["name"], len(limbs), len(conv.tris), pre, len(limbs),
            "\n".join("    {%d, %d, %d, %d, %d, %d}, // %s" % (l["pos"] + (l["child"], l["sibling"], l["mtx"], l["name"]))
                      for l in limbs),
            pre, len(vtx_lines), "\n".join(vtx_lines), pre, len(batch_lines), "\n".join(batch_lines),
            "\n".join(anim_text), pre, len(anims), "\n".join(anim_rows)))
        model_lines.append("""    { .name = "%s", .limbs = %slimbs, .limb_count = %d, .mtx_count = %d,
      .vertices = %svertices, .batches = %sbatches, .batch_count = %d, .tri_count = %d,
      .anims = %sanims, .anim_count = %d, .eyes = {%d, %d, %d}, .mouth = %d,
      .radius = %d, .height = %d },""" % (
            kind["name"], pre, len(limbs), dl_count, pre, pre, len(batch_lines), len(conv.tris), pre, len(anims),
            eyes[0], eyes[1], eyes[2], mouths[0], kind["cylinder"][0], kind["cylinder"][1]))
        tex_base += len(conv.texture_data)
    place_lines = ["    {%d, %d, %d, %d, %d, %d, %d, 0x%04X, 0x%04X, %d}, // %s" % (
        p["scene"], p["kind"], p["anim"], p["pos"][0], p["pos"][1], p["pos"][2], p["yaw"],
        p["talk"][0], p["talk"][1], p["attention"], p["label"]) for p in placements]
    text = """// GENERATED by scripts/convert_npcs.py from a local ZeldaRET extraction.
// Contains Nintendo model data: DO NOT COMMIT OR DISTRIBUTE.
#ifndef NPC_MODEL_H
#define NPC_MODEL_H

#define NPC_MODEL_COUNT %d
#define NPC_TEXTURE_COUNT %d
#define NPC_PLACEMENT_COUNT %d

%s

static const LinkTexture npc_textures[NPC_TEXTURE_COUNT] = {
%s
};

%s
static const NpcModel npc_models[NPC_MODEL_COUNT] = {
%s
};

static const NpcPlacement npc_placements[NPC_PLACEMENT_COUNT] = {
    // scene, model, animation, x, y, z, yaw, first message, message after talking once,
    // attention range type
%s
};

#endif
""" % (len(models), tex_base, len(placements), "\n\n".join(tex_text), "\n".join(all_tex_lines),
       "\n".join(parts), "\n".join(model_lines), "\n".join(place_lines))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--out", default="dsi-player-movement/source/npc_model.h")
    args = ap.parse_args()
    root = Path(args.extracted)
    models = []
    for kind in KINDS:
        limbs, conv, dl_count = build_model(root, kind)
        anims = [load_animation(root, kind, *a, limb_count=len(limbs)) for a in kind["anims"]]
        for w in sorted(conv.warnings):
            print("warning (%s): %s" % (kind["name"], w), file=sys.stderr)
        tex_bytes = sum(t["w"] * t["h"] * 2 for t in conv.texture_data)
        print("%-12s %2d limbs, %3d triangles, %2d batches, %2d textures (%5d bytes), animations: %s" % (
            kind["name"], len(limbs), len(conv.tris), len({m for m, _, _ in conv.tris}),
            len(conv.texture_data), tex_bytes, ", ".join("%s %d" % (a["name"], a["frames"]) for a in anims)))
        models.append((kind, limbs, conv, dl_count, anims))
    placements = []
    for folder, index in SCENES:
        placements += parse_placements(root, folder, index)
    print("placed: %s" % ", ".join(p["label"] for p in placements))
    write_header(Path(args.out), models, placements)
    print("wrote", args.out)


if __name__ == "__main__":
    main()
