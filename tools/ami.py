#!/usr/bin/env python3
"""Werkzeug fuer beide Test-Amigas ueber amiagent.

  tools/ami.py <030|pi> deploy            Programm + Fonts nach Work:AmiWordCraft/
  tools/ami.py <030|pi> sh '<Befehl>'     AmigaDOS-Befehl
  tools/ami.py <030|pi> shot <datei.png>  Bildschirmfoto (vorderster Screen)
  tools/ami.py <030|pi> key esc | type 'Text' | click x y
Token kommen aus .mcp.json (030) bzw. ~/.claude.json (pi) - nicht im Repo.
"""
import json, os, sys
SRV = os.environ.get("AMIMCP_SERVER", os.path.expanduser("~/Documents/CLAUDE/AmiHomeassist/amimcp/server"))
sys.path.insert(0, SRV)
sys.path.insert(0, os.path.join(SRV, '..'))
from amiga import Amiga          # noqa: E402
import png                       # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def client(which):
    if which == "030":
        env = json.load(open(os.path.join(ROOT, ".mcp.json")))["mcpServers"]["amiga030"]["env"]
    else:
        env = json.load(open(os.path.expanduser("~/.claude.json")))["mcpServers"]["amiga"]["env"]
    return Amiga(host=env["AMIGA_HOST"], port=int(env["AMIGA_PORT"]), token=env["AMIGA_TOKEN"], timeout=60)

def sh(a, cmd, timeout=120):
    rc, out = a.exec_command(cmd, timeout=timeout)
    return f"[rc {rc}]\n{out}"

def main():
    which, op = sys.argv[1], sys.argv[2]
    a = client(which)
    if op == "deploy":
        exe = "AmiWordCraft030" if which == "030" else "AmiWordCraft"
        a.exec_command("MakeDir >NIL: Work:AmiWordCraft Work:AmiWordCraft/fonts")
        files = [(f"build/{exe}", f"Work:AmiWordCraft/{exe}")]
        files.append((f"dist/{exe}.info", f"Work:AmiWordCraft/{exe}.info"))
        if a.exec_command("List >NIL: Work:AmiWordCraft.info")[0]:     # Schubladen-Icon nur, wenn keins da ist
            files.append(("dist/drawer.info", "Work:AmiWordCraft.info"))
        for f in sorted(os.listdir(os.path.join(ROOT, "build/fonts"))):
            files.append((f"build/fonts/{f}", f"Work:AmiWordCraft/fonts/{f}"))
        a.exec_command("MakeDir >NIL: Work:AmiWordCraft/dict Work:AmiWordCraft/dict/en-us Work:AmiWordCraft/dict/de")
        for lang in ("en-us", "de"):
            for f in sorted(os.listdir(os.path.join(ROOT, "assets/dict", lang))):
                files.append((f"assets/dict/{lang}/{f}", f"Work:AmiWordCraft/dict/{lang}/{f}"))
        for src, dst in files:
            data = open(os.path.join(ROOT, src), "rb").read()
            a.write_file(dst, data)
            print(f"{dst}: {len(data)} bytes")
        a.exec_command(f"Protect Work:AmiWordCraft/{exe} +rwed")
    elif op == "sh":
        print(sh(a, sys.argv[3], float(sys.argv[4]) if len(sys.argv) > 4 else 120))
    elif op == "drag":                 # tools/ami.py pi drag x0 y0 x1 y1
        x0, y0, x1, y1 = (int(v) for v in sys.argv[3:7])
        a.input_move(x0, y0)
        a.input_button("left", True)
        for k in range(1, 9):
            a.input_move(x0 + (x1 - x0) * k // 8, y0 + (y1 - y0) * k // 8)
        a.input_button("left", False)
    elif op == "rdown":                # Menue: rechte Taste halten bei x y
        a.input_move(int(sys.argv[3]), int(sys.argv[4]))
        a.input_button("right", True)
    elif op == "rmove":
        a.input_move(int(sys.argv[3]), int(sys.argv[4]))
    elif op == "rup":                  # loslassen (waehlt den Punkt unter dem Zeiger)
        a.input_button("right", False)
    elif op == "key":                  # tools/ami.py pi key esc [qualifier, z.B. 8 = Ctrl]
        k = sys.argv[3]
        k = int(k, 0) if k.startswith("0x") else k
        a.input_key(k, qualifiers=int(sys.argv[4], 0) if len(sys.argv) > 4 else 0)
    elif op == "type":                 # tools/ami.py 030 type 'Hallo'
        a.input_text(sys.argv[3])
    elif op == "click":                # tools/ami.py 030 click x y
        a.input_click(int(sys.argv[3]), int(sys.argv[4]), count=int(sys.argv[5]) if len(sys.argv) > 5 else 1)
    elif op == "shot":
        s = a.screenshot()
        out = sys.argv[3]
        open(out, "wb").write(png.screenshot_png(s))
        print(out, s.width, s.height)

if __name__ == "__main__":
    main()
