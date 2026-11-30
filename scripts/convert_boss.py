#!/usr/bin/env python3
"""Convert Gohma (BossGoma, object_goma) for the DSi player prototype.

Writes dsi-player-movement/source/boss_model.h: the textures, the skeleton,
one mesh per limb (drawn as the skeleton is walked: Gohma has 35 limbs with
meshes, more than the DS matrix stack can hold at once), and the animations
in the game's compact form (values that never change are stored once).

The game tints Gohma with the environment colour (her glow, red when she
attacks, dark when she blinks). Each material's colour is worked out with
the environment colour white and black, and the DS mixes the two.

Usage: python scripts/convert_boss.py [--extracted extracted/ntsc-1.2]
The output contains Nintendo model data: do not commit it.
"""
import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import convert_link_child as clc  # noqa: E402
import convert_npcs as cn  # noqa: E402
import convert_enemies as ce  # noqa: E402
from convert_link_child import NUM, num, read_inc  # noqa: E402

OBJECT = "object_goma"
SKEL = "gGohmaSkel"
# BossGoma's animations (boss.c GOHMA_ANIM_* order).
ANIMS = ["gGohmaWalkAnim", "gGohmaWalkCrouchedAnim", "gGohmaIdleCrouchedAnim", "gGohmaHangAnim",
         "gGohmaLandAnim", "gGohmaCrashAnim", "gGohmaStunnedAnim", "gGohmaPrepareAttackAnim", "gGohmaStandAnim",
         "gGohmaAttackAnim", "gGohmaRestAfterAttackAnim", "gGohmaRecoverAfterAttackAnim", "gGohmaDamageAnim",
         "gGohmaDeathAnim", "gGohmaClimbAnim", "gGohmaPrepareEggsAnim", "gGohmaLayEggsAnim",
         "gGohmaEyeRollAnim", "gGohmaInitialLandingAnim"]


def build(root, env):
    obj = root / "assets" / "objects" / OBJECT
    seg = re.search(r"(\w+),\s*//\s*segment", read_inc(obj / (SKEL + ".inc.c"))).group(1)
    names = re.findall(r"&(\w+)", read_inc(obj / (seg + ".inc.c")))
    limbs = []
    for n in names:
        limb = cn.parse_standard_limb(read_inc(obj / (n + ".inc.c")))
        limb["name"] = n
        limbs.append(limb)
    kind = {"name": "gohma", "object": OBJECT, "anim_object": OBJECT, "skel": SKEL, "faces": {}, "env": {}}
    clc.SEGMENT_TEXTURES, clc.FACE_SLOTS = {}, {}
    conv = cn.NpcConverter(root, kind)
    part = 0
    for i, limb in enumerate(limbs):
        limb["part"] = -1
        if limb["dl"] == "NULL":
            continue
        limb["part"] = part
        conv.group = part
        state = ce.new_state()
        state["env"] = env
        conv.run_dl(limb["dl"], 0, state)
        part += 1
    return limbs, conv, part


def load_compact_animation(root, name):
    obj = root / "assets" / "objects" / OBJECT
    head = read_inc(obj / (name + ".inc.c"))
    frames = num(re.search(NUM + r",\s*//\s*frameCount", head).group(1))
    data_name = re.search(r"(\w+),\s*//\s*frameData", head).group(1)
    idx_name = re.search(r"(\w+),\s*//\s*jointIndices", head).group(1)
    static_max = num(re.search(NUM + r",\s*//\s*staticIndexMax", head).group(1))
    data = [num(v) for v in re.findall(r"(-?0x[0-9A-Fa-f]+|-?\d+),", read_inc(obj / (data_name + ".inc.c")))]
    data = [v - 0x10000 if v > 0x7FFF else v for v in data]
    joints = [num(g) for m in re.finditer(
        r"\{\s*" + NUM + r",\s*//\s*x\s*" + NUM + r",\s*//\s*y\s*" + NUM + r",\s*//\s*z\s*\}",
        read_inc(obj / (idx_name + ".inc.c"))) for g in m.groups()]
    return {"name": name, "frames": frames, "static_max": static_max, "data": data, "joints": joints}


def dark_colours(conv_w, conv_b, group):
    """Per batch of conv_w's group (in mesh_text's order), its colour with the
    environment colour black."""
    first_tri = {}
    for i, (mat, verts, g) in enumerate(conv_w.tris):
        if g == group and mat not in first_tri:
            first_tri[mat] = i
    out = []
    for mat in sorted(first_tri):
        rgb = conv_b.material_info[conv_b.tris[first_tri[mat]][0]][0]
        out.append(tuple(round(c * 255) for c in rgb))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--out", default="dsi-player-movement/source/boss_model.h")
    args = ap.parse_args()
    root = Path(args.extracted)
    limbs, conv, parts = build(root, (255, 255, 255))
    _, conv_b, _ = build(root, (0, 0, 0))
    if len(conv.tris) != len(conv_b.tris):
        raise SystemExit("the two conversions differ")

    tex_text, tex_rows = [], []
    for i, t in enumerate(conv.texture_data):
        words = [ce.ds_texel(*p) for p in t["pixels"]]
        rows = ["    " + ", ".join("0x%04X" % w for w in words[j:j + 16]) + "," for j in range(0, len(words), 16)]
        tex_text.append("static const u16 boss_tex_%d[%d] __attribute__((aligned(4))) = { // %s\n%s\n};" % (
            i, len(words), t["name"], "\n".join(rows)))
        tex_rows.append("    {boss_tex_%d, %d, %d}, // %s" % (i, t["w"], t["h"], t["name"]))

    part_text, part_rows, total_tris = [], [], 0
    for k in range(parts):
        text, nb, nt = ce.mesh_text("boss_p%d_" % k, conv, k)
        dark = dark_colours(conv, conv_b, k)
        if len(dark) != nb:
            raise SystemExit("part %d: %d dark colours for %d batches" % (k, len(dark), nb))
        part_text.append(text + "static const u8 boss_p%d_dark[%d] = { %s };\n" % (
            k, max(1, nb * 3), ", ".join("%d, %d, %d" % c for c in dark) or "0"))
        part_rows.append("    {boss_p%d_vertices, boss_p%d_batches, boss_p%d_dark, %d, %d}," % (k, k, k, nb, nt))
        total_tris += nt

    anim_text, anim_rows, anim_bytes = [], [], 0
    for i, a in enumerate(load_compact_animation(root, n) for n in ANIMS):
        joints = a["joints"][:(len(limbs) + 1) * 3]
        anim_text.append("static const u16 boss_anim%d_joints[%d] = { %s };\nstatic const s16 boss_anim%d_data[%d] = { %s };" % (
            i, len(joints), ", ".join(str(j) for j in joints), i, len(a["data"]),
            ", ".join(str(v) for v in a["data"])))
        anim_rows.append("    {%d, %d, boss_anim%d_joints, boss_anim%d_data}, // %s" % (
            a["frames"], a["static_max"], i, i, a["name"]))
        anim_bytes += len(joints) * 2 + len(a["data"]) * 2

    limb_rows = ["    {%d, %d, %d, %d, %d, %d}, // %d %s" % (l["pos"] + (l["child"], l["sibling"], l["part"], i, l["name"]))
                 for i, l in enumerate(limbs)]
    text = """// GENERATED by scripts/convert_boss.py from a local ZeldaRET extraction.
// Contains Nintendo model data: DO NOT COMMIT OR DISTRIBUTE.
#ifndef BOSS_MODEL_H
#define BOSS_MODEL_H

#define BOSS_TEXTURE_COUNT %d
#define BOSS_LIMB_COUNT %d
#define BOSS_PART_COUNT %d
#define BOSS_ANIM_COUNT %d
#define BOSS_TRI_COUNT %d

%s

static const LinkTexture boss_textures[BOSS_TEXTURE_COUNT] = {
%s
};

// x, y, z, child, sibling, part (-1: none)
static const BossLimb boss_limbs[BOSS_LIMB_COUNT] = {
%s
};

%s
static const BossPart boss_parts[BOSS_PART_COUNT] = {
%s
};

%s
static const BossAnim boss_anims[BOSS_ANIM_COUNT] = {
%s
};

#endif
""" % (len(conv.texture_data), len(limbs), parts, len(ANIMS), total_tris, "\n".join(tex_text), "\n".join(tex_rows),
       "\n".join(limb_rows), "\n".join(part_text), "\n".join(part_rows), "\n".join(anim_text), "\n".join(anim_rows))
    out = Path(args.out)
    out.write_text(text)
    for w in sorted(conv.warnings):
        print("warning:", w, file=sys.stderr)
    print("Gohma: %d limbs, %d parts, %d triangles, %d textures (%d bytes of VRAM), animations %d bytes" % (
        len(limbs), parts, total_tris, len(conv.texture_data),
        sum(t["w"] * t["h"] * 2 for t in conv.texture_data), anim_bytes))
    print("wrote %s" % out)


if __name__ == "__main__":
    main()
