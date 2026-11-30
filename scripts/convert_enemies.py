#!/usr/bin/env python3
"""Convert Kokiri Forest's enemies from a local ZeldaRET extraction.

For now this is the Withered Deku Baba (EnKarebaba), which grows in the
Deku Tree's meadow in the daytime layer. Writes
`dsi-player-movement/source/enemy_model.h` with:

  * the Deku Baba head: its standard skeleton (one matrix per limb), the
    jaws' display lists, textures, and the chomp animation
    (gDekubabaChompAnim) sampled into one pose per frame,
  * the parts EnKarebaba_Draw adds with their own matrices: the three stem
    segments, the leaves at the base, and the Deku Stick it leaves behind,
  * the enemies placed in the scene's main layer.

Textures keep their 1-bit alpha (bit 15 of the DS texel), since the leaves
are cut out (G_RM_AA_ZB_TEX_EDGE).

The generated header contains Nintendo's game data. It is gitignored and must
never be committed. This script contains no game data.

Usage:
  python scripts/convert_enemies.py [--extracted extracted/ntsc-1.2]
      [--out dsi-player-movement/source/enemy_model.h]
"""
import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import convert_link_child as clc  # noqa: E402
import convert_npcs as cn  # noqa: E402
from convert_link_child import NUM, num, read_inc, combine_mode, to_t16, s8  # noqa: E402

KIND = {"name": "dekubaba", "object": "object_dekubaba", "anim_object": "object_dekubaba",
        "skel": "gDekubabaHeadSkel", "faces": {}, "env": {}}
ANIMS = ["gDekubabaChompAnim", "gDekubabaIdleAnim"]
# The parts drawn with their own matrices, in the order of the DEKUBABA_PART_*
# enum in enemy.h.
PARTS = ["gDekubabaStem0DL", "gDekubabaStem1DL", "gDekubabaStem2DL", "gDekubabaBaseLeavesDL",
         "gDekubabaDekuStickDL"]
SCENES = [("overworld/spot04", 0), ("dungeons/ydan", 7)]   # (scene folder, index in scene_model.h's scene list)
# actor -> EnemyPlacement.kind (enemy.h ENEMY_KIND_*)
ENEMY_ACTORS = {"ACTOR_EN_KAREBABA": 0, "ACTOR_EN_DEKUBABA": 1, "ACTOR_EN_ST": 2, "ACTOR_EN_SW": 3,
                "ACTOR_EN_HINTNUTS": 4, "ACTOR_EN_GOMA": 5}

# The other enemies' models (enemy.h ENEMY_MODEL_*; model 0 is the Deku Baba
# above): object, skeleton, animations, and parts drawn with one matrix.
MODELS = [
    {"name": "skulltula", "object": "object_st", "skel": "object_st_Skel_005298",
     # EnSt / EnSw sAnimationInfo: idle loop, (land), (hit the ground / bounce)
     "anims": ["object_st_Anim_000304", "object_st_Anim_005B98", "object_st_Anim_0055A8"],
     "parts": ["gSkulltulaTokenDL"]},
    {"name": "scrub", "object": "object_hintnuts", "skel": "gHintNutsSkel",
     "anims": ["gHintNutsStandAnim", "gHintNutsUpAnim", "gHintNutsBurrowAnim", "gHintNutsLookAroundAnim",
               "gHintNutsSpitAnim", "gHintNutsUnburrowAnim", "gHintNutsRunAnim", "gHintNutsFreezeAnim",
               "gHintNutsTalkAnim"],
     "parts": ["gHintNutsNutDL", "gHintNutsFlowerDL"]},
    {"name": "larva", "object": "object_gol", "skel": "gObjectGolSkel",
     "anims": ["gObjectGolStandAnim", "gObjectGolRunningAnim", "gObjectGolPrepareJumpAnim",
               "gObjectGolJumpHeadbuttAnim", "gObjectGolLandFromJumpAnim", "gObjectGolDamagedAnim",
               "gObjectGolDeathAnim", "gObjectGolDeadTwitchingAnim"],
     "parts": ["gObjectGolEggDL"]},
]


def new_state():
    return {"tex": None, "tex_on": False, "combine": combine_mode(["G_CC_SHADE"]),
            "prim": (255, 255, 255), "env": (255, 255, 255), "lit": True, "texgen": False,
            "scale_s": 0xFFFF, "scale_t": 0xFFFF, "cms": "G_TX_CLAMP", "cmt": "G_TX_CLAMP",
            "shift_s": 0, "shift_t": 0, "uls": 0, "ult": 0, "tlut": None, "face_slot": 0}


def build(root):
    obj = root / "assets" / "objects" / KIND["object"]
    names = re.findall(r"&(\w+)", read_inc(obj / "gDekubabaHeadLimbs.inc.c"))
    limbs = []
    for n in names:
        limb = cn.parse_standard_limb(read_inc(obj / (n + ".inc.c")))
        limb["name"] = n
        limbs.append(limb)
    # SkelAnime_DrawOpa loads one matrix per limb that has a display list.
    mtx = 0
    for limb in limbs:
        limb["mtx"] = mtx if limb["dl"] != "NULL" else -1
        mtx += limb["dl"] != "NULL"
    clc.SEGMENT_TEXTURES, clc.FACE_SLOTS = {}, {}
    conv = cn.NpcConverter(root, KIND)
    # group 0: the head; 1 + n: PARTS[n].
    conv.group = 0
    for limb in limbs:
        if limb["dl"] != "NULL":
            conv.run_dl(limb["dl"], limb["mtx"], new_state())
    for i, dl in enumerate(PARTS):
        conv.group = 1 + i
        conv.run_dl(dl, 0, new_state())
    return limbs, conv, mtx


def build_model(root, spec):
    """A standard skeleton (SkelAnime_DrawOpa) and its parts: (limbs, conv,
    matrix count). Group 0 is the skeleton, 1 + n part n."""
    obj = root / "assets" / "objects" / spec["object"]
    seg = re.search(r"(\w+),\s*//\s*segment", read_inc(obj / (spec["skel"] + ".inc.c"))).group(1)
    names = re.findall(r"&(\w+)", read_inc(obj / (seg + ".inc.c")))
    limbs = []
    for n in names:
        limb = cn.parse_standard_limb(read_inc(obj / (n + ".inc.c")))
        limb["name"] = n
        limbs.append(limb)
    mtx = 0
    for limb in limbs:
        limb["mtx"] = mtx if limb["dl"] != "NULL" else -1
        mtx += limb["dl"] != "NULL"
    kind = {"name": spec["name"], "object": spec["object"], "anim_object": spec["object"], "skel": spec["skel"],
            "faces": {}, "env": {}}
    clc.SEGMENT_TEXTURES, clc.FACE_SLOTS = {}, {}
    conv = cn.NpcConverter(root, kind)
    conv.group = 0
    for limb in limbs:
        if limb["dl"] != "NULL":
            conv.run_dl(limb["dl"], limb["mtx"], new_state())
    for i, dl in enumerate(spec["parts"]):
        conv.group = 1 + i
        conv.run_dl(dl, 0, new_state())
    return limbs, conv, mtx, kind


def ds_texel(r, g, b, a):
    return (0x8000 if a >= 128 else 0) | ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3)


def mesh_text(pre, conv, group, tex_base=0):
    batches = {}
    for mat, verts, g in conv.tris:
        if g == group:
            batches.setdefault(mat, []).append(verts)
    vtx, rows, first = [], [], 0
    for mat in sorted(batches):
        rgb, lit, tex, flags, desc, slot = conv.material_info[mat]
        for verts in batches[mat]:
            for v in verts:
                a, b, c = v["nrm"]
                if v["lit"]:
                    a, b, c = s8(a), s8(b), s8(c)
                u, t = (to_t16(v["u"]), to_t16(v["v"])) if tex >= 0 else (0, 0)
                vtx.append("    {%d, %d, %d, %d, %d, %d, %d, %d, %d}," % (
                    v["pos"][0], v["pos"][1], v["pos"][2], a, b, c, u, t, v["mtx"]))
        count = len(batches[mat]) * 3
        rows.append("    {%3d, %3d, %3d, %d, %2d, 0, 0x%05X, %5d, %5d, 0}, // %s" % (
            round(rgb[0] * 255), round(rgb[1] * 255), round(rgb[2] * 255), 1 if lit else 0,
            tex + tex_base if tex >= 0 else tex, flags, first, count, desc))
        first += count
    text = "static const LinkVertex %svertices[%d] = {\n%s\n};\nstatic const LinkBatch %sbatches[%d] = {\n%s\n};\n" % (
        pre, len(vtx), "\n".join(vtx), pre, len(rows), "\n".join(rows))
    return text, len(rows), first // 3


def parse_placements(root):
    out = []
    pat = (r"(ACTOR_\w+),\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*pos\s*\{\s*" +
           NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*rot\s*" + NUM + r"[^,]*,\s*//\s*params")
    for folder, index in SCENES:
        scene_dir = root / "assets" / "scenes" / folder
        for f in sorted(scene_dir.glob("*_room_*_ActorEntryList.inc.c")):
            if "AltHeaders" in f.name:
                continue          # the main (child daytime) layer only
            for m in re.finditer(pat, read_inc(f)):
                if m.group(1) not in ENEMY_ACTORS:
                    continue
                x, y, z, _, ry, _, params = (num(g) for g in m.groups()[1:])
                room = int(re.search(r"_room_(\d+)_", f.name).group(1))
                out.append((index, ENEMY_ACTORS[m.group(1)], room, x, y, z, ry, params & 0xFFFF, f.name))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--out", default="dsi-player-movement/source/enemy_model.h")
    args = ap.parse_args()
    root = Path(args.extracted)
    limbs, conv, mtx_count = build(root)
    anims = [cn.load_animation(root, KIND, a, 0, -1, False, len(limbs)) for a in ANIMS]
    placements = parse_placements(root)

    # The other models, their textures appended after the Deku Baba's.
    all_textures = list(conv.texture_data)
    model_texts, model_rows = [], []
    for k, spec in enumerate(MODELS):
        m_limbs, m_conv, m_mtx, m_kind = build_model(root, spec)
        base = len(all_textures)
        all_textures += m_conv.texture_data
        pre = "%s_" % spec["name"]
        body, nb, nt = mesh_text(pre, m_conv, 0, base)
        m_anims = [cn.load_animation(root, m_kind, a, 0, -1, False, len(m_limbs)) for a in spec["anims"]]
        stride = (len(m_limbs) + 1) * 3
        anim_parts, anim_rows2 = [], []
        for i, a in enumerate(m_anims):
            rows = ["    " + ", ".join(str(v) for v in a["data"][f * stride:(f + 1) * stride]) + ","
                    for f in range(a["frames"])]
            anim_parts.append("static const s16 %sanim_%d[%d] = { // %s\n%s\n};" % (
                pre, i, a["frames"] * stride, a["name"], "\n".join(rows)))
            anim_rows2.append("    {%sanim_%d, %d, 0}, // %s" % (pre, i, a["frames"], a["name"]))
        parts_text, parts_rows = [], []
        for i, dl in enumerate(spec["parts"]):
            text, pnb, pnt = mesh_text("%spart%d_" % (pre, i), m_conv, 1 + i, base)
            parts_text.append("// %s\n%s" % (dl, text))
            parts_rows.append("    {%spart%d_vertices, %spart%d_batches, %d, %d}, // %s" % (pre, i, pre, i, pnb, pnt, dl))
        model_texts.append("""// ---- %s (%s): %d triangles ----
static const LinkLimb %slimbs[%d] = {
%s
};
%s
%s
static const NpcAnim %sanims[%d] = {
%s
};
%s
static const EnemyMesh %sparts[%d] = {
%s
};
""" % (spec["name"], spec["skel"], nt, pre, len(m_limbs),
       "\n".join("    {%d, %d, %d, %d, %d, %d}, // %s" % (l["pos"] + (l["child"], l["sibling"], l["mtx"], l["name"]))
                 for l in m_limbs),
       body, "\n".join(anim_parts), pre, len(m_anims), "\n".join(anim_rows2), "\n".join(parts_text),
       pre, max(1, len(spec["parts"])), "\n".join(parts_rows)))
        model_rows.append("    {%slimbs, %d, %d, %svertices, %sbatches, %d, %d, %sanims, %d, %sparts, %d}, // %s" % (
            pre, len(m_limbs), m_mtx, pre, pre, nb, nt, pre, len(m_anims), pre, len(spec["parts"]), spec["name"]))
        for w in sorted(m_conv.warnings):
            print("warning (%s):" % spec["name"], w, file=sys.stderr)
        print("%s: %d limbs, %d triangles, %d textures, anims %s" % (
            spec["name"], len(m_limbs), nt, len(m_conv.texture_data), [a["frames"] for a in m_anims]))

    tex_text, tex_rows = [], []
    for i, t in enumerate(all_textures):
        words = [ds_texel(*p) for p in t["pixels"]]
        rows = ["    " + ", ".join("0x%04X" % w for w in words[j:j + 16]) + "," for j in range(0, len(words), 16)]
        tex_text.append("static const u16 enemy_tex_%d[%d] __attribute__((aligned(4))) = { // %s\n%s\n};" % (
            i, len(words), t["name"], "\n".join(rows)))
        tex_rows.append("    {enemy_tex_%d, %d, %d}, // %s" % (i, t["w"], t["h"], t["name"]))

    head_text, head_batches, head_tris = mesh_text("baba_head_", conv, 0)
    part_texts, part_rows = [], []
    for i, dl in enumerate(PARTS):
        text, nb, nt = mesh_text("baba_part%d_" % i, conv, 1 + i)
        part_texts.append("// %s\n%s" % (dl, text))
        part_rows.append("    {baba_part%d_vertices, baba_part%d_batches, %d, %d}, // %s" % (i, i, nb, nt, dl))
    stride = (len(limbs) + 1) * 3
    anim_text, anim_rows = [], []
    for i, a in enumerate(anims):
        rows = ["    " + ", ".join(str(v) for v in a["data"][f * stride:(f + 1) * stride]) + ","
                for f in range(a["frames"])]
        anim_text.append("static const s16 baba_anim_%d[%d] = { // %s\n%s\n};" % (
            i, a["frames"] * stride, a["name"], "\n".join(rows)))
        anim_rows.append("    {baba_anim_%d, %d, 0}," % (i, a["frames"]))
    place_rows = ["    {%d, %d, %d, %d, %d, %d, %d, 0x%04X}, // %s" % p for p in placements]

    text = """// GENERATED by scripts/convert_enemies.py from a local ZeldaRET extraction.
// Contains Nintendo model data: DO NOT COMMIT OR DISTRIBUTE.
#ifndef ENEMY_MODEL_H
#define ENEMY_MODEL_H

#define ENEMY_TEXTURE_COUNT %d
#define ENEMY_PLACEMENT_COUNT %d
#define BABA_LIMB_COUNT %d
#define BABA_MTX_COUNT %d
#define BABA_PART_COUNT %d

%s

static const LinkTexture enemy_textures[ENEMY_TEXTURE_COUNT] = {
%s
};

// ---- Deku Baba head (gDekubabaHeadSkel): %d triangles ----
static const LinkLimb baba_limbs[BABA_LIMB_COUNT] = {
%s
};
%s
%s
static const NpcAnim baba_anims[%d] = {
%s
};

%s
static const EnemyMesh baba_parts[BABA_PART_COUNT] = {
%s
};

static const EnemyPlacement enemy_placements[ENEMY_PLACEMENT_COUNT] = {
    // scene, kind, room, x, y, z, yaw, params
%s
};

#define BABA_HEAD_BATCH_COUNT %d
#define BABA_HEAD_TRI_COUNT %d

%s
// The models after the Deku Baba (enemy.h ENEMY_MODEL_SKULLTULA...): limbs,
// limb count, matrix count, mesh, animations, parts.
#define ENEMY_MODEL_EXTRA_COUNT %d
static const EnemyModel enemy_models_extra[ENEMY_MODEL_EXTRA_COUNT] = {
%s
};

#endif
""" % (len(all_textures), len(placements), len(limbs), mtx_count, len(PARTS),
       "\n".join(tex_text), "\n".join(tex_rows), head_tris,
       "\n".join("    {%d, %d, %d, %d, %d, %d}, // %s" % (l["pos"] + (l["child"], l["sibling"], l["mtx"], l["name"]))
                 for l in limbs),
       head_text, "\n".join(anim_text), len(anims), "\n".join(anim_rows),
       "\n".join(part_texts), "\n".join(part_rows), "\n".join(place_rows), head_batches, head_tris,
       "\n".join(model_texts), len(MODELS), "\n".join(model_rows))
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text)
    for w in sorted(conv.warnings):
        print("warning:", w, file=sys.stderr)
    print("Deku Baba: %d limbs, head %d triangles, parts %s, %d textures, chomp %d frames" % (
        len(limbs), head_tris, [mesh_text("x", conv, 1 + i)[2] for i in range(len(PARTS))],
        len(conv.texture_data), anims[0]["frames"]))
    print("placements: %d" % len(placements))
    print("textures: %d, %d bytes of VRAM" % (len(all_textures), sum(t["w"] * t["h"] * 2 for t in all_textures)))
    print("wrote %s" % out)


if __name__ == "__main__":
    main()
