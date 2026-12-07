/*
 * main.c - AmiWordCraft: Start, Ereignisschleife, Tastatur und Maus
 *
 *   AmiWordCraft [Datei] [ECS|RTG] [DE|EN] [BENCH]
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <intuition/intuition.h>
#include <devices/inputevent.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "awc.h"
#include "doc.h"
#include "view.h"
#include "ui.h"

#define VERSTR "0.1.0"
const char vers[] = "$VER: AmiWordCraft " VERSTR " (07.12.2026)";

extern LONG font_deflicker;
extern struct Screen *gfx_screen(void);

/* ---------- Beispieldokument ---------- */
static Para *add_para(Doc *d, const char *s, int style, int align)
{
    /* *fett*  ~kursiv~  _unterstrichen_  ^16 pt^  `rot` im Beispieltext */
    wch t[600];
    uint16_t a[600];
    LONG n = 0;
    Fmt f = { 0, 0, 0 };
    Para *p;
    while (*s && n < 600) {
        UWORD c = utf8_next(&s);
        if (c == '*') { f.flags ^= A_BOLD; continue; }
        if (c == '~') { f.flags ^= A_ITALIC; continue; }
        if (c == '_') { f.flags ^= A_UNDER; continue; }
        if (c == '^') { f.size = f.size ? 0 : 16; continue; }
        if (c == '`') { f.color = f.color ? 0 : 0x01C00000; continue; }
        t[n] = c;
        a[n++] = fmt_id(&f);
    }
    if (d->n == 1 && d->p[0]->len == 0) {
        para_free(d->p[0]);
        d->n = 0;
    }
    if ((p = para_new(t, a, n, style))) {
        Para **np = realloc(d->p, (d->n + 1) * sizeof(Para *));
        if (!np) { para_free(p); return NULL; }
        d->p = np;
        d->cap = d->n + 1;
        p->align = align;
        d->p[d->n++] = p;
    }
    return p;
}

static void add_li(Doc *d, const char *s, int type, int level)
{
    Para *p = add_para(d, s, ST_NORMAL, AL_LEFT);
    if (p) {
        p->list = type;
        p->level = level;
    }
}

static void sample(Doc *d)
{
    add_para(d, "AmiWordCraft", ST_TITLE, AL_LEFT);
    add_para(d, "AmiWordCraft is a word processor for the Amiga in the spirit of WordCraft: "
                "the ribbon, styles, rulers and pages you know, rewritten in C for AmigaOS 3.2. "
                "It runs on a plain *68030 with ECS* as well as on a ~PiStorm with RTG~.", ST_NORMAL, AL_LEFT);
    add_para(d, "Was schon geht", ST_HEAD1, AL_LEFT);
    add_para(d, "Text eingeben, markieren (Maus oder Shift+Cursor), *fett*, ~kursiv~ und "
                "_unterstrichen_ formatieren, Formatvorlagen und Ausrichtung w\xc3\xa4hlen, "
                "R\xc3\xbc" "ckg\xc3\xa4ngig machen, die Zwischenablage nutzen sowie Textdateien "
                "\xc3\xb6" "ffnen und speichern. Die rechte Maustaste zeigt die Men\xc3\xbcs.",
            ST_NORMAL, AL_JUSTIFY);
    add_para(d, "Tastenk\xc3\xbcrzel", ST_HEAD2, AL_LEFT);
    add_para(d, "Ctrl+B/I/U formatieren, Ctrl+Z/Y r\xc3\xbc" "ckg\xc3\xa4ngig/wiederholen, "
                "Ctrl+C/X/V Zwischenablage, Ctrl+A alles, Ctrl+O/S \xc3\xb6" "ffnen/speichern, "
                "Ctrl+E/L/R/J Ausrichtung, Ctrl+1/2 \xc3\x9c" "berschriften, Ctrl+Q beenden.",
            ST_NORMAL, AL_LEFT);
    add_para(d, "Neu: Seiten, Gr\xc3\xb6\xc3\x9f" "en, Farben, Listen", ST_HEAD1, AL_LEFT);
    add_para(d, "Jedes Zeichen kann eine eigene ^Schriftgr\xc3\xb6\xc3\x9f" "e^ und `Farbe` haben "
                "(Ribbon: Gr\xc3\xb6\xc3\x9f" "enfeld, A+ und A-, Schriftfarbe). Die Zeilenh\xc3\xb6he "
                "richtet sich nach dem gr\xc3\xb6\xc3\x9ften Zeichen.", ST_NORMAL, AL_LEFT);
    add_li(d, "Aufz\xc3\xa4hlungen und Nummerierung mit bis zu neun Ebenen", LI_BULLET, 0);
    add_li(d, "Tab und Shift+Tab \xc3\xa4ndern die Ebene", LI_BULLET, 1);
    add_li(d, "\xe2\x80\x9e- \xe2\x80\x9c oder \xe2\x80\x9e" "1. \xe2\x80\x9c am Absatzanfang startet eine Liste", LI_BULLET, 1);
    add_li(d, "Enter in einem leeren Punkt beendet die Liste", LI_BULLET, 0);
    add_li(d, "DIN-A4-Seiten mit R\xc3\xa4ndern und Seitenzahlen", LI_NUMBER, 0);
    add_li(d, "Tabulatoren alle 1,25 cm", LI_NUMBER, 0);
    add_li(d, "Unterpunkte werden mit Buchstaben gez\xc3\xa4hlt", LI_NUMBER, 1);
    add_li(d, "und darunter r\xc3\xb6misch", LI_NUMBER, 2);
    add_li(d, "Scrollen per Blitter, auch \xc3\xbc" "ber Seitengrenzen", LI_NUMBER, 0);
    add_para(d, "*Nr.\tEuro\tArtikel*", ST_NOSPACING, AL_LEFT);
    add_para(d, "1\t9,90\tDisketten (10 St\xc3\xbc" "ck)", ST_NOSPACING, AL_LEFT);
    add_para(d, "2\t24,00\tMaus", ST_NOSPACING, AL_LEFT);
    add_para(d, "3\t19,50\tJoystick", ST_NORMAL, AL_LEFT);
    add_para(d, "\xe2\x80\x9e" "Gute Software ist wie ein gutes Werkzeug \xe2\x80\x93 man merkt sie nicht.\xe2\x80\x9c",
            ST_NORMAL, AL_CENTER);
    add_para(d, "Mehrseitig", ST_HEAD2, AL_LEFT);
    {
        LONG i;
        for (i = 0; i < 6; i++)
            add_para(d, "Dieser Absatz f\xc3\xbcllt die erste Seite, damit der Seitenumbruch zu sehen ist. "
                        "Die Zeilen werden auf die n\xc3\xa4" "chste Seite verteilt, sobald der untere Rand "
                        "erreicht ist; \xc3\x9c" "berschriften und Abst\xc3\xa4nde bleiben dabei erhalten.",
                     ST_NORMAL, AL_JUSTIFY);
    }
    d->caret.p = d->anchor.p = 1;
    d->caret.o = d->anchor.o = d->p[1]->len;
    d->modified = 0;
}

/* ---------- Tastatur ---------- */
static BOOL timed_key(struct IntuiMessage *m)
{
    UWORD q = m->Qualifier, c = m->Code;
    BOOL shift = (q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) != 0;
    BOOL ctrl = (q & IEQUALIFIER_CONTROL) != 0;
    BOOL alt = (q & (IEQUALIFIER_LALT | IEQUALIFIER_RALT)) != 0;
    if (m->Class == IDCMP_VANILLAKEY) {
        if (ctrl && c < 32) {
            static const char *const k[27] = { 0,
                "select.all", "format.bold", "edit.copy", 0, "para.alignCenter", 0, 0, 0,
                "format.italic", "para.justify", 0, "para.alignLeft", 0, "file.new", "file.open", 0,
                "file.exit", "para.alignRight", "file.save", 0, "format.underline", "edit.paste", 0,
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
        if (ctrl && (c == '1' || c == '2')) {
            ui_run(c == '1' ? "para.heading1" : "para.heading2");
            return FALSE;
        }
        switch (c) {
        case 8:   ui_key_edit(0); return TRUE;
        case 127: ui_key_edit(1); return TRUE;
        case 13:  ui_key_edit(2); return TRUE;
        case 27:  if (doc_has_sel(D)) ui_set_sel(D->caret, D->caret); return FALSE;
        }
        if (c >= 32 && (c < 127 || c >= 160)) {
            ui_type(c);
            return TRUE;
        }
        return FALSE;
    }
    /* RAWKEY: Cursor, Rad, F1 */
    if (c & IECODE_UP_PREFIX)
        return FALSE;
    switch (c) {
    case 0x4F: ui_move(alt ? MV_HOME : ctrl ? MV_WORDLEFT : MV_LEFT, shift); return TRUE;
    case 0x4E: ui_move(alt ? MV_END : ctrl ? MV_WORDRIGHT : MV_RIGHT, shift); return TRUE;
    case 0x4C: ui_move(alt ? MV_TOP : ctrl ? MV_PGUP : MV_UP, shift); return TRUE;
    case 0x4D: ui_move(alt ? MV_BOTTOM : ctrl ? MV_PGDN : MV_DOWN, shift); return TRUE;
    case 0x42: ui_tab(shift); return TRUE;     /* Shift+Tab kommt nicht als VANILLAKEY */
    case 0x7A: view_scroll_by(-3 * view_font(ST_NORMAL, 0)->lineh); return FALSE;
    case 0x7B: view_scroll_by(3 * view_font(ST_NORMAL, 0)->lineh); return FALSE;
    case 0x50:                      /* F1: Deflicker (ECS) umschalten */
        font_deflicker = !font_deflicker;
        view_fonts_flush();
        ui_fonts_flush();
        ui_draw_all();
        return FALSE;
    }
    return FALSE;
}

/* ---------- Maus ---------- */
static enum { DR_NONE, DR_TEXT, DR_THUMB, DR_RULER } drag;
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
    if (y >= vtop && y < vbot && x >= pagex && x < pagex + pagew) {
        Pos p = view_hit(x, y);
        if (DoubleClick(last_s, last_m, m->Seconds, m->Micros) && !shift)
            clicks++;
        else
            clicks = 1;
        last_s = m->Seconds;
        last_m = m->Micros;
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
        ui_ruler_drag(mx);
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
    printf("mode %s %ldx%ld\n", gfx_name(), (long)SW, (long)SH);
}

/* ---------- Start ---------- */
static int app_main(int argc, char **argv)
{
    LONG want = -1, lang = -1, i;
    BOOL bm = FALSE, run = TRUE, status_dirty = FALSE;
    const char *file = NULL;
    struct IntuiMessage *im;
    ULONG t_start;
    for (i = 1; i < argc; i++) {
        if (!stricmp(argv[i], "ECS")) want = GFX_ECS;
        else if (!stricmp(argv[i], "RTG")) want = GFX_RTG;
        else if (!stricmp(argv[i], "BENCH")) bm = TRUE;
        else if (!stricmp(argv[i], "DE")) lang = 1;
        else if (!stricmp(argv[i], "EN")) lang = 0;
        else file = argv[i];
    }
    if (!tmr_open() || !gfx_open(want)) {
        printf("AmiWordCraft: cannot open screen\n");
        tmr_close();
        return RETURN_FAIL;
    }
    t_start = tmr_us();
    ui_set_lang(lang);
    if (!(D = doc_new()) || !ui_setup() || !view_font(ST_NORMAL, 0)) {
        printf("AmiWordCraft: fonts missing (PROGDIR:fonts/) or no memory\n");
        run = FALSE;
    } else {
        ui_menus(gfx_screen());
        if (file)
            ui_open_file(file);
        else {
            sample(D);
            ui_draw_all();
        }
        if (bm) {
            printf("start to first screen: %lu us\n", (unsigned long)(tmr_us() - t_start));
            bench();
            run = FALSE;
        }
    }
    while (run) {
        WaitPort(win->UserPort);
        while (run && (im = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            struct IntuiMessage m = *im;
            ULONG t0 = tmr_us();
            BOOL timed = FALSE;
            ReplyMsg((struct Message *)im);
            switch (m.Class) {
            case IDCMP_VANILLAKEY:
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
        if (run && status_dirty && IsMsgPortEmpty(win->UserPort)) {
            status_dirty = FALSE;
            ui_status();
        }
    }
    ui_menus_free();
    view_fonts_free();
    ui_free();
    doc_free(D);
    gfx_close();
    tmr_close();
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
