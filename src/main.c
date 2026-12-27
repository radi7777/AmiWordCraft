/*
 * main.c - AmiWordCraft: Start, Ereignisschleife, Tastatur und Maus
 *
 *   AmiWordCraft [Datei] [ECS|RTG] [DE|EN] [BENCH]
 */
#include <exec/types.h>
#include <graphics/modeid.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <intuition/intuition.h>
#include <devices/inputevent.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <workbench/startup.h>
#include <workbench/workbench.h>
#include <proto/icon.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "awc.h"
#include "version.h"
#include "doc.h"
#include "view.h"
#include "ui.h"
#include "proof.h"
#include "update.h"
#include "fontdb.h"
#include "tpl.h"
#include "docx.h"

const char vers[] = "$VER: AmiWordCraft " AWC_VER_STR " (27.12.2026)";

extern struct Screen *gfx_screen(void);

/* ---------- Tastatur ---------- */
static BOOL timed_key(struct IntuiMessage *m)
{
    UWORD q = m->Qualifier, c = m->Code;
    BOOL shift = (q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) != 0;
    BOOL ctrl = (q & IEQUALIFIER_CONTROL) != 0;
    BOOL alt = (q & (IEQUALIFIER_LALT | IEQUALIFIER_RALT)) != 0;
    if (m->Class == IDCMP_VANILLAKEY) {
        if (!ctrl && nav_key(c, shift))
            return FALSE;
        if (ctrl && alt && (c & 0x1F) == 6) {               /* Strg+Alt+F: Fussnote (Word) */
            ui_run("references.footnote");
            return FALSE;
        }
        if (ctrl && c == 6) {
            ui_run("nav.find");
            return FALSE;
        }
        if (ctrl && shift && (c == 3 || c == 22)) {        /* Strg+Umschalt+C/V: Format kopieren/einfuegen */
            ui_run(c == 3 ? "edit.copyFormat" : "edit.pasteFormat");
            return FALSE;
        }
        if (ctrl && shift && (c == 1 || c == 11 || c == 4)) {  /* Strg+Umschalt+A/K/D wie Word */
            ui_run(c == 1 ? "format.allCaps" : c == 11 ? "format.smallCaps" : "format.doubleUnderline");
            return FALSE;
        }
        if (ctrl && c == 11) {                              /* Strg+K: Link */
            ui_run("insert.link");
            return FALSE;
        }
        if (ctrl && c == 7) {                               /* Strg+G: Gehe zu */
            ui_run("edit.goto");
            return FALSE;
        }
        if (ctrl && shift && (c == ' ' || c == 0)) {        /* Strg+Umschalt+Leertaste */
            ui_run("text.nbsp");
            return TRUE;
        }
        if (ctrl && (c == '_' || c == 31)) {                /* Strg+Umschalt+- (Word, deutsche Tastatur) */
            ui_run("text.nbHyphen");
            return TRUE;
        }
        if (ctrl && c == 8) {
            ui_run("nav.replace");
            return FALSE;
        }
        if (ctrl && c < 32) {
            static const char *const k[27] = { 0,
                "select.all", "format.bold", "edit.copy", 0, "para.alignCenter", 0, 0, 0,
                "format.italic", "para.justify", 0, "para.alignLeft", 0, "file.new", "file.open", 0,
                "file.exit", "para.alignRight", "file.save", "para.hangingIndent", "format.underline", "edit.paste", 0,
                "edit.cut", "edit.redo", "edit.undo" };
            if (c == 14 && shift)
                ui_run("para.normal");
            else if (c == 12 && shift)
                ui_run("para.bullets");
            else if (c < 27 && k[c])
                ui_run(k[c]);
            return FALSE;
        }
        if (ctrl && (c == '<' || c == '>')) {
            ui_run(c == '>' ? "format.growFont" : "format.shrinkFont");
            return TRUE;
        }
        if (c == 9) {
            ui_tab(shift);
            return TRUE;
        }
        if (ctrl && c >= '1' && c <= '3') {
            ui_run(c == '1' ? "para.heading1" : c == '2' ? "para.heading2" : "para.heading3");
            return FALSE;
        }
        /* Word: Strg+# bzw. Strg+= tiefgestellt, Strg++ hochgestellt, Strg+* Formatierungszeichen */
        if (ctrl && (c == '#' || c == '=' || c == '+')) {
            ui_run(c == '+' ? "format.superscript" : "format.subscript");
            return FALSE;
        }
        if (ctrl && c == '*') {
            ui_run("view.formattingMarks");
            return FALSE;
        }
        switch (c) {
        case 8:                             /* mit Alt: das ganze Wort */
            if (alt) ui_run("text.deleteWordBack");
            else ui_key_edit(0);
            return TRUE;
        case 127:
            if (alt || ctrl) ui_run("text.deleteWordForward");
            else ui_key_edit(1);
            return TRUE;
        case 13:
            if (shift) ui_type(LBR);
            else ui_key_edit(2);
            return TRUE;
        case 27:
            if (ui_focus)                   /* Esc beendet den Fokusmodus */
                ui_run("view.focus");
            else if (doc_has_sel(D))
                ui_set_sel(D->caret, D->caret);
            return FALSE;
        }
        if (c >= 32 && (c < 127 || c >= 160)) {
            ui_type(c);
            return TRUE;
        }
        return FALSE;
    }
    /* RAWKEY: Cursor, Rad, F-Tasten */
    if (c & IECODE_UP_PREFIX)
        return FALSE;
    if (ctrl && alt && (c == 0x4C || c == 0x4D)) {      /* Absatz: springen, mit Umschalt verschieben */
        if (shift)
            ui_run(c == 0x4C ? "para.moveUp" : "para.moveDown");
        else
            ui_move(c == 0x4C ? MV_PARAUP : MV_PARADOWN, FALSE);
        return TRUE;
    }
    switch (c) {
    case 0x48: ui_move(MV_PGUP, shift); return TRUE;    /* PC-Tastaturen: Bild auf/ab, Pos1, Ende */
    case 0x49: ui_move(MV_PGDN, shift); return TRUE;
    case 0x70: ui_move(ctrl ? MV_TOP : MV_HOME, shift); return TRUE;
    case 0x71: ui_move(ctrl ? MV_BOTTOM : MV_END, shift); return TRUE;
    case 0x4F: ui_move(alt ? MV_HOME : ctrl ? MV_WORDLEFT : MV_LEFT, shift); return TRUE;
    case 0x4E: ui_move(alt ? MV_END : ctrl ? MV_WORDRIGHT : MV_RIGHT, shift); return TRUE;
    case 0x4C: ui_move(alt ? MV_TOP : ctrl ? MV_PGUP : MV_UP, shift); return TRUE;
    case 0x4D: ui_move(alt ? MV_BOTTOM : ctrl ? MV_PGDN : MV_DOWN, shift); return TRUE;
    case 0x42: ui_tab(shift); return TRUE;     /* Shift+Tab kommt nicht als VANILLAKEY */
    case 0x7A:                      /* Rad; mit Strg: Zoom */
    case 0x7B:
        if (ctrl)
            ui_run(c == 0x7A ? "view.zoomIn" : "view.zoomOut");
        else
            view_scroll_by((c == 0x7A ? -3 : 3) * view_font(ST_NORMAL, 0)->lineh);
        return FALSE;
    case 0x52:                      /* Umschalt+F3: Gross/Klein wechseln */
        if (shift)
            ui_cycle_case();
        else
            ui_run("edit.findNext");        /* F3 wie in Word */
        return FALSE;
    case 0x54:                      /* F5: Gehe zu */
        ui_run("edit.goto");
        return FALSE;
    case 0x56:                      /* F7: Rechtschreibung wie in Word */
        ui_run("review.spelling");
        return FALSE;
    }
    return FALSE;
}

/* ---------- Maus ---------- */
static enum { DR_NONE, DR_TEXT, DR_THUMB, DR_RULER, DR_BTN } drag;
static LONG drag_y0, drag_s0, mx, my;
static ULONG last_s, last_m;
static LONG clicks;

static void mouse_down(struct IntuiMessage *m)
{
    LONG x = m->MouseX, y = m->MouseY;
    BOOL shift = (m->Qualifier & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) != 0;
    if (y >= vtop && y < vbot && x >= sbx) {
        LONG h = view_scrollbar_hit(y);
        if (h)
            view_scroll_by(h * (vbot - vtop - view_font(ST_NORMAL, 0)->lineh));
        else {
            drag = DR_THUMB;
            drag_y0 = y;
            drag_s0 = scrolly;
        }
        return;
    }
    if (nav_click(x, y))
        return;
    nav_blur();
    if (y >= vtop && y < vbot && x >= pagex && x < pagex + pagew) {
        Pos p = view_hit(x, y);
        if ((m->Qualifier & IEQUALIFIER_CONTROL) && ui_follow_link(p))
            return;                 /* Strg+Klick: Link oeffnen */
        if (DoubleClick(last_s, last_m, m->Seconds, m->Micros) && !shift)
            clicks++;
        else
            clicks = 1;
        last_s = m->Seconds;
        last_m = m->Micros;
        if (clicks == 2 && ui_footnote_at(p)) {     /* Doppelklick auf Fussnotenverweis */
            clicks = 0;
            return;
        }
        if (clicks == 2) {          /* Doppelklick: Wort */
            Pos a, b;
            view_word_at(p, &a, &b);
            ui_set_sel(a, b);
        } else if (clicks >= 3) {   /* Dreifach: Absatz */
            Pos a, b;
            a.p = b.p = p.p;
            a.o = 0;
            b.o = D->p[p.p]->len;
            ui_set_sel(a, b);
        } else
            ui_set_sel(shift ? D->anchor : p, p);
        drag = DR_TEXT;
        return;
    }
    if (ui_ruler_down(x, y)) {
        drag = DR_RULER;
        return;
    }
    if (ui_press(x, y)) {
        drag = DR_BTN;
        return;
    }
    {
        const char *cmd = ui_btn_at(x, y);
        if (cmd)
            ui_run(cmd);
    }
}

static void mouse_drag(void)
{
    if (drag == DR_THUMB)
        view_scroll_to(drag_s0 + view_thumb_drag(my - drag_y0));
    else if (drag == DR_RULER)
        ui_ruler_drag(mx, my);
    else if (drag == DR_BTN)
        ui_press_move(mx, my);
    else if (drag == DR_TEXT && clicks == 1) {
        LONG y = my;
        if (y < vtop) { view_scroll_by(y - vtop); y = vtop; }
        if (y >= vbot) { view_scroll_by(y - vbot + 1); y = vbot - 1; }
        {
            Pos p = view_hit(mx, y);
            if (pos_cmp(p, D->caret))
                ui_set_sel(D->anchor, p);
        }
    }
}

/* ---------- Benchmark ---------- */
static void bench(void)
{
    static const char txt[] = "The quick brown fox jumps over the lazy dog. ";
    ULONG t0, t_full, t_undo, t_bold;
    LONG i;
    Pos a;
    t0 = tmr_us();                      /* realistisch: mit fertig geladenem Woerterbuch messen */
    proof_wait();
    proof_poll();
    printf("dictionary (lang %ld) ready after %lu us: %s\n", (long)proof_lang, (unsigned long)(tmr_us() - t0),
           proof_get() ? "yes" : "no");
    t0 = tmr_us();
    ui_draw_all();
    t_full = tmr_us() - t0;
#define MEASURE(stmt) do { ULONG t_ = tmr_us(), d_; stmt; d_ = tmr_us() - t_; \
        ui_t_sum += d_; ui_t_n++; if (d_ > ui_t_max) ui_t_max = d_; } while (0)
    a.p = 1;
    a.o = D->p[1]->len / 2;
    ui_set_sel(a, a);
    ui_t_sum = ui_t_max = ui_t_n = 0;
    for (i = 0; i < 300; i++)
        MEASURE(ui_type(txt[i % (sizeof(txt) - 1)]));
    printf("type 300 left:    avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
    a.p = 3;
    a.o = D->p[3]->len / 2;
    ui_set_sel(a, a);
    ui_t_sum = ui_t_max = ui_t_n = 0;
    for (i = 0; i < 300; i++)
        MEASURE(ui_type(txt[i % (sizeof(txt) - 1)]));
    printf("type 300 justify: avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
    ui_t_sum = ui_t_max = ui_t_n = 0;
    for (i = 0; i < 100; i++)
        MEASURE(ui_key_edit(0));
    printf("bksp 100:  avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
    ui_t_sum = ui_t_max = ui_t_n = 0;
    for (i = 0; i < 40; i++)
        MEASURE(ui_move(i < 20 ? MV_UP : MV_DOWN, FALSE));
    printf("cursor 40: avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
    ui_t_sum = ui_t_max = ui_t_n = 0;
    for (i = 0; i < 10; i++)
        MEASURE(ui_key_edit(2));
    for (i = 0; i < 10; i++)
        MEASURE(ui_key_edit(0));
    printf("enter/merge 20: avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
    {   /* langes Dokument: Seite 15 bearbeiten, Scrollen, Springen */
        LONG cur, tot;
        view_page(&cur, &tot);
        if (tot >= 15) {
            LONG lh = view_font(ST_NORMAL, 0)->lineh, ph = vbot - vtop - lh;
            printf("long doc: %ld pages, %ld paragraphs\n", (long)tot, (long)D->n);
            t0 = tmr_us();
            view_goto_page(15);
            printf("goto page 15: %lu us\n", (unsigned long)(tmr_us() - t0));
            a.p = D->caret.p + 1 < D->n ? D->caret.p + 1 : D->caret.p;
            a.o = D->p[a.p]->len / 2;
            ui_set_sel(a, a);
            ui_t_sum = ui_t_max = ui_t_n = 0;
            for (i = 0; i < 300; i++)
                MEASURE(ui_type(txt[i % (sizeof(txt) - 1)]));
            printf("p15 type 300:   avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
            ui_t_sum = ui_t_max = ui_t_n = 0;
            for (i = 0; i < 100; i++)
                MEASURE(ui_key_edit(0));
            printf("p15 bksp 100:   avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
            ui_t_sum = ui_t_max = ui_t_n = 0;
            for (i = 0; i < 10; i++)
                MEASURE(ui_key_edit(2));
            for (i = 0; i < 10; i++)
                MEASURE(ui_key_edit(0));
            printf("p15 enter/merge 20: avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
            ui_t_sum = ui_t_max = ui_t_n = 0;
            for (i = 0; i < 40; i++)
                MEASURE(ui_move(i < 20 ? MV_UP : MV_DOWN, FALSE));
            printf("p15 cursor 40:  avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
            ui_t_sum = ui_t_max = ui_t_n = 0;
            for (i = 0; i < 60; i++)
                MEASURE(view_scroll_by((i < 30 ? 3 : -3) * lh));
            printf("wheel 3 lines 60: avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
            ui_t_sum = ui_t_max = ui_t_n = 0;
            for (i = 0; i < 100; i++)
                MEASURE(view_scroll_by(lh));
            printf("scroll 1 line 100: avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
            ui_t_sum = ui_t_max = ui_t_n = 0;
            for (i = 0; i < 20; i++)
                MEASURE(view_scroll_by(ph));
            printf("page down 20:   avg %lu us  max %lu us\n", (unsigned long)(ui_t_sum / ui_t_n), (unsigned long)ui_t_max);
            t0 = tmr_us();
            view_goto_page(tot);
            printf("goto last page: %lu us\n", (unsigned long)(tmr_us() - t0));
            t0 = tmr_us();
            view_goto_page(1);
            printf("goto page 1:    %lu us\n", (unsigned long)(tmr_us() - t0));
        }
    }
    t0 = tmr_us();
    ui_run("select.all");
    ui_run("format.bold");
    t_bold = tmr_us() - t0;
    t0 = tmr_us();
    while (doc_undo(D))
        ;
    ui_draw_all();
    t_undo = tmr_us() - t0;
    printf("select all + bold: %lu us\n", (unsigned long)t_bold);
    printf("undo all + redraw: %lu us\n", (unsigned long)t_undo);
    printf("full redraw:       %lu us\n", (unsigned long)t_full);
    {   /* Zoom: neue Groesse (kalt), zurueck, nochmal (warm); Einstellung danach wiederherstellen */
        char zb[8];
        LONG zn = GetVar((STRPTR)"AmiWordCraft/zoom", (STRPTR)zb, sizeof(zb), GVF_GLOBAL_ONLY);
        ULONG t1, t2, t3;
        t0 = tmr_us(); ui_run("view.zoomOut"); t1 = tmr_us() - t0;
        t0 = tmr_us(); ui_run("view.zoomIn");  t2 = tmr_us() - t0;
        t0 = tmr_us(); ui_run("view.zoomOut"); t3 = tmr_us() - t0;
        ui_run("view.zoomIn");
        printf("zoom out (new size): %lu us\n", (unsigned long)t1);
        printf("zoom in (back):      %lu us\n", (unsigned long)t2);
        printf("zoom out (again):    %lu us\n", (unsigned long)t3);
        if (zn > 0)
            SetVar((STRPTR)"AmiWordCraft/zoom", (STRPTR)zb, -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
        else {
            DeleteVar((STRPTR)"AmiWordCraft/zoom", GVF_GLOBAL_ONLY);
            DeleteVar((STRPTR)"AmiWordCraft/zoom", GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
        }
    }
    {
        int32_t n = 0;
        uint8_t *b;
        DocxPage pg;
        Frag *f = NULL;
        t0 = tmr_us();
        b = docx_write(D, &n);
        t_full = tmr_us() - t0;
        t0 = tmr_us();
        if (b) f = docx_read(b, n, &pg);
        t_undo = tmr_us() - t0;
        printf("docx write: %lu us, read: %lu us (%ld bytes, %s)\n", (unsigned long)t_full,
               (unsigned long)t_undo, (long)n, f ? "ok" : "FEHLER");
        if (f) {
            frag_free(f);
            docx_page_free(&pg);
        }
        free(b);
    }
    printf("mode %s %ldx%ld\n", gfx_name(), (long)SW, (long)SH);
}

/* Farbzahl (4, 8 .. 256) als Bitplanes; 0: ungueltig */
static LONG col_planes(const char *s)
{
    LONG n = s ? atol(s) : 0, p = 0;
    while (n > 1) {
        n >>= 1;
        p++;
    }
    return p >= 2 && p <= 8 ? p : 0;
}

/* Vom Icon gestartet: Tooltypes des eigenen Icons wie Shell-Argumente lesen.
   Die mitgelieferten Icons haben keine; wer will, traegt z.B. WINDOW selbst ein. */
static void wb_tooltypes(struct WBStartup *wm, LONG *want, LONG *lang, BOOL *askmode, LONG *cols)
{
    struct Library *IconBase;
    struct DiskObject *dob;
    BPTR old;
    if (!wm || wm->sm_NumArgs < 1 || !(IconBase = OpenLibrary((STRPTR)"icon.library", 36)))
        return;
    old = CurrentDir(wm->sm_ArgList[0].wa_Lock);
    dob = GetDiskObject((STRPTR)wm->sm_ArgList[0].wa_Name);
    CurrentDir(old);
    if (dob) {
        STRPTR *tt = (STRPTR *)dob->do_ToolTypes;
        if (tt) {
            if (FindToolType(tt, (STRPTR)"ECS")) *want = GFX_ECS;
            if (FindToolType(tt, (STRPTR)"RTG")) *want = GFX_RTG;
            if (FindToolType(tt, (STRPTR)"WINDOW")) *want = GFX_WB;
            if (FindToolType(tt, (STRPTR)"SCREENMODE")) *askmode = TRUE;
            *cols = col_planes((const char *)FindToolType(tt, (STRPTR)"COLORS"));
            if (FindToolType(tt, (STRPTR)"DE")) *lang = 1;
            if (FindToolType(tt, (STRPTR)"EN")) *lang = 0;
        }
        FreeDiskObject(dob);
    }
    CloseLibrary(IconBase);
}

/* ---------- Start ---------- */
static int app_main(int argc, char **argv)
{
    LONG want = -1, lang = -1, cols = 0, i;
    BOOL bm = FALSE, run = TRUE, status_dirty = FALSE, askmode = FALSE;
    ULONG modeid = INVALID_ID;
    const char *file = NULL, *pdftest = NULL;
    struct IntuiMessage *im;
    ULONG t_start;
    char args[300];                     /* Kommandozeile fuer den Neustart */
    if (argc == 0)                      /* libnix: argv ist dann die WBStartup-Nachricht */
        wb_tooltypes((struct WBStartup *)argv, &want, &lang, &askmode, &cols);
    for (i = 1; i < argc; i++) {
        if (!stricmp(argv[i], "ECS")) want = GFX_ECS;
        else if (!stricmp(argv[i], "RTG")) want = GFX_RTG;
        else if (!stricmp(argv[i], "WINDOW")) want = GFX_WB;
        else if (!stricmp(argv[i], "BENCH")) bm = TRUE;
        else if (!stricmp(argv[i], "PDFTEST") && i + 1 < argc) pdftest = argv[++i], bm = TRUE;
        else if (!stricmp(argv[i], "SCREENMODE")) askmode = TRUE;
        else if (!strnicmp(argv[i], "COLORS=", 7)) cols = col_planes(argv[i] + 7);
        else if (!stricmp(argv[i], "DE")) lang = 1;
        else if (!stricmp(argv[i], "EN")) lang = 0;
        else if ((!stricmp(argv[i], "UPDVERIFY") || !stricmp(argv[i], "UPDINSTALL")) && i + 1 < argc) {
            tmr_open();
            upd_verify_file(argv[i + 1], !stricmp(argv[i], "UPDINSTALL"));
            tmr_close();
            return RETURN_OK;
        } else file = argv[i];
    }
    ui_set_lang(lang);
    ui_load_zoom();
    proof_init(lang_de);
    if (want < 0 && !bm) {              /* gespeicherter Modus; beim ersten Start fragen */
        char b[16];
        LONG n = GetVar((STRPTR)"AmiWordCraft/screenmode", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY);
        if (n > 0 && !stricmp(b, "wb") && !askmode) {
            want = GFX_WB;              /* Fenster auf der Workbench */
            n = 1;
        } else if (n > 0)
            modeid = strtoul(b, NULL, 16);
        if (want < 0 && (askmode || n <= 0) && gfx_wb_ok() &&
            sys_ask(T("Open AmiWordCraft in a window on the Workbench or on its own screen?"),
                    T("Workbench Window"), T("Own Screen"), NULL) == 1) {
            SetVar((STRPTR)"AmiWordCraft/screenmode", (STRPTR)"wb", -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
            want = GFX_WB;
        } else if (want < 0 && (askmode || n <= 0)) {
            ULONG m = gfx_choose_mode(modeid, T("AmiWordCraft: Screen Mode"), T("OK"), T("Automatic"));
            ui_save_mode(m);
            modeid = m;
        }
        if (modeid == 0)
            modeid = INVALID_ID;        /* "0" = automatisch */
    }
    if (!cols) {                        /* Farbzahl des Chipsatz-Bildschirms (Ansicht > Farben) */
        char b[8];
        if (GetVar((STRPTR)"AmiWordCraft/colors", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) > 0)
            cols = col_planes(b);
    }
    gfx_planes = cols ? cols : 2;
    kbd_open();
    if (!tmr_open() || !gfx_open(want, modeid)) {
        kbd_close();
        printf("AmiWordCraft: cannot open screen\n");
        tmr_close();
        return RETURN_FAIL;
    }
    t_start = tmr_us();
    if (gfx_wb_err[0]) {                /* Fenster gewuenscht, aber nicht moeglich: Grund nennen */
        char msg[400];
        sprintf(msg, T("The window on the Workbench could not be opened:\n%s\nAmiWordCraft uses its own screen instead."), gfx_wb_err);
        sys_ask(msg, T("OK"), NULL, NULL);
    }
    {
        char b[4];
        if (GetVar((STRPTR)"AmiWordCraft/contrast", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) > 0 && b[0] == '1')
            gfx_contrast(TRUE);
        if (GetVar((STRPTR)"AmiWordCraft/autocorrect", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) > 0 && b[0] == '0')
            doc_autocorr = 0;
        if (gfx_mode == GFX_RTG && GetVar((STRPTR)"AmiWordCraft/dark", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) > 0 &&
            b[0] == '1')
            gfx_darkmode(TRUE);
    }
    if (!(D = doc_new()) || !ui_setup() || !view_font(ST_NORMAL, 0)) {
        printf("AmiWordCraft: fonts missing (PROGDIR:fonts/) or no memory\n");
        run = FALSE;
    } else {
        ui_menus(gfx_screen());
        if (file) {
            ULONG t_ = tmr_us();
            ui_open_file(file);
            if (bm)
                printf("open %s: %lu us (%ld paragraphs)\n", file, (unsigned long)(tmr_us() - t_), (long)D->n);
        }
        else {
            tpl_sample(D);
            ui_draw_all();
        }
        if (!bm)
            ui_recover_check();
        if (pdftest) {
            printf("pdftest: %s\n", ui_pdf_test(pdftest) ? "ok" : "failed");
            run = FALSE;
        } else if (bm) {
            printf("start to first screen: %lu us\n", (unsigned long)(tmr_us() - t_start));
            if (D->n < 4)               /* Datei fehlt oder zu kurz: nichts zu messen */
                printf("bench: document has only %ld paragraphs, skipped\n", (long)D->n);
            else
                bench();
            run = FALSE;
        } else
            upd_check(FALSE);           /* im Hintergrund; ohne Netz passiert nichts */
    }
    while (run) {
        ULONG got = Wait((1UL << win->UserPort->mp_SigBit) | upd_sigmask() | proof_sigmask() | SIGBREAKF_CTRL_C);
        if (got & SIGBREAKF_CTRL_C)         /* Break: beenden, AutoRecover-Kopie bleibt */
            run = FALSE;
        if ((got & proof_sigmask()) && proof_poll()) {   /* Woerterbuch geladen: Fehler zeigen */
            view_draw_all();
            view_flush();
        }
        if (got & upd_sigmask()) {
            upd_poll();
            if (ui_quit_req)
                run = FALSE;
        }
        while (run && (im = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            struct IntuiMessage m = *im;
            ULONG t0 = tmr_us();
            BOOL timed = FALSE;
            ReplyMsg((struct Message *)im);
            gfx_msg(&m);
            switch (m.Class) {
            case IDCMP_CLOSEWINDOW:
                ui_run("file.exit");
                break;
            case IDCMP_NEWSIZE:
                if (gfx_resized())
                    ui_resize();
                break;
            case IDCMP_VANILLAKEY:
                if ((m.Qualifier & IEQUALIFIER_RCOMMAND) && ui_menukey(&m))
                    break;                  /* fallthrough */
            case IDCMP_RAWKEY:
                timed = timed_key(&m);
                break;
            case IDCMP_MOUSEBUTTONS:
                if (m.Code == SELECTDOWN) {
                    mx = m.MouseX;
                    my = m.MouseY;
                    mouse_down(&m);
                } else if (m.Code == SELECTUP) {
                    if (drag == DR_RULER)
                        ui_ruler_up();
                    if (drag == DR_TEXT)
                        ui_mouse_up();
                    if (drag == DR_BTN) {
                        drag = DR_NONE;         /* der Befehl kann ein Fenster oeffnen */
                        ui_press_up(m.MouseX, m.MouseY);
                    }
                    drag = DR_NONE;
                }
                break;
            case IDCMP_MOUSEMOVE:
                mx = m.MouseX;
                my = m.MouseY;
                if (drag)
                    mouse_drag();
                break;
            case IDCMP_INTUITICKS:
                upd_tick();
                ui_tick();
                if (drag == DR_TEXT && (my < vtop || my >= vbot))
                    mouse_drag();   /* automatisch scrollen beim Ziehen */
                break;
            case IDCMP_MENUPICK:
                ui_menupick(m.Code);
                break;
            }
            if (timed) {
                ULONG dt = tmr_us() - t0;
                ui_t_last = dt;
                ui_t_sum += dt;
                ui_t_n++;
                if (dt > ui_t_max)
                    ui_t_max = dt;
            }
            if (m.Class != IDCMP_INTUITICKS && m.Class != IDCMP_MOUSEMOVE)
                status_dirty = TRUE;
            if (ui_quit_req)
                run = FALSE;
        }
        if (run && gfx_resized())       /* Groesse geaendert, waehrend ein Dialog offen war */
            ui_resize();
        if (run && status_dirty && IsMsgPortEmpty(win->UserPort)) {
            status_dirty = FALSE;
            ui_status();
        }
    }
    upd_shutdown();
    args[0] = 0;
    if (upd_restart) {                  /* neue Fassung mit denselben Einstellungen starten */
        if (want == GFX_ECS && !ui_mode_changed) strcat(args, "ECS ");
        if (want == GFX_RTG && !ui_mode_changed) strcat(args, "RTG ");
        if (want == GFX_WB && gfx_inwin && !ui_mode_changed) strcat(args, "WINDOW ");
        if (lang == 1) strcat(args, "DE ");
        if (lang == 0) strcat(args, "EN ");
        if (ui_file[0] && strlen(ui_file) < 250 && !D->modified) {
            strcat(args, "\"");
            strcat(args, ui_file);
            strcat(args, "\"");
        }
    }
    ui_menus_free();
    view_fonts_free();
    view_hyph_free();
    proof_free();
    fontdb_free();
    ui_free();
    doc_free(D);
    gfx_close();
    kbd_close();
    tmr_close();
    /* erst jetzt, wenn Bildschirm und Speicher frei sind: sonst laeuft die neue Instanz
       neben der alten an, was auf Karten mit wenig Grafikspeicher knapp werden kann */
    if (upd_restart)
        upd_relaunch(args);
    return RETURN_OK;
}

/* Vom Icon kommen oft nur 4-8 KB Stapel: eigenen holen (wie AmiPixelShop) */
#define AWC_STACK (128 * 1024)
static struct StackSwapStruct sss;
static int m_argc, m_ret;
static char **m_argv;

static void __attribute__((noinline)) call_app(void)
{
    m_ret = app_main(m_argc, m_argv);
}

int main(int argc, char **argv)
{
    struct Task *me = FindTask(NULL);
    APTR stk;
    if ((ULONG)me->tc_SPUpper - (ULONG)me->tc_SPLower >= AWC_STACK)
        return app_main(argc, argv);
    if (!(stk = AllocVec(AWC_STACK, MEMF_ANY)))
        return app_main(argc, argv);
    m_argc = argc;
    m_argv = argv;
    sss.stk_Lower = stk;
    sss.stk_Upper = (ULONG)stk + AWC_STACK;
    sss.stk_Pointer = (APTR)sss.stk_Upper;
    StackSwap(&sss);
    call_app();
    StackSwap(&sss);
    FreeVec(stk);
    return m_ret;
}
