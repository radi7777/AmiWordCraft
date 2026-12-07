#!/usr/bin/env python3
"""Update-Paket AmiWordCraft.upd fuer den eingebauten Updater (src/update.c) bauen.

Aufruf: tools/mkupd.py <ausgabe.upd>   (im Projektverzeichnis, nach make; besser: make upd)
Enthaelt beide Programme, LICENSE, NOTICE und README - nicht Icons und Schriften,
damit eigene Icon-Positionen und Tooltypes erhalten bleiben.
Signiert wird mit build/updsign und dem geheimen Schluessel
~/.amiwordcraft/upd_sign.key (nie ins Repo).
"""
import os, subprocess, sys, zlib

files = [("AmiWordCraft", "build/AmiWordCraft"), ("AmiWordCraft030", "build/AmiWordCraft030"),
         ("LICENSE", "LICENSE"), ("NOTICE", "NOTICE"), ("README.md", "README.md")]
# Schriften und englisches Woerterbuch (Deutsch laedt die App selbst, GPL)
for d, pat in (("assets/fonts", (".ttf", ".txt")), ("assets/dict/en-us", ("",))):
    for f in sorted(os.listdir(d)):
        if f.endswith(pat):
            files.append(((d.replace("assets/", "") + "/" + f), d + "/" + f))

out = bytearray(b"AWCUPD1\n")
for name, src in files:
    data = open(src, "rb").read()
    comp = zlib.compress(data, 9)
    out += b"F %s %d %d %08x\n" % (name.encode(), len(data), len(comp), zlib.crc32(data) & 0xFFFFFFFF)
    out += comp
out += b"END\n"
open(sys.argv[1], "wb").write(out)

key = os.path.expanduser("~/.amiwordcraft/upd_sign.key")
if not os.path.exists(key):
    os.remove(sys.argv[1])
    sys.exit("Signieren nicht moeglich: %s fehlt" % key)
subprocess.run(["build/updsign", "sign", key, sys.argv[1]], check=True)
print("%s: %d files, %d bytes" % (sys.argv[1], len(files), os.path.getsize(sys.argv[1])))
