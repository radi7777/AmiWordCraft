#!/usr/bin/env python3
"""64x64-PNG (RGBA, 8 Bit) -> icon.raw fuer tools/mkicon.c.

Ausgabe: 256*3 Byte Palette, 64*64 Byte Pixel; Index 0 = transparent,
1..252 = Farbwuerfel 6x7x6. Aufruf: icon2raw.py in.png out.raw
"""
import struct, sys, zlib

data = open(sys.argv[1], "rb").read()
pos, idat = 8, b""
while pos < len(data):
    n, t = struct.unpack(">I4s", data[pos:pos + 8])
    body = data[pos + 8:pos + 8 + n]
    if t == b"IHDR":
        w, h, depth, ctype, _, _, inter = struct.unpack(">IIBBBBB", body)
        assert (w, h, depth, ctype, inter) == (64, 64, 8, 6, 0), "need 64x64 RGBA8"
    elif t == b"IDAT":
        idat += body
    pos += 12 + n
raw, bpp, stride = zlib.decompress(idat), 4, 64 * 4
rows, prev, i = [], bytearray(stride), 0
for y in range(64):
    f, line = raw[i], bytearray(raw[i + 1:i + 1 + stride]); i += 1 + stride
    for x in range(stride):
        a = line[x - bpp] if x >= bpp else 0
        b = prev[x]; c = prev[x - bpp] if x >= bpp else 0
        if f == 1: line[x] = (line[x] + a) & 255
        elif f == 2: line[x] = (line[x] + b) & 255
        elif f == 3: line[x] = (line[x] + (a + b) // 2) & 255
        elif f == 4:
            p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
            line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
    rows.append(line); prev = line
pal = bytearray(768)
for r in range(6):
    for g in range(7):
        for b in range(6):
            k = 1 + (r * 7 + g) * 6 + b
            pal[k * 3:k * 3 + 3] = bytes((r * 51, g * 255 // 6, b * 51))
px = bytearray()
for line in rows:
    for x in range(64):
        r, g, b, a = line[x * 4:x * 4 + 4]
        px.append(0 if a < 128 else 1 + (((r * 5 + 127) // 255) * 7 + (g * 6 + 127) // 255) * 6 + (b * 5 + 127) // 255)
open(sys.argv[2], "wb").write(pal + px)
