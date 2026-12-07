/*
 * main.c - AmiWordCraft M0-Prototyp
 *
 * Zweck: messen, wie schnell 68030/ECS und PiStorm/RTG Text setzen und
 * zeichnen, waehrend getippt wird, und den Look (Ribbon, Seite) pruefen.
 *
 *   AmiWordCraft [ECS|RTG] [BENCH]
 *
 * Tasten: Text, Return, Backspace, Del, Cursor, F1 Deflicker an/aus, Esc Ende.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <stdio.h>
#include <string.h>
#include "awc.h"

#define VERSTR "0.0.1"
const char vers[] = "$VER: AmiWordCraft " VERSTR " (07.12.2026)";

extern LONG font_deflicker;
void font_drop(Font *f);

/* ---------- Fonts und Masse ---------- */
static Font *fui, *fuib, *fbody, *fhead, *ftitle;
static LONG hl;                 /* Dicke waagerechter Linien */
static LONG y_tabs, y_rib, y_rib1, y_ruler, y_canvas, y_stat;
static LONG pagex, pagew, pagey, textx, textw, doctop, caretw;

/* ---------- Dokument ---------- */
#define MAXP 256
#define MAXL 200
typedef struct Para {
    UBYTE *t;
    LONG len, cap, style, nl, top;
    LONG ls[MAXL + 1];          /* Zeilenanfaenge, ls[nl] = len */
} Para;

enum { ST_NORMAL, ST_TITLE, ST_HEAD };
static Para *para[MAXP];
static LONG np, cp, co;         /* Absatzanzahl, Caret-Absatz, -Offset */

static Font *sfont(LONG s) { return s == ST_TITLE ? ftitle : s == ST_HEAD ? fhead : fbody; }
static LONG scol(LONG s)   { return s == ST_HEAD ? C_HEADING : C_TEXT; }
static LONG smid(LONG s)   { return s == ST_HEAD ? -1 : C_CHROME; }
static LONG sbefore(LONG s){ return s == ST_HEAD ? fbody->lineh : 0; }
static LONG safter(LONG s) { return s == ST_NORMAL ? fbody->lineh / 2 : fbody->lineh / 4; }

/* ---------- Messung ---------- */
static ULONG t_last, t_sum, t_max, t_n, t_launch;
static BOOL status_dirty;

static Para *para_new(const UBYTE *s, LONG n, LONG style)
{
    Para *p = AllocVec(sizeof(Para), MEMF_ANY | MEMF_CLEAR);
    if (!p)
        return NULL;
    p->cap = n + 64;
    if (!(p->t = AllocVec(p->cap, MEMF_ANY))) {
        FreeVec(p);
        return NULL;
    }
    memcpy(p->t, s, n);
    p->len = n;
    p->style = style;
    return p;
}

static void para_free(Para *p)
{
    if (p) {
        FreeVec(p->t);
        FreeVec(p);
    }
}

static BOOL para_room(Para *p, LONG need)
{
    UBYTE *n;
    if (p->len + need <= p->cap)
        return TRUE;
    if (!(n = AllocVec(p->cap * 2 + need, MEMF_ANY)))
        return FALSE;
    memcpy(n, p->t, p->len);
    FreeVec(p->t);
    p->t = n;
    p->cap = p->cap * 2 + need;
    return TRUE;
}

/* Zeilenumbruch: gierig an Leerzeichen, notfalls mitten im Wort */
static void layout(Para *p)
{
    Font *f = sfont(p->style);
    LONG w64 = textw << 6, start = 0, nl = 0;
    do {
        LONG x = 0, j = start, brk = -1;
        while (j < p->len) {
            Glyph *g = font_glyph(f, p->t[j]);
            LONG a = g ? g->adv : 0;
            if (p->t[j] == ' ') {
                x += a;
                brk = ++j;
                continue;
            }
            if (x + a > w64 && j > start) {
                if (brk > start)
                    j = brk;
                break;
            }
            x += a;
            j++;
        }
        p->ls[nl++] = start;
        start = j;
    } while (start < p->len && nl < MAXL);
    p->nl = nl;
    p->ls[nl] = p->len;
}

static void tops(LONG from)
{
    LONG i, y = from ? para[from - 1]->top + para[from - 1]->nl * sfont(para[from - 1]->style)->lineh
                       + safter(para[from - 1]->style) : doctop;
    for (i = from; i < np; i++) {
        y += sbefore(para[i]->style);
        para[i]->top = y;
        y += para[i]->nl * sfont(para[i]->style)->lineh + safter(para[i]->style);
    }
}

static LONG line_of(Para *p, LONG off)
{
    LONG l;
    for (l = p->nl - 1; l > 0; l--)
        if (off >= p->ls[l])
            break;
    return l;
}

/* ---------- Zeichnen ---------- */
static LONG dy0, dy1;           /* geaenderter Bereich (Textspalte) */

static void dirty(LONG y0, LONG y1)
{
    if (y0 < dy0) dy0 = y0;
    if (y1 > dy1) dy1 = y1;
}

static void text_clip(void)
{
    gfx_clip(pagex, pagey, pagex + pagew, y_stat);
}

static void draw_line(LONG pi, LONG l)
{
    Para *p = para[pi];
    Font *f = sfont(p->style);
    LONG lh = f->lineh, y = p->top + l * lh;
    if (y >= y_stat || y + lh <= pagey)
        return;
    text_clip();
    gfx_fill(textx - 4, y, textw + 8 + caretw, lh, C_PAPER);
    font_draw(f, textx << 6, y + f->ascent, p->t + p->ls[l], p->ls[l + 1] - p->ls[l],
              scol(p->style), smid(p->style));
    if (pi == cp && line_of(p, co) == l) {
        LONG cx = textx + ((font_width(f, p->t + p->ls[l], co - p->ls[l]) + 32) >> 6);
        gfx_fill(cx, y, caretw, lh, C_TEXT);
    }
    dirty(y, y + lh);
}

static void draw_para(LONG pi)
{
    LONG l;
    for (l = 0; l < para[pi]->nl; l++)
        draw_line(pi, l);
}

static void flush_dirty(void)
{
    if (dy1 > dy0) {
        text_clip();
        gfx_flush(textx - 4, dy0, textw + 8 + caretw, dy1 - dy0);
    }
    dy0 = 0x7FFFFFFF;
    dy1 = 0;
}

static void hline(LONG x, LONG y, LONG w, LONG col)
{
    gfx_fill(x, y, w, hl, col);
}

static void vline(LONG x, LONG y, LONG h, LONG col)
{
    gfx_fill(x, y, 1, h, col);
}

/* Absatz-Ausrichtungssymbol aus 2px-Balken (flimmerarm) */
static void align_icon(LONG x, LONG y, LONG kind)
{
    static const UBYTE wl[4] = { 14, 10, 14, 8 };
    LONG i;
    for (i = 0; i < 4; i++) {
        LONG w = kind == 3 ? 14 : wl[i];
        LONG xx = kind == 1 ? x + (14 - w) / 2 : kind == 2 ? x + 14 - w : x;
        gfx_fill(xx, y + i * 4, w, 2, C_UITEXT);
    }
}

static LONG label_w(Font *f, const char *s)
{
    return (font_width(f, (const UBYTE *)s, strlen(s)) + 63) >> 6;
}

static void draw_status(void);

static void draw_chrome(void)
{
    static const char *tabs[] = { "File", "Home", "Insert", "Draw", "Design", "Layout",
        "References", "Mailings", "Review", "View", "Help" };
    LONG u = fui->lineh, x, i, gx, r1, r2, rl, w, gap = gfx_mode == GFX_ECS ? 8 : 14;
    const char *title = "Document1 - AmiWordCraft";

    gfx_noclip();
    /* Titelzeile */
    gfx_fill(0, 0, SW, y_tabs, C_CHROME);
    font_text(fuib, (SW - label_w(fuib, title)) / 2, (y_tabs - u) / 2, title, C_UITEXT, -1);
    w = gfx_mode == GFX_ECS ? 150 : 300;
    gfx_fill(SW - w - gap, 3, w, y_tabs - 6, C_FIELD);
    font_text(fui, SW - w - gap + 8, (y_tabs - u) / 2, "Search", C_UIDIM, C_CHROME);

    /* Tabs */
    gfx_fill(0, y_tabs, SW, y_rib - y_tabs, C_CHROME);
    x = gap;
    for (i = 0; i < 11; i++) {
        LONG tw = label_w(fui, tabs[i]);
        font_text(i == 1 ? fuib : fui, x, y_tabs + 2, tabs[i], i == 1 ? C_ACCENT : C_UITEXT, -1);
        if (i == 1)
            gfx_fill(x, y_tabs + 2 + u + 1, label_w(fuib, tabs[i]), gfx_mode == GFX_ECS ? 2 : 3, C_ACCENT);
        x += tw + gap * 2;
    }

    /* Ribbon: Home */
    gfx_fill(0, y_rib, SW, y_rib1 - y_rib, C_CHROME);
    r1 = y_rib + 4;
    r2 = r1 + u + 6;
    rl = y_rib1 - u - 3;
    gx = gap;
#define GROUP_END(name) do { \
        LONG lw = label_w(fui, name); \
        font_text(fui, gx + (x - gx - lw) / 2, rl, name, C_UIDIM, -1); \
        x += gap; vline(x, y_rib + 4, y_rib1 - y_rib - 8, C_SEP); \
        gx = x += gap; } while (0)

    /* Zwischenablage */
    x = gx;
    font_text(fui, x, r1 + u / 2, "Paste", C_UITEXT, -1);
    x += label_w(fui, "Paste") + gap;
    font_text(fui, x, r1, "Cut", C_UITEXT, -1);
    font_text(fui, x, r2, "Copy", C_UITEXT, -1);
    x += label_w(fui, "Copy");
    GROUP_END("Clipboard");

    /* Schrift */
    w = gfx_mode == GFX_ECS ? 96 : 150;
    gfx_fill(x, r1, w, u + 2, C_FIELD);
    font_text(fui, x + 4, r1 + 1, "Source Sans 3", C_UITEXT, C_CHROME);
    gfx_fill(x + w + 4, r1, 28, u + 2, C_FIELD);
    font_text(fui, x + w + 8, r1 + 1, gfx_mode == GFX_ECS ? "11" : "12", C_UITEXT, C_CHROME);
    font_text(fuib, x + 2, r2, "B", C_UITEXT, -1);
    font_text(fui, x + 22, r2, "U", C_UITEXT, -1);
    hline(x + 22, r2 + u - 2, label_w(fui, "U"), C_UITEXT);
    font_text(fui, x + 42, r2, "ab", C_UITEXT, -1);
    hline(x + 42, r2 + u / 2, label_w(fui, "ab"), C_UITEXT);
    font_text(fuib, x + 70, r2, "A", C_UITEXT, -1);
    gfx_fill(x + 68, r2 + u, 14, hl + 1, C_ACCENT);
    x += w + 32;
    GROUP_END("Font");

    /* Absatz */
    for (i = 0; i < 4; i++)
        align_icon(x + i * 22, r2 + 2, i);
    font_text(fui, x, r1, "\xb7 List   1. List", C_UITEXT, -1);
    x += 4 * 22 - 8;
    GROUP_END("Paragraph");

    /* Formatvorlagen */
    {
        static const char *nm[] = { "Normal", "No Spacing", "Heading 1", "Title" };
        LONG bw = gfx_mode == GFX_ECS ? 62 : 96, bh = rl - r1 - 3;
        for (i = 0; i < 4; i++) {
            LONG bx = x + i * (bw + 4);
            if (bx + bw > SW - 4 * gap - 40)
                break;
            gfx_fill(bx, r1, bw, bh, C_FIELD);
            if (i == 0) {
                hline(bx, r1, bw, C_ACCENT);
                hline(bx, r1 + bh - hl, bw, C_ACCENT);
                gfx_fill(bx, r1, 2, bh, C_ACCENT);
                gfx_fill(bx + bw - 2, r1, 2, bh, C_ACCENT);
            }
            gfx_clip(bx + 2, r1, bx + bw - 2, r1 + bh);
            font_text(i == 2 ? fuib : fui, bx + 4, r1 + 3, i == 3 ? "AaBb" : "AaBbCcDd",
                      i == 2 ? C_HEADING : C_UITEXT, i == 2 ? -1 : C_CHROME);
            font_text(fui, bx + (bw - label_w(fui, nm[i])) / 2, r1 + bh - u - 2, nm[i],
                      C_UITEXT, C_CHROME);
            gfx_noclip();
        }
        x += i * (bw + 4) - 4;
    }
    GROUP_END("Styles");

    /* Bearbeiten */
    if (x + 60 < SW) {
        font_text(fui, x, r1, "Find", C_UITEXT, -1);
        font_text(fui, x, r2, "Replace", C_UITEXT, -1);
        x += label_w(fui, "Replace");
        GROUP_END("Editing");
    }
#undef GROUP_END
    hline(0, y_rib1 - hl, SW, C_SEP);

    /* Arbeitsflaeche, Lineal, Seite */
    gfx_fill(0, y_rib1, SW, y_stat - y_rib1, C_CANVAS);
    {
        LONG m = textx - pagex, cm, rh = u;
        gfx_fill(pagex, y_ruler, pagew, rh, C_CHROME);
        gfx_fill(textx, y_ruler, textw, rh, C_FIELD);
        for (cm = 1; cm * pagew / 21 < pagew; cm++) {
            LONG tx = pagex + cm * pagew / 21, hx = tx - pagew / 42;
            char nb[12];
            vline(hx, y_ruler + rh / 2 - 1, 3, C_UIDIM);
            if (tx - pagex > m && tx < textx + textw) {
                sprintf(nb, "%ld", (long)(cm - (m * 21 + pagew / 2) / pagew));
                if (nb[0] != '0' && nb[0] != '-')
                    font_text(fui, tx - label_w(fui, nb) / 2, y_ruler, nb, C_UIDIM, C_CHROME);
            } else
                vline(tx, y_ruler + rh / 2 - 2, 5, C_UIDIM);
        }
    }
    if (gfx_mode == GFX_RTG)
        gfx_fill(pagex + 2, pagey + 2, pagew, y_stat - pagey, C_SHADOW);
    gfx_fill(pagex, pagey, pagew, y_stat - pagey, C_PAPER);
    draw_status();
}

static LONG words(void)
{
    LONG i, j, n = 0;
    for (i = 0; i < np; i++) {
        BOOL in = FALSE;
        for (j = 0; j < para[i]->len; j++) {
            BOOL w = para[i]->t[j] > ' ';
            if (w && !in)
                n++;
            in = w;
        }
    }
    return n;
}

static void draw_status(void)
{
    char buf[160];
    LONG u = fui->lineh, y = y_stat + hl + (SH - y_stat - hl - u) / 2;
    gfx_noclip();
    gfx_fill(0, y_stat, SW, SH - y_stat, C_STATUS);
    hline(0, y_stat, SW, C_SEP);
    sprintf(buf, "Page 1 of 1    %ld words    English (United States)", (long)words());
    font_text(fui, 10, y, buf, C_UIDIM, -1);
    if (t_n)
        sprintf(buf, "Key %ld.%ld ms  avg %ld.%ld  max %ld.%ld   %s %ldx%ld  F1 deflicker %s",
                (long)(t_last / 1000), (long)(t_last / 100 % 10),
                (long)(t_sum / t_n / 1000), (long)(t_sum / t_n / 100 % 10),
                (long)(t_max / 1000), (long)(t_max / 100 % 10),
                gfx_name(), (long)SW, (long)SH, font_deflicker ? "on" : "off");
    else
        sprintf(buf, "%s %ldx%ld   F1 deflicker %s", gfx_name(), (long)SW, (long)SH,
                font_deflicker ? "on" : "off");
    font_text(fui, SW - label_w(fui, buf) - 10, y, buf, C_UIDIM, -1);
    gfx_flush(0, y_stat, SW, SH - y_stat);
}

static void full_redraw(void)
{
    LONG i;
    draw_chrome();
    for (i = 0; i < np && para[i]->top < y_stat; i++)
        draw_para(i);
    gfx_noclip();
    gfx_flush(0, 0, SW, SH);
    dy0 = 0x7FFFFFFF;
    dy1 = 0;
}

/* ---------- Bearbeiten ----------
 * Nach jeder Aenderung wird nur neu gezeichnet, was sich wirklich geaendert
 * hat: Zeilen, deren Inhalt oder Umbruch anders ist. Aendert sich die Hoehe
 * eines Absatzes, wird alles darunter verschoben (Blitter) statt neu gesetzt. */
static LONG bottom(LONG pi)
{
    Para *p = para[pi];
    return p->top + p->nl * sfont(p->style)->lineh + safter(p->style);
}

static void col_fill(LONG y0, LONG y1)
{
    text_clip();
    gfx_fill(textx - 4, y0, textw + 8 + caretw, y1 - y0, C_PAPER);
    dirty(y0, y1);
}

/* alle Zeilen im Bereich y0..y1 neu */
static void draw_range(LONG y0, LONG y1)
{
    LONG i, l;
    if (y0 < pagey) y0 = pagey;
    if (y1 > y_stat) y1 = y_stat;
    if (y0 >= y1)
        return;
    col_fill(y0, y1);
    for (i = 0; i < np; i++) {
        Para *p = para[i];
        LONG lh = sfont(p->style)->lineh;
        if (p->top >= y1)
            break;
        for (l = 0; l < p->nl; l++)
            if (p->top + (l + 1) * lh > y0 && p->top + l * lh < y1)
                draw_line(i, l);
    }
}

/* Inhalt unterhalb von oldb nach newb verschieben */
static void shift_below(LONG oldb, LONG newb)
{
    LONG d = newb - oldb, y = d > 0 ? oldb : newb;
    if (!d)
        return;
    if (y < pagey) y = pagey;
    if (y < y_stat && y_stat - y > (d > 0 ? d : -d)) {
        text_clip();
        gfx_scroll(textx - 4, y, textw + 8 + caretw, y_stat - y, d);
    }
    if (d < 0)
        draw_range(y_stat + d, y_stat);
}

/* Absaetze p0..p1 ab Zeile l0 (in p0) neu; oldb = alte Unterkante von p1 */
static void reflow(LONG p0, LONG l0, LONG p1, LONG oldb)
{
    LONG i, l, y0 = para[p0]->top + l0 * sfont(para[p0]->style)->lineh, nb;
    tops(p0);
    nb = bottom(p1);
    shift_below(oldb, nb);
    if (y0 < y_stat) {
        col_fill(y0 < pagey ? pagey : y0, nb < y_stat ? nb : y_stat);
        for (i = p0; i <= p1; i++)
            for (l = i == p0 ? l0 : 0; l < para[i]->nl; l++)
                draw_line(i, l);
    }
}

static LONG ols[MAXL + 1];

/* Text in para[cp] an pos um d Zeichen geaendert (ols/oldnl: alter Umbruch) */
static void edited(LONG pos, LONG d, LONG oldnl, LONG oldcl, LONG oldb)
{
    Para *p = para[cp];
    LONG l, ncl;
    layout(p);
    if (p->nl != oldnl) {
        l = oldcl > 0 ? oldcl - 1 : 0;
        if (l >= p->nl) l = p->nl - 1;
        reflow(cp, l, cp, oldb);
        return;
    }
    ncl = line_of(p, co);
    for (l = 0; l < p->nl; l++) {
        LONG a = ols[l] > pos ? ols[l] + d : ols[l];
        LONG b = ols[l + 1] > pos ? ols[l + 1] + d : ols[l + 1];
        if (a != p->ls[l] || b != p->ls[l + 1] || (ols[l] <= pos && pos <= ols[l + 1]) ||
            l == oldcl || l == ncl)
            draw_line(cp, l);
    }
}

static void remember(Para *p, LONG *oldnl, LONG *oldcl, LONG *oldb)
{
    memcpy(ols, p->ls, (p->nl + 1) * sizeof(LONG));
    *oldnl = p->nl;
    *oldcl = line_of(p, co);
    *oldb = bottom(cp);
}

static void ins_char(UBYTE c)
{
    Para *p = para[cp];
    LONG oldnl, oldcl, oldb;
    if (!para_room(p, 1))
        return;
    remember(p, &oldnl, &oldcl, &oldb);
    memmove(p->t + co + 1, p->t + co, p->len - co);
    p->t[co] = c;
    p->len++;
    co++;
    edited(co - 1, 1, oldnl, oldcl, oldb);
}

static void del_back(void)
{
    Para *p = para[cp];
    if (co > 0) {
        LONG oldnl, oldcl, oldb;
        remember(p, &oldnl, &oldcl, &oldb);
        memmove(p->t + co - 1, p->t + co, p->len - co);
        p->len--;
        co--;
        edited(co, -1, oldnl, oldcl, oldb);
    } else if (cp > 0) {
        Para *q = para[cp - 1];
        LONG i, oldb = bottom(cp), l0 = q->nl - 1;
        if (!para_room(q, p->len))
            return;
        co = q->len;
        memcpy(q->t + q->len, p->t, p->len);
        q->len += p->len;
        para_free(p);
        for (i = cp; i < np - 1; i++)
            para[i] = para[i + 1];
        np--;
        cp--;
        layout(q);
        reflow(cp, l0, cp, oldb);
    }
}

static void del_fwd(void)
{
    Para *p = para[cp];
    if (co < p->len) {
        co++;
        del_back();
    } else if (cp < np - 1) {
        cp++;
        co = 0;
        del_back();
    }
}

static void split(void)
{
    Para *p = para[cp], *n;
    LONG i, oldb = bottom(cp), l0 = line_of(p, co);
    if (np >= MAXP || !(n = para_new(p->t + co, p->len - co, ST_NORMAL)))
        return;
    p->len = co;
    for (i = np; i > cp + 1; i--)
        para[i] = para[i - 1];
    para[cp + 1] = n;
    np++;
    layout(p);
    layout(n);
    cp++;
    co = 0;
    if (l0 >= p->nl) l0 = p->nl - 1;
    reflow(cp - 1, l0, cp, oldb);
}

/* Caret bewegen: alte und neue Zeile neu zeichnen */
static void move_to(LONG npi, LONG nco)
{
    LONG op = cp, ol = line_of(para[cp], co);
    cp = npi;
    co = nco;
    draw_line(op, ol);
    draw_line(cp, line_of(para[cp], co));
}

static LONG offset_at(Para *p, LONG l, LONG x)
{
    Font *f = sfont(p->style);
    LONG i, x64 = (x - textx) << 6, cur = 0;
    for (i = p->ls[l]; i < p->ls[l + 1]; i++) {
        Glyph *g = font_glyph(f, p->t[i]);
        LONG a = g ? g->adv : 0;
        if (cur + a / 2 > x64)
            return i;
        cur += a;
    }
    /* Zeilenende: nicht hinter das umbrechende Leerzeichen */
    if (l < p->nl - 1 && i > p->ls[l])
        return i - 1;
    return i;
}

static void vertical(LONG dir)
{
    Para *p = para[cp];
    Font *f = sfont(p->style);
    LONG l = line_of(p, co), pi = cp;
    LONG x = textx + (font_width(f, p->t + p->ls[l], co - p->ls[l]) >> 6);
    l += dir;
    if (l < 0) {
        if (--pi < 0) return;
        l = para[pi]->nl - 1;
    } else if (l >= p->nl) {
        if (++pi >= np) return;
        l = 0;
    }
    move_to(pi, offset_at(para[pi], l, x));
}

static void click(LONG x, LONG y)
{
    LONG i;
    for (i = 0; i < np; i++) {
        Para *p = para[i];
        LONG lh = sfont(p->style)->lineh;
        if (y < p->top + p->nl * lh || i == np - 1) {
            LONG l = (y - p->top) / lh;
            if (l < 0) l = 0;
            if (l >= p->nl) l = p->nl - 1;
            move_to(i, offset_at(p, l, x));
            return;
        }
    }
}

static void toggle_deflicker(void)
{
    LONG i;
    font_deflicker = !font_deflicker;
    font_flush(fui); font_flush(fuib); font_flush(fbody); font_flush(fhead); font_flush(ftitle);
    for (i = 0; i < np; i++)
        layout(para[i]);
    tops(0);
    full_redraw();
}

/* ---------- Taste/Maus verarbeiten, Zeit messen ---------- */
static BOOL handle(struct IntuiMessage *m)
{
    ULONG t0 = tmr_us(), dt;
    BOOL timed = TRUE;
    if (m->Class == IDCMP_VANILLAKEY) {
        UBYTE c = m->Code;
        if (c == 27)
            return FALSE;
        if (c == 8) del_back();
        else if (c == 127) del_fwd();
        else if (c == 13) split();
        else if (c >= 32 && c != 127 && (c < 128 || c >= 160)) ins_char(c);
        else timed = FALSE;
    } else if (m->Class == IDCMP_RAWKEY) {
        Para *p = para[cp];
        switch (m->Code) {
        case 0x4F: if (co > 0) move_to(cp, co - 1); else if (cp > 0) move_to(cp - 1, para[cp - 1]->len); break;
        case 0x4E: if (co < p->len) move_to(cp, co + 1); else if (cp < np - 1) move_to(cp + 1, 0); break;
        case 0x4C: vertical(-1); break;
        case 0x4D: vertical(1); break;
        case 0x50: toggle_deflicker(); timed = FALSE; break;
        default: timed = FALSE;
        }
    } else if (m->Class == IDCMP_MOUSEBUTTONS && m->Code == SELECTDOWN) {
        if (m->MouseY >= pagey && m->MouseY < y_stat)
            click(m->MouseX, m->MouseY);
        else
            timed = FALSE;
    } else
        timed = FALSE;
    flush_dirty();
    if (timed) {
        dt = tmr_us() - t0;
        t_last = dt;
        t_sum += dt;
        t_n++;
        if (dt > t_max)
            t_max = dt;
        status_dirty = TRUE;
    }
    return TRUE;
}

/* ---------- Beispieltext (Latin-1) ---------- */
static const struct { LONG style; const char *s; } sample[] = {
    { ST_TITLE, "AmiWordCraft" },
    { ST_NORMAL, "AmiWordCraft is a word processor for the Amiga in the spirit of WordCraft: "
                 "the ribbon, styles, rulers and pages you know, rewritten in C for AmigaOS 3.2. "
                 "This first prototype measures how fast a 68030 and a PiStorm can lay out and "
                 "draw text while you type." },
    { ST_HEAD, "Warum ein eigener Bildschirm?" },
    { ST_NORMAL, "Auf ECS l\xe4uft das Programm mit 640\xd7" "512 Pixeln und nur vier Farben im "
                 "Interlace-Modus. Damit es m\xf6glichst wenig flimmert, gibt es kaum d\xfcnne "
                 "waagerechte Linien, und die Schrift wird mit einem Halbton gegl\xe4ttet. Mit "
                 "einer RTG-Karte sieht es dagegen fast genauso aus wie das Original." },
    { ST_NORMAL, "Type anywhere to test. F1 switches deflicker on and off, Esc quits." },
};

static BOOL make_doc(void)
{
    LONG i;
    for (i = 0; i < (LONG)(sizeof(sample) / sizeof(sample[0])); i++) {
        if (!(para[np] = para_new((const UBYTE *)sample[i].s, strlen(sample[i].s), sample[i].style)))
            return FALSE;
        layout(para[np++]);
    }
    tops(0);
    cp = 1;
    co = para[1]->len;
    return TRUE;
}

/* ---------- Abmessungen ---------- */
static BOOL setup(void)
{
    BOOL ecs = gfx_mode == GFX_ECS;
    LONG big = !ecs && SH >= 1000;
    const char *rg = "PROGDIR:fonts/SourceSans3-Regular.ttf";
    const char *sb = "PROGDIR:fonts/SourceSans3-Semibold.ttf";
    fui = font_load(rg, ecs ? 12 : big ? 15 : 14);
    fuib = font_load(sb, ecs ? 12 : big ? 15 : 14);
    fbody = font_load(rg, ecs ? 14 : big ? 17 : 16);
    fhead = font_load(sb, ecs ? 20 : big ? 26 : 24);
    ftitle = font_load(rg, ecs ? 30 : big ? 44 : 40);
    if (!fui || !fuib || !fbody || !fhead || !ftitle)
        return FALSE;
    hl = ecs ? 2 : 1;
    caretw = ecs ? 2 : 1;
    y_tabs = fui->lineh + (ecs ? 6 : 14);
    y_rib = y_tabs + fui->lineh + (ecs ? 6 : 10);
    y_rib1 = y_rib + 3 * fui->lineh + (ecs ? 14 : 24);
    y_ruler = y_rib1 + (ecs ? 4 : 8);
    y_canvas = y_rib1;
    pagey = y_ruler + fui->lineh + (ecs ? 6 : 14);
    y_stat = SH - fui->lineh - (ecs ? 6 : 12);
    pagew = ecs ? SW - 80 : (SW - 80 < 816 ? SW - 80 : 816);
    pagex = (SW - pagew) / 2;
    textx = pagex + pagew * 25 / 210;
    textw = pagew - 2 * (textx - pagex);
    doctop = pagey + (ecs ? 36 : 72);
    return TRUE;
}

/* ---------- Benchmark ---------- */
static void bench(void)
{
    static const char txt[] = "The quick brown fox jumps over the lazy dog. ";
    struct IntuiMessage m;
    ULONG t0, t_cold, t_warm, t_disk, t_start = t_launch;
    LONG i;
    font_drop(fui); font_drop(fuib); font_drop(fbody); font_drop(fhead); font_drop(ftitle);
    t0 = tmr_us();
    full_redraw();                              /* Cache leer -> kalt */
    t_cold = tmr_us() - t0;
    font_flush(fui); font_flush(fuib); font_flush(fbody); font_flush(fhead); font_flush(ftitle);
    t0 = tmr_us();
    full_redraw();                              /* Cache von Disk */
    t_disk = tmr_us() - t0;
    t0 = tmr_us();
    full_redraw();
    t_warm = tmr_us() - t0;
    memset(&m, 0, sizeof(m));
    cp = 3;
    co = para[3]->len / 2;
    t_sum = t_max = t_n = 0;
    m.Class = IDCMP_VANILLAKEY;
    for (i = 0; i < 300; i++) {
        m.Code = txt[i % (sizeof(txt) - 1)];
        handle(&m);
    }
    printf("type 300:  avg %lu us  max %lu us\n", (unsigned long)(t_sum / t_n), (unsigned long)t_max);
    t_sum = t_max = t_n = 0;
    m.Code = 8;
    for (i = 0; i < 100; i++)
        handle(&m);
    printf("bksp 100:  avg %lu us  max %lu us\n", (unsigned long)(t_sum / t_n), (unsigned long)t_max);
    t_sum = t_max = t_n = 0;
    m.Class = IDCMP_RAWKEY;
    for (i = 0; i < 40; i++) {
        m.Code = i < 20 ? 0x4C : 0x4D;
        handle(&m);
    }
    printf("cursor 40: avg %lu us  max %lu us\n", (unsigned long)(t_sum / t_n), (unsigned long)t_max);
    printf("full redraw cold (raster glyphs): %lu us\n", (unsigned long)t_cold);
    printf("full redraw glyphs from disk:     %lu us\n", (unsigned long)t_disk);
    printf("full redraw warm:                 %lu us\n", (unsigned long)t_warm);
    printf("start to first screen:            %lu us\n", (unsigned long)t_start);
    printf("mode %s %ldx%ld\n", gfx_name(), (long)SW, (long)SH);
}

/* ---------- Start ---------- */
static int app_main(int argc, char **argv)
{
    LONG want = -1, i, bm = 0;
    struct IntuiMessage *m;
    BOOL run = TRUE;
    for (i = 1; i < argc; i++) {
        if (!stricmp(argv[i], "ECS")) want = GFX_ECS;
        else if (!stricmp(argv[i], "RTG")) want = GFX_RTG;
        else if (!stricmp(argv[i], "BENCH")) bm = 1;
    }
    BOOL tok = tmr_open();
    if (tok)
        t_launch = tmr_us();
    if (!tok || !gfx_open(want)) {
        printf("AmiWordCraft: cannot open screen\n");
        tmr_close();
        return RETURN_FAIL;
    }
    if (!setup() || !make_doc()) {
        printf("AmiWordCraft: fonts missing (PROGDIR:fonts/) or no memory\n");
        run = FALSE;
    }
    if (run) {
        full_redraw();
        t_launch = tmr_us() - t_launch;
        if (bm) {
            bench();
            run = FALSE;
        }
    }
    while (run) {
        WaitPort(win->UserPort);
        while (run && (m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            struct IntuiMessage c = *m;
            ReplyMsg((struct Message *)m);
            run = handle(&c);
        }
        if (run && status_dirty && IsMsgPortEmpty(win->UserPort)) {
            status_dirty = FALSE;
            draw_status();
        }
    }
    for (i = 0; i < np; i++)
        para_free(para[i]);
    font_free(fui); font_free(fuib); font_free(fbody); font_free(fhead); font_free(ftitle);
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
