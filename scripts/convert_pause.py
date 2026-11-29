#!/usr/bin/env python3
"""Convert OOT's pause menu (the "kaleido scope") textures for the DSi prototype.

Reads a local ZeldaRET extraction and writes dsi-player-movement/source/
pause_model.h with, in DS texture formats:

  * the four pages' backgrounds (Select Item, Map, Quest Status, Equipment;
    English titles): each page's 3x5 grid of 80x32 IA8 tiles joined into one
    240x160 image, stored as a 256x128 and a 256x32 texture, 16 grey levels
    (4 bits per texel, index 0 transparent),
  * the item and equipment icons the prototype has (Deku Stick, Deku Nut,
    Kokiri Sword, Deku Shield, Kokiri Tunic, Kokiri Boots), their names, the
    cursor corners, the equipped-item outline, the info panel and ammo digits,
  * the world map (CI8, 256 colours), the clouds over undiscovered areas
    (with 3-bit alpha), the location dot, the area box, "Current Position"
    and Kokiri Forest's name.

Textures are padded to powers of two; each entry records the size used.

The generated header contains Nintendo's textures. It is gitignored and must
never be committed. This script itself contains no game data.

Usage:
  python scripts/convert_pause.py [--extracted extracted/ntsc-1.2]
      [--out dsi-player-movement/source/pause_model.h]

Standard library only (Python 3.8+).
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from convert_link_child import png_decode  # noqa: E402

TEX = "assets/textures/"
FMT_DIRECT, FMT_I4, FMT_PAL256, FMT_A3I5, FMT_PAL16 = 0, 1, 2, 3, 4   # PAUSE_FMT_* in pause.h

# Page backgrounds in PauseMenuPage order (ITEM, MAP, QUEST, EQUIP): the 15
# tiles column by column, as sItemPageBgQuadsENGTexs etc.
PAGES = {
    "item": ["gPauseSelectItem00ENGTex", "gPauseSelectItem01Tex", "gPauseSelectItem02Tex", "gPauseSelectItem03Tex",
             "gPauseSelectItem04Tex", "gPauseSelectItem10ENGTex", "gPauseSelectItem11Tex", "gPauseSelectItem12Tex",
             "gPauseSelectItem13Tex", "gPauseSelectItem14Tex", "gPauseSelectItem20ENGTex", "gPauseSelectItem21Tex",
             "gPauseSelectItem22Tex", "gPauseSelectItem23Tex", "gPauseSelectItem24Tex"],
    "map": ["gPauseMap00Tex", "gPauseMap01Tex", "gPauseMap02Tex", "gPauseMap03Tex", "gPauseMap04Tex",
            "gPauseMap10ENGTex", "gPauseMap11Tex", "gPauseMap12Tex", "gPauseMap13Tex", "gPauseMap14Tex",
            "gPauseMap20Tex", "gPauseMap21Tex", "gPauseMap22Tex", "gPauseMap23Tex", "gPauseMap24Tex"],
    "quest": ["gPauseQuestStatus00ENGTex", "gPauseQuestStatus01Tex", "gPauseQuestStatus02Tex",
              "gPauseQuestStatus03Tex", "gPauseQuestStatus04Tex", "gPauseQuestStatus10ENGTex",
              "gPauseQuestStatus11Tex", "gPauseQuestStatus12Tex", "gPauseQuestStatus13Tex",
              "gPauseQuestStatus14Tex", "gPauseQuestStatus20ENGTex", "gPauseQuestStatus21Tex",
              "gPauseQuestStatus22Tex", "gPauseQuestStatus23Tex", "gPauseQuestStatus24Tex"],
    "equip": ["gPauseEquipment00Tex", "gPauseEquipment01Tex", "gPauseEquipment02Tex", "gPauseEquipment03Tex",
              "gPauseEquipment04Tex", "gPauseEquipment10ENGTex", "gPauseEquipment11Tex", "gPauseEquipment12Tex",
              "gPauseEquipment13Tex", "gPauseEquipment14Tex", "gPauseEquipment20Tex", "gPauseEquipment21Tex",
              "gPauseEquipment22Tex", "gPauseEquipment23Tex", "gPauseEquipment24Tex"],
}
ICONS = ["gItemIconDekuStickTex", "gItemIconDekuNutTex", "gItemIconSwordKokiriTex", "gItemIconShieldDekuTex",
         "gItemIconTunicKokiriTex", "gItemIconBootsKokiriTex", "gItemIconOcarinaFairyTex",
         "gItemIconSlingshotTex"]
NAMES = ["gDekuStickItemNameENGTex", "gDekuNutItemNameENGTex", "gKokiriSwordItemNameENGTex",
         "gDekuShieldItemNameENGTex", "gKokiriTunicItemNameENGTex", "gKokiriBootsItemNameENGTex",
         "gFairyOcarinaItemNameENGTex", "gFairySlingshotItemNameENGTex"]
CURSORS = ["gPauseMenuCursorTopLeftTex", "gPauseMenuCursorTopRightTex", "gPauseMenuCursorBottomLeftTex",
           "gPauseMenuCursorBottomRightTex"]
# KaleidoScope_DrawWorldMap's cloudTexs, in WORLD_MAP_QUAD_CLOUDS_* order.
CLOUDS = ["gWorldMapCloudSacredForestMeadowTex", "gWorldMapCloudHyruleFieldTex", "gWorldMapCloudLonLonRanchTex",
          "gWorldMapCloudMarketTex", "gWorldMapCloudHyruleCastleTex", "gWorldMapCloudKakarikoVillageTex",
          "gWorldMapCloudGraveyardTex", "gWorldMapCloudDeathMountainTrailTex", "gWorldMapCloudGoronCityTex",
          "gWorldMapCloudZorasRiverTex", "gWorldMapCloudZorasDomainTex", "gWorldMapCloudZorasFountainTex",
          "gWorldMapCloudGerudoValleyTex", "gWorldMapCloudGerudosFortressTex", "gWorldMapCloudDesertColossusTex",
          "gWorldMapCloudLakeHyliaTex"]


def p2(n):
    v = 8
    while v < n:
        v *= 2
    return v


class Out:
    def __init__(self, root):
        self.root = Path(root)
        self.entries = []   # (name, fmt, w, h, used_w, used_h, data bytes, palette list or None)

    def find(self, name):
        hits = sorted((self.root / TEX).glob("*/" + name + ".*png"))
        if not hits:
            raise SystemExit("missing extracted texture: " + name)
        return hits[0]

    def load(self, name):
        return png_decode(self.find(name))

    def add(self, name, fmt, w, h, pixels):
        """pixels: row-major (r, g, b, a) of w x h; padded to a power of two."""
        tw, th = p2(w), p2(h)
        grid = [[(0, 0, 0, 0)] * tw for _ in range(th)]
        for y in range(h):
            for x in range(w):
                grid[y][x] = pixels[y * w + x]
        palette = None
        if fmt == FMT_DIRECT:
            words = []
            for row in grid:
                for r, g, b, a in row:
                    words.append((0x8000 if a >= 128 else 0) | ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3))
            data = b"".join(v.to_bytes(2, "little") for v in words)
        elif fmt == FMT_I4:
            # 16 grey levels; index 0 is transparent.
            idx = []
            for row in grid:
                for r, g, b, a in row:
                    idx.append(0 if a < 128 else 1 + (max(r, g, b) * 14 + 127) // 255)
            data = bytes(idx[i] | (idx[i + 1] << 4) for i in range(0, len(idx), 2))
            palette = [0] + [(v << 10) | (v << 5) | v for v in ((i * 31 + 7) // 14 for i in range(15))]
        elif fmt == FMT_A3I5:
            # 32 grey levels with 3-bit alpha.
            out = []
            for row in grid:
                for r, g, b, a in row:
                    out.append((min(31, max(r, g, b) >> 3)) | ((a >> 5) << 5))
            data = bytes(out)
            palette = [(i << 10) | (i << 5) | i for i in range(32)]
        elif fmt == FMT_PAL16:
            # 16 colours chosen by median cut (the world map: parchment tones).
            pixels_all = [px[:3] for row in grid for px in row]
            palette_rgb = median_cut(pixels_all, 16)
            cache = {}
            idx = []
            for c in pixels_all:
                if c not in cache:
                    cache[c] = min(range(len(palette_rgb)), key=lambda i: sum(
                        (a - b) ** 2 for a, b in zip(c, palette_rgb[i])))
                idx.append(cache[c])
            data = bytes(idx[i] | (idx[i + 1] << 4) for i in range(0, len(idx), 2))
            palette = [((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3) for r, g, b in palette_rgb]
            palette += [0] * (16 - len(palette))
        elif fmt == FMT_PAL256:
            colours = {}
            out = []
            for row in grid:
                for px in row:
                    key = px[:3]
                    if key not in colours:
                        if len(colours) >= 256:
                            raise SystemExit("%s: more than 256 colours" % name)
                        colours[key] = len(colours)
                    out.append(colours[key])
            data = bytes(out)
            palette = [0] * 256
            for (r, g, b), i in colours.items():
                palette[i] = ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3)
        else:
            raise SystemExit("bad format")
        self.entries.append((name, fmt, tw, th, w, h, data, palette))
        return len(self.entries) - 1

    def add_png(self, name, fmt):
        w, h, px = self.load(name)
        if ".i4." in self.find(name).name or ".i8." in self.find(name).name:
            # Intensity textures are their own alpha on the N64 (TEXEL0's
            # alpha is the intensity): clouds and the "Current Position" title.
            px = [(r, g, b, r) for r, g, b, _a in px]
        return self.add(name, fmt, w, h, px)


def median_cut(colours, n):
    """Split the colour box with the widest channel at its median until
    there are n boxes; each box's mean is a palette entry."""
    boxes = [list(colours)]
    while len(boxes) < n:
        best, axis, spread = -1, 0, -1
        for i, b in enumerate(boxes):
            if len(b) < 2:
                continue
            for a in range(3):
                vals = [c[a] for c in b]
                s = max(vals) - min(vals)
                if s > spread:
                    best, axis, spread = i, a, s
        if best < 0 or spread == 0:
            break
        b = sorted(boxes.pop(best), key=lambda c: c[axis])
        boxes += [b[:len(b) // 2], b[len(b) // 2:]]
    return [tuple(sum(c[a] for c in b) // len(b) for a in range(3)) for b in boxes]


def page_image(out, tiles):
    """Join the 15 tiles (column by column, five rows each) into 240x160."""
    W, H = 240, 160
    px = [(0, 0, 0, 0)] * (W * H)
    for i, t in enumerate(tiles):
        w, h, p = out.load(t)
        if (w, h) != (80, 32):
            raise SystemExit("%s: expected 80x32" % t)
        col, row = i // 5, i % 5
        for y in range(32):
            for x in range(80):
                px[(row * 32 + y) * W + col * 80 + x] = p[y * 80 + x]
    return px


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--out", default="dsi-player-movement/source/pause_model.h")
    args = ap.parse_args()
    out = Out(args.extracted)
    defines = []

    def define(name, index):
        defines.append("#define %s %d" % (name, index))

    for key in ("item", "map", "quest", "equip"):
        img = page_image(out, PAGES[key])
        top = out.add("page_%s_top" % key, FMT_I4, 240, 128, img[:240 * 128])
        out.add("page_%s_bottom" % key, FMT_I4, 240, 32, img[240 * 128:])
        define("PT_PAGE_%s" % key.upper(), top)
    for i, n in enumerate(ICONS):
        idx = out.add_png(n, FMT_DIRECT)
        if i == 0:
            define("PT_ICON_FIRST", idx)
    for i, n in enumerate(NAMES):
        idx = out.add_png(n, FMT_I4)
        if i == 0:
            define("PT_NAME_FIRST", idx)
    for i, n in enumerate(CURSORS):
        idx = out.add_png(n, FMT_I4)
        if i == 0:
            define("PT_CURSOR_FIRST", idx)
    define("PT_OUTLINE", out.add_png("gEquippedItemOutlineTex", FMT_I4))
    define("PT_INFO_LEFT", out.add_png("gInfoPanelBgLeftTex", FMT_I4))
    define("PT_INFO_RIGHT", out.add_png("gInfoPanelBgRightTex", FMT_I4))
    for d in range(10):
        idx = out.add_png("gAmmoDigit%dTex" % d, FMT_I4)
        if d == 0:
            define("PT_DIGIT_FIRST", idx)
    define("PT_WORLD_MAP", out.add_png("gWorldMapImageTex", FMT_PAL16))
    for i, n in enumerate(CLOUDS):
        idx = out.add_png(n, FMT_A3I5)
        if i == 0:
            define("PT_CLOUD_FIRST", idx)
    define("PT_MAP_DOT", out.add_png("gWorldMapDotTex", FMT_I4))
    define("PT_AREA_BOX", out.add_png("gWorldMapAreaBox2Tex", FMT_A3I5))   # WORLD_MAP_AREA_KOKIRI_FOREST
    define("PT_CURRENT_POSITION", out.add_png("gPauseCurrentPositionENGTex", FMT_A3I5))
    define("PT_KOKIRI_FOREST_NAME", out.add_png("gKokiriForestPointNameENGTex", FMT_I4))
    define("PT_KOKIRI_FOREST_POSITION", out.add_png("gKokiriForestPositionNameENGTex", FMT_I4))

    data_text, rows = [], []
    total = 0
    for i, (name, fmt, tw, th, w, h, data, pal) in enumerate(out.entries):
        words = [int.from_bytes(data[j:j + 4].ljust(4, b"\0"), "little") for j in range(0, len(data), 4)]
        lines = ["    " + ", ".join("0x%08X" % v for v in words[k:k + 8]) + "," for k in range(0, len(words), 8)]
        data_text.append("static const u32 pause_tex_%d[%d] = { // %s\n%s\n};" % (i, len(words), name, "\n".join(lines)))
        if pal is not None:
            pl = ["    " + ", ".join("0x%04X" % v for v in pal[k:k + 16]) + "," for k in range(0, len(pal), 16)]
            data_text.append("static const u16 pause_pal_%d[%d] __attribute__((aligned(4))) = {\n%s\n};" % (
                i, len(pal), "\n".join(pl)))
        rows.append("    {pause_tex_%d, %s, %d, %d, %d, %d, %d, %d}, // %s" % (
            i, "pause_pal_%d" % i if pal is not None else "NULL", len(pal) if pal else 0, fmt, tw, th, w, h, name))
        total += len(data)

    text = """// GENERATED by scripts/convert_pause.py from a local ZeldaRET extraction.
// Contains Nintendo's textures: DO NOT COMMIT OR DISTRIBUTE.
#ifndef PAUSE_MODEL_H
#define PAUSE_MODEL_H

#define PAUSE_TEXTURE_COUNT %d
#define PAUSE_TEXTURE_BYTES %d
%s

%s

static const PauseTexture pause_textures[PAUSE_TEXTURE_COUNT] = {
    // data, palette, palette size, format, texture width, height, used width, height
%s
};

#endif
""" % (len(out.entries), total, "\n".join(defines), "\n".join(data_text), "\n".join(rows))
    Path(args.out).write_text(text)
    print("%d textures, %d bytes of texture VRAM" % (len(out.entries), total))
    print("wrote %s" % args.out)


if __name__ == "__main__":
    main()
