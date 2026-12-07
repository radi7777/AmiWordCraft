/*
 * view.c - Dokumentansicht: Umbruch, Zeichnen, Auswahl, Scrollen, Treffer
 *
 * Koordinaten: Dokument-y beginnt bei 0 an der ersten Textzeile.
 * Bildschirm-y = doc0 + y - scrolly, doc0 = vtop + Abstand + oberer Rand.
 * Nur geaenderte Zeilen werden neu gezeichnet; aendert sich die Hoehe,
 * wird der Rest verschoben (ECS: Blitter).
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <proto/exec.h>
#include <stdlib.h>
#include <string.h>
#include "awc.h"
#include "doc.h"
#include "view.h"

Doc *D;
LONG pagex, pagew, textx, textw, vtop, vbot, sbx, sbw, caretw, hl;
LONG scrolly;
static LONG gap, tmargin, bmargin, doc_h;
static Font *sf[ST_NUM][4];
static LONG goalx = -1;
static BOOL keep_goal;

/* ---------- Formatvorlagen ---------- */
static const char *ff_reg  = "PROGDIR:fonts/SourceSans3-Regular.ttf";
static const char *ff_semi = "PROGDIR:fonts/SourceSans3-Semibold.ttf";
static const char *ff_bold = "PROGDIR:fonts/SourceSans3-Bold.ttf";
static const char *ff_it   = "PROGDIR:fonts/SourceSans3-It.ttf";

static LONG style_px(LONG s)
{
    static const UBYTE ecs[ST_NUM] = { 14, 14, 30, 20, 17 };
    static const UBYTE rtg[ST_NUM] = { 16, 16, 40, 24, 20 };
    static const UBYTE big[ST_NUM] = { 17, 17, 44, 26, 21 };
    return gfx_mode == GFX_ECS ? ecs[s] : SH >= 1000 ? big[s] : rtg[s];
}

static BOOL heading(LONG s) { return s == ST_HEAD1 || s == ST_HEAD2; }

/* Font fuer Vorlage + Attribut (Bit 0 fett, Bit 1 kursiv), bei Bedarf laden */
Font *view_font(LONG s, LONG a)
{
    Font *f;
    a &= 3;
    if ((f = sf[s][a]))
        return f;
    switch (a) {
    case 0: f = font_load(heading(s) ? ff_semi : ff_reg, style_px(s)); break;
    case 1: f = font_load(ff_bold, style_px(s)); break;
    default: f = font_load(ff_it, style_px(s));
             if (f && (a == 3 || heading(s))) f->fakebold = TRUE;
    }
    if (!f)
        f = a ? view_font(s, 0) : NULL;     /* Ersatz: Grundschrift */
    return sf[s][a] = f;
}

static LONG scol(LONG s)  { return heading(s) ? C_HEADING : C_TEXT; }
static LONG smid(LONG s)  { return heading(s) ? -1 : C_CHROME; }
static LONG lineh(Para *p){ return view_font(p->style, 0)->lineh; }
static LONG before(Para *p)
{
    LONG b = view_font(ST_NORMAL, 0)->lineh;
    return p->style == ST_HEAD1 ? b : p->style == ST_HEAD2 ? b / 2 : 0;
}
static LONG after(Para *p)
{
    LONG b = view_font(ST_NORMAL, 0)->lineh;
    switch (p->style) {
    case ST_NORMAL: return b / 2;
    case ST_NOSPACING: return 0;
    default: return b / 4;
    }
}

static inline LONG sy(LONG docy) { return vtop + gap + tmargin + docy - scrolly; }

/* ---------- Umbruch ---------- */
static inline LONG cadv(Para *p, LONG i)
{
    Glyph *g = font_glyph(view_font(p->style, p->a[i]), p->t[i]);
    return g ? g->adv : 0;
}

static BOOL lines_room(Para *p, LONG n)
{
    LONG *nl;
    if (n <= p->lcap)
        return TRUE;
    if (!(nl = realloc(p->ls, (n + 8) * sizeof(LONG))))
        return FALSE;
    p->ls = (int32_t *)nl;
    p->lcap = n + 8;
    return TRUE;
}

static void layout(Para *p)
{
    LONG w64 = textw << 6, start = 0, nl = 0;
    do {
        LONG x = 0, j = start, brk = -1;
        while (j < p->len) {
            LONG a = cadv(p, j);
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
        if (!lines_room(p, nl + 2))
            break;
        p->ls[nl++] = start;
        start = j;
    } while (start < p->len);
    p->nl = p->lnl = nl;
    p->ls[nl] = p->len;
}

static void tops(LONG from)
{
    LONG i, y = 0;
    if (from > 0) {
        Para *q = D->p[from - 1];
        y = q->top + q->lnl * lineh(q) + after(q);
    }
    for (i = from; i < D->n; i++) {
        Para *p = D->p[i];
        if (!p->nl)
            layout(p);
        y += before(p);
        p->top = y;
        y += p->lnl * lineh(p) + after(p);
    }
    doc_h = y;
}

static LONG bottom(LONG pi)
{
    Para *p = D->p[pi];
    return p->top + p->lnl * lineh(p) + after(p);
}

static LONG line_of(Para *p, LONG off)
{
    LONG l;
    for (l = p->lnl - 1; l > 0; l--)
        if (off >= p->ls[l])
            break;
    return l;
}

/* Zeilengeometrie: Start-x, Zusatz je Leerzeichen (Blocksatz) */
typedef struct LG { LONG x0, extra, rem, end; } LG;

static void line_geom(Para *p, LONG l, LG *g)
{
    LONG s = p->ls[l], e = p->ls[l + 1], i, w = 0, ns = 0, fr;
    while (e > s && p->t[e - 1] == ' ')
        e--;
    for (i = s; i < e; i++) {
        w += cadv(p, i);
        if (p->t[i] == ' ')
            ns++;
    }
    fr = (textw << 6) - w;
    g->x0 = g->extra = g->rem = 0;
    g->end = e;
    if (fr <= 0)
        return;
    switch (p->align) {
    case AL_CENTER: g->x0 = fr / 2; break;
    case AL_RIGHT:  g->x0 = fr; break;
    case AL_JUSTIFY:
        if (l < p->lnl - 1 && ns) {
            g->extra = fr / ns;
            g->rem = fr % ns;
        }
    }
}

/* x (1/64 px relativ zu textx) vor Zeichen off in Zeile l */
static LONG char_x(Para *p, LONG l, LONG off)
{
    LG g;
    LONG i, x, k = 0;
    line_geom(p, l, &g);
    x = g.x0;
    for (i = p->ls[l]; i < off && i < p->ls[l + 1]; i++) {
        x += cadv(p, i);
        if (p->t[i] == ' ' && i < g.end) {
            x += g.extra + (k < g.rem);
            k++;
        }
    }
    return x;
}

/* ---------- Zeichnen ---------- */
static LONG dy0 = 0x7FFFFFFF, dy1;

static void dirty(LONG y0, LONG y1)
{
    if (y0 < dy0) dy0 = y0;
    if (y1 > dy1) dy1 = y1;
}

static void page_clip(void)
{
    gfx_clip(pagex, vtop, pagex + pagew, vbot);
}

void view_flush(void)
{
    if (dy1 > dy0) {
        page_clip();
        gfx_flush(pagex, dy0, pagew, dy1 - dy0);
    }
    dy0 = 0x7FFFFFFF;
    dy1 = 0;
}

static void draw_line(LONG pi, LONG l)
{
    Para *p = D->p[pi];
    Font *f0 = view_font(p->style, 0);
    LONG lh = f0->lineh, y = sy(p->top + l * lh), base, i, x, k = 0;
    LONG s0 = -1, s1 = -1, col = scol(p->style), mid = smid(p->style);
    BOOL eol = FALSE;
    Pos a, b;
    LG g;
    if (y >= vbot || y + lh <= vtop || l >= p->lnl)
        return;
    page_clip();
    gfx_fill(textx - 4, y, textw + 8 + caretw, lh, C_PAPER);
    dirty(y, y + lh);
    base = y + f0->ascent;
    if (doc_has_sel(D)) {
        doc_sel(D, &a, &b);
        if (pi >= a.p && pi <= b.p) {
            s0 = pi == a.p ? a.o : 0;
            s1 = pi == b.p ? b.o : p->len;
            eol = pi < b.p && l == p->lnl - 1;
        }
    }
    line_geom(p, l, &g);
    /* 1. Auswahl-Hintergrund */
    if (s1 > s0 || eol) {
        x = g.x0;
        for (i = p->ls[l], k = 0; i < p->ls[l + 1]; i++) {
            LONG w = cadv(p, i);
            if (p->t[i] == ' ' && i < g.end) {
                w += g.extra + (k < g.rem);
                k++;
            }
            if (i >= s0 && i < s1)
                gfx_fill(textx + (x >> 6), y, ((x + w) >> 6) - (x >> 6), lh, C_SELBG);
            x += w;
        }
        if (eol)
            gfx_fill(textx + (x >> 6), y, f0->px / 3 + 2, lh, C_SELBG);
    }
    /* 2. Text, Unter-/Durchstreichung */
    x = g.x0;
    for (i = p->ls[l], k = 0; i < p->ls[l + 1]; i++) {
        UWORD at = p->a[i];
        Font *f = view_font(p->style, at);
        BOOL sel = i >= s0 && i < s1;
        LONG w = font_char(f, (textx << 6) + x, base, p->t[i], sel ? C_SELTEXT : col, sel ? -1 : mid);
        if (p->t[i] == ' ' && i < g.end) {
            w += g.extra + (k < g.rem);
            k++;
        }
        if (at & (A_UNDER | A_STRIKE)) {
            LONG x0 = textx + (x >> 6), ww = ((x + w) >> 6) - (x >> 6);
            LONG c = sel ? C_SELTEXT : col;
            if (at & A_UNDER)
                gfx_fill(x0, base + (f0->descent > 4 ? 2 : 1), ww, hl, c);
            if (at & A_STRIKE)
                gfx_fill(x0, base - f0->ascent * 3 / 10, ww, hl, c);
        }
        x += w;
    }
    /* 3. Schreibmarke */
    if (!doc_has_sel(D) && pi == D->caret.p && line_of(p, D->caret.o) == l)
        gfx_fill(textx + ((char_x(p, l, D->caret.o) + 32) >> 6), y, caretw, lh, C_TEXT);
}

static LONG find_para(LONG docy)
{
    LONG lo = 0, hi = D->n - 1;
    while (lo < hi) {
        LONG m = (lo + hi + 1) >> 1;
        if (D->p[m]->top - before(D->p[m]) <= docy)
            lo = m;
        else
            hi = m - 1;
    }
    return lo;
}

/* Bildschirmbereich y0..y1 der Seitenspalte komplett neu */
static void draw_area(LONG y0, LONG y1)
{
    LONG ptop = vtop + gap - scrolly, i, l;
    if (y0 < vtop) y0 = vtop;
    if (y1 > vbot) y1 = vbot;
    if (y0 >= y1)
        return;
    page_clip();
    if (ptop > y0)
        gfx_fill(pagex, y0, pagew, (ptop < y1 ? ptop : y1) - y0, C_CANVAS);
    if (ptop < y1)
        gfx_fill(pagex, ptop > y0 ? ptop : y0, pagew, y1 - (ptop > y0 ? ptop : y0), C_PAPER);
    dirty(y0, y1);
    for (i = find_para(y0 - sy(0)); i < D->n; i++) {
        Para *p = D->p[i];
        LONG lh = lineh(p);
        if (sy(p->top) >= y1)
            break;
        for (l = 0; l < p->lnl; l++) {
            LONG ly = sy(p->top + l * lh);
            if (ly + lh > y0 && ly < y1)
                draw_line(i, l);
        }
    }
}

void view_draw_scrollbar(void)
{
    LONG vh = vbot - vtop, total = gap + tmargin + doc_h + bmargin, th, ty;
    gfx_noclip();
    gfx_fill(sbx, vtop, sbw, vh, C_CANVAS);
    if (total > vh) {
        th = vh * vh / total;
        if (th < 16) th = 16;
        ty = vtop + (vh - th) * scrolly / (total - vh);
        gfx_fill(sbx + 3, ty, sbw - 6, th, C_THUMB);
    }
    gfx_flush(sbx, vtop, sbw, vh);
}

void view_draw_all(void)
{
    LONG i;
    for (i = 0; i < D->n; i++)
        if (!D->p[i]->nl)
            layout(D->p[i]);
    tops(0);
    draw_area(vtop, vbot);
    view_flush();
    view_draw_scrollbar();
}

/* ---------- Scrollen ---------- */
static LONG max_scroll(void)
{
    LONG m = gap + tmargin + doc_h + bmargin - (vbot - vtop);
    return m > 0 ? m : 0;
}

void view_scroll_to(LONG ny)
{
    LONG d, vh = vbot - vtop;
    if (ny > max_scroll()) ny = max_scroll();
    if (ny < 0) ny = 0;
    d = ny - scrolly;
    if (!d)
        return;
    view_flush();
    scrolly = ny;
    if (d >= vh || -d >= vh)
        draw_area(vtop, vbot);
    else {
        page_clip();
        gfx_scroll(pagex, vtop, pagew, vh, -d);
        if (d > 0)
            draw_area(vbot - d, vbot);
        else
            draw_area(vtop, vtop - d);
    }
    view_flush();
    view_draw_scrollbar();
}

void view_scroll_by(LONG d)
{
    view_scroll_to(scrolly + d);
}

void view_ensure_caret(void)
{
    Para *p = D->p[D->caret.p];
    LONG lh = lineh(p), l = line_of(p, D->caret.o);
    LONG y0 = sy(p->top + l * lh), y1 = y0 + lh;
    if (y0 < vtop)
        view_scroll_by(y0 - vtop - lh);
    else if (y1 > vbot)
        view_scroll_by(y1 - vbot + lh);
}

/* ---------- Aenderungen ---------- */
/* Inhalt unterhalb von oldb nach newb (Dokument-y) verschieben */
static void shift_below(LONG oldb, LONG newb)
{
    LONG d = newb - oldb, y = sy(d > 0 ? oldb : newb);
    if (!d)
        return;
    if (y < vtop) y = vtop;
    if (y < vbot && vbot - y > (d > 0 ? d : -d)) {
        page_clip();
        gfx_scroll(pagex, y, pagew, vbot - y, d);
    }
    if (d < 0)
        draw_area(vbot + d, vbot);
}

static void redraw_pos(Pos c)
{
    Para *p;
    if (c.p < 0 || c.p >= D->n)
        return;
    p = D->p[c.p];
    if (!p->nl)
        return;
    draw_line(c.p, line_of(p, c.o > p->len ? p->len : c.o));
}

/* alle Zeilen zwischen zwei Positionen */
static void redraw_between(Pos a, Pos b)
{
    LONG i, l;
    if (pos_cmp(a, b) > 0) { Pos t = a; a = b; b = t; }
    if (a.p >= D->n) return;
    if (b.p >= D->n) { b.p = D->n - 1; b.o = D->p[b.p]->len; }
    for (i = a.p; i <= b.p; i++) {
        Para *p = D->p[i];
        LONG l0 = i == a.p ? line_of(p, a.o) : 0, l1 = i == b.p ? line_of(p, b.o) : p->lnl - 1;
        if (sy(p->top) >= vbot)
            break;
        for (l = l0; l <= l1; l++)
            draw_line(i, l);
    }
}

void view_caret_moved(Pos oc, Pos oa)
{
    Pos lo = oc, hi = oc;
    Pos v[3];
    int i;
    v[0] = oa; v[1] = D->caret; v[2] = D->anchor;
    if (pos_cmp(oc, oa) == 0 && !doc_has_sel(D)) {
        redraw_pos(oc);
        redraw_pos(D->caret);
    } else {
        for (i = 0; i < 3; i++) {
            if (pos_cmp(v[i], lo) < 0) lo = v[i];
            if (pos_cmp(v[i], hi) > 0) hi = v[i];
        }
        redraw_between(lo, hi);
    }
    if (keep_goal)
        keep_goal = FALSE;
    else
        goalx = -1;
}

static LONG ols[512];

void view_changed(Pos oc, Pos oa)
{
    Change c = D->chg;
    LONG oldb, i, l;
    if (c.inplace) {
        Para *p = D->p[c.p0];
        LONG oldnl = p->lnl, ocl = oc.p == c.p0 && oldnl ? 0 : -1;
        if (oldnl && oldnl < 511) {
            memcpy(ols, p->ls, (oldnl + 1) * sizeof(LONG));
            if (ocl == 0)
                for (ocl = oldnl - 1; ocl > 0 && oc.o < ols[ocl]; ocl--)
                    ;
            oldb = bottom(c.p0);
            layout(p);
            if (p->lnl == oldnl) {
                LONG ncl = line_of(p, D->caret.o);
                for (l = 0; l < p->lnl; l++) {
                    LONG a = ols[l] > c.pos ? ols[l] + c.delta : ols[l];
                    LONG b = ols[l + 1] > c.pos ? ols[l + 1] + c.delta : ols[l + 1];
                    if (a != p->ls[l] || b != p->ls[l + 1] || (ols[l] <= c.pos && c.pos <= ols[l + 1]) ||
                        l == ocl || l == ncl)
                        draw_line(c.p0, l);
                }
                goto done;
            }
            /* Zeilenzahl geaendert: wie unten, ab Zeile davor */
            tops(c.p0);
            shift_below(oldb, bottom(c.p0));
            l = ocl > 0 ? ocl - 1 : 0;
            draw_area(sy(p->top + l * lineh(p)), sy(bottom(c.p0)));
            goto done;
        }
        p->nl = 0;
    }
    if (c.p0 + c.n_new < D->n) {
        Para *nx = D->p[c.p0 + c.n_new];
        oldb = nx->top - before(nx);
    } else
        oldb = doc_h;
    for (i = c.p0; i < c.p0 + c.n_new; i++)
        layout(D->p[i]);
    tops(c.p0);
    i = c.p0 + c.n_new - 1;
    if (i >= D->n) i = D->n - 1;
    shift_below(oldb, bottom(i));
    draw_area(sy(c.p0 ? bottom(c.p0 - 1) : -tmargin), sy(bottom(i)));
    if (pos_cmp(oc, oa))
        redraw_between(oc, oa);     /* alte Auswahl ausserhalb des Bereichs */
    else
        redraw_pos(oc);
done:
    goalx = -1;
}

/* ---------- Treffer und Bewegung ---------- */
static LONG offset_at(Para *p, LONG l, LONG x)
{
    LG g;
    LONG i, x64 = (x - textx) << 6, cur, k = 0;
    line_geom(p, l, &g);
    cur = g.x0;
    for (i = p->ls[l]; i < p->ls[l + 1]; i++) {
        LONG a = cadv(p, i);
        if (p->t[i] == ' ' && i < g.end) {
            a += g.extra + (k < g.rem);
            k++;
        }
        if (cur + a / 2 > x64)
            return i;
        cur += a;
    }
    if (l < p->lnl - 1 && i > p->ls[l])     /* nicht hinter das umbrechende Leerzeichen */
        return i - 1;
    return i;
}

Pos view_hit(LONG x, LONG y)
{
    LONG docy = y - sy(0), l;
    Pos r;
    Para *p;
    r.p = find_para(docy);
    p = D->p[r.p];
    l = (docy - p->top) / lineh(p);
    if (docy < p->top) l = 0;
    if (l >= p->lnl) l = p->lnl - 1;
    if (l < 0) l = 0;
    r.o = offset_at(p, l, x);
    return r;
}

static BOOL wordch(wch c)
{
    return c > ' ' && !strchr(".,;:!?()[]\"'", c < 128 ? (int)c : 'a');
}

void view_word_at(Pos c, Pos *a, Pos *b)
{
    Para *p = D->p[c.p];
    LONG s = c.o, e = c.o;
    while (s > 0 && wordch(p->t[s - 1])) s--;
    while (e < p->len && wordch(p->t[e])) e++;
    while (e < p->len && p->t[e] == ' ') e++;      /* wie Word: Leerzeichen danach */
    a->p = b->p = c.p;
    a->o = s;
    b->o = e;
}

Pos view_move(LONG dir)
{
    Pos c = D->caret;
    Para *p = D->p[c.p];
    LONG l = line_of(p, c.o);
    switch (dir) {
    case MV_LEFT:
        if (c.o > 0) c.o--;
        else if (c.p > 0) { c.p--; c.o = D->p[c.p]->len; }
        break;
    case MV_RIGHT:
        if (c.o < p->len) c.o++;
        else if (c.p < D->n - 1) { c.p++; c.o = 0; }
        break;
    case MV_WORDLEFT:
        if (c.o == 0 && c.p > 0) { c.p--; c.o = D->p[c.p]->len; break; }
        while (c.o > 0 && p->t[c.o - 1] == ' ') c.o--;
        while (c.o > 0 && p->t[c.o - 1] != ' ') c.o--;
        break;
    case MV_WORDRIGHT:
        if (c.o == p->len && c.p < D->n - 1) { c.p++; c.o = 0; break; }
        while (c.o < p->len && p->t[c.o] != ' ') c.o++;
        while (c.o < p->len && p->t[c.o] == ' ') c.o++;
        break;
    case MV_HOME:
        c.o = p->ls[l];
        break;
    case MV_END:
        c.o = p->ls[l + 1];
        if (l < p->lnl - 1 && c.o > p->ls[l]) c.o--;
        break;
    case MV_TOP:
        c.p = c.o = 0;
        break;
    case MV_BOTTOM:
        c.p = D->n - 1;
        c.o = D->p[c.p]->len;
        break;
    case MV_UP:
    case MV_DOWN:
    case MV_PGUP:
    case MV_PGDN: {
        LONG n = dir == MV_UP || dir == MV_DOWN ? 1 : (vbot - vtop) / lineh(p) - 1;
        LONG keep = goalx;
        if (goalx < 0)
            goalx = textx + (char_x(p, l, c.o) >> 6);
        while (n-- > 0) {
            if (dir == MV_UP || dir == MV_PGUP) {
                if (--l < 0) {
                    if (c.p == 0) { l = 0; break; }
                    p = D->p[--c.p];
                    l = p->lnl - 1;
                }
            } else if (++l >= p->lnl) {
                if (c.p == D->n - 1) { l = p->lnl - 1; break; }
                p = D->p[++c.p];
                l = 0;
            }
        }
        c.o = offset_at(p, l, goalx);
        keep_goal = TRUE;           /* Spalte fuer weitere Auf/Ab merken */
        (void)keep;
        return c;
    }
    }
    return c;
}

/* ---------- Geometrie, Fonts, Rollbalken ---------- */
void view_setup(LONG top, LONG bot)
{
    BOOL ecs = gfx_mode == GFX_ECS;
    hl = ecs ? 2 : 1;
    caretw = ecs ? 2 : 1;
    sbw = ecs ? 12 : 16;
    sbx = SW - sbw;
    vtop = top;
    vbot = bot;
    pagew = ecs ? SW - 80 : (SW - 80 < 816 ? SW - 80 : 816);
    pagex = (SW - sbw - pagew) / 2;
    textx = pagex + pagew * 25 / 210;
    textw = pagew - 2 * (textx - pagex);
    gap = ecs ? 6 : 14;
    tmargin = ecs ? 36 : 72;
    bmargin = ecs ? 36 : 72;
    scrolly = 0;
}

void view_fonts_flush(void)
{
    LONG s, a, i;
    for (s = 0; s < ST_NUM; s++)
        for (a = 0; a < 4; a++)
            if (sf[s][a]) {
                for (i = 0; i < a; i++)
                    if (sf[s][i] == sf[s][a])
                        break;
                if (i == a)
                    font_flush(sf[s][a]);
            }
    for (i = 0; i < D->n; i++)
        D->p[i]->nl = 0;
}

void view_fonts_free(void)
{
    LONG s, a, i;
    for (s = 0; s < ST_NUM; s++)
        for (a = 0; a < 4; a++)
            if (sf[s][a]) {
                for (i = 0; i < a; i++)
                    if (sf[s][i] == sf[s][a])
                        break;
                if (i == a)
                    font_free(sf[s][a]);
            }
    memset(sf, 0, sizeof(sf));
}

LONG view_scrollbar_hit(LONG y)
{
    LONG vh = vbot - vtop, total = gap + tmargin + doc_h + bmargin, th, ty;
    if (total <= vh)
        return 0;
    th = vh * vh / total;
    if (th < 16) th = 16;
    ty = vtop + (vh - th) * scrolly / (total - vh);
    return y < ty ? -1 : y >= ty + th ? 1 : 0;
}

LONG view_thumb_drag(LONG dys)
{
    LONG vh = vbot - vtop, total = gap + tmargin + doc_h + bmargin, th;
    if (total <= vh)
        return 0;
    th = vh * vh / total;
    if (th < 16) th = 16;
    return vh - th > 0 ? dys * (total - vh) / (vh - th) : 0;
}
