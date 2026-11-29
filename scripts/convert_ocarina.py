#!/usr/bin/env python3
"""Convert the Fairy Ocarina for the DSi prototype.

Writes dsi-player-movement/source/ocarina_model.h with:

  * the ocarina's sounds from the extraction: the instrument sequence 0
    plays Link's notes with (Soundfont 0 instrument 52,
    OCARINA_INSTRUMENT_DEFAULT) and the one the songs' fanfares play them
    with (Soundfont 0 instrument 53), as 16-bit PCM with their envelopes,
  * the twelve songs' notes (pitch, length, volume), read from the
    decompilation's sOcarinaSongNotes (src/audio/game/general.c), which the
    game uses to recognise and play back songs,
  * the staff's textures: the note-staff message background, the treble
    clef and the five note-button icons.

The generated header contains Nintendo's game data. It is gitignored and must
never be committed. This script itself contains no game data.

Usage:
  python scripts/convert_ocarina.py [--extracted extracted/ntsc-1.2]
      [--reference ../oot-reference] [--out dsi-player-movement/source/ocarina_model.h]
"""
import argparse
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import convert_music as cm  # noqa: E402
import convert_pause as cp  # noqa: E402

PLAYER_PROGRAM = 52     # seq 0 ARRAY_5F30[OCARINA_INSTRUMENT_DEFAULT - 1] (AudioOcarina writes the id - 1 to IO port 7)
PLAYBACK_PROGRAM = 53   # the song fanfares (Sequence_68...73)
SONGS = 12              # OCARINA_SONG_MINUET .. OCARINA_SONG_STORMS
PITCHES = {"C4": 0, "DFLAT4": 1, "D4": 2, "EFLAT4": 3, "E4": 4, "F4": 5, "GFLAT4": 6, "G4": 7, "AFLAT4": 8,
           "A4": 9, "BFLAT4": 10, "B4": 11, "C5": 12, "DFLAT5": 13, "D5": 14, "EFLAT5": 15, "NONE": 255}
TOP_PITCH = 39 + 15     # OOT semitone of the highest note (E-flat 5)


def instrument(audio, program):
    root = ET.parse(audio / "soundfonts" / "Soundfont_0.xml").getroot()
    bank_path = root.get("SampleBank").split("/")[-1]
    bank = ET.parse(audio / "samplebanks" / bank_path).getroot()
    files = {s.get("Name"): audio / "samples" / bank.get("Name") / Path(s.get("Path")).name.replace(".aifc", ".wav")
             for s in bank.findall("Sample")}
    envs = {e.get("Name"): (int(e.get("Release")), [(int(p.get("Delay")), int(p.get("Arg"))) for p in e.findall("Point")])
            for e in root.find("Envelopes").findall("Envelope")}
    inst = next(i for i in root.find("Instruments").findall("Instrument") if int(i.get("ProgramNumber")) == program)
    release, points = envs[inst.get("Envelope")]
    release = int(inst.get("Release", release))
    info = cm.read_wav(files[inst.get("Sample")])
    pcm, loop = info["pcm"], -1
    if info["loop"] and info["loop"][1] > info["loop"][0]:
        start, end = info["loop"]
        pcm, loop = pcm[:end], start
    base = cm.note_number(inst.get("BaseNote")) + 21 if inst.get("BaseNote") else info["unity"]
    rate = info["rate"]

    def align(pcm, loop):
        if loop < 0:
            return (pcm + [0] if len(pcm) & 1 else pcm), loop
        if (len(pcm) - loop) & 1:
            pcm = pcm + pcm[loop:]
        if loop & 1:
            pcm, loop = [pcm[0]] + pcm, loop + 1
        return pcm, loop

    pcm, loop = align(pcm, loop)
    while rate * 2 ** ((TOP_PITCH + 21 - base) / 12.0) > cm.DS_MAX_FREQ:
        pcm = [(pcm[i] + pcm[i + 1]) // 2 for i in range(0, len(pcm), 2)]
        rate //= 2
        if loop >= 0:
            loop //= 2
        pcm, loop = align(pcm, loop)
    return {"name": inst.get("Sample"), "pcm": pcm, "rate": rate, "base": base, "loop": loop,
            "release": release, "points": points[:8], "program": program}


def songs(reference):
    text = (reference / "src" / "audio" / "game" / "general.c").read_text(encoding="utf-8", errors="replace")
    body = text[text.index("OcarinaNote sOcarinaSongNotes[OCARINA_SONG_MAX][20] = {"):]
    out = []
    for block in re.finditer(r"//\s*(OCARINA_SONG_\w+)\s*\{(.*?)\n    \},", body, re.S):
        notes = []
        for m in re.finditer(r"\{\s*OCARINA_PITCH_(\w+),\s*(?:FRAMERATE_CONST\(\s*(\d+)\s*,\s*\d+\s*\)|(\d+)),\s*(\d+)",
                             block.group(2)):
            notes.append((PITCHES[m.group(1)], int(m.group(2) or m.group(3)), int(m.group(4))))
        out.append((block.group(1), notes))
        if len(out) == SONGS:
            break
    if len(out) != SONGS:
        raise SystemExit("could not read the songs from %s" % reference)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--reference", default="../oot-reference")
    ap.add_argument("--out", default="dsi-player-movement/source/ocarina_model.h")
    args = ap.parse_args()
    audio = Path(args.extracted) / "assets" / "audio"
    sounds = [instrument(audio, PLAYER_PROGRAM), instrument(audio, PLAYBACK_PROGRAM)]
    song_list = songs(Path(args.reference))

    tex = cp.Out(args.extracted)
    tex.add_png("gNoteStaffMessageBackgroundTex", cp.FMT_I4)
    tex.add_png("gOcarinaTrebleClefTex", cp.FMT_I4)
    for n in ("A", "CDown", "CRight", "CLeft", "CUp"):       # OCARINA_BTN_* order
        tex.add_png("gOcarinaBtnIcon%sTex" % n, cp.FMT_I4)

    parts = []
    pcm_index = {}      # the two instruments share the ocarina sample: store it once
    for i, s in enumerate(sounds):
        if s["name"] in pcm_index:
            continue
        pcm_index[s["name"]] = i
        rows =["    " + ", ".join(str(v) for v in s["pcm"][k:k + 24]) + "," for k in range(0, len(s["pcm"]), 24)]
        parts.append("static const s16 ocarina_pcm_%d[%d] __attribute__((aligned(4))) = { // %s\n%s\n};" % (
            i, len(s["pcm"]), s["name"], "\n".join(rows)))
    sample_rows = ["    {ocarina_pcm_%d, %d, %d, %d, %d}, // program %d" % (
        pcm_index[s["name"]], len(s["pcm"]), s["rate"], s["base"], s["loop"], s["program"]) for i, s in enumerate(sounds)]
    env_rows = ["    {%d, %d, {%s}}," % (s["release"], len(s["points"]), ", ".join("{%d, %d}" % p for p in s["points"]))
                for s in sounds]
    song_rows = []
    for name, notes in song_list:
        song_rows.append("    { %d, { %s } }, // %s" % (
            len(notes), ", ".join("{%d, %d, %d}" % n for n in notes), name))
    tex_parts, tex_rows = [], []
    for i, (name, fmt, tw, th, w, h, data, pal) in enumerate(tex.entries):
        words = [int.from_bytes(data[j:j + 4].ljust(4, b"\0"), "little") for j in range(0, len(data), 4)]
        lines = ["    " + ", ".join("0x%08X" % v for v in words[k:k + 8]) + "," for k in range(0, len(words), 8)]
        tex_parts.append("static const u32 ocarina_tex_%d[%d] = { // %s\n%s\n};" % (i, len(words), name, "\n".join(lines)))
        pl = ["    " + ", ".join("0x%04X" % v for v in pal[k:k + 16]) + "," for k in range(0, len(pal), 16)]
        tex_parts.append("static const u16 ocarina_pal_%d[%d] __attribute__((aligned(4))) = {\n%s\n};" % (
            i, len(pal), "\n".join(pl)))
        tex_rows.append("    {ocarina_tex_%d, ocarina_pal_%d, %d, %d, %d, %d, %d, %d}, // %s" % (
            i, i, len(pal), fmt, tw, th, w, h, name))

    text = """// GENERATED by scripts/convert_ocarina.py from a local ZeldaRET extraction and
// decompilation. Contains Nintendo game data: DO NOT COMMIT OR DISTRIBUTE.
#ifndef OCARINA_MODEL_H
#define OCARINA_MODEL_H

%s

// 0: Link's notes (Soundfont 0 instrument 52), 1: song playback (instrument 53).
static const MusicSample ocarina_samples[2] = {
%s
};
static const MusicEnvelope ocarina_envelopes[2] = {
%s
};

// sOcarinaSongNotes: pitch (semitones above middle C, 255 = rest), length
// (60 Hz frames), volume.
static const OcarinaSong ocarina_songs[%d] = {
%s
};

%s

// Staff background, treble clef, then the note buttons A, C-down, C-right,
// C-left, C-up.
static const PauseTexture ocarina_textures[%d] = {
%s
};

#endif
""" % ("\n".join(parts), "\n".join(sample_rows), "\n".join(env_rows), SONGS, "\n".join(song_rows),
       "\n".join(tex_parts), len(tex.entries), "\n".join(tex_rows))
    Path(args.out).write_text(text)
    for name, notes in song_list:
        print("%-26s %s" % (name, " ".join(str(n[0]) for n in notes if n[0] != 255)))
    print("samples: %s" % ", ".join("%s %d Hz %d KiB" % (s["name"], s["rate"], len(s["pcm"]) // 512) for s in sounds))
    print("wrote %s" % args.out)


if __name__ == "__main__":
    main()
