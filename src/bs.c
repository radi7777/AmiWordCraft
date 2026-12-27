/*
 * bs.c - Backstage wie in WordCraft: blaue Leiste links (Start, Neu, Oeffnen,
 * Speichern ...), rechts Vorlagen und zuletzt geoeffnete Dateien.
 * Eigene Ereignisschleife; beim Verlassen wird das Fenster neu gezeichnet.
 */
#include <exec/types.h>
#include <intuition/intuition.h>
#include <dos/dos.h>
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
#include "print.h"
#include "version.h"

#define NREC 8
static char recent[NREC][256];
static LONG nrec = -1;                  /* -1: noch nicht gelesen */
static Font *fbig;

/* ---------- Zuletzt geoeffnet (ENVARC:AmiWordCraft/recent) ---------- */
static void rec_load(void)
{
    LONG len;
    UBYTE *s = sys_load("ENV:AmiWordCraft/recent", &len);
    nrec = 0;
    if (!s)
        return;
    {
        char *p = (char *)s, *e = (char *)s + len;
        while (p < e && nrec < NREC) {
            char *q = memchr(p, '\n', e - p);
            LONG l = (q ? q : e) - p;
            if (l > 0 && l < 255) {
                memcpy(recent[nrec], p, l);
                recent[nrec++][l] = 0;
            }
            p = q ? q + 1 : e;
        }
    }
    free(s);
}

static void rec_save(void)
{
    char buf[NREC * 257];
    LONG i, n = 0;
    BPTR l;
    for (i = 0; i < nrec; i++) {        /* libnix: Rueckgabe von sprintf unbrauchbar */
        strcpy(buf + n, recent[i]);
        n += strlen(recent[i]);
        buf[n++] = '\n';
    }
    if ((l = CreateDir("ENVARC:AmiWordCraft"))) UnLock(l);
    if ((l = CreateDir("ENV:AmiWordCraft"))) UnLock(l);
    sys_save("ENVARC:AmiWordCraft/recent", (UBYTE *)buf, n);
    sys_save("ENV:AmiWordCraft/recent", (UBYTE *)buf, n);
}

void bs_recent_add(const char *path)
{
    LONG i;
    if (nrec < 0)
        rec_load();
    for (i = 0; i < nrec; i++)
        if (!stricmp(recent[i], path))
            break;
    if (i == nrec && nrec < NREC)
        nrec++;
    if (i == nrec)
        i = nrec - 1;
    memmove(recent[1], recent[0], i * sizeof(recent[0]));
    strncpy(recent[0], path, 255);
    rec_save();
}

/* ---------- Zeichnen ---------- */
enum { PG_HOME, PG_NEW, PG_ABOUT, PG_EXPORT, PG_PRINT };
static LONG copies = 1;
static char prn[40], pstat[120];
static BOOL prn_ok;
enum { IT_HOME, IT_NEW, IT_OPEN, IT_INFO, IT_SAVE, IT_SAVEAS, IT_PRINT, IT_EXPORT, IT_OPTIONS, IT_ABOUT, IT_N };
static const char *const itn[IT_N] = {
    N_("Home"), N_("New"), N_("Open"), N_("Info"), N_("Save"), N_("Save As"), N_("Print"), N_("Export"),
    N_("Options"), N_("About") };

typedef struct Hit { WORD x, y, w, h; WORD what; } Hit;   /* what: 0..IT_N-1, 100+ Kachel, 200+ Datei, 99 zurueck */
static Hit hits[40];
static LONG nhits;

static void hit(LONG x, LONG y, LONG w, LONG h, LONG what)
{
    if (nhits < 40) {
        hits[nhits].x = x; hits[nhits].y = y; hits[nhits].w = w; hits[nhits].h = h;
        hits[nhits].what = what;
        nhits++;
    }
}

/* Mini-Vorschau einer Vorlage */
static void preview(LONG x, LONG y, LONG w, LONG h, LONG kind)
{
    LONG i, lx = x + w / 8, lw = w - w / 4, yy = y + h / 10, lh = h > 160 ? 3 : 2;
    BOOL ecs = gfx_mode == GFX_ECS;
    gfx_fill(x, y, w, h, C_UIDIM);
    gfx_fill(x + 1, y + 1, w - 2, h - 2, C_PAPER);
    if (kind == 1) {
        gfx_fill(lx, yy, lw * 2 / 3, lh * 2, C_TEXT);
        yy += lh * 5;
        for (i = 0; i < 4; i++, yy += lh * 2)
            gfx_fill(lx, yy, i == 3 ? lw / 2 : lw, 1, ecs ? C_TEXT : C_UIDIM);
        yy += lh * 2;
        gfx_fill(lx, yy, lw / 2, lh, C_HEADING);
        yy += lh * 3;
        for (i = 0; i < 5; i++, yy += lh * 2)
            gfx_fill(lx, yy, i == 4 ? lw / 3 : lw, 1, ecs ? C_TEXT : C_UIDIM);
        yy += lh;
        for (i = 0; i < 3; i++, yy += lh * 2) {
            gfx_fill(lx + 2, yy, 2, 1, C_TEXT);
            gfx_fill(lx + 6, yy, lw - 10, 1, ecs ? C_TEXT : C_UIDIM);
        }
    } else if (kind == 2) {
        gfx_fill(lx, yy, lw / 3, lh, C_TEXT);
        yy += lh * 2;
        gfx_fill(lx, yy, lw * 2 / 3, 1, ecs ? C_TEXT : C_UIDIM);
        yy += lh * 5;
        for (i = 0; i < 3; i++, yy += lh * 2)
            gfx_fill(lx, yy, lw / 3, 1, ecs ? C_TEXT : C_UIDIM);
        yy += lh * 3;
        gfx_fill(lx, yy, lw / 4, lh, C_TEXT);
        yy += lh * 3;
        for (i = 0; i < 5; i++, yy += lh * 2)
            gfx_fill(lx, yy, i == 4 ? lw / 2 : lw, 1, ecs ? C_TEXT : C_UIDIM);
        yy += lh * 3;
        gfx_fill(lx, yy, lw / 4, 1, ecs ? C_TEXT : C_UIDIM);
    }
}

static void tiles(LONG x, LONG y)
{
    static const char *const tn[3] = { N_("Blank document"), N_("Sample document"), N_("Letter") };
    BOOL ecs = gfx_mode == GFX_ECS;
    LONG tw = ecs ? 92 : SH >= 1000 ? 146 : 120, th = tw * 297 / 210, i;
    for (i = 0; i < 3; i++) {
        LONG tx = x + i * (tw + (ecs ? 14 : 24));
        preview(tx, y, tw, th, i);
        font_text(fui, tx, y + th + 4, T(tn[i]), C_UITEXT, C_CHROME);
        hit(tx, y, tw, th + fui->lineh + 6, 100 + i);
    }
}

static LONG draw_bs(LONG page, LONG sel)
{
    BOOL ecs = gfx_mode == GFX_ECS;
    LONG sw = ecs ? 120 : SH >= 1000 ? 220 : 180, u = fui->lineh, rh = u * 2 + (ecs ? 0 : 6);
    LONG i, y, x0 = sw + (ecs ? 18 : 40), yy;
    char buf[300];
    nhits = 0;
    gfx_noclip();
    gfx_fill(0, 0, SW, SH, C_CHROME);
    gfx_fill(0, 0, sw, SH, C_SIDE);
    /* zurueck: Pfeil "<" aus zwei Strichen */
    for (i = 0; i < 6; i++) {
        gfx_fill(18 + 5 - i, 14 + i, 2, 1, C_PAPER);
        gfx_fill(18 + i, 20 + i, 2, 1, C_PAPER);
    }
    hit(0, 0, sw, 40, 99);
    y = ecs ? 44 : 64;
    for (i = 0; i < IT_N; i++) {
        BOOL dis = i == IT_OPTIONS;
        LONG iy = i == IT_ABOUT ? SH - rh - (ecs ? 8 : 20) : y;
        if (i == sel) {
            gfx_fill(0, iy, sw, rh, C_SIDEHOT);
            if (ecs)
                gfx_fill(0, iy, 3, rh, C_PAPER);
        }
        font_text(dis ? fui : fuib, ecs ? 14 : 28, iy + (rh - u) / 2, T(itn[i]), dis ? C_SIDEDIM : C_PAPER, -1);
        if (!dis)
            hit(0, iy, sw, rh, i);
        y += rh;
    }
    y = ecs ? 16 : 40;
    if (page == PG_PRINT) {
        LONG bw = ecs ? 110 : 160, bh = u * 3, cx, bx = u + (ecs ? 6 : 10);
        font_text(fbig, x0, y, T("Print"), C_UITEXT, -1);
        y += fbig->lineh + u;
        /* Knopf Drucken */
        gfx_fill(x0, y, bw, bh, prn_ok ? C_ACCENT : C_UIDIM);
        font_text(fuib, x0 + (bw - font_textw(fuib, T("Print"))) / 2, y + (bh - u) / 2, T("Print"), C_PAPER, -1);
        if (prn_ok)
            hit(x0, y, bw, bh, 400);
        /* Kopien: [-] n [+] */
        cx = x0 + bw + (ecs ? 16 : 32);
        font_text(fui, cx, y + (bh - u) / 2, T("Copies:"), C_UITEXT, C_CHROME);
        cx += font_textw(fui, T("Copies:")) + 8;
        for (i = 0; i < 3; i++) {
            LONG w = i == 1 ? bx * 2 : bx, yy2 = y + (bh - bx) / 2;
            gfx_fill(cx, yy2, w, bx, C_UIDIM);
            gfx_fill(cx + 1, yy2 + 1, w - 2, bx - 2, C_FIELD);
            if (i == 1) {
                sprintf(buf, "%ld", (long)copies);
                font_text(fui, cx + (w - font_textw(fui, buf)) / 2, yy2 + (bx - u) / 2, buf, C_UITEXT, C_FIELD);
            } else {                    /* Minus/Plus als Striche (ECS: Text zu duenn) */
                LONG l = bx / 2, t = ecs ? 2 : 1;
                gfx_fill(cx + (w - l) / 2, yy2 + (bx - t) / 2, l, t, C_UITEXT);
                if (i)
                    gfx_fill(cx + (w - t) / 2, yy2 + (bx - l) / 2, t, l, C_UITEXT);
            }
            if (i != 1)
                hit(cx, yy2, w, bx, i ? 402 : 401);
            cx += w + 4;
        }
        y += bh + u * 2;
        font_text(fuib, x0, y, T("Printer"), C_UITEXT, -1);
        y += u + 6;
        if (prn_ok)
            strcpy(buf, prn);
        else
            sprintf(buf, "%s [%ld]", T("No printer is set up (Prefs/Printer)."), (long)print_err);
        font_text(fui, x0, y, buf, prn_ok ? C_UITEXT : C_UIDIM, C_CHROME);
        y += u * 2;
        if (pstat[0])
            font_text(fui, x0, y, pstat, C_UITEXT, C_CHROME);
    } else if (page == PG_EXPORT) {
        /* Reihenfolge wie WordCraft: Word, PDF, dann die einfachen Formate */
        static const char *const fm[6] = { N_("Word document (*.docx)"), N_("PDF document (*.pdf)"),
                                           N_("Plain text (*.txt)"), N_("Markdown (*.md)"),
                                           N_("Rich Text Format (*.rtf)"), N_("Web page (*.html)") };
        static const UBYTE kind[6] = { 0, 4, 1, 2, 3, 5 };
        LONG rw = ecs ? 300 : 480, rh2 = u * 2 + (ecs ? 4 : 12);
        font_text(fbig, x0, y, T("Export"), C_UITEXT, -1);
        y += fbig->lineh + u;
        for (i = 0; i < 6; i++) {
            gfx_fill(x0, y, rw, rh2, C_UIDIM);
            gfx_fill(x0 + 1, y + 1, rw - 2, rh2 - 2, C_FIELD);
            font_text(fuib, x0 + (ecs ? 10 : 16), y + (rh2 - u) / 2, T(fm[i]), C_UITEXT, C_FIELD);
            hit(x0, y, rw, rh2, 300 + kind[i]);
            y += rh2 + (ecs ? 6 : 10);
        }
    } else if (page == PG_ABOUT) {
        static const char *const ab[] = {
            N_("A word processor for AmigaOS 3 in the spirit of WordCraft."),
            N_("Native C port of github.com/storytold/wordcraft (MIT/Apache-2.0)."),
            N_("Font: Source Sans 3 (SIL Open Font License)."),
            N_("Runs on a 68030 with ECS and on PiStorm with RTG."),
        };
        font_text(fbig, x0, y, "AmiWordCraft", C_UITEXT, -1);
        y += fbig->lineh + u;
        sprintf(buf, "%s " AWC_VER_STR " beta  \xc2\xb7  %s", T("Version"), gfx_name());
        font_text(fuib, x0, y, buf, C_UITEXT, C_CHROME);
        y += u * 2;
        for (i = 0; i < 4; i++, y += u + 4)
            font_text(fui, x0, y, T(ab[i]), C_UITEXT, C_CHROME);
        {                               /* Knopf: Nach Updates suchen */
            const char *t = T("Check for Updates...");
            LONG bw = font_textw(fuib, t) + (ecs ? 20 : 32), bh = u * 2 + (ecs ? 2 : 6);
            y += u;
            gfx_fill(x0, y, bw, bh, C_UIDIM);
            gfx_fill(x0 + 1, y + 1, bw - 2, bh - 2, C_FIELD);
            font_text(fuib, x0 + (bw - font_textw(fuib, t)) / 2, y + (bh - u) / 2, t, C_UITEXT, C_FIELD);
            hit(x0, y, bw, bh, 500);
        }
    } else {
        if (page == PG_HOME) {
            struct DateStamp ds;
            LONG h;
            DateStamp(&ds);
            h = ds.ds_Minute / 60;
            font_text(fbig, x0, y, T(h < 12 ? N_("Good morning") : h < 18 ? N_("Good afternoon") : N_("Good evening")),
                      C_UITEXT, -1);
        } else
            font_text(fbig, x0, y, T("New"), C_UITEXT, -1);
        y += fbig->lineh + u;
        tiles(x0, y);
        y += (ecs ? 92 : SH >= 1000 ? 146 : 120) * 297 / 210 + u * 3;
        if (page == PG_HOME) {
            if (nrec < 0)
                rec_load();
            font_text(fuib, x0, y, T("Recent"), C_UITEXT, -1);
            y += u * 2;
            if (!nrec)
                font_text(fui, x0, y, T("Documents you open will show up here."), C_UIDIM, C_CHROME);
            for (i = 0; i < nrec && y + u * 2 < SH; i++) {
                const char *fp = FilePart((STRPTR)recent[i]);
                yy = y;
                font_text(fuib, x0, yy, fp, C_UITEXT, -1);
                font_text(fui, x0 + (ecs ? 150 : 300), yy, recent[i], C_UIDIM, C_CHROME);
                hit(x0, yy - 2, SW - x0 - 20, u + 4, 200 + i);
                y += u + (ecs ? 6 : 10);
            }
        }
    }
    gfx_flush(0, 0, SW, SH);
    return sw;
}

static LONG cur_page, cur_sel;

static void subst(char *out, const char *tpl, const char *key, const char *val)
{
    const char *k = strstr(tpl, key);
    if (!k) {
        strcpy(out, tpl);
        return;
    }
    memcpy(out, tpl, k - tpl);
    strcpy(out + (k - tpl), val);
    strcat(out, k + strlen(key));
}

static void print_progress(LONG pg, LONG pages)
{
    char a[16], b[16], t[120];
    sprintf(a, "%ld", (long)pg);
    sprintf(b, "%ld", (long)pages);
    subst(t, T("Page {page} of {pages}"), "{page}", a);
    subst(pstat, t, "{pages}", b);
    strcat(pstat, " \xe2\x80\xa6");
    draw_bs(cur_page, cur_sel);
}

static void do_print(void)
{
    LONG r;
    pstat[0] = 0;
    r = print_doc(copies, print_progress);
    if (r == PR_OK)
        subst(pstat, T("Sent to {printer}"), "{printer}", prn);
    else if (r == PR_CANCEL)
        strcpy(pstat, T("Printing was cancelled."));
    else
        subst(pstat, T("Print failed: {error}"), "{error}",
              r == PR_NOMEM ? T("not enough memory") : r == PR_NODEVICE ? T("printer.device could not be opened") : T("printer error"));
}

LONG bs_start;
void bs_run(void)
{
    LONG page = bs_start == 1 ? PG_ABOUT : PG_HOME, sel = bs_start == 1 ? IT_ABOUT : IT_HOME, i, what;
    BOOL done = FALSE;
    if (!fbig)
        fbig = font_load("PROGDIR:fonts/SourceSans3-Semibold.ttf", gfx_mode == GFX_ECS ? 24 : SH >= 1000 ? 34 : 30);
    if (!fbig)
        fbig = fuib;
    bs_start = 0;
    draw_bs(page, sel);
    while (!done) {
        struct IntuiMessage *m;
        WaitPort(win->UserPort);
        while (!done && (m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            gfx_msg(m);
            ULONG cl = m->Class;
            UWORD code = m->Code;
            LONG mx = m->MouseX, my = m->MouseY;
            ReplyMsg((struct Message *)m);
            if (cl == IDCMP_VANILLAKEY && code == 27) {
                done = TRUE;
                break;
            }
            if (cl != IDCMP_MOUSEBUTTONS || code != SELECTDOWN)
                continue;
            what = -1;
            for (i = 0; i < nhits; i++)
                if (mx >= hits[i].x && mx < hits[i].x + hits[i].w && my >= hits[i].y && my < hits[i].y + hits[i].h)
                    what = hits[i].what;
            switch (what) {
            case 99:
                done = TRUE;
                break;
            case IT_HOME: case IT_NEW: case IT_ABOUT: case IT_EXPORT: case IT_PRINT:
                page = what == IT_HOME ? PG_HOME : what == IT_NEW ? PG_NEW : what == IT_EXPORT ? PG_EXPORT :
                       what == IT_PRINT ? PG_PRINT : PG_ABOUT;
                sel = what;
                if (page == PG_PRINT) {
                    const char *n = print_name();
                    prn_ok = n != NULL;
                    strncpy(prn, n && n[0] ? n : "printer.device", sizeof(prn) - 1);
                    pstat[0] = 0;
                }
                draw_bs(page, sel);
                break;
            case 400:
                cur_page = page;
                cur_sel = sel;
                do_print();
                draw_bs(page, sel);
                break;
            case 500:
                ui_draw_all();
                ui_run("help.checkUpdates");
                return;
            case 401: case 402:
                copies += what == 402 ? 1 : -1;
                if (copies < 1) copies = 1;
                if (copies > 99) copies = 99;
                draw_bs(page, sel);
                break;
            case IT_OPEN:
                ui_draw_all();
                ui_run("file.open");
                return;
            case IT_INFO:                   /* Dokumenteigenschaften */
                ui_draw_all();
                ui_run("file.properties");
                return;
            case IT_SAVE:
            case IT_SAVEAS:
                ui_draw_all();
                ui_save(what == IT_SAVEAS);
                return;
            case 300: case 301: case 302: case 303: case 304: case 305:
                ui_draw_all();
                ui_export(what - 300);
                return;
            case 100: case 101: case 102:
                if (ui_ask_save()) {
                    ui_new_from(what - 100);
                    done = TRUE;
                } else
                    draw_bs(page, sel);
                break;
            default:
                if (what >= 200 && what < 200 + nrec) {
                    char path[256];
                    BPTR l;
                    strcpy(path, recent[what - 200]);
                    if (!(l = Lock((STRPTR)path, ACCESS_READ))) {   /* gibt es nicht mehr: aus der Liste */
                        sys_ask(T("The file could not be opened."), "OK", NULL, NULL);
                        nrec--;
                        memmove(recent[what - 200], recent[what - 199], (nrec - (what - 200)) * sizeof(recent[0]));
                        rec_save();
                        draw_bs(page, sel);
                        break;
                    }
                    UnLock(l);
                    if (ui_ask_save()) {
                        ui_draw_all();          /* Menue weg, auch wenn das Laden scheitert */
                        ui_open_file(path);
                        return;
                    }
                    draw_bs(page, sel);
                }
            }
        }
    }
    ui_draw_all();
}

void bs_free(void)
{
    if (fbig && fbig != fuib)
        font_free(fbig);
    fbig = NULL;
}
