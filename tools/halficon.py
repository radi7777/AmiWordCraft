#!/usr/bin/env python3
"""Farb-Icon (OS 3.5 Glow, FORM ICON) einer .info-Datei auf halbe Groesse bringen.

  tools/halficon.py in.info out.info [preview.png]

Je 2x2 Pixel werden gemittelt und wieder auf die Palette des Bildes gelegt;
transparent wird ein Pixel, wenn mindestens zwei der vier transparent sind.
Die Bilder werden unkomprimiert geschrieben (icon.library liest beides).
"""
import struct, sys, zlib


def bits(data, depth):
    """RLE-Bitstrom lesen: Werte zu je depth Bit"""
    pos = 0
    def read(n):
        nonlocal pos
        v = 0
        for _ in range(n):
            byte = data[pos >> 3] if (pos >> 3) < len(data) else 0
            v = (v << 1) | ((byte >> (7 - (pos & 7))) & 1)
            pos += 1
        return v
    return read


def unpack(data, comp, depth, count):
    if not comp:
        return list(data[:count])
    read, out = bits(data, depth), []
    while len(out) < count:
        c = read(8)
        if c < 128:
            out += [read(depth) for _ in range(c + 1)]
        elif c > 128:
            v = read(depth)
            out += [v] * (257 - c)
    return out[:count]


def parse_imag(d, w, h):
    tcol, ncol, flags, icomp, pcomp, depth, ilen, plen = struct.unpack(">BBBBBBHH", d[:10])
    ncol += 1
    img = unpack(d[10:10 + ilen + 1], icomp, depth, w * h)
    pal = []
    if flags & 2:
        praw = unpack(d[10 + ilen + 1:], pcomp, 8, ncol * 3)
        pal = [tuple(praw[i * 3:i * 3 + 3]) for i in range(ncol)]
    return {"tcol": tcol if flags & 1 else None, "img": img, "pal": pal, "ncol": ncol}


def build_imag(im, pal):
    flags = (1 if im["tcol"] is not None else 0) | (2 if pal else 0)
    img = bytes(im["img"])
    praw = b"".join(bytes(c) for c in pal) if pal else b""
    head = struct.pack(">BBBBBBHH", im["tcol"] or 0, im["ncol"] - 1, flags, 0, 0, 8,
                       len(img) - 1, max(len(praw) - 1, 0))
    return head + img + praw


def half(im, pal, w, h):
    t = im["tcol"]
    nw, nh, out = w // 2, h // 2, []
    for y in range(nh):
        for x in range(nw):
            q = [im["img"][(2 * y + dy) * w + 2 * x + dx] for dy in (0, 1) for dx in (0, 1)]
            opaque = [v for v in q if v != t]
            if len(opaque) < 3 and t is not None:
                out.append(t)
                continue
            r = sum(pal[v][0] for v in opaque) / len(opaque)
            g = sum(pal[v][1] for v in opaque) / len(opaque)
            b = sum(pal[v][2] for v in opaque) / len(opaque)
            best = min((i for i in range(len(pal)) if i != t),
                       key=lambda i: (pal[i][0] - r) ** 2 + (pal[i][1] - g) ** 2 + (pal[i][2] - b) ** 2)
            out.append(best)
    return dict(im, img=out)


def png(path, w, h, rgba):
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    raw = b"".join(b"\0" + bytes(rgba[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                           chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def main():
    d = open(sys.argv[1], "rb").read()
    f = d.find(b"FORM")
    assert f > 0 and d[f + 8:f + 12] == b"ICON", "kein Farb-Icon"
    end = f + 8 + struct.unpack(">I", d[f + 4:f + 8])[0]
    pos, face, imags, other = f + 12, None, [], []
    while pos + 8 <= end:
        cid, n = d[pos:pos + 4], struct.unpack(">I", d[pos + 4:pos + 8])[0]
        body = d[pos + 8:pos + 8 + n]
        if cid == b"FACE":
            face = bytearray(body)
        elif cid == b"IMAG":
            imags.append(body)
        else:
            other.append((cid, body))
        pos += 8 + n + (n & 1)
    w, h = face[0] + 1, face[1] + 1
    parsed = [parse_imag(b, w, h) for b in imags]
    pals = [p["pal"] or parsed[0]["pal"] for p in parsed]
    small = [half(p, pals[i], w, h) for i, p in enumerate(parsed)]
    face[0], face[1] = w // 2 - 1, h // 2 - 1
    chunks = [(b"FACE", bytes(face))] + [(b"IMAG", build_imag(s, parsed[i]["pal"])) for i, s in enumerate(small)]
    chunks += other
    form = b"ICON" + b"".join(c + struct.pack(">I", len(b)) + b + (b"\0" if len(b) & 1 else b"") for c, b in chunks)
    out = d[:f] + b"FORM" + struct.pack(">I", len(form)) + form + d[end:]
    open(sys.argv[2], "wb").write(out)
    print(f"{w}x{h} -> {w // 2}x{h // 2}, {len(d)} -> {len(out)} Bytes")
    if len(sys.argv) > 3:       # Vorschau: normal und ausgewaehlt nebeneinander, 4x vergroessert
        s, z = w // 2, 4
        rgba = bytearray(2 * s * z * s * z * 4)
        for k, im in enumerate(small):
            for y in range(s * z):
                for x in range(s * z):
                    v = im["img"][(y // z) * s + x // z]
                    o = (y * 2 * s * z + k * s * z + x) * 4
                    rgba[o:o + 4] = bytes((0, 0, 0, 0)) if v == im["tcol"] else bytes(pals[k][v]) + b"\xff"
        png(sys.argv[3], 2 * s * z, s * z, rgba)


main()
