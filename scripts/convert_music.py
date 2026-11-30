#!/usr/bin/env python3
"""Convert an OOT music sequence from a local ZeldaRET extraction for the DS.

Reads `extracted/<version>/assets/audio`: the disassembled sequence
(sequences/seq_N.seq, whose comments hold every instruction's offset and raw
bytes), its soundfont (soundfonts/Soundfont_N.xml) and the decoded samples
(samples/SampleBank_*/SampleNNN.wav). Writes a header for the
dsi-player-movement prototype:

  * the sequence flattened into timed events (notes with pitch, velocity and
    length; channel volume and pan; tempo; sequence volume) by running the
    bytecode through a reimplementation of the game's sequence player
    (src/audio/internal/seqplayer.c), with the loop found where the
    sequence script jumps back,
  * the instruments' envelopes, release rates and key-split samples,
  * the samples as 16-bit PCM cut at their loop end, with loop points.

The default is Kokiri Forest's theme (NA_BGM_KOKIRI, Sequence_60) and Inside
the Deku Tree (NA_BGM_INSIDE_DEKU_TREE, Sequence_28), as a table of songs.
The generated header contains Nintendo's game data: it is gitignored and must
never be committed. This script contains no game data.

Usage:
  python scripts/convert_music.py [--extracted extracted/ntsc-1.2] [--seq 60,28,27]
      [--out dsi-player-movement/source/music_model.h]
"""
import argparse
import re
import struct
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

NOTE_NAMES = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
MAX_TICKS = 60000          # safety limit for sequences that never loop
DS_MAX_FREQ = 65535        # soundPlaySample takes a 16-bit frequency
# AudioHeap_Init (NTSC): 32 kHz, 60 updates/s, ticksPerUpdate = 3, and the
# envelope (Audio_AdsrUpdate) runs once per tick, 180 times a second. Delays
# are multiplied by ticksPerUpdate / 4, so one delay unit is 1/240 s; a
# release rate fades by adsrDecayTable[r] = 1 / (3 * scaleInv) per tick.
ENV_UNITS_PER_SECOND = 240.0
TICKS_PER_SECOND = 180.0
TATUMS_PER_BEAT = 48


def release_scale_inv(r):
    """AudioHeap_InitAdsrDecayTable: the divisor for release rate r."""
    if r == 0:
        return None
    if r >= 251:
        return {255: 0.25, 254: 0.33, 253: 0.5, 252: 0.66, 251: 0.75}[r]
    if r >= 128:
        return 251 - r
    if r >= 16:
        return 4 * (143 - r)
    return 60 * (23 - r)
NUM_CHANNELS = 16
NUM_LAYERS = 8


def note_number(name):
    """OOT pitch name (C4, EF3, BF4...) to the game's semitone index
    (PITCH_A0 = 0, so C4 = 39 and MIDI = index + 21)."""
    m = re.fullmatch(r"([A-G])(F|S)?(-?\d)", name)
    if not m:
        raise SystemExit("bad note name " + name)
    midi = 12 * (int(m.group(3)) + 1) + NOTE_NAMES[m.group(1)]
    midi += {"F": -1, "S": 1}.get(m.group(2), 0)
    return midi - 21


# ---------------------------------------------------------------------------
# Sequence bytecode
# ---------------------------------------------------------------------------

def load_sequence(path):
    """Rebuild the sequence binary from the disassembly's byte comments."""
    data = bytearray()
    for line in path.read_text().splitlines():
        m = re.match(r"/\* 0x([0-9A-F]+) \[([^\]]*)\] \*/", line)
        if not m:
            continue
        off = int(m.group(1), 16)
        raw = bytes(int(b, 16) for b in m.group(2).split())
        if len(data) < off:
            data.extend(b"\0" * (off - len(data)))
        data[off:off + len(raw)] = raw
    font = re.search(r'#include "Soundfont_(\d+)\.h"', path.read_text())
    return bytes(data), int(font.group(1)) if font else None


class Script:
    """SeqScriptState: program counter, call/loop stack and value register."""

    def __init__(self, data, pc):
        self.data, self.pc = data, pc
        self.stack, self.loops = [], []
        self.value = 0

    def u8(self):
        v = self.data[self.pc]
        self.pc += 1
        return v

    def s16(self):
        v = (self.data[self.pc] << 8) | self.data[self.pc + 1]
        self.pc += 2
        return v - 0x10000 if v >= 0x8000 else v

    def u16(self):
        return self.s16() & 0xFFFF

    def compressed(self):           # AudioSeq_ScriptReadCompressedU16
        v = self.u8()
        if v & 0x80:
            v = ((v << 8) & 0x7F00) | self.u8()
        return v

    def flow(self, cmd):
        """Control flow (0xF2-0xFF, AudioSeq_HandleScriptFlowControl).
        Returns a delay, 0 to continue, or -1 at the script's end."""
        if cmd == 0xFF:                                     # end
            if not self.stack:
                return -1
            self.pc = self.stack.pop()
            self.loops.pop()
        elif cmd == 0xFE:                                   # delay1
            return 1
        elif cmd == 0xFD:                                   # delay
            return self.compressed()
        elif cmd == 0xFC:                                   # call
            target = self.u16()
            self.stack.append(self.pc)
            self.loops.append(None)
            self.pc = target
        elif cmd == 0xF8:                                   # loop
            count = self.u8()
            self.stack.append(self.pc)
            self.loops.append(count)
        elif cmd == 0xF7:                                   # loopend
            self.loops[-1] -= 1
            if self.loops[-1] != 0:
                self.pc = self.stack[-1]
            else:
                self.stack.pop()
                self.loops.pop()
        elif cmd == 0xF6:                                   # break
            self.stack.pop()
            self.loops.pop()
        elif cmd in (0xF5, 0xF9, 0xFA, 0xFB):               # bgez bltz beqz jump
            target = self.u16()
            v = self.value
            if (cmd == 0xFA and v != 0) or (cmd == 0xF9 and v >= 0) or (cmd == 0xF5 and v < 0):
                return 0
            self.pc = target
        elif cmd in (0xF2, 0xF3, 0xF4):                     # rbltz rbeqz rjump
            rel = self.u8()
            rel = rel - 256 if rel >= 128 else rel
            v = self.value
            if (cmd == 0xF3 and v != 0) or (cmd == 0xF2 and v >= 0):
                return 0
            self.pc += rel
        else:
            raise SystemExit("unhandled control flow 0x%02X" % cmd)
        return 0


class Layer:
    def __init__(self, data, pc):
        self.s = Script(data, pc)
        self.enabled = True
        self.delay = 0
        self.transpose = 0
        self.last_delay = 0
        self.short_delay = 0
        self.vel_sq = 0.0
        self.gate = 0x80
        self.instr = None           # per-layer instrument override


class Channel:
    def __init__(self):
        self.enabled = False
        self.s = None
        self.delay = 0
        self.layers = [None] * NUM_LAYERS
        self.volume = 127
        self.pan = 64
        self.transpose = 0
        self.large_notes = False
        self.instr = None


class Interpreter:
    """Runs a sequence tatum by tatum (AudioSeq_SequencePlayerProcessSequence)
    and records note and parameter events."""

    def __init__(self, data):
        self.data = data
        self.seq = Script(data, 0)
        self.seq_delay = 0
        self.io = [-1] * 8                    # soundScriptIO starts at -1
        self.channels = [Channel() for _ in range(NUM_CHANNELS)]
        self.tick = 0
        self.events = []                      # (tick, kind, ...)
        self.visited = {}                     # sequence pc -> first tick executed
        self.loop = None                      # (start tick, end tick)
        self.ended = False
        self.short_vel = [12, 25, 38, 51, 57, 64, 71, 76, 83, 89, 96, 102, 109, 115, 121, 127]
        self.short_gate = [229, 203, 177, 151, 139, 126, 113, 100, 87, 74, 61, 48, 36, 23, 10, 0]

    def ev(self, *e):
        self.events.append((self.tick,) + e)

    # -- sequence level --------------------------------------------------------
    def run_seq(self):
        if self.seq_delay > 1:
            self.seq_delay -= 1
            return
        s = self.seq
        while True:
            self.visited.setdefault(s.pc, self.tick)
            cmd = s.u8()
            if cmd >= 0xF2:
                if cmd == 0xFB:
                    target = (self.data[s.pc] << 8) | self.data[s.pc + 1]
                    if target in self.visited and target < s.pc:
                        # The sequence jumps back: everything from the
                        # target's first tick to now repeats forever.
                        self.loop = (self.visited[target], self.tick)
                        self.ended = True
                        return
                d = s.flow(cmd)
                if d < 0:
                    self.ended = True
                    return
                if d:
                    self.seq_delay = d
                    return
                continue
            hi = cmd & 0xF0
            if hi == 0x90:                                  # ldchan
                ch = self.channels[cmd & 0xF]
                self.start_channel(ch, s.u16())
            elif hi == 0x80:                                # ldio
                port = cmd & 7
                s.value = self.io[port]
                if port < 2:
                    self.io[port] = -1
            elif hi == 0x70:                                # stio
                self.io[cmd & 7] = s.value
            elif cmd == 0xCC:                               # ldi
                v = s.u8()
                s.value = v - 256 if v >= 128 else v
            elif cmd == 0xC8:                               # sub
                s.value = ((s.value - s.u8() + 128) % 256) - 128
            elif cmd == 0xC9:                               # and
                s.value &= s.u8()
            elif cmd == 0xD7:                               # initchan
                mask = s.u16()
                for i in range(NUM_CHANNELS):
                    if mask & (1 << i):
                        self.channels[i] = Channel()
            elif cmd == 0xD6:                               # freechan
                mask = s.u16()
                for i in range(NUM_CHANNELS):
                    if mask & (1 << i):
                        self.stop_channel(i)
            elif cmd == 0xDB:                               # vol
                self.ev("seqvol", s.u8())
            elif cmd == 0xDD:                               # tempo
                self.ev("tempo", s.u8())
            elif cmd in (0xD3, 0xD5, 0xDA, 0xD9):           # mute behaviour/scale, vol mode/scale
                s.u8()
            elif cmd == 0xD4:                               # mute
                pass
            else:
                raise SystemExit("unhandled sequence command 0x%02X at 0x%04X" % (cmd, s.pc - 1))

    def start_channel(self, ch, pc):
        # AudioSeq_SequenceChannelEnable: new script, layers stopped.
        ch.enabled = True
        ch.s = Script(self.data, pc)
        ch.delay = 0
        ch.layers = [None] * NUM_LAYERS

    def stop_channel(self, i):
        ch = self.channels[i]
        ch.enabled = False
        ch.layers = [None] * NUM_LAYERS

    # -- channel level -------------------------------------------------------
    def run_channel(self, idx):
        ch = self.channels[idx]
        if not ch.enabled:
            return
        if ch.delay > 1:
            ch.delay -= 1
        else:
            s = ch.s
            while True:
                cmd = s.u8()
                if cmd >= 0xF2:
                    d = s.flow(cmd)
                    if d < 0:
                        self.stop_channel(idx)          # AudioSeq_SequenceChannelDisable
                        return
                    if d:
                        ch.delay = d
                        break
                    continue
                if cmd < 0x10:                              # cdelay
                    ch.delay = cmd
                    break
                if 0x88 <= cmd < 0x90:                      # ldlayer
                    ch.layers[cmd & 7] = Layer(self.data, s.u16())
                elif 0x90 <= cmd < 0x98:                    # dellayer
                    ch.layers[cmd & 7] = None
                elif cmd == 0xC1:                           # instr
                    ch.instr = s.u8()
                elif cmd == 0xC3:                           # short
                    ch.large_notes = False
                elif cmd == 0xC4:                           # noshort
                    ch.large_notes = True
                elif cmd == 0xDF:                           # vol
                    ch.volume = s.u8()
                    self.ev("chvol", idx, ch.volume)
                elif cmd == 0xDD:                           # pan
                    ch.pan = s.u8()
                    self.ev("chpan", idx, ch.pan)
                elif cmd == 0xDB:                           # transpose
                    v = s.u8()
                    ch.transpose = v - 256 if v >= 128 else v
                elif cmd in (0xD8, 0xD4, 0xD7, 0xE0, 0xD9, 0xE3, 0xEE, 0xD3, 0xE9, 0xDC):
                    s.u8()                                  # vibrato, reverb, priority... (not reproduced)
                elif cmd == 0xCC:                           # ldi
                    v = s.u8()
                    s.value = v - 256 if v >= 128 else v
                else:
                    raise SystemExit("unhandled channel command 0x%02X at 0x%04X" % (cmd, s.pc - 1))
        for li in range(NUM_LAYERS):
            if ch.layers[li] is not None:
                self.run_layer(idx, ch, li)

    # -- layer level -----------------------------------------------------------
    def run_layer(self, idx, ch, li):
        layer = ch.layers[li]
        if not layer.enabled:
            return
        if layer.delay > 1:
            layer.delay -= 1
            return
        s = layer.s
        while True:
            cmd = s.u8()
            if cmd >= 0xF2:
                d = s.flow(cmd)
                if d < 0:
                    ch.layers[li] = None
                    return
                if d:
                    raise SystemExit("delay command inside a layer")
                continue
            if cmd == 0xC0:                                 # ldelay (rest)
                layer.delay = s.compressed()
                return
            if cmd < 0xC0:                                  # note
                kind = cmd & 0xC0
                if ch.large_notes:
                    if kind == 0x00:
                        delay = s.compressed(); vel = s.u8(); layer.gate = s.u8(); layer.last_delay = delay
                    elif kind == 0x40:
                        delay = s.compressed(); vel = s.u8(); layer.gate = 0; layer.last_delay = delay
                    else:
                        delay = layer.last_delay; vel = s.u8(); layer.gate = s.u8()
                    layer.vel_sq = (min(vel, 127) ** 2) / (127.0 ** 2)
                else:
                    if kind == 0x00:
                        delay = s.compressed(); layer.last_delay = delay
                    elif kind == 0x40:
                        delay = layer.short_delay
                    else:
                        delay = layer.last_delay
                semitone = (cmd & 0x3F) + ch.transpose + layer.transpose
                gate_delay = (layer.gate * delay) >> 8
                length = max(1, delay - gate_delay)
                instr = layer.instr if layer.instr is not None else ch.instr
                if instr is not None and 0 <= semitone < 128:
                    self.ev("note", idx, semitone, layer.vel_sq, length, instr)
                layer.delay = delay
                return
            if cmd == 0xC2:                                 # transpose
                v = s.u8()
                layer.transpose = v - 256 if v >= 128 else v
            elif cmd == 0xC1:                               # shortvel
                v = s.u8()
                layer.vel_sq = v * v / (127.0 ** 2)
            elif cmd == 0xC9:                               # shortgate
                layer.gate = s.u8()
            elif cmd == 0xC3:                               # shortdelay
                layer.short_delay = s.compressed()
            elif cmd in (0xC4, 0xC5, 0xC8, 0xCB):           # legato on/off, no portamento, no drum pan
                pass
            elif cmd == 0xC6:                               # instr
                layer.instr = s.u8()
            elif cmd == 0xCA:                               # notepan
                s.u8()
            elif 0xD0 <= cmd < 0xE0:                        # short velocity / gate from tables
                if cmd < 0xD0 + 16 and (cmd & 0xF0) == 0xD0:
                    v = self.short_vel[cmd & 0xF]
                    layer.vel_sq = v * v / (127.0 ** 2)
            elif 0xE0 <= cmd < 0xF0:
                layer.gate = self.short_gate[cmd & 0xF]
            else:
                raise SystemExit("unhandled layer command 0x%02X at 0x%04X" % (cmd, s.pc - 1))

    def run(self):
        while not self.ended and self.tick < MAX_TICKS:
            self.run_seq()
            if self.ended:
                break
            for i in range(NUM_CHANNELS):
                self.run_channel(i)
            self.tick += 1
        return self.events, self.loop, self.tick


# ---------------------------------------------------------------------------
# Soundfont and samples
# ---------------------------------------------------------------------------

def read_wav(path):
    data = path.read_bytes()
    info = {"loop": None, "unity": 60, "rate": 32000}
    i = 12
    while i + 8 <= len(data):
        cid = data[i:i + 4]
        size = struct.unpack("<I", data[i + 4:i + 8])[0]
        body = data[i + 8:i + 8 + size]
        if cid == b"fmt ":
            fmt, chans, rate = struct.unpack("<HHI", body[:8])
            bits = struct.unpack("<H", body[14:16])[0]
            if fmt != 1 or chans != 1 or bits != 16:
                raise SystemExit("%s: expected 16-bit mono PCM" % path)
            info["rate"] = rate
        elif cid == b"data":
            info["pcm"] = list(struct.unpack("<%dh" % (size // 2), body[:size // 2 * 2]))
        elif cid == b"smpl":
            info["unity"] = struct.unpack("<I", body[12:16])[0]
            if struct.unpack("<I", body[28:32])[0] > 0:
                start, end = struct.unpack("<II", body[44:52])
                # smpl loop end is inclusive (the last sample played); store
                # it exclusive.
                info["loop"] = (start, end + 1)
        i += 8 + size + (size & 1)
    return info


def load_soundfont(audio, font_index):
    root = ET.parse(audio / "soundfonts" / ("Soundfont_%d.xml" % font_index)).getroot()
    bank_path = root.get("SampleBank").split("/")[-1]
    bank = ET.parse(audio / "samplebanks" / bank_path).getroot()
    sample_files = {s.get("Name"): audio / "samples" / bank.get("Name") / Path(s.get("Path")).name.replace(".aifc", ".wav")
                    for s in bank.findall("Sample")}
    envelopes = {}
    for env in root.find("Envelopes").findall("Envelope"):
        envelopes[env.get("Name")] = (int(env.get("Release")),
                                      [(int(p.get("Delay")), int(p.get("Arg"))) for p in env.findall("Point")])
    instruments = {}
    for inst in root.find("Instruments").findall("Instrument"):
        if inst.get("Envelope") is None:
            continue
        instruments[int(inst.get("ProgramNumber"))] = {
            "env": inst.get("Envelope"),
            "release": int(inst.get("Release", envelopes[inst.get("Envelope")][0])),
            "normal": (inst.get("Sample"), inst.get("BaseNote")),
            "low": (inst.get("SampleLo"), inst.get("BaseNoteLo")) if inst.get("SampleLo") else None,
            "high": (inst.get("SampleHi"), inst.get("BaseNoteHi")) if inst.get("SampleHi") else None,
            "range_lo": note_number(inst.get("RangeLo")) if inst.get("RangeLo") else -1,
            "range_hi": note_number(inst.get("RangeHi")) if inst.get("RangeHi") else 128,
        }
    # Drums (program 127): a note picks the drum whose range holds it, which
    # plays at its own fixed pitch (its tuning alone, whatever the note). That
    # is the pitch an instrument with the drum's base note has on middle C
    # (note 39, where gPitchFrequencies is 1), so each drum becomes program
    # DRUM_PROGRAM + k and its notes are played as middle C.
    drums = root.find("Drums")
    for k, d in enumerate(drums.findall("Drum") if drums is not None else []):
        instruments[DRUM_PROGRAM + k] = {
            "env": d.get("Envelope"),
            "release": int(d.get("Release", envelopes[d.get("Envelope")][0])),
            "normal": (d.get("Sample"), d.get("BaseNote")),
            "low": None, "high": None, "range_lo": -1, "range_hi": 128,
            "drum_range": (note_number(d.get("NoteStart")), note_number(d.get("NoteEnd"))),
        }
    return envelopes, instruments, sample_files


DRUM_PROGRAM = 128
DRUM_NOTE = 39


def map_drums(events, instruments):
    """Program 127 notes -> the drum instruments (see load_soundfont)."""
    out = []
    for e in events:
        if e[1] == "note" and e[6] == 127:
            semitone = e[3]
            prog = next((p for p, ins in instruments.items()
                         if "drum_range" in ins and ins["drum_range"][0] <= semitone <= ins["drum_range"][1]), None)
            if prog is None:
                continue
            e = e[:3] + (DRUM_NOTE,) + e[4:6] + (prog,)
        out.append(e)
    return out


# ---------------------------------------------------------------------------
# Output
# ---------------------------------------------------------------------------

def song_section(song, seq_index, events, loop, end_tick, envelopes, instruments, sample_files):
    """Arrays of song number `song` (prefixed m<song>_) and its MusicSong initialiser."""
    used_instr = sorted({e[6] for e in events if e[1] == "note"})
    missing = [i for i in used_instr if i not in instruments]
    if missing:
        raise SystemExit("instruments used but not in the soundfont: %s" % missing)

    # Samples used by those instruments.
    sample_ids, samples = {}, []
    max_note = {}
    for e in events:
        if e[1] == "note":
            max_note[e[6]] = max(max_note.get(e[6], 0), e[3])

    def sample_index(name, base_note, top_note=127):
        key = (name, base_note)
        if key not in sample_ids:
            info = read_wav(sample_files[name])
            pcm = info["pcm"]
            # Base note: the soundfont's override (OOT pitch name) or the WAV's MIDI unity note.
            base_midi = note_number(base_note) + 21 if base_note else info["unity"]
            loop_start = -1
            if info["loop"] and info["loop"][1] > info["loop"][0]:
                start, end = info["loop"]
                pcm = pcm[:end]
                loop_start = start
            rate = info["rate"]

            def align(pcm, loop_start):
                """Even loop start and even loop length (the DS counts loops in
                32-bit words) without changing what plays: pad before the
                start, and repeat an odd-length loop twice."""
                if loop_start < 0:
                    if len(pcm) & 1:
                        pcm = pcm + [0]
                    return pcm, loop_start
                if (len(pcm) - loop_start) & 1:
                    pcm = pcm + pcm[loop_start:]
                if loop_start & 1:
                    pcm = [pcm[0]] + pcm
                    loop_start += 1
                return pcm, loop_start

            pcm, loop_start = align(pcm, loop_start)
            # Halve the rate (averaging pairs) while the highest note played
            # would need more than the DS hardware's maximum frequency.
            # Aligned first, so the loop maps exactly onto the halved data.
            while rate * 2 ** ((top_note + 21 - base_midi) / 12.0) > DS_MAX_FREQ:
                pcm = [(pcm[i] + pcm[i + 1]) // 2 for i in range(0, len(pcm), 2)]
                rate //= 2
                if loop_start >= 0:
                    loop_start //= 2
                pcm, loop_start = align(pcm, loop_start)
            sample_ids[key] = len(samples)
            samples.append({"name": name, "pcm": pcm, "rate": rate, "base": base_midi, "loop": loop_start})
        return sample_ids[key]

    env_names = sorted({instruments[i]["env"] for i in used_instr})
    env_index = {n: k for k, n in enumerate(env_names)}
    inst_lines = []
    inst_map = [-1] * 256
    for k, prog in enumerate(used_instr):
        ins = instruments[prog]
        inst_map[prog] = k
        top = max_note.get(prog, 127)
        normal = sample_index(*ins["normal"], top_note=min(top, ins["range_hi"] - 1))
        low = sample_index(*ins["low"], top_note=min(top, ins["range_lo"])) if ins["low"] else normal
        high = sample_index(*ins["high"], top_note=top) if ins["high"] else normal
        inst_lines.append("    {%d, %d, %d, %d, %d, %d, %d}, // program %d" % (
            env_index[ins["env"]], ins["release"], low, normal, high, ins["range_lo"], ins["range_hi"], prog))

    env_lines = []
    for n in env_names:
        release, points = envelopes[n]
        pts = ", ".join("{%d, %d}" % p for p in points[:8])
        env_lines.append("    {%d, %d, {%s}}, // %s" % (release, len(points[:8]), pts, n))

    sample_text, sample_table = [], []
    for k, s in enumerate(samples):
        rows = ["    " + ", ".join(str(v) for v in s["pcm"][i:i + 24]) + "," for i in range(0, len(s["pcm"]), 24)]
        sample_text.append("static const s16 m%d_pcm_%d[%d] __attribute__((aligned(4))) = { // %s\n%s\n};" % (
            song, k, len(s["pcm"]), s["name"], "\n".join(rows)))
        sample_table.append("    {m%d_pcm_%d, %d, %d, %d, %d}," % (song, k, len(s["pcm"]), s["rate"], s["base"], s["loop"]))

    kinds = {"tempo": 0, "seqvol": 1, "chvol": 2, "chpan": 3, "note": 4}
    ev_lines = []
    for e in events:
        tick, kind = e[0], e[1]
        if kind == "note":
            _, _, ch, semitone, vel_sq, length, prog = e
            ev_lines.append("    {%d, 4, %d, %d, %d, %d, %d}," % (tick, ch, semitone, int(round(vel_sq * 255)), length, inst_map[prog]))
        elif kind in ("chvol", "chpan"):
            ev_lines.append("    {%d, %d, %d, %d, 0, 0, 0}," % (tick, kinds[kind], e[2], e[3]))
        else:
            ev_lines.append("    {%d, %d, 0, %d, 0, 0, 0}," % (tick, kinds[kind], e[2]))
    loop_start = loop[0] if loop else -1
    loop_end = loop[1] if loop else end_tick
    first_loop_event = next((i for i, e in enumerate(events) if e[0] >= loop_start), len(events)) if loop else -1

    blob = song_file(events, loop_start, loop_end, first_loop_event, samples, env_names, envelopes,
                     used_instr, instruments, inst_map, env_index, sample_index, max_note)
    pre = "m%d_" % song
    text = """// ---- Song %d: Sequence_%d ----
%s

static const MusicSample %ssamples[%d] = {
    // PCM16, length (samples), rate (Hz), base note (MIDI), loop start (-1 = none)
%s
};

static const MusicEnvelope %senvelopes[%d] = {
    // release rate, point count, points (delay in 1/240 s units, target level 0-32767)
%s
};

static const MusicInstrument %sinstruments[%d] = {
    // envelope, release rate, sample low / normal / high, low range end, high range start (OOT semitones)
%s
};

static const MusicEvent %sevents[%d] = {
    // tick, kind (0 tempo, 1 seq volume, 2 channel volume, 3 channel pan, 4 note),
    // channel, value (tempo / volume / pan / semitone), velocity^2 (0-255), length (ticks), instrument
%s
};
""" % (song, seq_index, "\n\n".join(sample_text), pre, len(samples), "\n".join(sample_table),
       pre, len(env_names), "\n".join(env_lines), pre, len(used_instr), "\n".join(inst_lines),
       pre, len(events), "\n".join(ev_lines))
    init = "    { %sevents, %d, %d, %d, %d, %ssamples, %sinstruments, %senvelopes }, // Sequence_%d" % (
        pre, len(events), loop_start, loop_end, first_loop_event, pre, pre, pre, seq_index)
    return text, init, samples, blob


def song_file(events, loop_start, loop_end, first_loop_event, samples, env_names, envelopes, used_instr,
              instruments, inst_map, env_index, sample_index, max_note):
    """A song as one little-endian file for the ROM's file system (layout:
    SongFileHeader and the Music* structs in music.c / music.h)."""
    kinds = {"tempo": 0, "seqvol": 1, "chvol": 2, "chpan": 3, "note": 4}
    ev = bytearray()
    for e in events:
        tick, kind = e[0], e[1]
        if kind == "note":
            _, _, ch, semitone, vel_sq, length, prog = e
            ev += struct.pack("<IBBhBxHBxxx", tick, 4, ch, semitone, int(round(vel_sq * 255)), length, inst_map[prog])
        elif kind in ("chvol", "chpan"):
            ev += struct.pack("<IBBhBxHBxxx", tick, kinds[kind], e[2], e[3], 0, 0, 0)
        else:
            ev += struct.pack("<IBBhBxHBxxx", tick, kinds[kind], 0, e[2], 0, 0, 0)
    inst = bytearray()
    for prog in used_instr:
        ins = instruments[prog]
        top = max_note.get(prog, 127)
        normal = sample_index(*ins["normal"], top_note=min(top, ins["range_hi"] - 1))
        low = sample_index(*ins["low"], top_note=min(top, ins["range_lo"])) if ins["low"] else normal
        high = sample_index(*ins["high"], top_note=top) if ins["high"] else normal
        inst += struct.pack("<BBBBBxhh", env_index[ins["env"]], ins["release"], low, normal, high,
                            ins["range_lo"], ins["range_hi"])
    env = bytearray()
    for n in env_names:
        release, points = envelopes[n]
        pts = list(points[:8]) + [(0, 0)] * (8 - len(points[:8]))
        env += struct.pack("<BB16h", release, len(points[:8]), *[v for pt in pts for v in pt])
    HEADER = "<4sIiiiIIIIIII"
    out = bytearray(struct.calcsize(HEADER))

    def section(data):
        while len(out) % 4:
            out.append(0)
        at = len(out)
        out.extend(data)
        return at
    sample_table_at = section(bytes(20 * len(samples)))
    for k, smp in enumerate(samples):
        at = section(struct.pack("<%dh" % len(smp["pcm"]), *smp["pcm"]))
        struct.pack_into("<IIIii", out, sample_table_at + 20 * k, at, len(smp["pcm"]), smp["rate"], smp["base"],
                         smp["loop"])
    ev_at, inst_at, env_at = section(ev), section(inst), section(env)
    struct.pack_into(HEADER, out, 0, b"OSQ1", len(events), loop_start, loop_end, first_loop_event, len(samples),
                     len(used_instr), len(env_names), ev_at, sample_table_at, inst_at, env_at)
    return bytes(out)


def write_header(path, seqs):
    text = """// GENERATED by scripts/convert_music.py from a local ZeldaRET extraction (Sequence_%s).
// The songs themselves are in the ROM's file system (nitrofs/music/song<n>.bin,
// gitignored: they contain Nintendo game data).
#ifndef MUSIC_MODEL_H
#define MUSIC_MODEL_H

#define MUSIC_SONG_COUNT %d

#endif
""" % (", ".join(str(q) for q in seqs), len(seqs))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--extracted", default="extracted/ntsc-1.2")
    ap.add_argument("--seq", default="60,28,27",
                    help="comma-separated sequence numbers, in music.h's MUSIC_SONG_* order "
                         "(60 = Kokiri Forest, 28 = Inside the Deku Tree)")
    ap.add_argument("--out", default="dsi-player-movement/source/music_model.h")
    ap.add_argument("--nitrofs", default="dsi-player-movement/nitrofs",
                    help="the ROM's file system directory; songs go in its music/ folder")
    ap.add_argument("--preview-wav", help="also render the converted song to a WAV for listening")
    args = ap.parse_args()

    audio = Path(args.extracted) / "assets" / "audio"
    seqs = [int(q) for q in args.seq.split(",")]
    sections = []
    for k, seq in enumerate(seqs):
        data, font = load_sequence(audio / "sequences" / ("seq_%d.seq" % seq))
        if font is None:
            raise SystemExit("sequence %d has no soundfont include" % seq)
        interp = Interpreter(data)
        events, loop, end_tick = interp.run()
        envelopes, instruments, sample_files = load_soundfont(audio, font)
        events = map_drums(events, instruments)
        text, init, samples, blob = song_section(k, seq, events, loop, end_tick, envelopes, instruments,
                                                 sample_files)
        out = Path(args.nitrofs) / "music" / ("song%d.bin" % k)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(blob)
        sections.append(out)
        notes = sum(1 for e in events if e[1] == "note")
        print("song %d: sequence %d (soundfont %d): %d bytes, %d events (%d notes), %d ticks" % (
            k, seq, font, len(data), len(events), notes, end_tick))
        print("  loop: %s" % ("ticks %d-%d" % loop if loop else "none (ends)"))
        print("  samples: %d, %d KiB of PCM16" % (len(samples), sum(len(q["pcm"]) * 2 for q in samples) // 1024))
        if args.preview_wav and k == 0:
            render_preview(args.preview_wav, events, loop, envelopes, instruments, sample_files)
            print("wrote", args.preview_wav)
    write_header(Path(args.out), seqs)
    for out in sections:
        print("wrote %s (%d KiB)" % (out, out.stat().st_size // 1024))
    print("wrote", args.out)


if __name__ == "__main__":
    main()
