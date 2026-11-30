#!/usr/bin/env python3
"""Convert the dialogue a scene needs from a local ZeldaRET extraction.

Reads `extracted/<version>/text/message_data.h` (the English messages: the
NES block of each DEFINE_MESSAGE) and writes
`dsi-player-movement/source/text_model.h` with:

  * the messages spoken by the converted townspeople (see convert_npcs.py)
    and shown by the scenes' signs, plus every message they lead on to,
    encoded for the DS text box (below),
  * the signs: position, facing and message, from the scenes' actor lists
    (EnKanban shows message 0x0300 | params).

Encoding (one byte stream per message, 0-terminated):
  0x20-0x7E  text            0x0A  new line
  0x01       box break (wait for A)
  0x02 c     colour c (0 default, 1 red, 2 green, 3 blue, 4 light blue, 5 purple, 6 yellow, 7 black)
  0x04 / 05  two / three choices (the last lines are the options)
  0x06 hi lo continue with message hi << 8 | lo
  0x07 n     box break after n frames (20 Hz)
  0x08 n     close after n frames
  0x09 / 0B  quick text on / off (printed at once)
  0x0C       end (the speaker decides what happens next)
The player's name is written in as "Link". Button symbols become their
letters; other characters the DS font lacks become "?".

The generated header contains Nintendo's game text. It is gitignored and must
never be committed. This script contains no game text.
"""
import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import convert_npcs  # noqa: E402
from convert_link_child import NUM, num, read_inc  # noqa: E402

COLORS = {"DEFAULT": 0, "RED": 1, "ADJUSTABLE": 2, "BLUE": 3, "LIGHTBLUE": 4, "PURPLE": 5, "YELLOW": 6,
          "BLACK": 7}
PLAYER_NAME = "Link"
# Font symbols in the extraction (Unicode) -> what the 8x8 DS font can show.
SYMBOLS = {
    "Ⓐ": "A", "Ⓑ": "B", "Ⓒ": "C", "Ⓛ": "L", "Ⓡ": "R", "Ⓩ": "Z",
    "▲": "^", "▼": "v", "◀": "<", "▶": ">", "‘": "'", "’": "'",
    "“": '"', "”": '"', "…": "...", "é": "e", "è": "e", "ê": "e", "à": "a",
    "â": "a", "ô": "o", "û": "u", "î": "i", "ç": "c", "ü": "u", "ö": "o",
    "ä": "a", "ß": "ss", "À": "A", "É": "E", "—": "-", "–": "-",
}
TOKEN = re.compile(r'\s+|/\*.*?\*/|"((?:[^"\\]|\\.)*)"|([A-Z_][A-Z0-9_]*)(\s*\(([^()]*)\))?', re.S)


def split_args(text):
    out, depth, cur = [], 0, ""
    for ch in text:
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
            continue
        depth += ch == "("
        depth -= ch == ")"
        cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def parse_messages(path):
    """id -> (box type, position, MSG body) for the English text."""
    s = Path(path).read_text(encoding="utf-8", errors="replace")
    out = {}
    for m in re.finditer(r"DEFINE_MESSAGE(_NES|_JPN)?\(", s):
        # Find the matching parenthesis.
        i, depth = m.end(), 1
        in_str = False
        while depth:
            c = s[i]
            if in_str:
                if c == "\\":
                    i += 1
                elif c == '"':
                    in_str = False
            elif c == '"':
                in_str = True
            elif c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
            i += 1
        args = split_args(s[m.end():i - 1])
        variant = m.group(1)
        if variant == "_JPN":
            continue
        msgs = args[3:]
        english = msgs[0] if variant == "_NES" else (msgs[1] if len(msgs) > 1 else "")
        body = re.fullmatch(r"MSG\((.*)\)", english.strip(), re.S)
        if not body or "MISSING" in body.group(1)[:20]:
            continue
        out[num(args[0])] = (args[1], args[2], body.group(1))
    return out


def unescape(text):
    return text.encode("latin-1", "backslashreplace").decode("unicode_escape") if "\\" in text else text


def encode(body, unknown):
    """MSG body -> (bytes, [message ids it continues with])."""
    out, nexts = bytearray(), []
    pos = 0
    while pos < len(body):
        m = TOKEN.match(body, pos)
        if not m:
            raise ValueError("cannot parse message at: %r" % body[pos:pos + 20])
        pos = m.end()
        if m.group(1) is not None:
            for ch in unescape(m.group(1)):
                if ch == "\n":
                    out.append(0x0A)
                elif 0x20 <= ord(ch) <= 0x7E:
                    out.append(ord(ch))
                elif ch in SYMBOLS:
                    out += SYMBOLS[ch].encode("ascii")
                else:
                    unknown.add(ord(ch))
                    out.append(ord("?"))
            continue
        name = m.group(2)
        if not name:
            continue
        args = split_args(m.group(4)) if m.group(3) else []
        if name == "BOX_BREAK":
            out.append(0x01)
        elif name == "COLOR":
            out += bytes((0x02, COLORS.get(args[0], 0)))
        elif name == "NAME":
            out += PLAYER_NAME.encode("ascii")
        elif name == "TWO_CHOICE":
            out.append(0x04)
        elif name == "THREE_CHOICE":
            out.append(0x05)
        elif name == "TEXTID":
            t = num(args[0])
            out += bytes((0x06, t >> 8, t & 0xFF))
            nexts.append(t)
        elif name == "BOX_BREAK_DELAYED":
            out += bytes((0x07, min(255, num(args[0]))))
        elif name == "FADE":
            out += bytes((0x08, min(255, num(args[0]))))
        elif name == "QUICKTEXT_ENABLE":
            out.append(0x09)
        elif name == "QUICKTEXT_DISABLE":
            out.append(0x0B)
        elif name in ("EVENT", "PERSISTENT"):
            out.append(0x0C)
        elif name == "SHIFT":
            out += b" " * max(0, round(num(args[0]) / 8))   # pixels -> 8-pixel DS characters
        # Everything else (sound effects, item icons, text speed, backgrounds,
        # unskippable, ocarina) has no effect on the DS text box yet.
    out.append(0)
    return bytes(out), nexts


def parse_signs(root, scene_folder, scene_index):
    scene_dir = root / "assets" / "scenes" / scene_folder
    out = []
    for f in sorted(scene_dir.glob("*_room_*_ActorEntryList.inc.c")):
        if "AltHeaders" in f.name:
            continue
        pat = (r"ACTOR_EN_KANBAN,\s*\{\s*" + NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*pos\s*\{\s*" +
               NUM + r",\s*" + NUM + r",\s*" + NUM + r"\s*\},\s*//\s*rot\s*" + NUM + r"[^,]*,\s*//\s*params")
        for m in re.finditer(pat, read_inc(f)):
            x, y, z, _, ry, _, params = (num(g) for g in m.groups())
            out.append({"scene": scene_index, "pos": (x, y, z), "yaw": ry, "text": (params & 0xFFFF) | 0x300})
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--out", default="dsi-player-movement/source/text_model.h")
    args = ap.parse_args()
    root = Path(args.extracted)
    messages = parse_messages(root / "text" / "message_data.h")
    signs = []
    for folder, index in convert_npcs.SCENES:
        signs += parse_signs(root, folder, index)
    # The messages of the items the Deku Tree's chests hold (sGetItemTable):
    # the Slingshot, the dungeon map, the compass, a recovery heart.
    # The Deku Tree's Deku Scrubs (Actor_SetTextWithPrefix: 0x1000 | params >> 8).
    item_messages = {0x0030, 0x0066, 0x0067, 0x0055, 0x101A, 0x109B, 0x109C,
                     0x0080, 0x00C6}   # the Kokiri's Emerald, Gohma's Heart Container
    wanted = sorted({t for t in convert_npcs.all_talk_ids() if t} | {s["text"] for s in signs} | item_messages)
    unknown, encoded, missing = set(), {}, []
    queue = list(wanted)
    while queue:
        t = queue.pop()
        if t in encoded:
            continue
        if t not in messages:
            missing.append(t)
            continue
        data, nexts = encode(messages[t][2], unknown)
        encoded[t] = (messages[t][0], messages[t][1], data)
        queue += nexts
    if missing:
        print("warning: messages not found: %s" % ", ".join("0x%04X" % t for t in sorted(missing)), file=sys.stderr)
    if unknown:
        print("characters shown as '?': %s" % ", ".join("U+%04X" % c for c in sorted(unknown)), file=sys.stderr)
    blob, table = bytearray(), []
    box_types = {"TEXTBOX_TYPE_BLACK": 0, "TEXTBOX_TYPE_WOODEN": 1, "TEXTBOX_TYPE_BLUE": 2,
                 "TEXTBOX_TYPE_OCARINA": 3, "TEXTBOX_TYPE_NONE_BOTTOM": 4, "TEXTBOX_TYPE_NONE_NO_SHADOW": 5}
    for t in sorted(encoded):
        box, pos, data = encoded[t]
        table.append("    {0x%04X, %d, %d}," % (t, box_types.get(box, 0), len(blob)))
        blob += data
    rows = ["    " + ", ".join("0x%02X" % b for b in blob[k:k + 20]) + "," for k in range(0, len(blob), 20)]
    sign_rows = ["    {%d, %d, %d, %d, %d, 0x%04X}," % ((s["scene"],) + s["pos"] + (s["yaw"], s["text"])) for s in signs]
    text = """// GENERATED by scripts/convert_text.py from a local ZeldaRET extraction.
// Contains Nintendo game text: DO NOT COMMIT OR DISTRIBUTE.
#ifndef TEXT_MODEL_H
#define TEXT_MODEL_H

#define TEXT_MESSAGE_COUNT %d
#define TEXT_SIGN_COUNT %d

static const u8 text_data[%d] = {
%s
};

static const TextMessage text_messages[TEXT_MESSAGE_COUNT] = {
    // id, box type (0 black, 1 wooden sign, 2 blue), offset into text_data
%s
};

static const TextSign text_signs[TEXT_SIGN_COUNT] = {
    // scene, x, y, z, yaw, message
%s
};

#endif
""" % (len(table), max(1, len(signs)), len(blob), "\n".join(rows), "\n".join(table),
       "\n".join(sign_rows) or "    {255, 0, 0, 0, 0, 0},")
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_text(text)
    print("messages: %d of %d in the game (%d requested, %d reached through follow-ons), %d bytes" % (
        len(encoded), len(messages), len(wanted), len(encoded) - len(set(wanted) & set(encoded)), len(blob)))
    print("signs: %d" % len(signs))
    print("wrote", args.out)


if __name__ == "__main__":
    main()
