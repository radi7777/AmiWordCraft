#!/usr/bin/env python3
"""Uebersetzungstabelle aus craft-i18n erzeugen: src/i18n_tab.h

Sucht in src/*.c alle T("...") und N_("..."), schlaegt die deutsche Fassung in
craft-i18n (locales/de/wordcraft.tsv, dann common.tsv) nach, Stand aus i18n.rev.
Eigene Texte, die es upstream nicht gibt: tools/i18n_extra.tsv (englisch<TAB>deutsch).

  tools/i18n.py [pfad/zu/craft-i18n]
"""
import os, re, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REV = open(os.path.join(ROOT, "i18n.rev")).read().strip()
SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "craft-i18n")

def fetch():
    if not os.path.isdir(SRC):
        subprocess.run(["git", "clone", "-q", "https://github.com/storytold/craft-i18n", SRC], check=True)
    subprocess.run(["git", "-C", SRC, "fetch", "-q", "--depth", "1", "origin", REV], check=False)
    subprocess.run(["git", "-C", SRC, "checkout", "-q", REV], check=True)

def unesc(s):
    return s.replace("\\n", "\n").replace("\\t", "\t").replace("\\\\", "\\")

def load_tsv(path, table):
    for line in open(path, encoding="utf-8"):
        if line.startswith("#") or "\t" not in line:
            continue
        cols = line.rstrip("\n").split("\t")
        if len(cols) >= 3 and cols[0] == "" and cols[2]:
            table.setdefault(unesc(cols[1]), unesc(cols[2]))

def cstr(s):
    out = '"'
    for b in s.encode("utf-8"):
        c = chr(b)
        if c == '"' or c == "\\":
            out += "\\" + c
        elif 32 <= b < 127:
            out += c
        else:
            out += '\\%03o' % b
    return out + '"'

def main():
    fetch()
    de = {}
    extra = os.path.join(ROOT, "tools", "i18n_extra.tsv")
    if os.path.exists(extra):
        load_tsv(extra, de)          # eigene haben Vorrang
    for f in ("wordcraft.tsv", "common.tsv"):
        load_tsv(os.path.join(SRC, "locales", "de", f), de)
    keys = set()
    for fn in os.listdir(os.path.join(ROOT, "src")):
        if fn.endswith(".c"):
            txt = open(os.path.join(ROOT, "src", fn), encoding="latin-1").read()
            for m in re.finditer(r'\b(?:T|N_)\("((?:[^"\\]|\\.)*)"\)', txt):
                keys.add(m.group(1).encode("latin-1").decode("unicode_escape"))
    keys = sorted(keys, key=lambda s: s.encode("utf-8"))
    missing = [k for k in keys if k not in de]
    with open(os.path.join(ROOT, "src", "i18n_tab.h"), "w") as o:
        o.write("/* erzeugt von tools/i18n.py aus craft-i18n %s - nicht von Hand aendern */\n" % REV[:12])
        o.write("#define TR_N %d\n" % len(keys))
        o.write("static const char *const tr_en[TR_N] = {\n")
        for k in keys:
            o.write("    %s,\n" % cstr(k))
        o.write("};\nstatic const char *const tr_de[TR_N] = {\n")
        for k in keys:
            o.write("    %s,\n" % (cstr(de[k]) if k in de else "0"))
        o.write("};\n")
    print("%d Texte, %d ohne deutsche Fassung%s" % (len(keys), len(missing),
          (": " + ", ".join(missing)) if missing else ""))

main()
