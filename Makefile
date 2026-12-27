# AmiWordCraft - Cross-Build mit bebbo m68k-amigaos-gcc
#   build/AmiWordCraft     68040 + FPU (PiStorm/Emu68)
#   build/AmiWordCraft030  68020/030 ohne FPU (ECS-Basis)
PATH := $(HOME)/opt/m68k-amigaos-gcc-16.2/bin:$(PATH)
CC      = m68k-amigaos-gcc
WARN    = -Wall -Wno-pointer-sign -Wno-stringop-truncation
INC     = -Isrc -Ithird_party/stb -Ithird_party/zlib -Ithird_party/tweetnacl
CF040   = -noixemul -O2 -m68040 -m68881 -fno-math-errno -fomit-frame-pointer $(WARN) $(INC)
CF030   = -noixemul -O2 -m68030 -msoft-float -fomit-frame-pointer $(WARN) $(INC)
# Linken mit -mcpu=68020 -m68881 (siehe AmiPixelShop: sonst Mathe ueber Amiga-Libs)
LD040   = -noixemul -mcpu=68020 -m68881
LD030   = -noixemul -m68030 -msoft-float
LDLIBS  = -lamiga -lm

SRCS    = main gfx font stb_impl doc view ui sys tpl bs nav zip xml docx export print net update fontdb pdf spell proof hyph iff iras kbd
ZSRCS   = adler32 crc32 deflate inffast inflate inftrees trees uncompr zutil
ZC      = $(ZSRCS:%=third_party/zlib/%.c)
B       = build
OBJ040  = $(SRCS:%=$(B)/o040/%.o) $(ZSRCS:%=$(B)/o040/z_%.o) $(B)/o040/tweetnacl.o
OBJ030  = $(SRCS:%=$(B)/o030/%.o) $(ZSRCS:%=$(B)/o030/z_%.o) $(B)/o030/tweetnacl.o
FONTS   = $(patsubst assets/fonts/%,$(B)/fonts/%,$(wildcard assets/fonts/*.ttf))

all: $(B)/AmiWordCraft $(B)/AmiWordCraft030 $(FONTS)

$(B)/AmiWordCraft: $(OBJ040)
	$(CC) $(LD040) -o $@ $^ $(LDLIBS)

$(B)/AmiWordCraft030: $(OBJ030)
	$(CC) $(LD030) -o $@ $^ $(LDLIBS)

$(B)/o040/%.o: src/%.c src/awc.h src/doc.h src/view.h src/ui.h
	@mkdir -p $(B)/o040
	$(CC) $(CF040) -c -o $@ $<

$(B)/o030/%.o: src/%.c src/awc.h src/doc.h src/view.h src/ui.h
	@mkdir -p $(B)/o030
	$(CC) $(CF030) -c -o $@ $<

$(B)/o040/z_%.o: third_party/zlib/%.c
	@mkdir -p $(B)/o040
	$(CC) $(CF040) -w -c -o $@ $<

$(B)/o030/z_%.o: third_party/zlib/%.c
	@mkdir -p $(B)/o030
	$(CC) $(CF030) -w -c -o $@ $<

$(B)/o040/docx.o $(B)/o030/docx.o: src/docx.h src/zip.h src/xml.h
$(B)/o040/update.o $(B)/o030/update.o: src/update.h src/upd_pk.h src/version.h src/net.h
$(B)/o040/bs.o $(B)/o030/bs.o $(B)/o040/net.o $(B)/o030/net.o $(B)/o040/main.o $(B)/o030/main.o: src/version.h

# Ed25519 (TweetNaCl, gemeinfrei) fuer die Signaturpruefung der Update-Pakete
$(B)/o040/tweetnacl.o: third_party/tweetnacl/tweetnacl.c
	@mkdir -p $(B)/o040
	$(CC) $(CF040) -w -c -o $@ $<

$(B)/o030/tweetnacl.o: third_party/tweetnacl/tweetnacl.c
	@mkdir -p $(B)/o030
	$(CC) $(CF030) -w -c -o $@ $<

# Update-Paket (signiert mit ~/.amiwordcraft/upd_sign.key, nie im Repo)
$(B)/updsign: tools/updsign.c third_party/tweetnacl/tweetnacl.c
	cc -O2 -w -Ithird_party/tweetnacl -o $@ $^

upd: all $(B)/updsign
	tools/mkupd.py $(B)/AmiWordCraft.upd
	$(B)/updsign verify src/upd_pk.h $(B)/AmiWordCraft.upd

# Aminet-Readme: die Uploader-Zeile (echte Adresse, Aminet verschleiert sie selbst)
# kommt nur in die hochgeladene Datei, nicht ins Repo und nicht ins Archiv
aminet: dist
	awk -v u="$$(git config user.email)" '{print} /^Author:/{printf "Uploader:     %s\n", u}' AmiWordCraft.readme > $(B)/AmiWordCraft.readme

# Release-Archiv build/AmiWordCraft.lha (Schublade mit Programmen, Icons, Schriften)
dist: all
	rm -rf $(B)/dist && mkdir -p $(B)/dist/AmiWordCraft/fonts
	cp $(B)/AmiWordCraft $(B)/AmiWordCraft030 README.md AmiWordCraft.readme LICENSE NOTICE $(B)/dist/AmiWordCraft/
	cp dist/AmiWordCraft.info dist/AmiWordCraft030.info $(B)/dist/AmiWordCraft/
	cp docs/AmiWordCraft.guide docs/AmiWordCraft_DE.guide $(B)/dist/AmiWordCraft/
	cp dist/guide.info $(B)/dist/AmiWordCraft/AmiWordCraft.guide.info && cp dist/guide.info $(B)/dist/AmiWordCraft/AmiWordCraft_DE.guide.info
	cp dist/drawer.info $(B)/dist/AmiWordCraft.info
	cp $(FONTS) assets/fonts/OFL-*.txt $(B)/dist/AmiWordCraft/fonts/
	mkdir -p $(B)/dist/AmiWordCraft/dict/en-us && cp assets/dict/en-us/* $(B)/dist/AmiWordCraft/dict/en-us/
	mkdir -p $(B)/dist/AmiWordCraft/dict/de && cp assets/dict/de/* $(B)/dist/AmiWordCraft/dict/de/
	cd $(B)/dist && rm -f ../AmiWordCraft.lha && lha ao5q ../AmiWordCraft.lha AmiWordCraft AmiWordCraft.info

$(B)/fonts/%: assets/fonts/%
	@mkdir -p $(B)/fonts
	cp $< $@

# Pruefen: keine Soft-Float-Aufrufe im 040-Build, keine FPU-Befehle im 030-Build
check: all
	@! m68k-amigaos-objdump -d $(B)/o040/*.o | grep -E "___(mul|add|div)[sd]f3|emutls" && echo "040: ok (keine Soft-Float)"
	@# konstante Tabellen im Codeteil (z.B. scolors) zerlegt objdump als Befehle: ueberspringen
	@# -m 68030: sonst liest objdump die Weite langer Spruenge (bra.l) als Befehl
	@m68k-amigaos-objdump -m m68k:68030 -d $(SRCS:%=$(B)/o030/%.o) | awk -F'\t' '/^[0-9a-f]+ <.*>:$$/ {data = $$0 ~ /<_(scolors|fcolors|K|crc_table|i[ce]_[A-Za-z]+_[0-9])>/} !data && $$3 ~ /^f(move|add|mul|div|sub|cmp|int|sqrt|b|s|tst|abs|neg)[a-z.]* / {print; n++} END {exit n > 0}' && echo "030: ok (keine FPU-Befehle)"
	@# libnix liest %d/%u/%x nur mit 16 Bit: immer %ld usw. mit (long)
	@! grep -nE '"[^"]*%[-+0#]*[0-9*]*(\.[0-9*]+)?[duxX]' $(filter-out src/i18n_tab.h,$(wildcard src/*.c src/*.h)) && echo "printf: ok (kein %d ohne l)"

# Uebersetzungen aus craft-i18n (Stand i18n.rev) neu erzeugen
i18n:
	tools/i18n.py

$(B)/o040/ui.o $(B)/o030/ui.o: src/i18n_tab.h src/icons_tab.h

# Tests des Dokumentmodells: auf dem Mac (ASan/UBSan) und als Amiga-Programm
DOCXC   = src/docx.c src/zip.c src/xml.c src/doc.c src/export.c
test: $(B)/test_doc030 $(B)/test_docx030
	@mkdir -p $(B)
	cc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -Isrc -o $(B)/test_doc_host tests/test_doc.c src/doc.c
	$(B)/test_doc_host
	cc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -Wno-deprecated-declarations -Isrc -Ithird_party/zlib -o $(B)/test_docx_host \
		tests/test_docx.c $(DOCXC) $(ZC) 2>&1 | grep -v "^third_party" || true
	$(B)/test_docx_host $(B)/rt.docx $(wildcard $(B)/wordcraft/crates/validate/corpus/calibration/*.docx)
	cc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -Isrc -o $(B)/test_spell_host tests/test_spell.c src/spell.c
	$(B)/test_spell_host assets/dict/en-us/spelling.aff assets/dict/en-us/spelling.dic
	cc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -Isrc -o $(B)/test_hyph_host tests/test_hyph.c src/hyph.c
	$(B)/test_hyph_host
	cc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -Wno-deprecated-declarations -Isrc -Ithird_party/zlib -Ithird_party/stb \
		-o $(B)/test_iff_host tests/test_iff.c src/iff.c $(ZC) 2>&1 | grep -v "^third_party" || true
	$(B)/test_iff_host
	cc -std=c99 -Wall -Wextra -O1 -g -fsanitize=address,undefined -Isrc -Ithird_party/stb -o $(B)/test_iras_host tests/test_iras.c src/iras.c
	$(B)/test_iras_host assets/fonts/*.ttf

$(B)/test_doc030: tests/test_doc.c src/doc.c src/doc.h
	$(CC) $(CF030) -O3 -o $@ tests/test_doc.c src/doc.c

$(B)/test_docx030: tests/test_docx.c $(DOCXC) src/docx.h src/zip.h src/xml.h
	$(CC) $(CF030) -O3 -w -o $@ tests/test_docx.c $(DOCXC) $(ZC)

serve:
	cd $(B) && python3 -m http.server 8068

clean:
	rm -rf $(B)/o040 $(B)/o030 $(B)/AmiWordCraft $(B)/AmiWordCraft030

.PHONY: all check serve clean test i18n upd dist aminet
