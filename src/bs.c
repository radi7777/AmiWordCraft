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
enum { PG_HOME, PG_NEW, PG_ABOUT, PG_EXPORT };
enum { IT_HOME, IT_NEW, IT_OPEN, IT_SAVE, IT_SAVEAS, IT_PRINT, IT_EXPORT, IT_OPTIONS, IT_ABOUT, IT_N };
static const char *const itn[IT_N] = {
    N_("Home"), N_("New"), N_("Open"), N_("Save"), N_("Save As"), N_("Print"), N_("Export"),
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
        BOOL dis = i == IT_PRINT || i == IT_OPTIONS;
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
    if (page == PG_EXPORT) {
        static const char *const fm[4] = { N_("Word document (*.docx)"), N_("Plain text (*.txt)"),
                                           N_("Markdown (*.md)"), N_("Rich Text Format (*.rtf)") };
        LONG rw = ecs ? 300 : 480, rh2 = u * 2 + (ecs ? 4 : 12);
        font_text(fbig, x0, y, T("Export"), C_UITEXT, -1);
        y += fbig->lineh + u;
        for (i = 0; i < 4; i++) {
            gfx_fill(x0, y, rw, rh2, C_UIDIM);
            gfx_fill(x0 + 1, y + 1, rw - 2, rh2 - 2, C_FIELD);
            font_text(fuib, x0 + (ecs ? 10 : 16), y + (rh2 - u) / 2, T(fm[i]), C_UITEXT, C_FIELD);
            hit(x0, y, rw, rh2, 300 + i);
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
        sprintf(buf, "%s 0.3 (M3)  \xc2\xb7  %s", T("Version"), gfx_name());
        font_text(fuib, x0, y, buf, C_UITEXT, C_CHROME);
        y += u * 2;
        for (i = 0; i < 4; i++, y += u + 4)
            font_text(fui, x0, y, T(ab[i]), C_UITEXT, C_CHROME);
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

void bs_run(void)
{
    LONG page = PG_HOME, sel = IT_HOME, i, what;
    BOOL done = FALSE;
    if (!fbig)
        fbig = font_load("PROGDIR:fonts/SourceSans3-Semibold.ttf", gfx_mode == GFX_ECS ? 24 : SH >= 1000 ? 34 : 30);
    if (!fbig)
        fbig = fuib;
    draw_bs(page, sel);
    while (!done) {
        struct IntuiMessage *m;
        WaitPort(win->UserPort);
        while (!done && (m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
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
            case IT_HOME: case IT_NEW: case IT_ABOUT: case IT_EXPORT:
                page = what == IT_HOME ? PG_HOME : what == IT_NEW ? PG_NEW : what == IT_EXPORT ? PG_EXPORT : PG_ABOUT;
                sel = what;
                draw_bs(page, sel);
                break;
            case IT_OPEN:
                ui_draw_all();
                ui_run("file.open");
                return;
            case IT_SAVE:
            case IT_SAVEAS:
                ui_draw_all();
                ui_save(what == IT_SAVEAS);
                return;
            case 300: case 301: case 302: case 303:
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
                    strcpy(path, recent[what - 200]);
                    if (ui_ask_save()) {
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
