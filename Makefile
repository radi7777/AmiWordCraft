# AmiWordCraft - Cross-Build mit bebbo m68k-amigaos-gcc
#   build/AmiWordCraft     68040 + FPU (PiStorm/Emu68)
#   build/AmiWordCraft030  68020/030 ohne FPU (ECS-Basis)
PATH := $(HOME)/opt/m68k-amigaos-gcc-16.2/bin:$(PATH)
CC      = m68k-amigaos-gcc
WARN    = -Wall -Wno-pointer-sign -Wno-stringop-truncation
INC     = -Isrc -Ithird_party/stb
CF040   = -noixemul -O2 -m68040 -m68881 -fno-math-errno -fomit-frame-pointer $(WARN) $(INC)
CF030   = -noixemul -O2 -m68030 -msoft-float -fomit-frame-pointer $(WARN) $(INC)
# Linken mit -mcpu=68020 -m68881 (siehe AmiPixelShop: sonst Mathe ueber Amiga-Libs)
LD040   = -noixemul -mcpu=68020 -m68881
LD030   = -noixemul -m68030 -msoft-float
LDLIBS  = -lamiga -lm

SRCS    = main gfx font stb_impl doc view ui sys tpl bs nav
B       = build
OBJ040  = $(SRCS:%=$(B)/o040/%.o)
OBJ030  = $(SRCS:%=$(B)/o030/%.o)
FONTS   = $(addprefix $(B)/fonts/,SourceSans3-Regular.ttf SourceSans3-Semibold.ttf SourceSans3-Bold.ttf SourceSans3-It.ttf)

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

$(B)/fonts/%: assets/fonts/%
	@mkdir -p $(B)/fonts
	cp $< $@

# Pruefen: keine Soft-Float-Aufrufe im 040-Build, keine FPU-Befehle im 030-Build
check: all
	@! m68k-amigaos-objdump -d $(B)/o040/*.o | grep -E "___(mul|add|div)[sd]f3|emutls" && echo "040: ok (keine Soft-Float)"
	@m68k-amigaos-objdump -d $(B)/o030/*.o | awk -F'\t' '$$3 ~ /^f(move|add|mul|div|sub|cmp|int|sqrt|b|s|tst|abs|neg)[a-z.]* / {print; n++} END {exit n > 0}' && echo "030: ok (keine FPU-Befehle)"

# Uebersetzungen aus craft-i18n (Stand i18n.rev) neu erzeugen
i18n:
	tools/i18n.py

$(B)/o040/ui.o $(B)/o030/ui.o: src/i18n_tab.h

# Tests des Dokumentmodells: auf dem Mac (ASan/UBSan) und als Amiga-Programm
test: $(B)/test_doc030
	@mkdir -p $(B)
	cc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -Isrc -o $(B)/test_doc_host tests/test_doc.c src/doc.c
	$(B)/test_doc_host

$(B)/test_doc030: tests/test_doc.c src/doc.c src/doc.h
	$(CC) $(CF030) -O3 -o $@ tests/test_doc.c src/doc.c

serve:
	cd $(B) && python3 -m http.server 8068

clean:
	rm -rf $(B)/o040 $(B)/o030 $(B)/AmiWordCraft $(B)/AmiWordCraft030

.PHONY: all check serve clean test i18n
