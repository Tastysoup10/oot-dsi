"""Helpers for scripts/convert_scene.py's pre-rendered rooms.

  * decode_jpeg: a small baseline JPEG decoder (the backgrounds are baseline
    JFIF images), so the converter needs no image library,
  * lz77_compress / lz77_decompress: the DS BIOS LZ77 format (type 0x10),
    decompressed on the DS with swiDecompressLZSSWram,
  * render_depth: rasterises triangles from a camera into the DS 3D engine's
    rear-plane depth format (Z-buffer mode).

This module contains no game data.
"""
import math
import struct

# ---------------------------------------------------------------------------
# Baseline JPEG
# ---------------------------------------------------------------------------

ZIGZAG = [0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7,
          14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46,
          53, 60, 61, 54, 47, 55, 62, 63]
_IDCT = [[(math.sqrt(0.5) if u == 0 else 1.0) * math.cos((2 * x + 1) * u * math.pi / 16) / 2 for u in range(8)]
         for x in range(8)]


def _idct(coef):
    """8x8 inverse DCT (natural order in, 64 samples out, level-shifted)."""
    tmp = [0.0] * 64
    for y in range(8):                       # rows: over u
        row = coef[y * 8:y * 8 + 8]
        if not any(row):
            continue
        for x in range(8):
            c = _IDCT[x]
            tmp[y * 8 + x] = sum(c[u] * row[u] for u in range(8))
    out = [0] * 64
    for x in range(8):                       # columns: over v
        col = [tmp[v * 8 + x] for v in range(8)]
        for y in range(8):
            c = _IDCT[y]
            val = sum(c[v] * col[v] for v in range(8)) + 128.0
            out[y * 8 + x] = 0 if val < 0 else 255 if val > 255 else int(val + 0.5)
    return out


class _Bits:
    def __init__(self, data):
        self.s = "".join(format(b, "08b") for b in data)
        self.p = 0

    def bit(self):
        b = self.s[self.p] if self.p < len(self.s) else "1"
        self.p += 1
        return b == "1"

    def get(self, n):
        if n == 0:
            return 0
        v = int(self.s[self.p:self.p + n].ljust(n, "1"), 2)
        self.p += n
        return v

    def huff(self, table):
        code, length = 0, 0
        while length < 16:
            code = (code << 1) | self.bit()
            length += 1
            sym = table.get((length, code))
            if sym is not None:
                return sym
        raise ValueError("bad Huffman code")


def _extend(v, n):
    return v - (1 << n) + 1 if n and v < (1 << (n - 1)) else v


def decode_jpeg(data):
    """Baseline JPEG to (width, height, [(r, g, b), ...] row-major)."""
    if data[:2] != b"\xff\xd8":
        raise ValueError("not a JPEG")
    pos, qt, ht, comps, restart = 2, {}, {}, [], 0
    width = height = 0
    planes = None
    while pos < len(data):
        if data[pos] != 0xFF:
            pos += 1
            continue
        marker = data[pos + 1]
        pos += 2
        if marker in (0xD8, 0x01) or 0xD0 <= marker <= 0xD7:
            continue
        if marker == 0xD9:
            break
        length = (data[pos] << 8) | data[pos + 1]
        seg = data[pos + 2:pos + length]
        if marker == 0xDB:
            i = 0
            while i < len(seg):
                pq, tq = seg[i] >> 4, seg[i] & 15
                i += 1
                vals = struct.unpack(">64H", seg[i:i + 128]) if pq else seg[i:i + 64]
                i += 128 if pq else 64
                q = [0] * 64
                for k in range(64):
                    q[ZIGZAG[k]] = vals[k]
                qt[tq] = q
        elif marker == 0xC4:
            i = 0
            while i < len(seg):
                tc, th = seg[i] >> 4, seg[i] & 15
                counts = seg[i + 1:i + 17]
                i += 17
                codes, code, k = {}, 0, 0
                for ln in range(1, 17):
                    for _ in range(counts[ln - 1]):
                        codes[(ln, code)] = seg[i + k]
                        k += 1
                        code += 1
                    code <<= 1
                i += k
                ht[(tc, th)] = codes
        elif marker in (0xC0, 0xC1):
            height, width = (seg[1] << 8) | seg[2], (seg[3] << 8) | seg[4]
            comps = [{"id": seg[6 + 3 * c], "h": seg[7 + 3 * c] >> 4, "v": seg[7 + 3 * c] & 15,
                      "tq": seg[8 + 3 * c]} for c in range(seg[5])]
        elif 0xC2 <= marker <= 0xCF and marker not in (0xC4, 0xC8, 0xCC):
            raise ValueError("only baseline JPEG is supported (marker 0x%02X)" % marker)
        elif marker == 0xDD:
            restart = (seg[0] << 8) | seg[1]
        elif marker == 0xDA:
            for c in range(seg[0]):
                cid, tables = seg[1 + 2 * c], seg[2 + 2 * c]
                for comp in comps:
                    if comp["id"] == cid:
                        comp["td"], comp["ta"] = tables >> 4, tables & 15
            pos += length
            # Entropy-coded data, split at restart markers, with stuffing removed.
            segments, cur = [], bytearray()
            while pos < len(data):
                b = data[pos]
                if b == 0xFF:
                    nxt = data[pos + 1]
                    if nxt == 0x00:
                        cur.append(0xFF)
                        pos += 2
                        continue
                    if 0xD0 <= nxt <= 0xD7:
                        segments.append(bytes(cur))
                        cur = bytearray()
                        pos += 2
                        continue
                    break
                cur.append(b)
                pos += 1
            segments.append(bytes(cur))
            planes = _decode_scan(segments, comps, qt, ht, width, height, restart)
            continue
        pos += length
    if planes is None:
        raise ValueError("JPEG has no image data")
    hmax = max(c["h"] for c in comps)
    vmax = max(c["v"] for c in comps)
    pixels = []
    for y in range(height):
        for x in range(width):
            vals = []
            for c, (plane, pw) in zip(comps, planes):
                vals.append(plane[(y * c["v"] // vmax) * pw + (x * c["h"] // hmax)])
            if len(vals) == 1:
                pixels.append((vals[0],) * 3)
                continue
            yy, cb, cr = vals[0], vals[1] - 128.0, vals[2] - 128.0
            rgb = (yy + 1.402 * cr, yy - 0.344136 * cb - 0.714136 * cr, yy + 1.772 * cb)
            pixels.append(tuple(0 if v < 0 else 255 if v > 255 else int(v + 0.5) for v in rgb))
    return width, height, pixels


def _decode_scan(segments, comps, qt, ht, width, height, restart):
    hmax = max(c["h"] for c in comps)
    vmax = max(c["v"] for c in comps)
    mcux = (width + 8 * hmax - 1) // (8 * hmax)
    mcuy = (height + 8 * vmax - 1) // (8 * vmax)
    planes = []
    for c in comps:
        pw = mcux * c["h"] * 8
        planes.append((bytearray(pw * mcuy * c["v"] * 8), pw))
    seg_i, bits = 0, _Bits(segments[0])
    pred = [0] * len(comps)
    for m in range(mcux * mcuy):
        if restart and m and m % restart == 0:
            seg_i += 1
            bits = _Bits(segments[seg_i])
            pred = [0] * len(comps)
        my, mx = divmod(m, mcux)
        for ci, c in enumerate(comps):
            q = qt[c["tq"]]
            dc, ac = ht[(0, c["td"])], ht[(1, c["ta"])]
            plane, pw = planes[ci]
            for by in range(c["v"]):
                for bx in range(c["h"]):
                    coef = [0] * 64
                    t = bits.huff(dc)
                    pred[ci] += _extend(bits.get(t), t)
                    coef[0] = pred[ci] * q[0]
                    k = 1
                    while k < 64:
                        rs = bits.huff(ac)
                        r, s = rs >> 4, rs & 15
                        if s == 0:
                            if r != 15:
                                break
                            k += 16
                            continue
                        k += r
                        z = ZIGZAG[k]
                        coef[z] = _extend(bits.get(s), s) * q[z]
                        k += 1
                    block = _idct(coef)
                    ox = (mx * c["h"] + bx) * 8
                    oy = (my * c["v"] + by) * 8
                    for yy in range(8):
                        plane[(oy + yy) * pw + ox:(oy + yy) * pw + ox + 8] = bytes(block[yy * 8:yy * 8 + 8])
    return planes


# ---------------------------------------------------------------------------
# DS BIOS LZ77 (type 0x10)
# ---------------------------------------------------------------------------

def lz77_compress(data):
    """Greedy LZ77 with hash chains. Displacements are kept >= 2 so the data
    can also be decompressed with the VRAM-safe (16-bit write) BIOS call."""
    data = bytes(data)
    n = len(data)
    out = bytearray(struct.pack("<I", (n << 8) | 0x10))
    chains = {}
    i = 0
    while i < n:
        flag_pos = len(out)
        out.append(0)
        flag = 0
        for bit in range(8):
            if i >= n:
                break
            best_len, best_disp = 0, 0
            if i + 3 <= n:
                cands = chains.get(data[i:i + 3])
                if cands:
                    mx = min(18, n - i)
                    for j in reversed(cands):
                        d = i - j
                        if d > 4096:
                            break
                        if d < 2:
                            continue
                        ln = 3
                        while ln < mx and data[j + ln] == data[i + ln]:
                            ln += 1
                        if ln > best_len:
                            best_len, best_disp = ln, d
                            if ln == mx:
                                break
            step = 1
            if best_len >= 3:
                flag |= 0x80 >> bit
                v = ((best_len - 3) << 12) | (best_disp - 1)
                out += bytes((v >> 8, v & 0xFF))
                step = best_len
            else:
                out.append(data[i])
            for k in range(i, min(i + step, n - 2)):
                lst = chains.setdefault(data[k:k + 3], [])
                lst.append(k)
                if len(lst) > 48:
                    del lst[:16]
            i += step
        out[flag_pos] = flag
    while len(out) % 4:
        out.append(0)
    return bytes(out)


def lz77_decompress(comp):
    header = struct.unpack("<I", comp[:4])[0]
    if header & 0xFF != 0x10:
        raise ValueError("not LZ77 type 0x10")
    size = header >> 8
    out = bytearray()
    p = 4
    while len(out) < size:
        flag = comp[p]
        p += 1
        for bit in range(8):
            if len(out) >= size:
                break
            if flag & (0x80 >> bit):
                v = (comp[p] << 8) | comp[p + 1]
                p += 2
                ln, d = (v >> 12) + 3, (v & 0xFFF) + 1
                for _ in range(ln):
                    out.append(out[-d])
            else:
                out.append(comp[p])
                p += 1
    return bytes(out[:size])


# ---------------------------------------------------------------------------
# Rear-plane depth
# ---------------------------------------------------------------------------

def _f32(v):
    """To libnds f32 (20.12) the way divf32/mulf32 produce it (truncation)."""
    return int(v * 4096) / 4096.0


def projection_terms(near, far):
    """Depth terms of libnds glFrustumf32 (from gluPerspective), quantised as
    the DS computes them: m[10] = -divf32(far + near, far - near),
    m[14] = -divf32(2 * mulf32(far, near), far - near)."""
    n, f = int(near * 4096), int(far * 4096)
    a = -((f + n) * 4096 // (f - n)) / 4096.0
    b = -((2 * (f * n >> 12)) * 4096 // (f - n)) / 4096.0
    return a, b


def look_at_basis(eye, at):
    f = [at[i] - eye[i] for i in range(3)]
    fl = math.sqrt(sum(v * v for v in f))
    f = [v / fl for v in f]
    s = [f[1] * 0 - f[2] * 1, f[2] * 0 - f[0] * 0, f[0] * 1 - f[1] * 0]   # f x up(0,1,0)
    sl = math.sqrt(sum(v * v for v in s))
    s = [v / sl for v in s]
    u = [s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]]
    return s, u, f


def render_depth(tris, eye, at, fovy_deg, scale, near, far, bias, width=256, height=192):
    """Rasterise world-space triangles into 15-bit DS Z-buffer depth values
    (((z << 14) / w) + 0x3FFF, as the hardware computes per pixel), nearest
    wins; uncovered pixels are 0x7FFF. `scale` converts world units to DS
    units, `bias` (DS units) pushes every surface that much further away so
    objects resting on it are not clipped by rounding."""
    s, u, f = look_at_basis(eye, at)
    cot = 1.0 / math.tan(math.radians(fovy_deg) / 2)
    aspect = width / height
    a, b = projection_terms(near, far)
    depth = [0x7FFF] * (width * height)

    def view(p):
        d = [(p[i] - eye[i]) * scale for i in range(3)]
        return (sum(d[i] * s[i] for i in range(3)), sum(d[i] * u[i] for i in range(3)),
                -sum(d[i] * f[i] for i in range(3)))

    for tri in tris:
        poly = [view(p) for p in tri]
        # Clip against the near plane (view z <= -near).
        clipped = []
        for i in range(len(poly)):
            p, q = poly[i], poly[(i + 1) % len(poly)]
            pin, qin = -p[2] >= near, -q[2] >= near
            if pin:
                clipped.append(p)
            if pin != qin:
                t = (-near - p[2]) / (q[2] - p[2])
                clipped.append(tuple(p[k] + (q[k] - p[k]) * t for k in range(3)))
        if len(clipped) < 3:
            continue
        scr = []
        for (x, y, z) in clipped:
            w = -z
            scr.append(((x * cot / aspect / w + 1.0) * width / 2, (1.0 - y * cot / w) * height / 2, w))
        for k in range(1, len(scr) - 1):
            _raster(scr[0], scr[k], scr[k + 1], depth, width, height, a, b, bias)
    return depth


def _raster(p0, p1, p2, depth, width, height, a, b, bias):
    area = (p1[0] - p0[0]) * (p2[1] - p0[1]) - (p2[0] - p0[0]) * (p1[1] - p0[1])
    if abs(area) < 1e-9:
        return
    x0 = max(0, int(math.floor(min(p0[0], p1[0], p2[0]))))
    x1 = min(width - 1, int(math.ceil(max(p0[0], p1[0], p2[0]))))
    y0 = max(0, int(math.floor(min(p0[1], p1[1], p2[1]))))
    y1 = min(height - 1, int(math.ceil(max(p0[1], p1[1], p2[1]))))
    # z/w is linear in screen space; so is 1/w.
    iw = [1.0 / p[2] for p in (p0, p1, p2)]
    for py in range(y0, y1 + 1):
        cy = py + 0.5
        for px in range(x0, x1 + 1):
            cx = px + 0.5
            w0 = ((p1[0] - cx) * (p2[1] - cy) - (p2[0] - cx) * (p1[1] - cy)) / area
            w1 = ((p2[0] - cx) * (p0[1] - cy) - (p0[0] - cx) * (p2[1] - cy)) / area
            w2 = 1.0 - w0 - w1
            if w0 < 0 or w1 < 0 or w2 < 0:
                continue
            dist = 1.0 / (w0 * iw[0] + w1 * iw[1] + w2 * iw[2]) + bias
            zndc = -a + b / dist          # (a * z + b) / w with z = -dist, w = dist
            d = int(zndc * 0x4000) + 0x3FFF
            d = 0 if d < 0 else 0x7FFF if d > 0x7FFF else d
            i = py * width + px
            if d < depth[i]:
                depth[i] = d
