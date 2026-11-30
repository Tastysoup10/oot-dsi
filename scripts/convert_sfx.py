#!/usr/bin/env python3
"""Render the game's sound effects for the DSi player prototype.

The effects are channel scripts in sequence 0 (the ZeldaRET decompilation's
assets/audio/sequences/seq_0.prg.seq, read in its disassembled form), playing
notes on soundfonts 0 and 1, the game's synthesised waves, and recorded
clips. Each effect listed in dsi-player-movement/source/sfx.h is run here
tick by tick (notes, rests, pitch slides, envelopes, release, volume) and
mixed down to one sample, written to dsi-player-movement/nitrofs/sfx/sfx.bin.

Link's voices pick one of several recordings at random each time: each one
is rendered, and the game chooses.

Not reproduced: vibrato, filters, reverb, stereo panning within an effect.

Usage: python scripts/convert_sfx.py [--extracted extracted/ntsc-1.2]
         [--reference ../oot-reference] [--wav-dir DIR]
The output contains Nintendo audio: do not commit it.
"""
import argparse
import math
import random
import re
import struct
import sys
import wave
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import convert_music as cm  # noqa: E402

OUT_RATE = 16384           # Hz
TICKS_PER_SECOND = 96.0    # sequence 0: tempo 120 * 48 tatums per beat
ENV_UNITS_PER_SECOND = 240.0
MAX_SECONDS = 3.0
GAIN = 0.75                # mix level (the game's effects at full volume)

FONTANY = {"FONTANY_INSTR_SFX": 126, "FONTANY_INSTR_DRUM": 127, "FONTANY_INSTR_SAWTOOTH": 128,
           "FONTANY_INSTR_TRIANGLE": 129, "FONTANY_INSTR_SINE": 130, "FONTANY_INSTR_SQUARE": 131,
           "FONTANY_INSTR_NOISE": 132, "FONTANY_INSTR_BELL": 133, "FONTANY_INSTR_8PULSE": 134,
           "FONTANY_INSTR_4PULSE": 135}
WAVE_TABLES = ["gSawtoothWaveSample", "gTriangleWaveSample", "gSineWaveSample", "gSquareWaveSample",
               "gWhiteNoiseSample", "D_8012EA90", "gEighthPulseWaveSample", "gQuarterPulseWaveSample"]


# ---------------------------------------------------------------------------
# The script
# ---------------------------------------------------------------------------

class Script:
    """seq_0.prg.seq: instructions by address, labels, arrays and envelopes."""

    def __init__(self, path):
        self.ins, self.labels, self.arrays, self.envelopes = {}, {}, {}, {}
        order, pending, block, block_name = [], [], None, None
        for line in path.read_text().splitlines():
            m = re.match(r"/\* 0x([0-9A-F]+) \[([^\]]*)\] \*/\s*(\w+)\s*(.*)", line)
            if m:
                block = None
                a = int(m.group(1), 16)
                for name in pending:
                    self.labels[name] = a
                pending = []
                # FRAMERATE_CONST(ntsc, pal): the NTSC value. Then split on
                # the commas outside brackets.
                body = re.sub(r"/\*.*?\*/", "", m.group(4))
                body = re.sub(r"FRAMERATE_CONST\(\s*([^,]+?)\s*,[^)]*\)", lambda mm: mm.group(1), body)
                args = [x.strip() for x in re.split(r",(?![^()]*\))", body)] if body.strip() else []
                self.ins[a] = (m.group(3), args)
                order.append(a)
                continue
            m = re.match(r"^\.(\w+)\s+(\w+)", line)
            if m:
                kind, name = m.groups()
                if kind == "array":
                    block, block_name = "array", name
                    self.arrays[name] = []
                elif kind == "envelope":
                    block, block_name = "envelope", name
                    self.envelopes[name] = []
                else:
                    block = None
                    pending.append(name)
                continue
            m = re.match(r"^(\w+):\s*$", line)
            if m:
                pending.append(m.group(1))
                continue
            s = line.strip()
            if block == "array" and s.startswith(".byte"):
                self.arrays[block_name] += [x.strip() for x in s[5:].split(",")]
            elif block == "envelope" and s:
                parts = s.replace(",", " ").split()
                self.envelopes[block_name].append((parts[0], [int(x, 0) for x in parts[1:]]))
        self.next = {a: (order[i + 1] if i + 1 < len(order) else None) for i, a in enumerate(order)}


def num(token):
    """A number, or a small expression of numbers and pitch names
    (unknown names count as 0)."""
    token = token.strip()
    try:
        return int(token, 0)
    except ValueError:
        pass
    expr = re.sub(r"PITCH_(\w+)", lambda m: str(cm.note_number(m.group(1))), token)
    expr = re.sub(r"[A-Za-z_]\w*", "0", expr)
    return int(eval(expr, {"__builtins__": {}}))


def pitch(token):
    if token.startswith("PITCH_"):
        return cm.note_number(token[6:])
    m = re.match(r"SF\d_EFFECT_(\d+)", token)
    if m:
        return int(m.group(1))
    return int(token, 0)


# ---------------------------------------------------------------------------
# Soundfonts and samples
# ---------------------------------------------------------------------------

def parse_envelope(children):
    """[(kind, args)] from XML or script: point/hang/disable/goto/restart."""
    out = []
    for kind, args in children:
        out.append((kind.lower(), args))
    return out


class Font:
    def __init__(self, audio, index):
        root = ET.parse(audio / "soundfonts" / ("Soundfont_%d.xml" % index)).getroot()
        bank = ET.parse(audio / "samplebanks" / root.get("SampleBank").split("/")[-1]).getroot()
        self.files = {s.get("Name"): audio / "samples" / bank.get("Name") / Path(s.get("Path")).name.replace(".aifc", ".wav")
                      for s in bank.findall("Sample")}
        self.envelopes = {}
        for env in root.find("Envelopes").findall("Envelope"):
            pts = []
            for c in env:
                if c.tag == "Point":
                    pts.append(("point", [int(c.get("Delay")), int(c.get("Arg"))]))
                elif c.tag == "Goto":
                    pts.append(("goto", [int(c.get("Index"))]))
                else:
                    pts.append((c.tag.lower(), []))
            self.envelopes[env.get("Name")] = (int(env.get("Release", 0)), pts)
        self.instruments = {}
        for inst in root.find("Instruments").findall("Instrument"):
            if inst.get("Envelope") is None:
                continue
            rel, pts = self.envelopes[inst.get("Envelope")]
            self.instruments[int(inst.get("ProgramNumber"))] = {
                "env": pts, "release": int(inst.get("Release", rel)),
                "normal": (inst.get("Sample"), inst.get("BaseNote")),
                "low": (inst.get("SampleLo"), inst.get("BaseNoteLo")) if inst.get("SampleLo") else None,
                "high": (inst.get("SampleHi"), inst.get("BaseNoteHi")) if inst.get("SampleHi") else None,
                "range_lo": cm.note_number(inst.get("RangeLo")) if inst.get("RangeLo") else -1,
                "range_hi": cm.note_number(inst.get("RangeHi")) if inst.get("RangeHi") else 128,
            }
        self.drums = []
        if root.find("Drums") is not None:
            for d in root.find("Drums").findall("Drum"):
                if d.get("Envelope") is None or d.get("Sample") is None:
                    continue           # an empty slot
                rel, pts = self.envelopes[d.get("Envelope")]
                self.drums.append({"env": pts, "release": int(d.get("Release", rel)),
                                   "sample": (d.get("Sample"), d.get("BaseNote")),
                                   "range": (cm.note_number(d.get("NoteStart") or d.get("Note")),
                                             cm.note_number(d.get("NoteEnd") or d.get("Note")))})
        self.effects = []
        if root.find("Effects") is not None:
            self.effects = [(e.get("Sample"), e.get("BaseNote")) for e in root.find("Effects").findall("Effect")]
        self._cache = {}

    def sample(self, name, base_note):
        """(pcm floats, rate, loop (start, end) or None, base midi note)."""
        key = (name, base_note)
        if key not in self._cache:
            info = cm.read_wav(self.files[name])
            base = cm.note_number(base_note) + 21 if base_note else info["unity"]
            pcm = [v / 32768.0 for v in info["pcm"]]
            loop = info["loop"] if info.get("loop") and info["loop"][1] > info["loop"][0] else None
            self._cache[key] = (pcm, info["rate"], loop, base)
        return self._cache[key]


def wave_tables(reference):
    text = (reference / "src" / "audio" / "internal" / "data.c").read_text()
    out = []
    for name in WAVE_TABLES:
        m = re.search(r"s16 " + name + r"\[[^\]]*\]\s*=\s*\{(.*?)\};", text, re.S)
        if not m:
            raise SystemExit("wave table %s not found" % name)
        body = re.sub(r"//[^\n]*", "", m.group(1))
        vals = [int(v) for v in re.findall(r"-?\d+", body)]
        out.append([v / 32768.0 for v in vals[:64]])
    return out


# ---------------------------------------------------------------------------
# Running an effect
# ---------------------------------------------------------------------------

class Layer:
    def __init__(self, pc):
        self.pc, self.delay, self.stack = pc, 0, []
        self.instr = None              # (font, program) / wave id; None: the channel's
        self.env = self.release = None
        self.transpose = 0
        self.porta = None              # (mode, target, time)
        self.last_delay = 0
        self.vel = 1.0


class Channel:
    def __init__(self, pc):
        self.pc, self.delay, self.stack = pc, 0, []
        self.layers = [None] * 8
        self.instr = None
        self.font = 0
        self.env = None
        self.release = 0
        self.transpose = 0
        self.volume = 1.0
        self.gain = 0
        self.value = 0


class Effect:
    def __init__(self, script, fonts, waves, rng):
        self.s, self.fonts, self.waves, self.rng = script, fonts, waves, rng
        self.notes = []                # dicts: start tick, length ticks, source, freq(t), vel, env, release
        self.io = [0] * 8

    def label(self, token):
        token = token.split("+")[0].strip().strip("()")
        return self.s.labels[token]

    def instrument(self, token, ch):
        token = token.strip()
        if token in FONTANY:
            return FONTANY[token]
        m = re.match(r"SF(\d)_INST_(\d+)", token)
        if m:
            return (int(m.group(1)), int(m.group(2)))
        n = int(token, 0)
        return n if n >= 126 else (ch.font, n)

    def set_instr(self, obj, instr):
        obj.instr = instr
        if isinstance(instr, tuple):
            ins = self.fonts[instr[0]].instruments.get(instr[1])
            if ins:
                obj.env, obj.release = ins["env"], ins["release"]

    def flow(self, obj, mn, args):
        """Control flow shared by channels and layers. Returns 'end', or None."""
        if mn == "end":
            if obj.stack:
                kind, a = obj.stack.pop()
                while kind == "loop":           # an end inside a loop ends the loop's call
                    if not obj.stack:
                        return "end"
                    kind, a = obj.stack.pop()
                obj.pc = a
                return None
            return "end"
        if mn in ("jump", "rjump"):
            obj.pc = self.label(args[0])
        elif mn == "call":
            obj.stack.append(("call", obj.pc))
            obj.pc = self.label(args[0])
        elif mn == "loop":
            obj.stack.append(("loop", (obj.pc, num(args[0]))))
        elif mn == "loopend":
            kind, (start, n) = obj.stack.pop()
            if n - 1 > 0:
                obj.stack.append(("loop", (start, n - 1)))
                obj.pc = start
        elif mn == "break":
            if obj.stack:
                obj.stack.pop()
        else:
            return "unknown"
        return None

    def run_channel(self, ch, tick):
        if ch.delay > 0:
            ch.delay -= 1
        while ch.delay == 0 and ch.pc is not None:
            mn, args = self.s.ins[ch.pc]
            ch.pc = self.s.next[ch.pc]
            r = self.flow(ch, mn, args)
            if r == "end":
                ch.pc = None
                break
            if r is None:
                continue
            if mn in ("delay", "cdelay"):
                ch.delay = num(args[0])
            elif mn == "ldlayer":
                # The layer starts with the channel's envelope and release.
                layer = Layer(self.label(args[1]))
                layer.env, layer.release = ch.env, ch.release
                ch.layers[num(args[0])] = layer
            elif mn == "dellayer":
                ch.layers[num(args[0])] = None
            elif mn == "instr":
                self.set_instr(ch, self.instrument(args[0], ch))
            elif mn == "font":
                ch.font = num(args[0])
            elif mn == "env":
                ch.env = self.s.envelopes[args[0]]
                if len(args) > 1:
                    ch.release = num(args[1])
            elif mn == "releaserate":
                ch.release = num(args[0])
            elif mn == "transpose":
                ch.transpose = num(args[0])
            elif mn == "vol":
                ch.volume = num(args[0]) / 127.0
            elif mn == "gain":
                ch.gain = num(args[0])
            elif mn == "ldi":
                ch.value = num(args[0])
            elif mn == "rand":
                n = num(args[0])
                ch.value = self.rng.randrange(n) if n > 0 else self.rng.randrange(256)
            elif mn == "sub":
                ch.value -= num(args[0])
            elif mn == "and":
                ch.value &= num(args[0])
            elif mn == "ldio":
                ch.value = self.io[num(args[0].replace("IO_PORT_", ""))]
            elif mn in ("rbeqz", "beqz"):
                if ch.value == 0:
                    ch.pc = self.label(args[0])
            elif mn in ("rbltz",):
                if ch.value < 0:
                    ch.pc = self.label(args[0])
            elif mn == "bgez":
                if ch.value >= 0:
                    ch.pc = self.label(args[0])
            elif mn == "testlayer":
                ch.value = 0 if ch.layers[num(args[0])] is not None else 1
            # vibrato, filters, reverb, pan, priorities, I/O stores: not reproduced
        for i, layer in enumerate(ch.layers):
            if layer is not None and not self.run_layer(ch, layer, tick):
                ch.layers[i] = None

    def run_layer(self, ch, layer, tick):
        if layer.delay > 0:
            layer.delay -= 1
            if layer.delay > 0:
                return True
        while layer.pc is not None:
            mn, args = self.s.ins[layer.pc]
            layer.pc = self.s.next[layer.pc]
            r = self.flow(layer, mn, args)
            if r == "end":
                return False
            if r is None:
                continue
            if mn in ("ldelay", "lldelay"):
                layer.delay = num(args[0])
                return True
            if mn in ("notedv", "notedvg", "notevg", "noteldv"):
                note = pitch(args[0])
                if mn == "notedv":
                    delay, vel, gate = num(args[1]), num(args[2]), 0
                elif mn == "notedvg":
                    delay, vel, gate = num(args[1]), num(args[2]), num(args[3])
                elif mn == "notevg":
                    delay, vel, gate = layer.last_delay, num(args[1]), num(args[2])
                else:
                    delay, vel, gate = num(args[1]), num(args[2]), 0
                layer.last_delay = delay
                self.play(ch, layer, note, delay, vel, gate, tick)
                layer.delay = delay
                if delay > 0:
                    return True
                continue
            if mn == "instr":
                self.set_instr(layer, self.instrument(args[0], ch))
            elif mn == "transpose":
                layer.transpose = num(args[0])
            elif mn == "env":
                layer.env = self.s.envelopes[args[0]]
                if len(args) > 1:
                    layer.release = num(args[1])
            elif mn == "releaserate":
                layer.release = num(args[0])
            elif mn == "portamento":
                layer.porta = (num(args[0]), pitch(args[1]), num(args[2]))
            elif mn == "noportamento":
                layer.porta = None
            elif mn == "shortvel":
                layer.vel = num(args[0]) / 127.0
            # legato, notepan, pan, ...: not reproduced
        return False

    def play(self, ch, layer, note, delay, vel, gate, tick):
        instr = layer.instr if layer.instr is not None else ch.instr
        env, release = layer.env, layer.release
        if instr is None:
            return
        font = self.fonts[ch.font]
        sample = None                  # (pcm, rate, loop, base midi)
        freq0 = None                   # Hz at the note (wave: cycles per second)
        wave = None
        if instr == 126:               # recorded clip: the note picks it, at its own pitch
            idx = (layer.transpose << 6) + note
            if idx >= len(font.effects):
                return
            sample = font.sample(*font.effects[idx])
            freq0 = sample[1] * 2 ** ((60 - sample[3]) / 12.0)
            env = env or [("point", [1, 32700]), ("hang", [])]
        elif instr == 127:             # drum
            semi = note + ch.transpose + layer.transpose
            drum = next((d for d in font.drums if d["range"][0] <= semi <= d["range"][1]), None)
            if drum is None:
                return
            sample = font.sample(*drum["sample"])
            freq0 = sample[1] * 2 ** ((60 - sample[3]) / 12.0)
            env, release = drum["env"], drum["release"]
        else:
            semi = note + ch.transpose + layer.transpose
            if isinstance(instr, tuple):
                ins = self.fonts[instr[0]].instruments.get(instr[1])
                if ins is None:
                    return
                part = ins["normal"]
                if semi <= ins["range_lo"] and ins["low"]:
                    part = ins["low"]
                elif semi >= ins["range_hi"] and ins["high"]:
                    part = ins["high"]
                sample = self.fonts[instr[0]].sample(*part)
                tune = lambda s: sample[1] * 2 ** ((s + 21 - sample[3]) / 12.0)
            else:
                wave = self.waves[instr - 128]
                tune = lambda s: 523.25 * 2 ** ((s - 39) / 12.0)
            freq0 = tune(semi)
            if layer.porta:
                mode, target, ptime = layer.porta
                ft = tune(target + ch.transpose + layer.transpose)
                m = mode & 0x7F
                start, end = (ft, freq0) if m in (1, 3, 5) else (freq0, ft) if m in (2, 4) else (freq0, freq0)
                ticks = (delay * ptime / 256.0) if (mode & 0x80) else ptime / 2.0
                freq0 = (start, end, max(ticks, 1.0))
                if m in (1, 2):
                    layer.porta = None
                elif m == 5:
                    layer.porta = (mode, semi - ch.transpose - layer.transpose, ptime)
        length = delay - ((gate * delay) >> 8) if delay > 0 else None
        velocity = (vel / 127.0) ** 2 * ch.volume ** 2
        if ch.gain:
            velocity *= ch.gain / 16.0
        self.notes.append({"start": tick, "length": length, "sample": sample, "wave": wave, "freq": freq0,
                           "vel": velocity, "env": env or [("point", [1, 32700]), ("hang", [])],
                           "release": release})

    def run(self, pc):
        chans = [Channel(pc)]
        tick = 0
        while tick < MAX_SECONDS * TICKS_PER_SECOND:
            for ch in chans:
                self.run_channel(ch, tick)
            if all(c.pc is None and not any(c.layers) for c in chans):
                break
            tick += 1
        return self.notes


# ---------------------------------------------------------------------------
# Mixing
# ---------------------------------------------------------------------------

def envelope_levels(points, total_ticks):
    """Per tick, the envelope's level (0-1, squared like the game's) while held."""
    out, level, i, guard = [], 0.0, 0, 0
    per_tick = ENV_UNITS_PER_SECOND / TICKS_PER_SECOND
    while len(out) < total_ticks and guard < 64:
        if i >= len(points):
            out += [level] * (total_ticks - len(out))
            break
        kind, args = points[i]
        if kind == "point":
            delay, arg = args
            target = (arg / 32767.0) ** 2
            n = max(1, int(round(delay / per_tick)))
            for k in range(n):
                out.append(level + (target - level) * (k + 1) / n)
                if len(out) >= total_ticks:
                    break
            level = target
            i += 1
        elif kind == "goto":
            i = args[0]
            guard += 1
        elif kind == "restart":
            i = 0
            guard += 1
        elif kind == "disable":
            out += [0.0] * (total_ticks - len(out))
            break
        else:                          # hang
            out += [level] * (total_ticks - len(out))
            break
    return out[:total_ticks]


def render(notes):
    spt = OUT_RATE / TICKS_PER_SECOND
    total = int(MAX_SECONDS * OUT_RATE)
    mix = [0.0] * total
    for n in notes:
        start = int(n["start"] * spt)
        # Release: the note's length (or, for clips, until they end).
        inv = cm.release_scale_inv(n["release"]) if n["release"] else None
        release_s = (inv / 60.0) if inv else 0.02
        held_ticks = n["length"] if n["length"] is not None else int(MAX_SECONDS * TICKS_PER_SECOND)
        env = envelope_levels(n["env"], held_ticks + 1)
        f = n["freq"]
        if n["sample"] is not None:
            pcm, rate, loop, _ = n["sample"]
        else:
            pcm, loop = n["wave"], (0, 64)
        pos = 0.0
        rel_left = None
        i = start
        while i < total:
            t_tick = (i - start) / spt
            if isinstance(f, tuple):
                a, b, ticks = f
                c = min(1.0, t_tick / ticks)
                hz = a * (1.0 + (b / a - 1.0) * (2 ** c - 1.0))
            else:
                hz = f
            # A recording: hz is its playback rate. A wave: hz is cycles per
            # second of a 64-sample table.
            step = hz / OUT_RATE if n["sample"] is not None else hz * 64.0 / OUT_RATE
            if t_tick < held_ticks:
                lv = env[min(int(t_tick), len(env) - 1)]
                last_level = lv
            else:
                if rel_left is None:
                    rel_left = release_s * OUT_RATE
                    rel_total = rel_left
                    last_level = env[min(held_ticks, len(env) - 1)] if env else 0.0
                rel_left -= 1
                if rel_left <= 0:
                    break
                lv = last_level * rel_left / rel_total
            ip = int(pos)
            if ip >= len(pcm) - 1:
                if loop:
                    pos = loop[0] + (pos - loop[0]) % max(1, (loop[1] - loop[0]))
                    ip = int(pos)
                else:
                    break
            frac = pos - ip
            s = pcm[ip] + (pcm[min(ip + 1, len(pcm) - 1)] - pcm[ip]) * frac
            mix[i] += s * lv * n["vel"]
            pos += step
            if loop and pos >= loop[1]:
                pos = loop[0] + (pos - loop[1])
            i += 1
    # Trim the silent end.
    end = total
    while end > 0 and abs(mix[end - 1]) < 1e-3:
        end -= 1
    return mix[:end]


IMA_STEPS = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
             88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
             598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749,
             3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635,
             13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
IMA_INDEX = [-1, -1, -1, -1, 2, 4, 6, 8]


def ima_adpcm(samples):
    """The DS's 4-bit IMA-ADPCM: a header (first sample, step index), then
    nibbles, low first. Encoded the way the hardware decodes."""
    pred, index = (samples[0] if samples else 0), 0
    out = bytearray(struct.pack("<hBx", pred, index))
    nibbles = []
    for x in samples[1:]:
        step = IMA_STEPS[index]
        diff = x - pred
        code = 0
        if diff < 0:
            code = 8
            diff = -diff
        delta = step >> 3
        if diff >= step:
            code |= 4
            diff -= step
            delta += step
        if diff >= step >> 1:
            code |= 2
            diff -= step >> 1
            delta += step >> 1
        if diff >= step >> 2:
            code |= 1
            delta += step >> 2
        pred = max(-32767, min(32767, pred - delta if code & 8 else pred + delta))
        index = max(0, min(88, index + IMA_INDEX[code & 7]))
        nibbles.append(code)
    if len(nibbles) & 1:
        nibbles.append(0)
    out += bytes(nibbles[i] | (nibbles[i + 1] << 4) for i in range(0, len(nibbles), 2))
    out += b"\0" * ((-len(out)) % 4)
    return bytes(out)


def voice_variants(script, chan_label):
    """Link's voices: (effect indices, velocities) from the arrays the
    channel hands to the shared voice handler."""
    pc = script.labels[chan_label]
    arrays = []
    while pc is not None:
        mn, args = script.ins[pc]
        if mn in ("ldptr", "ldseq") and args and args[0] in script.arrays:
            arrays.append(script.arrays[args[0]])
        if mn in ("jump", "end"):
            break
        pc = script.next[pc]
    effects = next((a for a in arrays if a and a[0].startswith("SF0_EFFECT_")), None)
    vels = next((a for a in arrays if a and not a[0].startswith("SF")), None)
    if not effects:
        return None
    vels = vels or ["127"] * len(effects)
    return [(int(e.split("_")[-1]), int(v, 0)) for e, v in zip(effects, vels)]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--reference", default="../oot-reference")
    ap.add_argument("--header", default="dsi-player-movement/source/sfx.h")
    ap.add_argument("--nitrofs", default="dsi-player-movement/nitrofs")
    ap.add_argument("--wav-dir", help="also write each effect as a WAV here, to listen to")
    args = ap.parse_args()
    audio = Path(args.extracted) / "assets" / "audio"
    ref = Path(args.reference)
    script = Script(ref / "assets" / "audio" / "sequences" / "seq_0.prg.seq")
    fonts = [Font(audio, 0), Font(audio, 1)]
    waves = wave_tables(ref)
    tables = "".join((ref / "include" / "tables" / "sfx" / f).read_text()
                     for f in ["playerbank_table.h", "itembank_table.h", "environmentbank_table.h",
                               "enemybank_table.h", "systembank_table.h", "voicebank_table.h"])
    channel_of = {m.group(2): m.group(1) for m in re.finditer(r"DEFINE_SFX\((\w+), (\w+)", tables)}
    names = re.findall(r"^\s*SFX_\w+,\s*// (NA_SE_\w+)", Path(args.header).read_text(), re.M)

    entries = []                   # per effect: list of variants (PCM floats)
    for name in names:
        chan = channel_of.get(name)
        if chan is None:
            raise SystemExit("%s: not in the sfx tables" % name)
        variants = []
        voices = voice_variants(script, chan) if name.startswith("NA_SE_VO_") else None
        if voices:
            for eff, vel in voices:
                sample = fonts[0].sample(*fonts[0].effects[eff])
                note = {"start": 0, "length": None, "sample": sample, "wave": None,
                        "freq": sample[1] * 2 ** ((60 - sample[3]) / 12.0), "vel": (vel / 127.0) ** 2,
                        "env": [("point", [1, 32700]), ("hang", [])], "release": 0}
                variants.append(render([note]))
        else:
            notes = Effect(script, fonts, waves, random.Random(1)).run(script.labels[chan])
            variants.append(render(notes))
        entries.append(variants)
        peak = max((max((abs(v) for v in pcm), default=0.0) for pcm in variants), default=0.0)
        print("%-28s %d variant(s), %.2f s, peak %.2f" % (
            name, len(variants), max(len(p) for p in variants) / OUT_RATE, peak))

    # sfx.bin: "OSX1", count; per effect: first variant, variant count;
    # per variant: offset, length (bytes), then the IMA-ADPCM data.
    flat = [pcm for v in entries for pcm in v]
    header = struct.pack("<4sHH", b"OSX1", len(entries), len(flat))
    index = b"".join(struct.pack("<HH", sum(len(e) for e in entries[:k]), len(entries[k])) for k in range(len(entries)))
    data, table = bytearray(), bytearray()
    base = len(header) + len(index) + len(flat) * 8
    for pcm in flat:
        q = ima_adpcm([max(-32767, min(32767, int(round(v * GAIN * 32767)))) for v in pcm])
        table += struct.pack("<II", base + len(data), len(q))
        data += q
    out = Path(args.nitrofs) / "sfx" / "sfx.bin"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(header + index + bytes(table) + bytes(data))
    print("wrote %s (%d KiB, %d effects, %d Hz IMA-ADPCM)" % (out, out.stat().st_size // 1024, len(entries), OUT_RATE))
    if args.wav_dir:
        d = Path(args.wav_dir)
        d.mkdir(parents=True, exist_ok=True)
        for name, variants in zip(names, entries):
            for k, pcm in enumerate(variants):
                with wave.open(str(d / ("%s_%d.wav" % (name, k))), "wb") as w:
                    w.setnchannels(1)
                    w.setsampwidth(2)
                    w.setframerate(OUT_RATE)
                    w.writeframes(b"".join(struct.pack("<h", max(-32767, min(32767, int(v * GAIN * 32767))))
                                           for v in pcm))


if __name__ == "__main__":
    main()
