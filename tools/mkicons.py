#!/usr/bin/env python3
"""Ribbon-Symbole: SVGs aus WordCraft (crates/ui-egui/icons, MIT OR Apache-2.0)
in src/icons_tab.h umrechnen. Aufruf: tools/mkicons.py [Vorschau.svg]
Braucht rsvg-convert. RTG: 20x20 mit 4 Bit Deckung je Farbebene (Text, Akzent,
bis zu zwei feste Farben); ECS: 16x16 mit 1 Bit fuer Text und Akzent."""
import os, re, struct, subprocess, sys, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "build/wordcraft/crates/ui-egui/icons")

# Befehl -> Symbol
MAP = """
edit.paste paste
edit.cut cut
edit.copy copy
edit.formatPainter painter
nav.find find
nav.replace replace
select.all select
insert.blankPage blankPage
insert.pageBreak pageBreak
insert.coverPage coverPage
insert.table table
insert.picture picture
insert.link link
insert.bookmark bookmark
insert.header header
insert.footer footer
insert.pageNumber pageNumber
insert.pageNumberFormat numbering
insert.dateTime dateTime
insert.symbol?r symbol
table.delete deleteTable
table.insertAbove insertAbove
table.insertBelow insertBelow
table.insertLeft insertLeft
table.insertRight insertRight
table.distributeColumns distributeCols
table.toText toText
table.merge merge
table.split splitCells
layout.margins margins
layout.orientation orientation
layout.size size
layout.lineNumbers lineNumbers
layout.hyphenation hyphenation
para.dialog paraSpacing
para.keep breaks
design.watermark watermark
references.toc toc
references.updateToc updateTable
references.footnote footnote
references.endnote endnote
references.nextFootnote nextFootnote
review.spelling spelling
review.autoCorrect check
review.wordCount wordCount
proof.lang language
proof.show editor
review.newComment newComment
review.deleteComment deleteComment
review.previousComment prevComment
review.nextComment nextComment
review.trackChanges trackChanges
review.accept accept
review.reject reject
review.previousChange prevChange
review.nextChange nextChange
mailings.recipients recipients
mailings.insertField mergeField
mailings.finish finish
view.printLayout printLayout
view.focus focus
view.ruler ruler
view.navigationPane navPane
view.screenMode fullScreen
view.wbWindow newWindow
view.contrast interfaceTheme
view.darkMode darkMode
view.zoom zoom
view.onePage onePage
view.pageWidth pageWidth
help.guide bibliography
help.help help
help.checkUpdates update
help.about info
"""

def png_gray(data):
    pos, idat = 8, b""
    while pos < len(data):
        n, t = struct.unpack(">I4s", data[pos:pos + 8])
        if t == b"IHDR":
            w, h, bd, ct = struct.unpack(">IIBB", data[pos + 8:pos + 18])
        elif t == b"IDAT":
            idat += data[pos + 8:pos + 8 + n]
        pos += n + 12
    bpp = {0: 1, 2: 3, 4: 2, 6: 4}[ct]
    assert bd == 8
    raw, st, prev, out = zlib.decompress(idat), w * bpp, bytearray(w * bpp), []
    for y in range(h):
        f, ln = raw[y * (st + 1)], bytearray(raw[y * (st + 1) + 1:(y + 1) * (st + 1)])
        for i in range(st):
            a = ln[i - bpp] if i >= bpp else 0
            b, c = prev[i], prev[i - bpp] if i >= bpp else 0
            if f == 1: p = a
            elif f == 2: p = b
            elif f == 3: p = (a + b) // 2
            elif f == 4:
                q = a + b - c
                p = min((abs(q - a), 0, a), (abs(q - b), 1, b), (abs(q - c), 2, c))[2]
            else: p = 0
            ln[i] = (ln[i] + p) & 255
        prev = ln
        out += [ln[i * bpp] for i in range(w)]
    return out

def layers(svg):
    """je Ebene (Farbe, SVG: Ebene weiss, Rest schwarz)"""
    fixed = []
    for el in re.findall(r"<[^>]*class=\"fixed\"[^>]*>", svg):
        for c in re.findall(r"#[0-9A-Fa-f]{6}", el):
            if c.upper() not in fixed: fixed.append(c.upper())
    assert len(fixed) <= 2, fixed
    def only(k):
        def el(m):
            e = m.group(0)
            acc, fix = 'class="accent"' in e, 'class="fixed"' in e
            def col(c):
                c = c.group(0)
                hit = (k == "ink" and not acc and not fix) or (k == "acc" and acc and c != "currentColor") or \
                      (k == "ink" and c == "currentColor") or (fix and c.upper() == k)
                return "#ffffff" if hit else "#000000"
            return re.sub(r"#[0-9A-Fa-f]{6}|#[0-9A-Fa-f]{3}\b|currentColor", col, e)
        return re.sub(r"<(?!svg|/)[^>]*>", el, svg)
    return [("ink", only("ink")), ("acc", only("acc"))] + [(c, only(c)) for c in fixed]

def render(svg, px):
    r = subprocess.run(["rsvg-convert", "-w", str(px), "-h", str(px), "-b", "black"], input=svg.encode(),
                       capture_output=True, check=True)
    return png_gray(r.stdout)

pairs = [l.split() for l in MAP.strip().splitlines()]
names = list(dict.fromkeys(n for _, n in pairs))
o = ["/* erzeugt von tools/mkicons.py - Symbole aus WordCraft (WordCraft contributors, MIT OR Apache-2.0) */",
     "enum { IC_PX = 20, IC_PX_ECS = 16 };",
     "typedef struct { ULONG fix[2]; const UBYTE *l[4]; const UWORD *e[2]; } IconDef;"]
defs, prev = [], []
for n in names:
    ls = layers(open(os.path.join(SRC, n + ".svg")).read())
    ptr, fix = ["0"] * 4, [0, 0]
    small = []
    for k, (c, s) in enumerate(ls):
        big = render(s, 20)
        small.append(render(s, 16))
        if k >= 2: fix[k - 2] = int(c[1:], 16)
        if max(big) < 16: continue
        q = [(v + 8) // 17 for v in big]
        b = [q[i] << 4 | q[i + 1] for i in range(0, 400, 2)]
        o.append("static const UBYTE ic_%s_%d[200] = {%s};" % (n.replace(".", "_"), k, ",".join(map(str, b))))
        ptr[k] = "ic_%s_%d" % (n.replace(".", "_"), k)
        prev.append((n, c, big))
    acc = [max(v) for v in zip(*small[1:])]
    e = [[0] * 16, [0] * 16]
    for i in range(256):
        a, b = small[0][i], acc[i]
        if a + b >= 105:
            e[0 if a >= b else 1][i // 16] |= 0x8000 >> i % 16
    ep = []
    for k in (0, 1):
        if any(e[k]):
            o.append("static const UWORD ie_%s_%d[16] = {%s};" % (n, k, ",".join(map(str, e[k]))))
            ep.append("ie_%s_%d" % (n, k))
        else:
            ep.append("0")
    prev.append((n, "ecs", e))
    defs.append("    { { 0x%06X, 0x%06X }, { %s }, { %s } }," % (fix[0], fix[1], ", ".join(ptr), ", ".join(ep)))
o += ["static const IconDef icons[%d] = {" % len(names)] + defs + ["};",
      "static const struct { const char *cmd; UBYTE ic; } icon_cmd[%d] = {" % len(pairs)]
o += ['    { "%s", %d },' % (c, names.index(n)) for c, n in pairs] + ["};", ""]
open(os.path.join(ROOT, "src/icons_tab.h"), "w").write("\n".join(o))
print(len(names), "Symbole,", len(pairs), "Befehle")

if len(sys.argv) > 1:                       # Vorschau: RTG hell/dunkel und ECS, 3fach
    v = ['<svg xmlns="http://www.w3.org/2000/svg" width="1300" height="%d" shape-rendering="crispEdges">' % ((len(names) + 9) // 10 * 66)]
    def px(x, y, c, a=1): v.append('<rect x="%d" y="%d" width="2" height="2" fill="%s" fill-opacity="%.2f"/>' % (x, y, c, a))
    for i, n in enumerate(names):
        X, Y = i % 10 * 130, i // 10 * 66
        v.append('<rect x="%d" y="%d" width="42" height="44" fill="#f3f3f3"/><rect x="%d" y="%d" width="42" height="44" fill="#2b2b2b"/><rect x="%d" y="%d" width="36" height="44" fill="#aaa"/>' % (X, Y, X + 43, Y, X + 86, Y))
        v.append('<text x="%d" y="%d" font-size="11">%s</text>' % (X, Y + 56, n))
        for m, c, d in prev:
            if m != n: continue
            if c == "ecs":
                for k in (0, 1):
                    for y in range(16):
                        for x in range(16):
                            if d[k][y] & 0x8000 >> x: px(X + 88 + x * 2, Y + 6 + y * 2, ("#000", "#2255cc")[k])
            else:
                for j, a in enumerate(d):
                    if a > 8:
                        px(X + 1 + j % 20 * 2, Y + 2 + j // 20 * 2, {"ink": "#222", "acc": "#1E6FD9"}.get(c, c), a / 255)
                        px(X + 44 + j % 20 * 2, Y + 2 + j // 20 * 2, {"ink": "#eee", "acc": "#6CA6F0"}.get(c, c), a / 255)
    open(sys.argv[1], "w").write("\n".join(v + ["</svg>"]))
