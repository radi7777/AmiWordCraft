/*
 * ui.c - Ribbon, Titel- und Statusleiste, Menues, Befehle
 *
 * Jede Aktion ist ein Befehl mit der Kennung aus WordCraft (format.bold,
 * edit.undo, ...). Ribbon, Tasten und Menues rufen dieselben Befehle auf.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <intuition/intuition.h>
#include <libraries/gadtools.h>
#include <libraries/locale.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>
#include <proto/locale.h>
#include <proto/dos.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "awc.h"
#include "doc.h"
#include "view.h"
#include "ui.h"
#include "i18n_tab.h"

/* ---------- Sprache ---------- */
static BOOL lang_de;

void ui_set_lang(LONG de)
{
    if (de < 0) {
        struct Library *LocaleBase = OpenLibrary("locale.library", 38);
        de = 0;
        if (LocaleBase) {
            struct Locale *l = OpenLocale(NULL);
            if (l) {
                STRPTR pl = l->loc_PrefLanguages[0];
                de = pl && !strnicmp(pl, "deutsch", 7);
                CloseLocale(l);
            }
            CloseLibrary(LocaleBase);
        }
    }
    lang_de = de;
}

const char *T(const char *s)
{
    LONG lo = 0, hi = TR_N - 1;
    if (!lang_de)
        return s;
    while (lo <= hi) {
        LONG m = (lo + hi) >> 1, c = strcmp(s, tr_en[m]);
        if (!c)
            return tr_de[m] ? tr_de[m] : s;
        if (c < 0) hi = m - 1; else lo = m + 1;
    }
    return s;
}

/* "{name}" durch Zahl ersetzen */
static void fmt1(char *out, const char *pat, const char *name, LONG v)
{
    const char *p = strstr(pat, name);
    LONG n = p ? p - pat : (LONG)strlen(pat);
    memcpy(out, pat, n);
    out[n] = 0;
    if (p) {
        sprintf(out + n, "%ld%s", (long)v, p + strlen(name));
    }
}

/* ---------- Masse ---------- */
static Font *fui, *fuib, *fuii;
static LONG y_tabs, y_rib, y_rib1, y_ruler, y_stat, gapx;
char ui_file[256];
ULONG ui_t_last, ui_t_sum, ui_t_max, ui_t_n;

BOOL ui_setup(void)
{
    BOOL ecs = gfx_mode == GFX_ECS;
    LONG px = ecs ? 12 : SH >= 1000 ? 15 : 14;
    fui = font_load("PROGDIR:fonts/SourceSans3-Regular.ttf", px);
    fuib = font_load("PROGDIR:fonts/SourceSans3-Semibold.ttf", px);
    fuii = font_load("PROGDIR:fonts/SourceSans3-It.ttf", px);
    if (!fui || !fuib)
        return FALSE;
    if (!fuii)
        fuii = fui;
    gapx = ecs ? 8 : 14;
    y_tabs = fui->lineh + (ecs ? 6 : 14);
    y_rib = y_tabs + fui->lineh + (ecs ? 6 : 10);
    y_rib1 = y_rib + 3 * fui->lineh + (ecs ? 14 : 24);
    y_ruler = y_rib1 + (ecs ? 4 : 8);
    y_stat = SH - fui->lineh - (ecs ? 6 : 12);
    view_setup(y_ruler + fui->lineh + 2, y_stat);
    return TRUE;
}

void ui_free(void)
{
    if (fuii && fuii != fui) font_free(fuii);
    font_free(fui);
    font_free(fuib);
    fui = fuib = fuii = NULL;
}

void ui_fonts_flush(void)
{
    font_flush(fui);
    font_flush(fuib);
    if (fuii != fui)
        font_flush(fuii);
}

/* ---------- Knoepfe ---------- */
typedef struct Btn { WORD x, y, w, h; const char *cmd; } Btn;
static Btn btn[48];
static LONG nbtn;

static void add_btn(LONG x, LONG y, LONG w, LONG h, const char *cmd)
{
    if (nbtn < 48) {
        btn[nbtn].x = x; btn[nbtn].y = y; btn[nbtn].w = w; btn[nbtn].h = h;
        btn[nbtn].cmd = cmd;
        nbtn++;
    }
}

/* Zustand, der im Ribbon angezeigt wird */
typedef struct State { UWORD attr; UBYTE style, align, list, size; ULONG color; } State;
static State shown;
static ULONG last_color = 0x01C00000;   /* Schriftfarbe-Knopf: zuletzt gewaehlt (Rot wie Word) */

static LONG char_pt(LONG style, UWORD a)
{
    const Fmt *f = fmt_get(a);
    return f->size ? f->size : doc_style_pt(style);
}

static void cur_state(State *s)
{
    Pos a, b;
    LONG i, j, sz = -1;
    UWORD all = A_BOLD | A_ITALIC | A_UNDER | A_STRIKE;
    Para *p = D->p[D->caret.p];
    memset(s, 0, sizeof(*s));
    s->style = p->style;
    s->align = p->align;
    s->list = p->list;
    if (!doc_has_sel(D)) {
        UWORD at = doc_attr_at_caret(D);
        s->attr = fmt_get(at)->flags & all;
        s->size = char_pt(p->style, at);
        s->color = fmt_get(at)->color;
        return;
    }
    doc_sel(D, &a, &b);
    s->color = a.o < D->p[a.p]->len ? fmt_get(D->p[a.p]->a[a.o])->color : 0;
    for (i = a.p; i <= b.p; i++)
        for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : D->p[i]->len); j++) {
            LONG pt = char_pt(D->p[i]->style, D->p[i]->a[j]);
            all &= fmt_get(D->p[i]->a[j])->flags;
            sz = sz < 0 || sz == pt ? pt : 0;
        }
    s->attr = all;
    s->size = sz < 0 ? char_pt(p->style, doc_attr_at_caret(D)) : sz;
}

static void hline(LONG x, LONG y, LONG w, LONG col) { gfx_fill(x, y, w, hl, col); }
static void vline(LONG x, LONG y, LONG h, LONG col) { gfx_fill(x, y, 1, h, col); }
static void rfill(LONG x, LONG y, LONG w, LONG h, LONG c);

/* Listen-/Einzugssymbole 16x12: 0 Aufzaehlung, 1 Nummerierung, 2 Einzug -, 3 Einzug + */
static void list_icon(LONG x, LONG y, LONG kind)
{
    LONG i, k;
    for (i = 0; i < 3; i++) {
        LONG yy = y + i * 5;
        if (kind == 0)
            rfill(x, yy, 2, 2, C_UITEXT);
        else if (kind == 1)
            rfill(x + 1, yy - 1, 1, 4, C_UITEXT);
        rfill(x + (kind < 2 ? 5 : 6), yy, kind < 2 ? 11 : 10, 2, C_UITEXT);
    }
    if (kind >= 2)
        for (k = 0; k < 3; k++)
            rfill(kind == 3 ? x + k : x + 2 - k, y + 2 + k, 1, 7 - 2 * k, C_ACCENT);
}

static void align_icon(LONG x, LONG y, LONG kind)
{
    static const UBYTE wl[4] = { 14, 10, 14, 8 };
    LONG i;
    for (i = 0; i < 4; i++) {
        LONG w = kind == AL_JUSTIFY ? 14 : wl[i];
        LONG xx = kind == AL_CENTER ? x + (14 - w) / 2 : kind == AL_RIGHT ? x + 14 - w : x;
        rfill(xx, y + i * 4, w, 2, C_UITEXT);
    }
}

/* Teilweises Neuzeichnen des Ribbons: rd = zeichnen, sonst nur messen */
static BOOL rd, rfull;
static LONG rx0, rx1;

static void rmark(LONG x0, LONG x1)
{
    if (x0 < rx0) rx0 = x0;
    if (x1 > rx1) rx1 = x1;
}

static void rfill(LONG x, LONG y, LONG w, LONG h, LONG c)
{
    if (rd) {
        gfx_fill(x, y, w, h, c);
        rmark(x, x + w);
    }
}

static LONG rtext(Font *f, LONG x, LONG y, const char *s, LONG c, LONG m)
{
    LONG e;
    if (!rd)
        return x + font_textw(f, s);
    e = font_text(f, x, y, s, c, m);
    rmark(x, e);
    return e;
}

static void radd(LONG x, LONG y, LONG w, LONG h, const char *cmd)
{
    if (rfull)
        add_btn(x, y, w, h, cmd);
}

/* Textknopf; on = aktiv hinterlegt */
static LONG text_btn(Font *f, LONG x, LONG y, const char *s, const char *cmd, BOOL on, BOOL dis)
{
    LONG w = font_textw(f, s) + 8, h = fui->lineh + 2;
    if (on)
        rfill(x, y, w, h, C_BTNON);
    rtext(f, x + 4, y + 1, s, dis ? C_UIDIM : C_UITEXT, on ? C_CHROME : -1);
    if (cmd && !dis)
        radd(x, y, w, h, cmd);
    return x + w;
}

static const char *const tabs[] = { N_("File"), N_("Home"), N_("Insert"), N_("Draw"), N_("Design"),
    N_("Layout"), N_("References"), N_("Mailings"), N_("Review"), N_("View"), N_("Help") };

static void draw_title(void)
{
    char buf[300];
    const char *name = ui_file[0] ? (const char *)FilePart((STRPTR)ui_file) : T("Document1");
    LONG u = fui->lineh, w = gfx_mode == GFX_ECS ? 150 : 300;
    sprintf(buf, "%s%s - AmiWordCraft", name, D->modified ? " *" : "");
    gfx_noclip();
    gfx_fill(0, 0, SW, y_tabs, C_CHROME);
    font_text(fuib, (SW - font_textw(fuib, buf)) / 2, (y_tabs - u) / 2, buf, C_UITEXT, -1);
    gfx_fill(SW - w - gapx, 3, w, y_tabs - 6, C_FIELD);
    font_text(fui, SW - w - gapx + 8, (y_tabs - u) / 2, T("Search"), C_UIDIM, C_CHROME);
}

void ui_title(void)
{
    draw_title();
    gfx_flush(0, 0, SW, y_tabs);
}

static LONG size_x, size_y, color_x, color_y;     /* Klapplisten-Anker */

/* Gruppen: Bit 0 Zwischenablage, 1 Schriftart, 2 Absatz, 3 Formatvorlagen, 4 Bearbeitung */
#define RB_ALL 0xFF
static LONG gxs[6];

static void draw_ribbon(LONG mask)
{
    static const struct { const char *n; UBYTE st; const char *cmd; } gal[] = {
        { N_("Normal"), ST_NORMAL, "para.normal" },
        { N_("No Spacing"), ST_NOSPACING, "para.noSpacing" },
        { N_("Heading 1"), ST_HEAD1, "para.heading1" },
        { N_("Heading 2"), ST_HEAD2, "para.heading2" },
        { N_("Title"), ST_TITLE, "para.title" },
    };
    static const char *const acmd[4] = { "para.alignLeft", "para.alignCenter", "para.alignRight", "para.justify" };
    LONG u = fui->lineh, x, i, gx, r1, r2, rl, w, gw, gi;
    BOOL ecs = gfx_mode == GFX_ECS;
    State st;
    char nb[8];

    cur_state(&st);
    shown = st;
    rfull = mask == RB_ALL;
    rx0 = SW;
    rx1 = 0;
    if (rfull)
        nbtn = 0;
    gfx_noclip();
    /* Tabs */
    if (rfull)
        gfx_fill(0, y_tabs, SW, y_rib - y_tabs, C_CHROME);
    x = gapx;
    for (i = 0; i < 11 && rfull; i++) {
        const char *t = T(tabs[i]);
        LONG tw = font_textw(i == 1 ? fuib : fui, t);
        if (x + tw > SW - gapx)
            break;
        font_text(i == 1 ? fuib : fui, x, y_tabs + 2, t, i == 1 ? C_ACCENT : C_UITEXT, -1);
        if (i == 1)
            gfx_fill(x, y_tabs + 3 + u, tw, ecs ? 2 : 3, C_ACCENT);
        x += tw + gapx * (ecs ? 1 : 2) + (ecs ? 2 : 0);
    }

    if (rfull)
        gfx_fill(0, y_rib, SW, y_rib1 - y_rib, C_CHROME);
    r1 = y_rib + 3;
    r2 = r1 + u + 5;
    rl = y_rib1 - u - 3;
    gx = x = gapx;
    gi = 0;
#define GROUP_BEGIN() do { \
        rd = rfull || (mask & (1 << gi)); \
        if (!rfull && rd && gxs[gi + 1] > gxs[gi]) \
            rfill(gxs[gi], r1 - 1, gxs[gi + 1] - 2 * gapx - gxs[gi], rl - r1 + 1, C_CHROME); \
        gxs[gi] = x; } while (0)
#define GROUP_END(name) do { \
        const char *gn_ = T(name); LONG lw_ = font_textw(fui, gn_); \
        if (x - gx < lw_) x = gx + lw_; \
        rd = rfull; \
        rtext(fui, gx + (x - gx - lw_) / 2, rl, gn_, C_UIDIM, -1); \
        x += gapx; if (rfull) vline(x, y_rib + 4, y_rib1 - y_rib - 8, C_SEP); \
        gx = x += gapx; gi++; gxs[gi] = x; } while (0)

    /* Zwischenablage */
    GROUP_BEGIN();
    w = text_btn(fui, x, r1 + u / 2, T("Paste"), "edit.paste", FALSE, FALSE);
    gw = text_btn(fui, w + 2, r1, T("Cut"), "edit.cut", FALSE, !doc_has_sel(D));
    i = text_btn(fui, w + 2, r2, T("Copy"), "edit.copy", FALSE, !doc_has_sel(D));
    x = gw > i ? gw : i;
    GROUP_END(N_("Clipboard"));

    /* Schriftart */
    GROUP_BEGIN();
    w = ecs ? 96 : 150;
    rfill(x, r1, w, u + 2, C_FIELD);
    rtext(fui, x + 4, r1 + 1, "Source Sans 3", C_UITEXT, C_CHROME);
    rfill(x + w + 4, r1, 26, u + 2, C_FIELD);
    if (st.size)
        sprintf(nb, "%ld", (long)st.size);
    else
        nb[0] = 0;
    rtext(fui, x + w + 8, r1 + 1, nb, C_UITEXT, C_CHROME);
    radd(x + w + 4, r1, 26, u + 2, "format.size");
    i = text_btn(fui, x + w + 32, r1 - 1, "A+", "format.growFont", FALSE, FALSE);
    i = text_btn(fui, i, r1 - 1, "A-", "format.shrinkFont", FALSE, FALSE);
    size_x = x + w + 4;
    size_y = r1 + u + 2;
    i = text_btn(fuib, x, r2, "B", "format.bold", (st.attr & A_BOLD) != 0, FALSE);
    i = text_btn(fuii, i + 2, r2, "I", "format.italic", (st.attr & A_ITALIC) != 0, FALSE);
    gw = text_btn(fui, i + 2, r2, "U", "format.underline", (st.attr & A_UNDER) != 0, FALSE);
    rfill(i + 6, r2 + u - 1, gw - i - 8, hl, C_UITEXT);
    i = gw;
    gw = text_btn(fui, i + 2, r2, "ab", "format.strikethrough", (st.attr & A_STRIKE) != 0, FALSE);
    rfill(i + 6, r2 + u / 2 + 1, gw - i - 8, hl, C_UITEXT);
    /* Schriftfarbe: "A" mit Farbbalken, daneben Pfeil fuer die Palette */
    i = gw + 4;
    gw = text_btn(fuib, i, r2, "A", "format.color", FALSE, FALSE);
    rfill(i + 3, r2 + u - 2, gw - i - 6, 3, GFX_RGB(last_color & 0xFFFFFF));
    rfill(gw + 1, r2 + u / 2 - 1, 5, 1, C_UITEXT);
    rfill(gw + 2, r2 + u / 2, 3, 1, C_UITEXT);
    rfill(gw + 3, r2 + u / 2 + 1, 1, 1, C_UITEXT);
    radd(gw, r2, 8, u + 2, "format.colorPicker");
    color_x = i;
    color_y = r2 + u + 2;
    gw += 8;
    x = x + w + 30 > gw ? x + w + 30 : gw;
    if (x < size_x + 26 + 2 * font_textw(fui, "A+") + 20)
        x = size_x + 26 + 2 * font_textw(fui, "A+") + 20;
    GROUP_END(N_("Font"));

    /* Absatz */
    GROUP_BEGIN();
    {
        static const char *const lcmd[4] = { "para.bullets", "para.numbering", "para.outdent", "para.indent" };
        for (i = 0; i < 4; i++) {
            LONG bx = x + i * 22;
            if (i < 2 && st.list == (i == 0 ? LI_BULLET : LI_NUMBER))
                rfill(bx - 3, r1 - 1, 22, u + 2, C_BTNON);
            list_icon(bx, r1 + (u - 12) / 2 + 1, i);
            radd(bx - 3, r1 - 1, 22, u + 2, lcmd[i]);
        }
    }
    for (i = 0; i < 4; i++) {
        LONG bx = x + i * 22;
        if (st.align == i)
            rfill(bx - 3, r2 - 1, 20, u + 2, C_BTNON);
        align_icon(bx, r2 + 2, i);
        radd(bx - 3, r2 - 1, 20, u + 2, acmd[i]);
    }
    x += 4 * 22 - 6;
    GROUP_END(N_("Paragraph"));

    /* Formatvorlagen */
    GROUP_BEGIN();
    {
        LONG bw = ecs ? 66 : 100, bh = rl - r1 - 3;
        for (i = 0; i < 5; i++) {
            LONG bx = x + i * (bw + 4);
            const char *n = T(gal[i].n);
            Font *pf = gal[i].st == ST_HEAD1 || gal[i].st == ST_HEAD2 ? fuib : fui;
            if (bx + bw > SW - 6 * gapx - (ecs ? 60 : 90))
                break;
            if (rd) {
                rfill(bx, r1, bw, bh, C_FIELD);
                if (gal[i].st == st.style) {
                    hline(bx, r1, bw, C_ACCENT);
                    hline(bx, r1 + bh - hl, bw, C_ACCENT);
                    gfx_fill(bx, r1, 2, bh, C_ACCENT);
                    gfx_fill(bx + bw - 2, r1, 2, bh, C_ACCENT);
                }
                gfx_clip(bx + 2, r1, bx + bw - 2, r1 + bh);
                font_text(pf, bx + 4, r1 + 3, gal[i].st == ST_TITLE ? "AaBb" : "AaBbCcDd",
                          gal[i].st == ST_HEAD1 || gal[i].st == ST_HEAD2 ? C_HEADING : C_UITEXT,
                          gal[i].st == ST_HEAD1 || gal[i].st == ST_HEAD2 ? -1 : C_CHROME);
                font_text(fui, bx + (bw - font_textw(fui, n)) / 2, r1 + bh - u - 2, n, C_UITEXT, C_CHROME);
                gfx_noclip();
            }
            radd(bx, r1, bw, bh, gal[i].cmd);
        }
        x += i * (bw + 4) - 4;
    }
    GROUP_END(N_("Styles"));

    /* Bearbeitung */
    GROUP_BEGIN();
    if (x + 50 < SW) {
        gw = text_btn(fui, x, r1, T("Find"), NULL, FALSE, TRUE);
        i = text_btn(fui, x, r2, T("Select All"), "select.all", FALSE, FALSE);
        x = gw > i ? gw : i;
        GROUP_END(N_("Editing"));
    }
#undef GROUP_END
#undef GROUP_BEGIN
    if (rfull)
        hline(0, y_rib1 - hl, SW, C_SEP);
    rd = TRUE;
}

static void draw_ruler(void)
{
    LONG rh = fui->lineh, cm, m = textx - pagex;
    gfx_noclip();
    gfx_fill(0, y_rib1, SW, vtop - y_rib1, C_CANVAS);
    gfx_fill(pagex, y_ruler, pagew, rh, C_CHROME);
    gfx_fill(textx, y_ruler, textw, rh, C_FIELD);
    for (cm = 1; cm * pagew / 21 < pagew; cm++) {
        LONG tx = pagex + cm * pagew / 21, hx = tx - pagew / 42;
        char nb[12];
        vline(hx, y_ruler + rh / 2 - 1, 3, C_UIDIM);
        if (tx - pagex > m && tx < textx + textw) {
            sprintf(nb, "%ld", (long)(cm - (m * 21 + pagew / 2) / pagew));
            if (nb[0] != '0' && nb[0] != '-')
                font_text(fui, tx - font_textw(fui, nb) / 2, y_ruler, nb, C_UIDIM, C_CHROME);
        } else
            vline(tx, y_ruler + rh / 2 - 2, 5, C_UIDIM);
    }
}

void ui_status(void)
{
    char buf[200], a[80], b[80];
    LONG u = fui->lineh, y = y_stat + hl + (SH - y_stat - hl - u) / 2;
    LONG pg, npg;
    gfx_noclip();
    gfx_fill(0, y_stat, SW, SH - y_stat, C_STATUS);
    hline(0, y_stat, SW, C_SEP);
    view_page(&pg, &npg);
    fmt1(a, T("Page {page} of {pages}"), "{page}", pg);
    fmt1(b, a, "{pages}", npg);
    fmt1(a, T("{count} words"), "{count}", doc_words(D));
    sprintf(buf, "%s    %s    %s", b, a, lang_de ? "Deutsch (Deutschland)" : "English (United States)");
    font_text(fui, 10, y, buf, C_UIDIM, -1);
    if (ui_t_n)
        sprintf(buf, "%ld.%ld ms  (%ld.%ld / %ld.%ld)   %s %ldx%ld",
                (long)(ui_t_last / 1000), (long)(ui_t_last / 100 % 10),
                (long)(ui_t_sum / ui_t_n / 1000), (long)(ui_t_sum / ui_t_n / 100 % 10),
                (long)(ui_t_max / 1000), (long)(ui_t_max / 100 % 10),
                gfx_name(), (long)SW, (long)SH);
    else
        sprintf(buf, "%s %ldx%ld", gfx_name(), (long)SW, (long)SH);
    font_text(fui, SW - font_textw(fui, buf) - 10, y, buf, C_UIDIM, -1);
    gfx_flush(0, y_stat, SW, SH - y_stat);
}

void ui_draw_all(void)
{
    gfx_noclip();
    gfx_fill(0, 0, SW, SH, C_CANVAS);
    draw_title();
    draw_ribbon(RB_ALL);
    draw_ruler();
    gfx_flush(0, 0, SW, vtop);
    view_draw_all();
    ui_status();
    gfx_noclip();
    gfx_flush(0, vtop, pagex, vbot - vtop);                 /* Arbeitsflaeche neben der Seite */
    gfx_flush(pagex + pagew + 2, vtop, sbx - pagex - pagew - 2, vbot - vtop);
}

/* Ribbon nur neu, wenn sich der angezeigte Zustand geaendert hat */
static BOOL last_sel;
void ui_update(void)
{
    State st;
    BOOL sel = doc_has_sel(D);
    LONG mask = 0;
    cur_state(&st);
    if (sel != last_sel) mask |= 1 | 2;     /* Ausschneiden/Kopieren, Schriftknoepfe */
    if (st.attr != shown.attr || st.size != shown.size || st.color != shown.color) mask |= 2;
    if (st.style != shown.style) mask |= 2 | 8;
    if (st.align != shown.align || st.list != shown.list) mask |= 4;
    last_sel = sel;
    if (mask) {
        draw_ribbon(mask);
        if (rx1 > rx0)
            gfx_flush(rx0, y_rib, rx1 - rx0, y_rib1 - y_rib);
    }
}

const char *ui_btn_at(LONG x, LONG y)
{
    LONG i;
    for (i = 0; i < nbtn; i++)
        if (x >= btn[i].x && x < btn[i].x + btn[i].w && y >= btn[i].y && y < btn[i].y + btn[i].h)
            return btn[i].cmd;
    return NULL;
}

/* ---------- Befehle ---------- */
static void after_edit(Pos oc, Pos oa, BOOL ok)
{
    if (ok)
        view_changed(oc, oa);
    view_ensure_caret();
    view_flush();
    ui_update();
}

static void edit(int (*op)(Doc *))
{
    Pos oc = D->caret, oa = D->anchor;
    BOOL was = D->modified;
    after_edit(oc, oa, op(D));
    if (was != D->modified)
        ui_title();
}

void ui_type(UWORD c)
{
    Pos oc = D->caret, oa = D->anchor;
    BOOL was = D->modified;
    after_edit(oc, oa, doc_type(D, c));
    if (c == ' ') {                 /* Autoformat: "* " / "1. " am Absatzanfang */
        oc = D->caret;
        oa = D->anchor;
        if (doc_autolist(D))
            after_edit(oc, oa, TRUE);
    }
    if (!was)
        ui_title();
}

/* Tab: in Listen am Absatzanfang (oder ueber mehrere Absaetze) die Ebene,
   sonst ein Tabulatorzeichen */
void ui_tab(BOOL shift)
{
    Pos oc = D->caret, oa = D->anchor, a, b;
    doc_sel(D, &a, &b);
    if (D->p[a.p]->list && (a.p != b.p || a.o == 0)) {
        after_edit(oc, oa, doc_list_level(D, shift ? -1 : 1));
        return;
    }
    if (!shift)
        ui_type('\t');
}

void ui_key_edit(LONG what)
{
    switch (what) {
    case 0: edit(doc_backspace); break;
    case 1: edit(doc_delete); break;
    case 2: edit(doc_enter); break;
    }
}

void ui_move(LONG dir, BOOL extend)
{
    Pos oc = D->caret, oa = D->anchor, n = view_move(dir);
    if (!extend && doc_has_sel(D) && (dir == MV_LEFT || dir == MV_RIGHT)) {
        Pos a, b;
        doc_sel(D, &a, &b);         /* Auswahl aufheben: an ihren Rand */
        n = dir == MV_LEFT ? a : b;
    }
    doc_set_caret(D, n, extend);
    view_caret_moved(oc, oa);
    view_ensure_caret();
    view_flush();
    ui_update();
}

void ui_set_sel(Pos a, Pos c)
{
    Pos oc = D->caret, oa = D->anchor;
    doc_set_caret(D, a, FALSE);
    doc_set_caret(D, c, TRUE);
    view_caret_moved(oc, oa);
    view_flush();
    ui_update();
}

static void toggle(UWORD f)
{
    Pos oc = D->caret, oa = D->anchor;
    after_edit(oc, oa, doc_toggle_attr(D, f));
}

static int st_normal(Doc *d)   { return doc_set_style(d, ST_NORMAL); }
static int st_nosp(Doc *d)     { return doc_set_style(d, ST_NOSPACING); }
static int st_h1(Doc *d)       { return doc_set_style(d, ST_HEAD1); }
static int st_h2(Doc *d)       { return doc_set_style(d, ST_HEAD2); }
static int st_title(Doc *d)    { return doc_set_style(d, ST_TITLE); }
static int al_l(Doc *d)        { return doc_set_align(d, AL_LEFT); }
static int al_c(Doc *d)        { return doc_set_align(d, AL_CENTER); }
static int al_r(Doc *d)        { return doc_set_align(d, AL_RIGHT); }
static int al_j(Doc *d)        { return doc_set_align(d, AL_JUSTIFY); }

/* Zwischenablage: Text ins System, Formatierung intern merken */
static Frag *iclip;
static UBYTE *iclip_txt;
static LONG iclip_len;

static void copy_sel(void)
{
    Pos a, b;
    if (!doc_has_sel(D))
        return;
    doc_sel(D, &a, &b);
    frag_free(iclip);
    free(iclip_txt);
    iclip = frag_copy(D, a, b);
    iclip_txt = iclip ? frag_to_bytes(iclip, ENC_LATIN1, (int32_t *)&iclip_len) : NULL;
    if (iclip_txt)
        clip_write(iclip_txt, iclip_len);
}

static void cmd_copy(void) { copy_sel(); }
static void cmd_cut(void)  { if (doc_has_sel(D)) { copy_sel(); edit(doc_delete_sel); } }

static void cmd_paste(void)
{
    LONG len;
    UBYTE *s = clip_read(&len);
    Frag *f = NULL;
    BOOL own = FALSE;
    Pos oc = D->caret, oa = D->anchor;
    if (s && iclip && len == iclip_len && !memcmp(s, iclip_txt, len)) {
        f = iclip;                  /* unsere eigene Kopie: mit Formatierung */
        own = TRUE;
    } else if (s)
        f = frag_from_bytes(s, len, ENC_AUTO, NULL);
    else if (iclip)
        f = iclip, own = TRUE;
    if (f)
        after_edit(oc, oa, doc_insert_frag(D, f));
    if (!own)
        frag_free(f);
    free(s);
    ui_title();
}

static void cmd_undo(void) { edit(doc_undo); }
static void cmd_redo(void) { edit(doc_redo); }

static void cmd_selall(void)
{
    Pos a = { 0, 0 }, b;
    b.p = D->n - 1;
    b.o = D->p[b.p]->len;
    ui_set_sel(a, b);
}

static void cmd_bold(void)   { toggle(A_BOLD); }
static void cmd_italic(void) { toggle(A_ITALIC); }
static void cmd_under(void)  { toggle(A_UNDER); }
static void cmd_strike(void) { toggle(A_STRIKE); }
static void cmd_normal(void) { edit(st_normal); }
static void cmd_nosp(void)   { edit(st_nosp); }
static void cmd_h1(void)     { edit(st_h1); }
static void cmd_h2(void)     { edit(st_h2); }
static void cmd_title(void)  { edit(st_title); }
static void cmd_al(void)     { edit(al_l); }
static void cmd_ac(void)     { edit(al_c); }
static void cmd_ar(void)     { edit(al_r); }
static void cmd_aj(void)     { edit(al_j); }

static int li_bul(Doc *d)      { return doc_set_list(d, LI_BULLET); }
static int li_num(Doc *d)      { return doc_set_list(d, LI_NUMBER); }
static int li_in(Doc *d)       { return doc_list_level(d, 1); }
static int li_out(Doc *d)      { return doc_list_level(d, -1); }
static int f_grow(Doc *d)      { return doc_grow(d, 1); }
static int f_shrink(Doc *d)    { return doc_grow(d, -1); }
static void cmd_bullets(void)  { edit(li_bul); }
static void cmd_numbering(void){ edit(li_num); }
static void cmd_indent(void)   { edit(li_in); }
static void cmd_outdent(void)  { edit(li_out); }
static void cmd_grow(void)     { edit(f_grow); }
static void cmd_shrink(void)   { edit(f_shrink); }

static void set_color(ULONG c)
{
    Pos oc = D->caret, oa = D->anchor;
    after_edit(oc, oa, doc_set_color(D, c));
}
static void cmd_color(void) { set_color(last_color); }

static void cmd_pagenum(void)
{
    D->pagenum = !D->pagenum;
    view_draw_all();
}

/* ---------- Klappliste ----------
 * Eigene kleine Ereignisschleife; danach wird der verdeckte Bereich neu gezeichnet. */
typedef void (*PopItem)(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot);

static void pop_row(PopItem fn, LONG i, LONG x, LONG y, LONG w, LONG ih, BOOL hot)
{
    LONG ry = y + 2 + i * ih;
    gfx_fill(x + 2, ry, w - 4, ih, hot ? C_SELBG : C_FIELD);
    fn(i, x + 2, ry, w - 4, ih, hot);
}

static LONG popup(LONG x, LONG y, LONG w, LONG n, LONG cur, PopItem fn)
{
    LONG ih = fui->lineh + 4, h = n * ih + 4, hot = cur, res = -1;
    BOOL done = FALSE;
    if (y + h > SH) y = SH - h;
    if (x + w > SW) x = SW - w;
    gfx_noclip();
    gfx_fill(x, y, w, h, C_UIDIM);
    gfx_fill(x + 1, y + 1, w - 2, h - 2, C_FIELD);
    for (res = 0; res < n; res++)
        pop_row(fn, res, x, y, w, ih, res == hot);
    gfx_flush(x, y, w, h);
    res = -1;
    while (!done) {
        struct IntuiMessage *m;
        WaitPort(win->UserPort);
        while (!done && (m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            ULONG cl = m->Class;
            UWORD code = m->Code;
            LONG mx = m->MouseX, my = m->MouseY;
            LONG row = mx >= x && mx < x + w && my >= y + 2 && my < y + h - 2 ? (my - y - 2) / ih : -1;
            ReplyMsg((struct Message *)m);
            if (row >= n) row = -1;
            if (cl == IDCMP_MOUSEMOVE && row != hot) {
                gfx_noclip();
                if (hot >= 0) pop_row(fn, hot, x, y, w, ih, FALSE);
                if (row >= 0) pop_row(fn, row, x, y, w, ih, TRUE);
                hot = row;
                gfx_flush(x, y, w, h);
            } else if (cl == IDCMP_MOUSEBUTTONS && code == SELECTDOWN) {
                res = row;
                done = TRUE;
            } else if (cl == IDCMP_VANILLAKEY && code == 27)
                done = TRUE;
            else if (cl == IDCMP_VANILLAKEY && code == 13) {
                res = hot;
                done = TRUE;
            }
        }
    }
    /* verdeckten Bereich wiederherstellen */
    gfx_noclip();
    if (y < vtop) {
        draw_ribbon(RB_ALL);
        draw_ruler();
    }
    if (y + h > vtop) {
        LONG y0 = y > vtop ? y : vtop, y1 = y + h < vbot ? y + h : vbot;
        gfx_fill(0, y0, SW, y1 - y0, C_CANVAS);
        view_redraw(y0, y1);
        view_draw_scrollbar();
    }
    gfx_noclip();
    gfx_flush(0, y < vtop ? y_tabs : y, SW, h + (y < vtop ? y - y_tabs : 0));
    if (y + h > y_stat)
        ui_status();
    return res;
}

static const UBYTE fsizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72 };

static void size_item(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot)
{
    char nb[8];
    sprintf(nb, "%ld", (long)fsizes[i]);
    font_text(fui, x + 4, y + 2, nb, hot ? C_SELTEXT : C_UITEXT, hot ? -1 : C_CHROME);
    (void)w; (void)h;
}

static void cmd_size(void)
{
    LONG i, cur = -1, r;
    Pos oc = D->caret, oa = D->anchor;
    for (i = 0; i < (LONG)sizeof(fsizes); i++)
        if (fsizes[i] == shown.size)
            cur = i;
    r = popup(size_x, size_y, 40, sizeof(fsizes), cur, size_item);
    if (r >= 0)
        after_edit(oc, oa, doc_set_size(D, fsizes[r]));
}

/* Standardfarben aus Word */
static const struct { ULONG rgb; const char *n; } fcolors[] = {
    { 0, N_("Automatic") },
    { 0xC00000, N_("Dark Red") }, { 0xFF0000, N_("Red") }, { 0xFFC000, N_("Orange") },
    { 0xFFFF00, N_("Yellow") }, { 0x92D050, N_("Light Green") }, { 0x00B050, N_("Green") },
    { 0x00B0F0, N_("Light Blue") }, { 0x0070C0, N_("Blue") }, { 0x002060, N_("Dark Blue") },
    { 0x7030A0, N_("Purple") },
};

static void color_item(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot)
{
    LONG sw = h - 6;
    gfx_fill(x + 4, y + 3, sw, sw, C_UIDIM);
    gfx_fill(x + 5, y + 4, sw - 2, sw - 2, i ? GFX_RGB(fcolors[i].rgb) : C_TEXT);
    font_text(fui, x + sw + 10, y + 2, T(fcolors[i].n), hot ? C_SELTEXT : C_UITEXT, hot ? -1 : C_CHROME);
    (void)w;
}

static void cmd_colorpick(void)
{
    LONG i, w = 0, r, n = sizeof(fcolors) / sizeof(fcolors[0]);
    for (i = 0; i < n; i++)
        if (font_textw(fui, T(fcolors[i].n)) > w)
            w = font_textw(fui, T(fcolors[i].n));
    r = popup(color_x, color_y, w + fui->lineh + 20, n, -1, color_item);
    if (r < 0)
        return;
    if (r > 0)
        last_color = 0x01000000 | fcolors[r].rgb;
    set_color(r ? last_color : 0);
    draw_ribbon(2);                 /* Farbbalken am Knopf */
    gfx_flush(rx0, y_rib, rx1 - rx0, y_rib1 - y_rib);
}

/* ---------- Dateien ---------- */
BOOL ui_quit_req;

static LONG ask_save(void)
{
    char body[200];
    if (!D->modified)
        return 1;
    sprintf(body, "%s", T("Do you want to save your changes?"));
    switch (sys_ask(body, T("Save"), T("Don't Save"), T("Cancel"))) {
    case 1: return ui_save(FALSE);
    case 2: return 1;
    default: return 0;
    }
}

static void load_into(const char *path)
{
    LONG len;
    UBYTE *s = sys_load(path, &len);
    Frag *f;
    int enc;
    if (!s) {
        sys_ask(T("The file could not be opened."), "OK", NULL, NULL);
        return;
    }
    f = len ? frag_from_bytes(s, len, ENC_AUTO, &enc) : NULL;
    free(s);
    if (!f && len) {
        sys_ask(T("The file could not be opened."), "OK", NULL, NULL);
        return;
    }
    if (f) {
        doc_replace_all(D, f);
        frag_free(f);
        D->enc = enc;
    } else {
        Doc *n = doc_new();
        if (!n) return;
        doc_free(D);
        D = n;
    }
    strncpy(ui_file, path, sizeof(ui_file) - 1);
    scrolly = 0;
    ui_draw_all();
}

static void cmd_open(void)
{
    char path[256];
    if (!ask_save())
        return;
    if (sys_file_req(T("Open"), ui_file, path, FALSE))
        load_into(path);
}

void ui_open_file(const char *path)
{
    load_into(path);
}

BOOL ui_save(BOOL as)
{
    char path[256];
    Frag *f;
    UBYTE *s;
    LONG len;
    BOOL ok = FALSE;
    if (as || !ui_file[0]) {
        if (!sys_file_req(T("Save As"), ui_file, path, TRUE))
            return FALSE;
    } else
        strcpy(path, ui_file);
    if ((f = doc_all(D)) && (s = frag_to_bytes(f, D->enc, (int32_t *)&len))) {
        ok = sys_save(path, s, len);
        free(s);
    }
    frag_free(f);
    if (!ok) {
        sys_ask(T("The file could not be saved."), "OK", NULL, NULL);
        return FALSE;
    }
    strncpy(ui_file, path, sizeof(ui_file) - 1);
    D->modified = 0;
    ui_title();
    return TRUE;
}

static void cmd_save(void)   { ui_save(FALSE); }
static void cmd_saveas(void) { ui_save(TRUE); }

static void cmd_new(void)
{
    Doc *n;
    if (!ask_save() || !(n = doc_new()))
        return;
    doc_free(D);
    D = n;
    ui_file[0] = 0;
    scrolly = 0;
    ui_draw_all();
}

static void cmd_quit(void)
{
    if (ask_save())
        ui_quit_req = TRUE;
}

static const struct { const char *id; void (*fn)(void); } cmds[] = {
    { "file.new", cmd_new }, { "file.open", cmd_open }, { "file.save", cmd_save },
    { "file.saveAs", cmd_saveas }, { "file.exit", cmd_quit },
    { "edit.undo", cmd_undo }, { "edit.redo", cmd_redo },
    { "edit.cut", cmd_cut }, { "edit.copy", cmd_copy }, { "edit.paste", cmd_paste },
    { "select.all", cmd_selall },
    { "format.bold", cmd_bold }, { "format.italic", cmd_italic },
    { "format.underline", cmd_under }, { "format.strikethrough", cmd_strike },
    { "para.normal", cmd_normal }, { "para.noSpacing", cmd_nosp },
    { "para.heading1", cmd_h1 }, { "para.heading2", cmd_h2 }, { "para.title", cmd_title },
    { "para.alignLeft", cmd_al }, { "para.alignCenter", cmd_ac },
    { "para.alignRight", cmd_ar }, { "para.justify", cmd_aj },
    { "format.size", cmd_size }, { "format.growFont", cmd_grow }, { "format.shrinkFont", cmd_shrink },
    { "format.color", cmd_color }, { "format.colorPicker", cmd_colorpick },
    { "para.bullets", cmd_bullets }, { "para.numbering", cmd_numbering },
    { "para.indent", cmd_indent }, { "para.outdent", cmd_outdent },
    { "insert.pageNumber", cmd_pagenum },
};

BOOL ui_run(const char *id)
{
    LONG i;
    for (i = 0; i < (LONG)(sizeof(cmds) / sizeof(cmds[0])); i++)
        if (!strcmp(cmds[i].id, id)) {
            cmds[i].fn();
            return TRUE;
        }
    return FALSE;
}

/* ---------- Menues (rechte Maustaste) ---------- */
static struct Menu *menu;
static APTR vi;
static struct NewMenu nm[64];

static void nmadd(UBYTE type, const char *label, const char *key, const char *cmd)
{
    static LONG n;
    if (!type) { n = 0; return; }
    nm[n].nm_Type = type;
    nm[n].nm_Label = label ? (STRPTR)label : NM_BARLABEL;
    nm[n].nm_CommKey = (STRPTR)key;
    nm[n].nm_UserData = (APTR)cmd;
    n++;
    nm[n].nm_Type = NM_END;
}

/* Menuetexte: UTF-8 -> Latin-1 (Intuition kennt kein UTF-8) */
static char mbuf[2048];
static LONG mpos;
static const char *L1(const char *s)
{
    char *o = mbuf + mpos;
    while (*s && mpos < (LONG)sizeof(mbuf) - 2) {
        UWORD c = utf8_next(&s);
        mbuf[mpos++] = c < 256 ? c : '?';
    }
    mbuf[mpos++] = 0;
    return o;
}

BOOL ui_menus(struct Screen *scr)
{
    mpos = 0;
    nmadd(0, 0, 0, 0);
    nmadd(NM_TITLE, L1(T("File")), 0, 0);
    nmadd(NM_ITEM, L1(T("New")), "N", "file.new");
    nmadd(NM_ITEM, L1(T("Open...")), "O", "file.open");
    nmadd(NM_ITEM, L1(T("Save")), "S", "file.save");
    nmadd(NM_ITEM, L1(T("Save As...")), 0, "file.saveAs");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Quit")), "Q", "file.exit");
    nmadd(NM_TITLE, L1(T("Edit")), 0, 0);
    nmadd(NM_ITEM, L1(T("Undo")), "Z", "edit.undo");
    nmadd(NM_ITEM, L1(T("Redo")), "Y", "edit.redo");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Cut")), "X", "edit.cut");
    nmadd(NM_ITEM, L1(T("Copy")), "C", "edit.copy");
    nmadd(NM_ITEM, L1(T("Paste")), "V", "edit.paste");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Select All")), "A", "select.all");
    nmadd(NM_TITLE, L1(T("Insert")), 0, 0);
    nmadd(NM_ITEM, L1(T("Page numbering")), 0, "insert.pageNumber");
    nmadd(NM_TITLE, L1(T("Format")), 0, 0);
    nmadd(NM_ITEM, L1(T("Bold")), "B", "format.bold");
    nmadd(NM_ITEM, L1(T("Italic")), "I", "format.italic");
    nmadd(NM_ITEM, L1(T("Underline")), "U", "format.underline");
    nmadd(NM_ITEM, L1(T("Strikethrough")), 0, "format.strikethrough");
    nmadd(NM_ITEM, L1(T("Grow Font")), ">", "format.growFont");
    nmadd(NM_ITEM, L1(T("Shrink Font")), "<", "format.shrinkFont");
    nmadd(NM_ITEM, L1(T("Font Color")), 0, "format.colorPicker");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Normal")), 0, "para.normal");
    nmadd(NM_ITEM, L1(T("Heading 1")), "1", "para.heading1");
    nmadd(NM_ITEM, L1(T("Heading 2")), "2", "para.heading2");
    nmadd(NM_ITEM, L1(T("Title")), 0, "para.title");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Align Left")), "L", "para.alignLeft");
    nmadd(NM_ITEM, L1(T("Center")), "E", "para.alignCenter");
    nmadd(NM_ITEM, L1(T("Align Right")), "R", "para.alignRight");
    nmadd(NM_ITEM, L1(T("Justify")), "J", "para.justify");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Bullets")), 0, "para.bullets");
    nmadd(NM_ITEM, L1(T("Numbering")), 0, "para.numbering");
    nmadd(NM_ITEM, L1(T("Increase Indent")), 0, "para.indent");
    nmadd(NM_ITEM, L1(T("Decrease Indent")), 0, "para.outdent");
    if (!(vi = GetVisualInfo(scr, TAG_DONE)))
        return FALSE;
    if (!(menu = CreateMenus(nm, TAG_DONE)))
        return FALSE;
    if (!LayoutMenus(menu, vi, GTMN_NewLookMenus, TRUE, TAG_DONE))
        return FALSE;
    return SetMenuStrip(win, menu);
}

void ui_menus_free(void)
{
    if (menu) {
        if (win) ClearMenuStrip(win);
        FreeMenus(menu);
        menu = NULL;
    }
    if (vi) { FreeVisualInfo(vi); vi = NULL; }
    frag_free(iclip);
    iclip = NULL;
    free(iclip_txt);
    iclip_txt = NULL;
}

void ui_menupick(UWORD code)
{
    while (code != MENUNULL) {
        struct MenuItem *it = ItemAddress(menu, code);
        if (!it)
            break;
        if (GTMENUITEM_USERDATA(it))
            ui_run((const char *)GTMENUITEM_USERDATA(it));
        if (ui_quit_req)
            break;
        code = it->NextSelect;
    }
}
