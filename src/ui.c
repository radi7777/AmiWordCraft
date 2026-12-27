/*
 * ui.c - Ribbon, Titel- und Statusleiste, Menues, Befehle
 *
 * Jede Aktion ist ein Befehl mit der Kennung aus WordCraft (format.bold,
 * edit.undo, ...). Ribbon, Tasten und Menues rufen dieselben Befehle auf.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <intuition/intuition.h>
#include <graphics/modeid.h>
#include <libraries/gadtools.h>
#include <libraries/locale.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>
#include <proto/locale.h>
#include <proto/dos.h>
#include <dos/dostags.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "awc.h"
#include "doc.h"
#include "view.h"
#include "ui.h"
#include "tpl.h"
#include "docx.h"
#include "iff.h"
#include "export.h"
#include "update.h"
#include "fontdb.h"
#include "i18n_tab.h"
#include "stb_image.h"
#include "pdf.h"
#include "proof.h"

/* ---------- Sprache ---------- */
BOOL lang_de;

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

/* Woerter in der Auswahl */
static LONG sel_words(void)
{
    Pos a, b;
    LONG i, j, n = 0;
    doc_sel(D, &a, &b);
    for (i = a.p; i <= b.p; i++) {
        Para *p = D->p[i];
        LONG e = i == b.p ? b.o : p->len, in = 0;
        for (j = i == a.p ? a.o : 0; j < e; j++) {
            LONG w = p->t[j] > ' ';
            if (w && !in)
                n++;
            in = w;
        }
    }
    return n;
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
Font *fui, *fuib, *fuii;
static LONG y_tab0, y_tabs, y_rib, y_rib1, y_ruler, y_stat, gapx;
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
    /* ECS: Reiter stehen in der Titelzeile (spart eine Zeile), der Dateiname in der Statusleiste */
    /* Workbench-Fenster: Dateiname steht in der Fenster-Titelleiste, Reiter oben */
    y_tab0 = ecs || gfx_inwin ? 0 : y_tabs;
    y_rib = ecs || gfx_inwin ? y_tabs : y_tabs + fui->lineh + 10;
    y_rib1 = y_rib + 3 * fui->lineh + (ecs ? 14 : 24);
    y_ruler = y_rib1 + (ecs ? 4 : 8);
    y_stat = SH - fui->lineh - (ecs ? 6 : 12);
    view_setup(y_ruler + fui->lineh + 2, y_stat);
    return TRUE;
}

/* Workbench-Fenster wurde groesser/kleiner */
void ui_resize(void)
{
    y_stat = SH - fui->lineh - 12;
    view_resize(ui_focus ? SH : y_stat);
    ui_draw_all();
}

void ui_free(void)
{
    bs_free();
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
#define MAXBTN 192                  /* Reiter Start hat ueber 60 Knoepfe; was nicht passt, ist nicht klickbar */
static Btn btn[MAXBTN];
static LONG nbtn;

static void add_btn(LONG x, LONG y, LONG w, LONG h, const char *cmd)
{
    if (nbtn < MAXBTN) {
        btn[nbtn].x = x; btn[nbtn].y = y; btn[nbtn].w = w; btn[nbtn].h = h;
        btn[nbtn].cmd = cmd;
        nbtn++;
    }
}

/* Zustand, der im Ribbon angezeigt wird */
typedef struct State {
    UWORD attr; UBYTE style, align, list, size, face; ULONG color;    /* face 255: gemischt */
    WORD lind, rind, sb, sa; UBYTE lsp, pagenum, hf[2], inlink, intoc, hastoc;   /* Layout-/Einfuegen-Reiter */
    UBYTE intbl;                                       /* Schreibmarke in einer Tabelle */
} State;
enum { TAB_FILE, TAB_HOME, TAB_INSERT, TAB_DRAW, TAB_DESIGN, TAB_LAYOUT, TAB_REFS,
       TAB_MAIL, TAB_REVIEW, TAB_VIEW, TAB_HELP };
static LONG cur_tab = TAB_HOME;
BOOL ui_show_ruler = TRUE;
BOOL ui_focus;                          /* Fokusmodus: nur das Dokument (Esc beendet) */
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
    LONG i, j, sz = -1, fc = -1;
    UWORD all = A_BOLD | A_ITALIC | A_UNDER | A_STRIKE | A_SUB | A_SUP;
    Para *p = D->p[D->caret.p];
    memset(s, 0, sizeof(*s));
    s->style = p->style;
    s->align = p->align;
    s->list = p->list;
    s->lind = p->lind;
    s->rind = p->rind;
    s->sb = p->sb >= 0 ? p->sb : doc_style_sb(p->style);
    s->sa = p->sa >= 0 ? p->sa : doc_style_sa(p->style);
    s->lsp = p->lsp;
    s->pagenum = D->pagenum;
    s->hf[0] = D->hf[0] != NULL;
    s->hf[1] = D->hf[1] != NULL;
    {
        Pos la, lb;
        int32_t t0, t1;
        s->inlink = doc_link_range(D, D->caret, &la, &lb) != 0;
        s->intoc = p->toc != 0;
        s->hastoc = cur_tab == TAB_REFS && doc_toc_block(D, -1, &t0, &t1);
    }
    s->intbl = p->tbl;
    if (!doc_has_sel(D)) {
        UWORD at = doc_attr_at_caret(D);
        s->attr = fmt_get(at)->flags & all;
        s->size = char_pt(p->style, at);
        s->color = fmt_get(at)->color;
        s->face = fmt_get(at)->face ? fmt_get(at)->face : doc_sty[p->style < ST_NUM ? p->style : 0].face;
        return;
    }
    doc_sel(D, &a, &b);
    s->color = a.o < D->p[a.p]->len ? fmt_get(D->p[a.p]->a[a.o])->color : 0;
    for (i = a.p; i <= b.p; i++) {
        LONG la = -1;                   /* je Formatlauf einmal (Alles markieren: 68030) */
        for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : D->p[i]->len); j++) {
            LONG pt, fa;
            if (D->p[i]->a[j] == la)
                continue;
            la = D->p[i]->a[j];
            pt = char_pt(D->p[i]->style, la);
            fa = fmt_get(la)->face;
            if (!fa)
                fa = doc_sty[D->p[i]->style < ST_NUM ? D->p[i]->style : 0].face;
            all &= fmt_get(la)->flags;
            sz = sz < 0 || sz == pt ? pt : 0;
            fc = fc < 0 || fc == fa ? fa : 255;
        }
    }
    s->attr = all;
    s->face = fc < 0 ? fmt_get(doc_attr_at_caret(D))->face : fc;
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

/* ---------- Symbole (icons_tab.h, erzeugt von tools/mkicons.py) ---------- */
#include "icons_tab.h"
enum { NICONS = sizeof(icons) / sizeof(icons[0]) };
static LONG colr_x = 80;                /* Ansicht: Knopf fuer die Farbzahl */
static BOOL ic_meas;                    /* nur messen: alles mitzaehlen */
static BOOL ic_on;                      /* Symbol links neben dem Text: nur wenn der Reiter damit ganz passt */
#define IC_W ((LONG)(gfx_mode == GFX_ECS ? IC_PX_ECS : IC_PX))

static LONG icon_of(const char *cmd)
{
    LONG i;
    for (i = 0; cmd && i < (LONG)(sizeof(icon_cmd) / sizeof(icon_cmd[0])); i++)
        if (!strcmp(icon_cmd[i].cmd, cmd))
            return icon_cmd[i].ic;
    return -1;
}

static void draw_icon(LONG ic, LONG x, LONG y, BOOL dis)
{
    static Glyph *cache[NICONS][4];     /* je Farbebene eine Glyphe, beim ersten Zeichnen ausgepackt */
    const IconDef *d = &icons[ic];
    LONG k, i;
    if (!rd)
        return;
    if (gfx_mode == GFX_ECS) {
        for (k = 0; k < 2; k++) {
            ULONG m[IC_PX_ECS + 1];
            Glyph g;
            if (!d->e[k])
                continue;
            for (i = 0; i < IC_PX_ECS; i++)
                m[i] = (ULONG)d->e[k][i] << 16;
            m[IC_PX_ECS] = 0;
            memset(&g, 0, sizeof(g));
            g.w = g.h = IC_PX_ECS;
            g.m_full = g.m_mid = g.m_mono = m;
            gfx_glyph(x, y, &g, dis ? C_UIDIM : k ? C_ACCENT : C_UITEXT, -1);
        }
        rmark(x, x + IC_PX_ECS);
        return;
    }
    for (k = 0; k < 4; k++) {
        Glyph *g = cache[ic][k];
        if (!d->l[k])
            continue;
        if (!g) {
            g = malloc(sizeof(*g) + IC_PX * IC_PX);
            if (!g)
                return;
            memset(g, 0, sizeof(*g));
            g->w = g->h = IC_PX;
            g->cov = (UBYTE *)(g + 1);
            for (i = 0; i < IC_PX * IC_PX; i++)
                g->cov[i] = (i & 1 ? d->l[k][i >> 1] & 15 : d->l[k][i >> 1] >> 4) * 17;
            cache[ic][k] = g;
        }
        gfx_glyph(x, y, g, dis ? C_UIDIM : k == 0 ? C_UITEXT : k == 1 ? C_ACCENT : GFX_RGB(d->fix[k - 2]), -1);
    }
    rmark(x, x + IC_PX);
}

/* Grosser Knopf ueber beide Zeilen: Symbol, darunter der Name */
static LONG big_btn(LONG x, LONG r1, LONG r2, const char *s, const char *cmd, BOOL on, BOOL dis)
{
    LONG tw = font_textw(fui, s), w = (tw > IC_W ? tw : IC_W) + 8, h = r2 - r1 + fui->lineh + 2, ic = icon_of(cmd);
    if (on)
        rfill(x, r1, w, h, C_BTNON);
    rtext(fui, x + (w - tw) / 2, r2 + 1, s, dis ? C_UIDIM : C_UITEXT, on ? C_CHROME : -1);
    if (ic >= 0)
        draw_icon(ic, x + (w - IC_W) / 2, r1 + (r2 - r1 - IC_W + 1) / 2, dis);
    if (!dis)
        radd(x, r1, w, h, cmd);
    return x + w;
}

/* Textknopf; on = aktiv hinterlegt */
static LONG text_btn(Font *f, LONG x, LONG y, const char *s, const char *cmd, BOOL on, BOOL dis)
{
    LONG w = font_textw(f, s) + 8, h = fui->lineh + 2;
    LONG ic = ic_on && s[0] && s[1] ? icon_of(cmd) : -1, iw = ic >= 0 ? IC_W + 3 : 0;
    w += iw;
    if (on)
        rfill(x, y, w, h, C_BTNON);
    if (ic >= 0)
        draw_icon(ic, x + 3, y + (h - IC_W) / 2, dis);
    rtext(f, x + 4 + iw, y + 1, s, dis ? C_UIDIM : C_UITEXT, on ? C_CHROME : -1);
    /* Start wird beim Markieren nur teilweise neu gezeichnet, ohne neue Klickflaechen: auch
       graue Knoepfe (Ausschneiden, Kopieren) anmelden, die Befehle pruefen die Markierung selbst */
    if (cmd && (!dis || cur_tab == TAB_HOME))
        radd(x, y, w, h, cmd);
    return x + w;
}

/* Tabelle: "Loeschen" mit Pfeil fuer die Klappliste */
static LONG table_x, table_y, del_x, del_y;
static LONG del_btn(LONG x, LONG y)
{
    LONG u = fui->lineh, e = text_btn(fui, x, y, T("Delete"), "table.delete", FALSE, FALSE);
    rfill(e, y + u / 2, 5, 1, C_UITEXT);
    rfill(e + 1, y + u / 2 + 1, 3, 1, C_UITEXT);
    rfill(e + 2, y + u / 2 + 2, 1, 1, C_UITEXT);
    radd(e, y, 8, u + 2, "table.delete");
    del_x = x;
    del_y = y + u + 2;
    return e + 8;
}

/* Formatierung loeschen: "A" mit Radierer */
static LONG clear_btn(LONG x, LONG y)
{
    LONG i = text_btn(fui, x, y, "A ", "format.clear", FALSE, FALSE), u = fui->lineh;
    rfill(i - 10, y + u - 6, 7, 5, C_UITEXT);
    rfill(i - 9, y + u - 5, 5, 3, !GFX_RICH ? C_PAPER : GFX_RGB(0xF4A6C0));
    return i;
}

static const char *const tabs[] = { N_("File"), N_("Home"), N_("Insert"), N_("Draw"), N_("Design"),
    N_("Layout"), N_("References"), N_("Mailings"), N_("Review"), N_("View"), N_("Help") };

#define SEARCH_W (gfx_mode == GFX_ECS ? 56 : 300)

static void draw_search(void)
{
    LONG u = fui->lineh, w = SEARCH_W;
    gfx_fill(SW - w - gapx, 3, w, y_tabs - 6, C_FIELD);
    font_text(fui, SW - w - gapx + 8, (y_tabs - u) / 2, T("Search"), C_UIDIM, C_CHROME);
}

static void draw_title(void)
{
    char buf[300];
    const char *name = ui_file[0] ? (const char *)FilePart((STRPTR)ui_file) : T("Document1");
    LONG u = fui->lineh;
    sprintf(buf, "%s%s - AmiWordCraft", name, D->modified ? " *" : "");
    if (gfx_inwin) {                    /* Workbench-Fenster: Name in die Titelleiste */
        static char wt[300];
        strcpy(wt, buf);
        gfx_title(wt);
        return;
    }
    if (ui_focus || gfx_mode == GFX_ECS)    /* ECS: Zeile gehoert den Reitern (draw_ribbon) */
        return;
    gfx_noclip();
    gfx_fill(0, 0, SW, y_tabs, C_CHROME);
    font_text(fuib, (SW - font_textw(fuib, buf)) / 2, (y_tabs - u) / 2, buf, C_UITEXT, -1);
    draw_search();
}

static int title_mod = -1;          /* Stand des "*" im Titel */
void ui_title(void)
{
    title_mod = D->modified;
    if (gfx_mode == GFX_ECS) {
        ui_status();
        return;
    }
    draw_title();
    if (!gfx_inwin)
        gfx_flush(0, 0, SW, y_tabs);
}

static LONG size_x, size_y, color_x, color_y, font_x, font_y;     /* Klapplisten-Anker */
static const char *ui_arg = "";      /* Teil nach "?" im Befehl */
static LONG hil_x, case_x, case_y, style_x, style_y, zoom_x, zoom_y, stmenu_x;
static LONG zs_minus, zs_pct, zs_plus, zs_end;      /* Zoom in der Statusleiste */
static LONG st_lang0, st_lang1;                     /* Sprache in der Statusleiste */
static LONG st_wc0, st_wc1;                         /* Woerter: oeffnet "Woerter zaehlen" */
static BOOL fp_on;                                  /* Format uebertragen aktiv */
static LONG sym_bx, sym_by;                         /* Symbol-Klappliste unter dem Ribbon-Knopf */
static LONG lang_x, lang_y;                         /* Klappliste "Sprache" im Ribbon */
static const char *const proof_name[PL_NUM] = { "Deutsch (Deutschland)", "English (United States)" };
static UBYTE last_hilite = HL_YELLOW;     /* Textmarker-Knopf: zuletzt gewaehlt */
static LONG keep_x, list_x;
static LONG margins_x, linesp_x, linesp_y, bdr_x, shd_x, lnum_x, pgf_x, wm_x, mf_x, bm_x, hyph_x, acc_x, rej_x;
static MergeData mm;                    /* Empfaengerliste des Serienbriefs */
static ULONG last_shd = 0x01D9D9D9;
static LONG pc_x, pc_y;                 /* Klappliste Seitenfarbe */     /* Schattierungsknopf: zuletzt gewaehlte Farbe */

/* ---------- Reiter Einfuegen, Layout, Ansicht ---------- */
static LONG grp_x, grp_rl;

static void grp_end(LONG *x, const char *name)
{
    const char *gn = T(name);
    LONG lw = font_textw(fui, gn), gapx = gfx_mode == GFX_ECS ? 6 : 10;
    if (*x - grp_x < lw)
        *x = grp_x + lw;
    font_text(fui, grp_x + (*x - grp_x - lw) / 2, grp_rl, gn, C_UIDIM, -1);
    *x += gapx;
    gfx_fill(*x, y_rib + 4, 1, y_rib1 - y_rib - 8, C_SEP);
    *x += gapx;
    grp_x = *x;
}

/* Laenge in Twips als cm ("1,27 cm") bzw. Punkte ("6 pt") */
static void fmt_len(char *b, LONG tw, BOOL pt)
{
    if (pt && tw % 20)
        sprintf(b, lang_de ? "%ld,%ld Pt." : "%ld.%ld pt", (long)(tw / 20), (long)(tw % 20) / 2);
    else if (pt)
        sprintf(b, lang_de ? "%ld Pt." : "%ld pt", (long)(tw / 20));
    else {
        LONG h = (tw * 100 + (tw < 0 ? -283 : 283)) / 567;
        sprintf(b, "%s%ld%s%02ld cm", h < 0 ? "-" : "", (long)(h < 0 ? -h : h) / 100,
                lang_de ? "," : ".", (long)(h < 0 ? -h : h) % 100);
    }
}

/* Knopf mit gezeichnetem Plus/Minus (Schrift-"+" ist auf ECS zu duenn) */
static LONG pm_btn(LONG x, LONG y, const char *pre, BOOL plus, const char *cmd)
{
    LONG u = fui->lineh, w = (pre ? font_textw(fui, pre) + 2 : 0) + 7 + 8, cy = y + u / 2;
    if (pre)
        rtext(fui, x + 4, y + 1, pre, C_UITEXT, C_CHROME);
    x += w - 11;
    rfill(x, cy, 8, 2, C_UITEXT);         /* 8x8, Mitte bei (x+4, cy+1) */
    if (plus)
        rfill(x + 3, cy - 3, 2, 8, C_UITEXT);
    radd(x - (w - 11), y, w, u + 2, cmd);
    return x + 11;
}

/* Beschriftung, Wertfeld, Knoepfe - und + */
static LONG spin(LONG x, LONG y, LONG lw, const char *label, const char *val, const char *dec, const char *inc)
{
    LONG u = fui->lineh, fw = gfx_mode == GFX_ECS ? 54 : 70;
    font_text(fui, x, y + 1, label, C_UITEXT, C_CHROME);
    x += lw;
    gfx_fill(x, y, fw, u + 2, C_FIELD);
    font_text(fui, x + 4, y + 1, val, C_UITEXT, C_CHROME);
    x += fw + 2;
    x = pm_btn(x, y, NULL, FALSE, dec);
    return pm_btn(x, y, NULL, TRUE, inc);
}

static void draw_other_tab(State *st, LONG x, LONG r1, LONG r2, LONG rl)
{
    LONG i, w, gw, lw;
    char nb[24];
    grp_x = x;
    grp_rl = rl;
    rd = TRUE;
    switch (cur_tab) {
    case TAB_INSERT:
        w = text_btn(fui, x, r1, T("Blank Page"), "insert.blankPage", FALSE, FALSE);
        i = text_btn(fui, x, r2, T("Page Break"), "insert.pageBreak", FALSE, FALSE);
        x = w > i ? w : i;
        if (gfx_mode == GFX_RTG)
            x = text_btn(fui, x + 4, r1, T("Cover Page"), "insert.coverPage", FALSE, FALSE);
        grp_end(&x, N_("Pages"));
        /* Tabelle: kleines Raster als Symbol, darunter der Name.
           ECS in einer Tabelle: statt des Symbols "Loeschen", damit alles auf den Schirm passt */
        {
            BOOL ecs_del = gfx_mode == GFX_ECS && st->intbl;
            if (ecs_del) {
                gw = text_btn(fui, x, r2, T("Table"), "insert.table", FALSE, FALSE);
                i = del_btn(x, r1);
                if (i > gw) gw = i;
            } else
                gw = big_btn(x, r1, r2, T("Table"), "insert.table", FALSE, FALSE);
            table_x = x;
            table_y = r2 + fui->lineh + 2;
            x = gw;
        }
        grp_end(&x, N_("Tables"));
        x = big_btn(x, r1, r2, T("Pictures"), "insert.picture", FALSE, FALSE);
        grp_end(&x, N_("Illustrations"));
        x = big_btn(x, r1, r2, T("Link"), "insert.link", st->inlink, FALSE);
        bm_x = x;
        if (gfx_mode == GFX_RTG)
            x = big_btn(x, r1, r2, T("Bookmark"), "insert.bookmark", FALSE, FALSE);
        grp_end(&x, N_("Links"));
        w = text_btn(fui, x, r1, T("Header"), "insert.header", st->hf[0], FALSE);
        w = text_btn(fui, w + 4, r1, T("Footer"), "insert.footer", st->hf[1], FALSE);
        gw = text_btn(fui, x, r2, T("Page Number"), "insert.pageNumber", st->pagenum, FALSE);
        if (gfx_mode == GFX_RTG) {
            pgf_x = gw + 4;
            gw = text_btn(fui, gw + 4, r2, T("Format Page Numbers"), "insert.pageNumberFormat", FALSE, FALSE);
        } else
            pgf_x = x;
        x = w > gw ? w : gw;
        grp_end(&x, N_("Header & Footer"));
        x = big_btn(x, r1, r2, T("Date & Time"), "insert.dateTime", FALSE, FALSE);
        grp_end(&x, N_("Text"));
        sym_bx = x;
        sym_by = r2 + fui->lineh + 2;
        x = big_btn(x, r1, r2, T("Symbol"), "insert.symbol?r", FALSE, FALSE);
        grp_end(&x, N_("Symbols"));
        if (st->intbl) {
            w = text_btn(fui, x, r1, T("Insert Above"), "table.insertAbove", FALSE, FALSE);
            gw = text_btn(fui, x, r2, T("Insert Below"), "table.insertBelow", FALSE, FALSE);
            w = w > gw ? w : gw;
            i = text_btn(fui, w + 4, r1, T("Insert Left"), "table.insertLeft", FALSE, FALSE);
            gw = text_btn(fui, w + 4, r2, T("Insert Right"), "table.insertRight", FALSE, FALSE);
            w = i > gw ? i : gw;
            x = gfx_mode == GFX_ECS ? w : del_btn(w + 4, r1);
            if (gfx_mode == GFX_RTG) {          /* genug Platz: Verteilen und Umwandeln */
                w = text_btn(fui, x + 8, r1, T("Distribute Columns"), "table.distributeColumns", FALSE, FALSE);
                gw = text_btn(fui, x + 8, r2, T("Convert to Text"), "table.toText", FALSE, FALSE);
                x = w > gw ? w : gw;
                gw = font_textw(fui, T("Merge Cells")) > font_textw(fui, T("Split Cells")) ? font_textw(fui, T("Merge Cells"))
                                                                                          : font_textw(fui, T("Split Cells"));
                if (ic_meas || x + gw + (ic_on ? IC_W + 3 : 0) + 40 < SW) {
                    w = text_btn(fui, x + 8, r1, T("Merge Cells"), "table.merge", FALSE, FALSE);
                    gw = text_btn(fui, x + 8, r2, T("Split Cells"), "table.split", FALSE, FALSE);
                    x = w > gw ? w : gw;
                }
            }
            grp_end(&x, N_("Rows & Columns"));
        }
        break;
    case TAB_LAYOUT:
        w = text_btn(fui, x, r1, T("Margins"), "layout.margins", FALSE, FALSE);
        gw = text_btn(fui, x, r2, T("Orientation"), "layout.orientation", FALSE, FALSE);
        w = w > gw ? w : gw;
        x = text_btn(fui, w + 4, r1, T("Size"), "layout.size", FALSE, FALSE);
        gw = text_btn(fui, w + 4, r2, T("Line Numbers"), "layout.lineNumbers", D->lnnum != LN_NONE, FALSE);
        lnum_x = w + 4;
        if (gw > x) x = gw;
        hyph_x = lnum_x;
        if (gfx_mode == GFX_RTG) {
            hyph_x = x + 4;
            x = text_btn(fui, x + 4, r1, T("Hyphenation"), "layout.hyphenation", D->autohyph != 0, FALSE);
        }
        margins_x = grp_x;
        grp_end(&x, N_("Page Setup"));
        lw = font_textw(fui, T("Right:"));
        if (font_textw(fui, T("Left:")) > lw) lw = font_textw(fui, T("Left:"));
        lw += 6;
        fmt_len(nb, st->lind, FALSE);
        w = spin(x, r1, lw, T("Left:"), nb, "para.indents?l-", "para.indents?l+");
        fmt_len(nb, st->rind, FALSE);
        spin(x, r2, lw, T("Right:"), nb, "para.indents?r-", "para.indents?r+");
        x = w + 12;
        lw = font_textw(fui, T("Before:"));
        if (font_textw(fui, T("After:")) > lw) lw = font_textw(fui, T("After:"));
        lw += 6;
        fmt_len(nb, st->sb, TRUE);
        w = spin(x, r1, lw, T("Before:"), nb, "para.spacing?b-", "para.spacing?b+");
        fmt_len(nb, st->sa, TRUE);
        spin(x, r2, lw, T("After:"), nb, "para.spacing?a-", "para.spacing?a+");
        x = w + 8;
        w = text_btn(fui, x, r1, T("Paragraph Settings"), "para.dialog", FALSE, FALSE);
        keep_x = x;
        gw = text_btn(fui, x, r2, T("Line and Page Breaks"), "para.keep", FALSE, FALSE);
        x = w > gw ? w : gw;
        grp_end(&x, N_("Paragraph"));
        break;
    case TAB_DESIGN:
        wm_x = x;
        x = big_btn(x, r1, r2, T("Watermark"), "design.watermark", D->wmark != NULL, FALSE) + 8;
        {                                   /* Seitenfarbe: Farbfeld, Seitenrahmen: Kasten */
            LONG s = fui->lineh - 4;
            w = text_btn(fui, x + s + 8, r1, T("Page Color"), "design.pageColor", FALSE, FALSE);
            rfill(x + 2, r1 + 2, s, s, C_UIDIM);
            rfill(x + 3, r1 + 3, s - 2, s - 2, D->pagecolor ? GFX_RGB(D->pagecolor & 0xFFFFFF) : C_PAPER);
            radd(x, r1, w - x, fui->lineh + 2, "design.pageColor");
            pc_x = x;
            pc_y = r1 + fui->lineh + 2;
            gw = text_btn(fui, x + s + 8, r2, T("Page Borders"), "design.pageBorders", D->pgborder, FALSE);
            rfill(x + 2, r2 + 2, s, 1, C_UITEXT);
            rfill(x + 2, r2 + 1 + s, s, 1, C_UITEXT);
            rfill(x + 2, r2 + 2, 1, s, C_UITEXT);
            rfill(x + 1 + s, r2 + 2, 1, s, C_UITEXT);
            radd(x, r2, gw - x, fui->lineh + 2, "design.pageBorders");
            x = w > gw ? w : gw;
        }
        grp_end(&x, N_("Page Background"));
        break;
    case TAB_REFS:
        x = big_btn(x, r1, r2, T("Table of Contents"), "references.toc", st->intoc, FALSE);
        x = text_btn(fui, x + 4, r1, T("Update Table"), "references.updateToc", FALSE, !st->hastoc);
        grp_end(&x, N_("Table of Contents"));
        x = big_btn(x, r1, r2, T("Insert Footnote"), "references.footnote", FALSE, FALSE) + 4;
        w = text_btn(fui, x, r1, T("Insert Endnote"), "references.endnote", FALSE, FALSE);
        gw = text_btn(fui, x, r2, T("Next Footnote"), "references.nextFootnote", FALSE, FALSE);
        x = w > gw ? w : gw;
        grp_end(&x, N_("Footnotes"));
        break;
    case TAB_REVIEW:
        x = big_btn(x, r1, r2, T("Spelling & Grammar"), "review.spelling", FALSE, FALSE);
        w = text_btn(fui, x + 2, r1, T("AutoCorrect"), "review.autoCorrect", doc_autocorr != 0, FALSE);
        x = text_btn(fui, x + 2, r2, T("Word Count"), "review.wordCount", FALSE, FALSE);
        if (w > x) x = w;
        grp_end(&x, N_("Proofing"));
        lang_x = x;
        lang_y = r1 + fui->lineh + 2;
        w = text_btn(fui, x, r1, T("Language"), "proof.lang", FALSE, FALSE);
        gw = text_btn(fui, x, r2, T("Check Spelling as You Type"), "proof.show", proof_show, FALSE);
        x = w > gw ? w : gw;
        grp_end(&x, N_("Language"));
        if (gfx_mode != GFX_RTG) {          /* ECS: schmal, zwei Zeilen */
            w = text_btn(fui, x, r1, T("New Comment"), "review.newComment", FALSE, FALSE);
            gw = text_btn(fui, x, r2, T("Delete"), "review.deleteComment", FALSE, FALSE);
            gw = text_btn(fui, gw + 2, r2, "<", "review.previousComment", FALSE, FALSE);
            gw = text_btn(fui, gw + 2, r2, ">", "review.nextComment", FALSE, FALSE);
            x = w > gw ? w : gw;
        } else {
            x = big_btn(x, r1, r2, T("New Comment"), "review.newComment", FALSE, FALSE) + 4;
            w = text_btn(fui, x, r1, T("Delete"), "review.deleteComment", FALSE, FALSE);
            gw = text_btn(fui, x, r2, T("Previous"), "review.previousComment", FALSE, FALSE);
            x = w > gw ? w : gw;
            x = text_btn(fui, x + 2, r2, T("Next"), "review.nextComment", FALSE, FALSE);
        }
        grp_end(&x, N_("Comments"));
        if (gfx_mode == GFX_RTG) {          /* Nachverfolgung (ECS: Menue) */
            x = big_btn(x, r1, r2, T("Track Changes"), "review.trackChanges", D->track != 0, FALSE);
            grp_end(&x, N_("Tracking"));
            acc_x = x;
            w = text_btn(fui, x, r1, T("Accept"), "review.accept", FALSE, FALSE);
            gw = text_btn(fui, x, r2, T("Previous"), "review.previousChange", FALSE, FALSE);
            rej_x = (w > gw ? w : gw) + 2;
            w = text_btn(fui, rej_x, r1, T("Reject"), "review.reject", FALSE, FALSE);
            gw = text_btn(fui, rej_x, r2, T("Next"), "review.nextChange", FALSE, FALSE);
            x = w > gw ? w : gw;
            grp_end(&x, N_("Changes"));
        }
        break;
    case TAB_MAIL:
        {                                   /* Serienbrief: Liste, Feld, Fertigstellen */
            char rb[48];
            x = big_btn(x, r1, r2, T("Select Recipients"), "mailings.recipients", FALSE, FALSE);
            if (mm.nr > 0) {
                sprintf(rb, "%s: %ld", T("Recipients"), (long)mm.nr);
                x = rtext(fui, x + 6, r2 + 1, rb, C_UIDIM, -1) + 4;
            }
        }
        grp_end(&x, N_("Start Mail Merge"));
        mf_x = x;
        x = big_btn(x, r1, r2, T("Insert Merge Field"), "mailings.insertField", FALSE, mm.nf == 0);
        grp_end(&x, N_("Write & Insert Fields"));
        x = big_btn(x, r1, r2, T("Finish & Merge"), "mailings.finish", FALSE, mm.nr == 0);
        grp_end(&x, N_("Finish"));
        break;
    case TAB_VIEW:
        w = text_btn(fui, x, r1, T("Print Layout"), "view.printLayout", TRUE, FALSE);
        gw = text_btn(fui, x, r2, T("Focus"), "view.focus", FALSE, FALSE);
        x = w > gw ? w : gw;
        grp_end(&x, N_("Views"));
        w = text_btn(fui, x, r1, T("Ruler"), "view.ruler", ui_show_ruler, FALSE);
        gw = text_btn(fui, x, r2, T("Navigation Pane"), "view.navigationPane", navw > 0, FALSE);
        x = w > gw ? w : gw;
        grp_end(&x, N_("Show"));
        w = text_btn(fui, x, r1, T("Screen Mode..."), "view.screenMode", FALSE, FALSE);
        if (gfx_inwin || (gfx_mode == GFX_RTG && gfx_wb_ok()))
            w = text_btn(fui, w + 4, r1, T("Workbench Window"), "view.wbWindow", gfx_inwin, FALSE);
        if (gfx_mode == GFX_RTG) {
            gw = text_btn(fui, x, r2, T("High Contrast"), "view.contrast", gfx_hicontrast, FALSE);
            if (gw > w) w = gw;
            gw = text_btn(fui, gw + 4, r2, T("Dark Mode"), "view.darkMode", gfx_dark, FALSE);
            if (gw > w) w = gw;
        } else {
            char t[40];
            fmt1(t, T("{n} Colors"), "{n}", 1L << gfx_planes);
            colr_x = x;
            gw = text_btn(fui, x, r2, t, "view.colors", FALSE, FALSE);
            if (gw > w) w = gw;
        }
        x = w;
        grp_end(&x, N_("Display"));
        w = text_btn(fui, x, r1, T("Zoom"), "view.zoom", FALSE, FALSE);
        w = text_btn(fui, w + 4, r1, "100%", "view.zoom100", view_zoom_mode == ZM_PCT && view_zoom == 100, FALSE);
        gw = text_btn(fui, x, r2, T("One Page"), "view.onePage", view_zoom_mode == ZM_PAGE, FALSE);
        gw = text_btn(fui, gw + 4, r2, T("Page Width"), "view.pageWidth", view_zoom_mode == ZM_WIDTH, FALSE);
        zoom_x = x;
        zoom_y = r1 + fui->lineh + 2;
        x = w > gw ? w : gw;
        grp_end(&x, N_("Zoom"));
        break;
    case TAB_HELP:
        w = text_btn(fui, x, r1, T("User Guide"), "help.guide", FALSE, FALSE);
        gw = text_btn(fui, x, r2, T("Keyboard Shortcuts"), "help.help", FALSE, FALSE);
        x = w > gw ? w : gw;
        w = text_btn(fui, x + 4, r1, T("Check for Updates"), "help.checkUpdates", FALSE, FALSE);
        gw = text_btn(fui, x + 4, r2, T("About"), "help.about", FALSE, FALSE);
        x = w > gw ? w : gw;
        grp_end(&x, N_("Help"));
        break;
    default:
        font_text(fui, x, r1 + 2, T("Not available in this version yet."), C_UIDIM, -1);
    }
}

/* Gruppen: Bit 0 Zwischenablage, 1 Schriftart, 2 Absatz, 3 Formatvorlagen, 4 Bearbeitung */
#define RB_ALL 0xFF
static LONG gxs[6];

/* Name einer Formatvorlage in der Sprache der Oberflaeche */
static const char *style_name(LONG st)
{
    static const char *const nm[ST_USER] = { N_("Normal"), N_("No Spacing"), N_("Title"),
        N_("Heading 1"), N_("Heading 2"), N_("Heading 3"), N_("Heading 4"), N_("Heading 5"), N_("Heading 6"),
        N_("Subtitle"), N_("Quote"), N_("List Paragraph") };
    return st < ST_USER ? T(nm[st]) : doc_sty_name(st);
}

static void draw_ribbon_(LONG mask);
static void draw_ribbon(LONG mask)
{
    if (!ui_focus)
        draw_ribbon_(mask);
}
static void draw_ribbon_(LONG mask)
{
    static const struct { const char *n; UBYTE st; const char *cmd; } gal[] = {
        { N_("Normal"), ST_NORMAL, "para.normal" },
        { N_("No Spacing"), ST_NOSPACING, "para.noSpacing" },
        { N_("Heading 1"), ST_HEAD1, "para.heading1" },
        { N_("Heading 2"), ST_HEAD2, "para.heading2" },
        { N_("Heading 3"), ST_HEAD3, "para.heading3" },
        { N_("Title"), ST_TITLE, "para.title" },
    };
    static const char *const acmd[4] = { "para.alignLeft", "para.alignCenter", "para.alignRight", "para.justify" };
    LONG u = fui->lineh, x, i, gx, r1, r2, rl, w, gw, gi, rl_end, tgap;
    BOOL ecs = gfx_mode == GFX_ECS;
    LONG resv = ecs ? 60 : 90, icw = 0;  /* Platz fuer die Gruppe Bearbeitung */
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
    if (rfull) {
        gfx_fill(0, y_tab0, SW, y_rib - y_tab0, C_CHROME);
        if (ecs || gfx_inwin)
            draw_search();
    }
    x = ecs ? 4 : gapx;
    tgap = gapx * 2;
    if (ecs && rfull) {                 /* ECS: freien Platz neben dem Suchfeld gleichmaessig verteilen */
        LONG sum = 0, room = SW - 2 * gapx - SEARCH_W - x - 4;
        for (i = 0; i < 11; i++)
            sum += font_textw(i == cur_tab ? fuib : fui, T(tabs[i]));
        tgap = (room - sum) / 10;
        if (tgap > 16) tgap = 16;
        if (tgap < 6) tgap = 6;
    }
    for (i = 0; i < 11 && rfull; i++) {
        static const char *const tcmd[11] = { "file.backstage", "ui.tab?1", "ui.tab?2", "ui.tab?3", "ui.tab?4",
            "ui.tab?5", "ui.tab?6", "ui.tab?7", "ui.tab?8", "ui.tab?9", "ui.tab?10" };
        const char *t = T(tabs[i]);
        BOOL on = i == cur_tab;
        LONG tw = font_textw(on ? fuib : fui, t);
        LONG ty = y_tab0 + (gfx_inwin ? 5 : 2);     /* Fenster: Zeile ist so hoch wie das Suchfeld */
        if (x + tw > SW - gapx - (ecs || gfx_inwin ? SEARCH_W + gapx : 0))
            break;
        font_text(on ? fuib : fui, x, ty, t, on ? C_ACCENT : C_UITEXT, -1);
        if (on)
            gfx_fill(x, ty + 1 + u, tw, ecs ? 2 : 3, C_ACCENT);
        add_btn(x - 3, y_tab0, tw + 6, y_rib - y_tab0, tcmd[i]);
        x += tw + tgap;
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
            rfill(gxs[gi] - 3, r1 - 1, gxs[gi + 1] - 2 * gapx - gxs[gi] + 3, rl - r1 + 1, C_CHROME); /* Knoepfe ragen 3 vor */ \
        gxs[gi] = x; } while (0)
#define GROUP_END(name) do { \
        const char *gn_ = T(name); LONG lw_ = font_textw(fui, gn_); \
        if (x - gx < lw_) x = gx + lw_; \
        rd = rfull; \
        rtext(fui, gx + (x - gx - lw_) / 2, rl, gn_, C_UIDIM, -1); \
        x += gapx; if (rfull) vline(x, y_rib + 4, y_rib1 - y_rib - 8, C_SEP); \
        gx = x += gapx; gi++; gxs[gi] = x; } while (0)

    if (cur_tab != TAB_HOME) {
        /* erst mit Symbolen messen (leerer Ausschnitt): passt der Reiter nicht, nur Text */
        static LONG key = -1;
        static BOOL fits;
        LONG k = SW << 7 | cur_tab << 3 | (mm.nr > 0) << 2 | (st.intbl != 0) << 1 | (lang_de != 0);
        if (k != key) {
            LONG nb0 = nbtn;
            key = k;
            ic_on = ic_meas = TRUE;
            gfx_clip(0, 0, 0, 0);
            draw_other_tab(&st, x, r1, r2, rl);
            gfx_noclip();
            nbtn = nb0;
            ic_meas = FALSE;
            fits = grp_x - (ecs ? 6 : 10) <= SW;
        }
        ic_on = fits;
        draw_other_tab(&st, x, r1, r2, rl);
        goto out;
    }
    ic_on = !ecs && SW >= 1100;
    if (ic_on) {
        icw = IC_W + 3;
        resv += 2 * icw;
    }
    /* Zwischenablage */
    GROUP_BEGIN();
    w = big_btn(x, r1, r2, T("Paste"), "edit.paste", FALSE, FALSE);
    gw = text_btn(fui, w + 2, r1, T("Cut"), "edit.cut", FALSE, !doc_has_sel(D));
    i = text_btn(fui, w + 2, r2, T("Copy"), "edit.copy", FALSE, !doc_has_sel(D));
    x = gw > i ? gw : i;
    if (!ecs)                           /* ECS: nur im Menue und mit Strg+Umschalt+C/V */
        x = text_btn(fui, x + 2, r1 + u / 2, T("Format Painter"), "edit.formatPainter", fp_on, FALSE);
    GROUP_END(N_("Clipboard"));

    /* Schriftart */
    GROUP_BEGIN();
    w = ecs ? 96 : 150;
    rfill(x, r1, w, u + 2, C_FIELD);
    {
        char fn[52];
        const char *n = st.face == 255 ? "" : st.face ? doc_face_name(st.face) : "Source Sans 3";
        LONG k = 0;
        while (n[k] && k < 50) {            /* auf die Feldbreite kuerzen */
            fn[k] = n[k];
            fn[++k] = 0;
            if (font_textw(fui, fn) > w - 8) {
                fn[--k] = 0;
                break;
            }
        }
        fn[k] = 0;
        rtext(fui, x + 4, r1 + 1, fn, C_UITEXT, C_CHROME);
    }
    radd(x, r1, w, u + 2, "format.font");
    font_x = x;
    font_y = r1 + u + 2;
    rfill(x + w + 4, r1, 26, u + 2, C_FIELD);
    if (st.size)
        sprintf(nb, "%ld", (long)st.size);
    else
        nb[0] = 0;
    rtext(fui, x + w + 8, r1 + 1, nb, C_UITEXT, C_CHROME);
    radd(x + w + 4, r1, 26, u + 2, "format.size");
    i = pm_btn(x + w + 32, r1, "A", TRUE, "format.growFont");
    i = pm_btn(i, r1, "A", FALSE, "format.shrinkFont");
    /* Gross/Klein: "Aa" mit Pfeil; Formatierung loeschen: "A" mit Radierer */
    case_x = i + 2;
    case_y = r1 + u + 2;
    if (!ecs) {                         /* ECS: zu schmal, Menue und Umschalt+F3 reichen */
        LONG ax = text_btn(fui, i + 2, r1, "Aa", "format.changeCase", FALSE, FALSE);   /* nicht gi: zaehlt die Gruppen */
        rfill(ax, r1 + u / 2, 5, 1, C_UITEXT);
        rfill(ax + 1, r1 + u / 2 + 1, 3, 1, C_UITEXT);
        rfill(ax + 2, r1 + u / 2 + 2, 1, 1, C_UITEXT);
        radd(ax, r1, 8, u + 2, "format.changeCase");
        i = clear_btn(ax + 10, r1);
    }
    rl_end = i;
    size_x = x + w + 4;
    size_y = r1 + u + 2;
    i = text_btn(fuib, x, r2, "B", "format.bold", (st.attr & A_BOLD) != 0, FALSE);
    i = text_btn(fuii, i + 2, r2, "I", "format.italic", (st.attr & A_ITALIC) != 0, FALSE);
    gw = text_btn(fui, i + 2, r2, "U", "format.underline", (st.attr & A_UNDER) != 0, FALSE);
    rfill(i + 6, r2 + u - 1, gw - i - 8, hl, C_UITEXT);
    i = gw;
    gw = text_btn(fui, i + 2, r2, "ab", "format.strikethrough", (st.attr & A_STRIKE) != 0, FALSE);
    rfill(i + 6, r2 + u / 2 + 1, gw - i - 8, hl, C_UITEXT);
    if (!ecs) {                         /* ECS: zu schmal, Menue und Strg+#/+ reichen */
        i = text_btn(fui, gw + 2, r2, "x\xE2\x82\x82", "format.subscript", (st.attr & A_SUB) != 0, FALSE);
        gw = text_btn(fui, i + 2, r2, "x\xC2\xB2", "format.superscript", (st.attr & A_SUP) != 0, FALSE);
    }
    /* Textmarker: "ab" mit Farbbalken und Pfeil */
    i = gw + 4;
    gw = text_btn(fui, i, r2, "ab", "format.highlight", FALSE, FALSE);
    rfill(i + 3, r2 + u - 2, gw - i - 6, 3, !GFX_RICH ? C_CHROME : GFX_RGB(hl_rgb[last_hilite]));
    rfill(gw + 1, r2 + u / 2 - 1, 5, 1, C_UITEXT);
    rfill(gw + 2, r2 + u / 2, 3, 1, C_UITEXT);
    rfill(gw + 3, r2 + u / 2 + 1, 1, 1, C_UITEXT);
    radd(gw, r2, 8, u + 2, "format.highlightPicker");
    hil_x = i;
    gw += 8;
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
    if (ecs)
        gw = clear_btn(gw + 2, r2);
    x = rl_end > gw ? rl_end : gw;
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
        if (view_show_marks)
            rfill(x + 4 * 22 - 3, r1 - 1, 22, u + 2, C_BTNON);
        rtext(fui, x + 4 * 22 + 2, r1 + 1, "\xC2\xB6", C_UITEXT, view_show_marks ? C_CHROME : -1);
        radd(x + 4 * 22 - 3, r1 - 1, 22, u + 2, "view.formattingMarks");
        if (!ecs) {                         /* Sortieren: "AZ" mit Pfeil nach unten */
            LONG bx = x + 5 * 22, ay = r1 + 2, k;
            LONG ex = rtext(fui, bx, r1 + 1, "AZ", C_UITEXT, -1);
            rfill(ex + 3, ay, 1, u - 4, C_ACCENT);
            for (k = 1; k <= 2; k++)
                rfill(ex + 3 - k, ay + u - 5 - k, 2 * k + 1, 1, C_ACCENT);
            radd(bx - 3, r1 - 1, ex - bx + 10, u + 2, "para.sort");
            /* Listenbibliothek: gestufte Zeilen mit Pfeil */
            bx = ex + 14;
            for (k = 0; k < 3; k++) {
                rfill(bx + k * 3, r1 + 3 + k * 5, 2, 2, C_ACCENT);
                rfill(bx + k * 3 + 4, r1 + 3 + k * 5, 11 - k * 3, 1, C_UITEXT);
            }
            rfill(bx + 18, r1 + u / 2, 5, 1, C_UITEXT);
            rfill(bx + 19, r1 + u / 2 + 1, 3, 1, C_UITEXT);
            rfill(bx + 20, r1 + u / 2 + 2, 1, 1, C_UITEXT);
            radd(bx - 3, r1 - 1, 28, u + 2, "para.multilevel");
            list_x = bx - 3;
        }
    }
    for (i = 0; i < 4; i++) {
        LONG bx = x + i * 22;
        if (st.align == i)
            rfill(bx - 3, r2 - 1, 20, u + 2, C_BTNON);
        align_icon(bx, r2 + 2, i);
        radd(bx - 3, r2 - 1, 20, u + 2, acmd[i]);
    }
    /* Zeilenabstand: Symbol mit Doppelpfeil */
    {
        LONG bx = x + 4 * 22, by = r2 + 1, k;
        for (k = 0; k < 4; k++)
            rfill(bx + 6, by + 1 + k * 4, 9, 2, C_UITEXT);
        rfill(bx + 1, by, 1, u - 2, C_ACCENT);
        rfill(bx, by + 1, 3, 1, C_ACCENT);
        rfill(bx, by + u - 4, 3, 1, C_ACCENT);
        radd(bx - 3, r2 - 1, 22, u + 2, "para.lineSpacing");
        linesp_x = bx - 3;
        linesp_y = r2 + u + 2;
        bdr_x = shd_x = bx - 3;
        if (!ecs) {                         /* Rahmenlinien: Quadrat gepunktet, unten durchgezogen */
            LONG qx = bx + 22, qy = r2 + 2, qs = u - 4;
            for (k = 0; k < qs; k += 2) {
                rfill(qx + k, qy, 1, 1, C_UIDIM);
                rfill(qx, qy + k, 1, 1, C_UIDIM);
                rfill(qx + qs - 1, qy + k, 1, 1, C_UIDIM);
                rfill(qx + k, qy + qs / 2, 1, 1, C_UIDIM);
            }
            rfill(qx, qy + qs - 1, qs, 2, C_UITEXT);
            radd(qx - 3, r2 - 1, qs + 6, u + 2, "para.bottomBorder");
            rfill(qx + qs + 3, r2 + u / 2 - 1, 5, 1, C_UITEXT);
            rfill(qx + qs + 4, r2 + u / 2, 3, 1, C_UITEXT);
            rfill(qx + qs + 5, r2 + u / 2 + 1, 1, 1, C_UITEXT);
            radd(qx + qs + 2, r2 - 1, 8, u + 2, "para.borders");
            bdr_x = qx - 3;
            /* Schattierung: Farbfeld mit Rand, Pfeil fuer die Farben */
            qx += qs + 14;
            rfill(qx, qy, qs, qs - 4, C_UIDIM);
            rfill(qx + 1, qy + 1, qs - 2, qs - 6, C_PAPER);
            rfill(qx, qy + qs - 2, qs, 3, GFX_RGB(last_shd & 0xFFFFFF));
            radd(qx - 3, r2 - 1, qs + 6, u + 2, "para.shading");
            rfill(qx + qs + 3, r2 + u / 2 - 1, 5, 1, C_UITEXT);
            rfill(qx + qs + 4, r2 + u / 2, 3, 1, C_UITEXT);
            rfill(qx + qs + 5, r2 + u / 2 + 1, 1, 1, C_UITEXT);
            radd(qx + qs + 2, r2 - 1, 8, u + 2, "para.shadingPicker");
            shd_x = qx - 3;
        }
    }
    x += ecs ? 5 * 22 - 6 : 5 * 22 + 2 * (u + 6) + 10;
    GROUP_END(N_("Paragraph"));

    /* Formatvorlagen */
    GROUP_BEGIN();
    {
        LONG bw = ecs ? 66 : 100, bh = rl - r1 - 3;
        for (i = 0; i < (LONG)(sizeof(gal) / sizeof(gal[0])); i++) {
            LONG bx = x + i * (bw + 4);
            const char *n = T(gal[i].n);
            Font *pf = ST_IS_HEAD(gal[i].st) ? fuib : fui;
            if (bx + bw > SW - 6 * gapx - resv)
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
                          ST_IS_HEAD(gal[i].st) ? (gfx_dark ? GFX_RGB(0x8CB8EC) : C_HEADING) : C_UITEXT,
                          ST_IS_HEAD(gal[i].st) ? -1 : C_CHROME);
                font_text(fui, bx + (bw - font_textw(fui, n)) / 2, r1 + bh - u - 2, n, C_UITEXT, C_CHROME);
                gfx_noclip();
            }
            radd(bx, r1, bw, bh, gal[i].cmd);
        }
        if (i == 0) {                   /* kein Feld passt: Klappliste mit der aktuellen Vorlage */
            LONG fw = SW - 6 * gapx - resv - x;
            const char *n = style_name(st.style);
            if (fw > 90) fw = 90;
            if (fw < 50) fw = 50;
            rfill(x, r1, fw, u + 2, C_FIELD);
            if (rd) {
                gfx_clip(x, r1, x + fw - 10, r1 + u + 2);
                font_text(fui, x + 3, r1 + 1, n, C_UITEXT, C_CHROME);
                gfx_noclip();
            }
            rfill(x + fw - 8, r1 + u / 2, 5, 1, C_UITEXT);
            rfill(x + fw - 7, r1 + u / 2 + 1, 3, 1, C_UITEXT);
            rfill(x + fw - 6, r1 + u / 2 + 2, 1, 1, C_UITEXT);
            radd(x, r1, fw, u + 2, "para.stylePicker");
            style_x = x;
            style_y = r1 + u + 2;
            i = 1;
            bw = fw;
        } else
            style_y = 0;                    /* cmd_stylepick: am Pfeil der Gruppe */
        x += i * (bw + 4) - 4;
    }
    {                                   /* Pfeil rechts unten wie Words Startfeld: Vorlage aendern */
        LONG lw = font_textw(fui, T("Styles"));
        if (x - gx < lw + 18)
            x = gx + lw + 18;
        rfill(x - 8, rl + u / 2 - 2, 5, 1, C_UITEXT);
        rfill(x - 7, rl + u / 2 - 1, 3, 1, C_UITEXT);
        rfill(x - 6, rl + u / 2, 1, 1, C_UITEXT);
        radd(x - 14, rl - 1, 16, u + 2, "para.styleMenu");
        stmenu_x = x - 14;
    }
    GROUP_END(N_("Styles"));

    /* Bearbeitung */
    GROUP_BEGIN();
    gw = font_textw(fui, T("Find")) > font_textw(fui, T("Select All")) ? font_textw(fui, T("Find")) : font_textw(fui, T("Select All"));
    if (x + gw + icw + 16 < SW) {             /* nur wenn die Gruppe ganz passt (ECS, deutsch) */
        LONG x2 = x + font_textw(fui, T("Find")) + 28 + icw;
        gw = text_btn(fui, x, r1, T("Find"), "nav.find", FALSE, FALSE);
        if (x2 + font_textw(fui, T("Replace")) + icw + 16 < SW)
            gw = text_btn(fui, x2, r1, T("Replace"), "nav.replace", FALSE, FALSE);
        i = text_btn(fui, x, r2, T("Select All"), "select.all", FALSE, FALSE);
        x = gw > i ? gw : i;
        GROUP_END(N_("Editing"));
    }
out:
#undef GROUP_END
#undef GROUP_BEGIN
    if (rfull)
        hline(0, y_rib1 - hl, SW, C_SEP);
    rd = TRUE;
}

/* ---------- Lineal ----------
 * Wie Word: Raender grau, Textbereich weiss, Zaehlung in cm ab dem linken Rand.
 * Marken: Erstzeile (Dreieck oben), haengend (Dreieck unten), Kasten (beides),
 * rechter Einzug (Dreieck unten rechts). */
static LONG rul_l, rul_f, rul_r;        /* angezeigte Einzuege in Twips */
static LONG rul_drag;                   /* 0 keine, 1 Erstzeile, 2 haengend, 3 Kasten, 4 rechts, 5 Tabstopp */
static LONG rul_t;                      /* gezeigter Tabstopp-Satz (doc_tabs) */
static TabSet rul_ts;                   /* beim Ziehen: die uebrigen Stopps */
static TabStop rul_cur;                 /* der gezogene; pos < 0: vom Lineal gezogen = loeschen */
static LONG rul_px;                     /* Mausposition beim Anfassen */
static BOOL rul_moved, rul_new;
static UBYTE tab_al;                    /* Ausrichtung neuer Stopps: die zuletzt gewaehlte */

static void eff_indents(LONG *l, LONG *f, LONG *r)
{
    Para *p = D->p[D->caret.p];
    *l = p->lind + (p->list ? 720 * p->level + 360 : 0);
    *f = p->list ? -360 : p->find;
    *r = p->rind;
}

static void tri(LONG x, LONG y, BOOL down)
{
    LONG i;
    for (i = 0; i < 4; i++)
        gfx_fill(x - (down ? 4 - i : i), y + i, down ? 9 - 2 * i : 1 + 2 * i, 1, C_UIDIM);
}

/* Tabstopp-Marke 7x6: L, umgedrehtes T, gespiegeltes L, T mit Punkt */
static void tab_mark(LONG x, LONG y, LONG al, LONG c)
{
    LONG l = al == TA_LEFT ? 0 : al == TA_RIGHT ? -5 : -3, w = al == TA_LEFT || al == TA_RIGHT ? 6 : 7;
    gfx_fill(x, y, al == TA_LEFT || al == TA_RIGHT ? 2 : 1, 6, c);
    if (al == TA_RIGHT) l++;
    gfx_fill(x + l, y + 5, w, hl > 1 ? 2 : 1, c);
    if (al == TA_DEC)
        gfx_fill(x + 2, y + 1, 2, 2, c);
}

static void draw_ruler(void)
{
    LONG rh = fui->lineh, cm = view_tw(567), x0 = textx, i, y = y_ruler;
    LONG xr = textx + textw - view_tw(rul_r), xl = textx + view_tw(rul_l), xf = textx + view_tw(rul_l + rul_f);
    if (ui_focus)
        return;
    gfx_noclip();
    gfx_fill(0, y_rib1, SW, vtop - y_rib1, C_CANVAS);
    gfx_fill(pagex, y, pagew, rh, C_CHROME);
    gfx_fill(textx, y, textw, rh, C_FIELD);
    gfx_clip(pagex, y, pagex + pagew, y + rh);
    for (i = -(textx - pagex) * 4 / cm; x0 + i * cm / 4 < pagex + pagew; i++) {
        LONG tx = x0 + i * cm / 4;
        if (i == 0)
            continue;
        if (i % 4 == 0) {
            char nb[12];
            sprintf(nb, "%ld", (long)(i < 0 ? -i / 4 : i / 4));
            font_text(fui, tx - font_textw(fui, nb) / 2, y, nb, C_UIDIM, tx >= textx && tx < textx + textw ? C_CHROME : -1);
        } else if (i % 2 == 0)
            gfx_fill(tx, y + rh / 2 - 2, 1, 5, C_UIDIM);
        else
            gfx_fill(tx, y + rh / 2, 1, 1, C_UIDIM);
    }
    /* Einzugsmarken */
    tri(xf, y, TRUE);
    tri(xl, y + rh - 8, FALSE);
    gfx_fill(xl - 4, y + rh - 4, 9, 3, C_UIDIM);
    tri(xr, y + rh - 8, FALSE);
    if (!D->p[D->caret.p]->tbl) {       /* Tabstopps des Absatzes */
        const TabSet *ts = rul_drag == 5 ? &rul_ts : doc_tabs(rul_t);
        for (i = 0; i < ts->n; i++)
            tab_mark(textx + view_tw(ts->t[i].pos), y + rh - 8, ts->t[i].al, C_UITEXT);
        if (rul_drag == 5 && rul_cur.pos >= 0)
            tab_mark(textx + view_tw(rul_cur.pos), y + rh - 8, rul_cur.al, C_ACCENT);
    }
    gfx_noclip();
}

static void ruler_update(BOOL force)
{
    LONG l, f, r;
    eff_indents(&l, &f, &r);
    if (!force && l == rul_l && f == rul_f && r == rul_r && D->p[D->caret.p]->tabs == rul_t)
        return;
    rul_l = l; rul_f = f; rul_r = r;
    rul_t = D->p[D->caret.p]->tabs;
    if (ui_focus || !ui_show_ruler)
        return;
    draw_ruler();
    gfx_flush(0, y_ruler, SW, fui->lineh);
}

/* Lineal-Ziehen: TRUE, wenn eine Marke getroffen wurde */
static BOOL ruler_indent(LONG x, LONG y, LONG rh, LONG xl, LONG xf, LONG xr);
BOOL ui_ruler_down(LONG x, LONG y)
{
    LONG rh = fui->lineh, xl = textx + view_tw(rul_l), xf = textx + view_tw(rul_l + rul_f);
    LONG xr = textx + textw - view_tw(rul_r);
    if (ui_focus || !ui_show_ruler)
        return FALSE;
    if (y < y_ruler || y >= y_ruler + rh)
        return FALSE;
    rul_drag = 0;
    if (!D->p[D->caret.p]->list && ruler_indent(x, y, rh, xl, xf, xr))
        return TRUE;
    if (D->p[D->caret.p]->tbl || x < textx || x >= textx + textw)
        return FALSE;
    /* Tabstopp anfassen oder einen neuen setzen */
    {
        LONG i;
        rul_ts = *doc_tabs(D->p[D->caret.p]->tabs);
        rul_new = TRUE;
        for (i = 0; i < rul_ts.n; i++) {
            LONG tx = textx + view_tw(rul_ts.t[i].pos);
            if (x >= tx - 5 && x <= tx + 5) {
                rul_cur = rul_ts.t[i];
                doc_tabs_del(&rul_ts, rul_cur.pos);
                rul_new = FALSE;
                break;
            }
        }
        if (rul_new) {
            if (rul_ts.n >= TABS_MAX)
                return FALSE;
            rul_cur.al = tab_al;
            rul_cur.ld = TL_NONE;
        }
        rul_px = x;
        rul_moved = FALSE;
        rul_drag = 5;
        if (rul_new)
            ui_ruler_drag(x, y);
    }
    return TRUE;
}

static BOOL ruler_indent(LONG x, LONG y, LONG rh, LONG xl, LONG xf, LONG xr)
{
    if (x >= xf - 5 && x <= xf + 5 && y < y_ruler + rh / 2)
        rul_drag = 1;
    else if (x >= xl - 5 && x <= xl + 5)
        rul_drag = y >= y_ruler + rh - 4 ? 3 : 2;
    else if (x >= xr - 5 && x <= xr + 5)
        rul_drag = 4;
    return rul_drag != 0;
}

void ui_ruler_drag(LONG x, LONG y)
{
    LONG tw = view_px2tw(x - textx), full = D->pg_w - D->m_l - D->m_r, ol = rul_l;
    tw = (tw + (tw < 0 ? -71 : 71)) / 142 * 142;          /* auf 0,25 cm rasten */
    switch (rul_drag) {
    case 1: rul_f = tw - rul_l; break;
    case 2: rul_l = tw; rul_f = ol + rul_f - tw; break;
    case 3: rul_l = tw; break;
    case 4: rul_r = full - tw; break;
    case 5:
        if (!rul_new && !rul_moved && x > rul_px - 3 && x < rul_px + 3 && y >= y_ruler && y < y_ruler + fui->lineh)
            return;                         /* nur angeklickt */
        rul_moved = TRUE;
        if (y > y_ruler + 3 * fui->lineh || y < y_ruler - 2 * fui->lineh)
            rul_cur.pos = -1;               /* weggezogen */
        else
            rul_cur.pos = tw < 142 ? 142 : tw > full ? full : tw;
        break;
    default: return;
    }
    if (rul_l < 0) { rul_f += rul_l; rul_l = 0; }
    if (rul_l + rul_f < 0) rul_f = -rul_l;
    if (rul_r < 0) rul_r = 0;
    if (rul_l + 1440 > full - rul_r) rul_l = full - rul_r - 1440;
    draw_ruler();
    gfx_flush(0, y_ruler, SW, fui->lineh);
}

static void after_edit(Pos oc, Pos oa, BOOL ok);
static void tab_edit(LONG pos);
void ui_ruler_up(void)
{
    Pos oc = D->caret, oa = D->anchor;
    Para *p = D->p[D->caret.p];
    if (!rul_drag)
        return;
    if (rul_drag == 5) {
        BOOL ok = FALSE;
        rul_drag = 0;
        if (!rul_moved) {                   /* angeklickt: Eigenschaften des Stopps */
            draw_ruler();
            tab_edit(rul_cur.pos);
            return;
        }
        if (rul_cur.pos < 0 || doc_tabs_put(&rul_ts, rul_cur.pos, rul_cur.al, rul_cur.ld))
            ok = doc_set_pf(D, PF_TABS, doc_tabs_id(&rul_ts));
        after_edit(oc, oa, ok);
        ruler_update(TRUE);
        return;
    }
    rul_drag = 0;
    if (rul_l != p->lind || rul_f != p->find || rul_r != p->rind)
        after_edit(oc, oa, doc_set_indents(D, rul_l, rul_f, rul_r));
}

/* Meldung statt Seiten/Woerter links in der Statusleiste (NULL: aus) */
static char smsg[120];
static BOOL ar_old;                     /* Kopie eines nicht sauber beendeten Laufs da */
static LONG smsg_t;                     /* Ticks, bis die Meldung verschwindet; 0 = bleibt */
void ui_status_msg(const char *s)
{
    smsg_t = 0;
    if (s)
        strncpy(smsg, s, sizeof(smsg) - 1);
    else
        smsg[0] = 0;
    if (win)
        ui_status();
}
static void ui_status_brief(const char *s)      /* fuer etwa 3 Sekunden */
{
    ui_status_msg(s);
    smsg_t = 30;
}

void ui_status(void)
{
    char buf[200], a[80], b[80];
    LONG u = fui->lineh, y = y_stat + hl + (SH - y_stat - hl - u) / 2;
    LONG pg, npg;
    if (ui_focus)
        return;
    gfx_noclip();
    gfx_fill(0, y_stat, SW, SH - y_stat, C_STATUS);
    hline(0, y_stat, SW, C_SEP);
    view_page(&pg, &npg);
    fmt1(a, T("Page {page} of {pages}"), "{page}", pg);
    fmt1(b, a, "{pages}", npg);
    if (gfx_mode == GFX_ECS) {          /* Dateiname steht hier statt in der Titelzeile */
        const char *name = ui_file[0] ? (const char *)FilePart((STRPTR)ui_file) : T("Document1");
        strcpy(a, b);
        strncpy(b, name, 40);
        b[40] = 0;
        strcat(b, D->modified ? " *    " : "    ");
        strcat(b, a);
    }
    if (doc_has_sel(D)) {               /* wie upstream: "{selected} of {words} words" */
        char c[120];
        fmt1(c, T("{selected} of {words} words"), "{selected}", sel_words());
        fmt1(a, c, "{words}", doc_words(D));
    } else
        fmt1(a, T("{words} words"), "{words}", doc_words(D));
    if (smsg[0])
        strcpy(buf, smsg);
    else if (ar_old)                    /* bleibt stehen, bis wiederhergestellt/verworfen */
        strcpy(buf, T("Unsaved document found: File > Restore Unsaved Document..."));
    else
        sprintf(buf, "%s    %s    ", b, a);
    font_text(fui, 10, y, buf, C_UIDIM, -1);
    if (!smsg[0] && !ar_old) {
        char t[100];
        sprintf(t, "%s    ", b);
        st_wc0 = 10 + font_textw(fui, t);
        st_wc1 = st_wc0 + font_textw(fui, a);
    } else
        st_wc0 = st_wc1 = 0;
    if (!smsg[0] && !ar_old) {          /* Pruefsprache, anklickbar wie in Word */
        st_lang0 = 10 + font_textw(fui, buf);
        st_lang1 = font_text(fui, st_lang0, y, proof_name[proof_lang], C_UIDIM, -1);
    } else
        st_lang0 = st_lang1 = 0;
    /* rechts: Zoom "-  100 %  +" wie Word */
    {
        char z[16];
        LONG zw;
        sprintf(z, "%ld %%", (long)view_zoom_eff);
        LONG s = u / 2 | 1, cy = y + u / 2, t = hl;     /* Zeichen: s breit, Strich t */
        zw = font_textw(fui, "000 %");
        zs_end = SW - 6;
        zs_plus = zs_end - s - 10;
        zs_pct = zs_plus - zw - 10;
        zs_minus = zs_pct - s - 10;
        gfx_fill(zs_minus + 5, cy - t / 2, s, t, C_UITEXT);
        font_text(fui, zs_pct + (zw - font_textw(fui, z)) / 2 + 5, y, z, C_UITEXT, -1);
        gfx_fill(zs_plus + 5, cy - t / 2, s, t, C_UITEXT);
        gfx_fill(zs_plus + 5 + s / 2, cy - s / 2, 1, s, C_UITEXT);
    }
    if (ui_t_n)
        sprintf(buf, "%ld.%ld ms  (%ld.%ld / %ld.%ld)   %s %ldx%ld",
                (long)(ui_t_last / 1000), (long)(ui_t_last / 100 % 10),
                (long)(ui_t_sum / ui_t_n / 1000), (long)(ui_t_sum / ui_t_n / 100 % 10),
                (long)(ui_t_max / 1000), (long)(ui_t_max / 100 % 10),
                gfx_name(), (long)SW, (long)SH);
    else
        sprintf(buf, "%s %ldx%ld", gfx_name(), (long)SW, (long)SH);
    font_text(fui, zs_minus - font_textw(fui, buf) - 16, y, buf, C_UIDIM, -1);
    gfx_flush(0, y_stat, SW, SH - y_stat);
}

void ui_draw_all(void)
{
    view_geom();
    gfx_noclip();
    gfx_fill(0, 0, SW, SH, C_CANVAS);
    draw_title();
    draw_ribbon(RB_ALL);
    eff_indents(&rul_l, &rul_f, &rul_r);
    rul_t = D->p[D->caret.p]->tabs;
    draw_ruler();
    gfx_flush(0, 0, SW, vtop);
    view_draw_all();
    ui_status();
    gfx_noclip();
    gfx_flush(0, vtop, pagex, vbot - vtop);                 /* Arbeitsflaeche neben der Seite */
    gfx_flush(pagex + pagew + 2, vtop, sbx - pagex - pagew - 2, vbot - vtop);
    nav_draw();
}

/* Ribbon nur neu, wenn sich der angezeigte Zustand geaendert hat */
static BOOL last_sel;
void ui_update(void)
{
    State st;
    BOOL sel = doc_has_sel(D);
    LONG mask = 0;
    cur_state(&st);
    nav_update();
    if (cur_tab != TAB_HOME) {
        if (memcmp(&st, &shown, sizeof(st))) {
            draw_ribbon(RB_ALL);
            gfx_flush(0, y_rib, SW, y_rib1 - y_rib);
        }
        last_sel = sel;
        if (!rul_drag)
            ruler_update(FALSE);
        return;
    }
    if (sel != last_sel) mask |= 1 | 2;     /* Ausschneiden/Kopieren, Schriftknoepfe */
    if (st.attr != shown.attr || st.size != shown.size || st.color != shown.color || st.face != shown.face) mask |= 2;
    if (st.style != shown.style) mask |= 2 | 8;
    if (st.align != shown.align || st.list != shown.list) mask |= 4;
    last_sel = sel;
    if (!rul_drag)
        ruler_update(FALSE);
    if (mask) {
        draw_ribbon(mask);
        if (rx1 > rx0)
            gfx_flush(rx0, y_rib, rx1 - rx0, y_rib1 - y_rib);
    }
}

const char *ui_btn_at(LONG x, LONG y)
{
    LONG i;
    if (ui_focus)
        return NULL;
    if (y < y_tabs && x >= SW - SEARCH_W - gapx && x < SW - gapx)
        return "nav.find";                      /* Suchfeld in der Titelleiste */
    if (y >= y_stat && x >= st_lang0 && x < st_lang1)
        return "proof.lang?s";
    if (y >= y_stat && x >= st_wc0 && x < st_wc1)
        return "review.wordCount";
    if (y >= y_stat && x >= zs_minus && x < zs_end)  /* Zoom in der Statusleiste */
        return x < zs_pct ? "view.zoomOut" : x < zs_plus ? "view.zoom?s" : "view.zoomIn";
    for (i = 0; i < nbtn; i++)
        if (x >= btn[i].x && x < btn[i].x + btn[i].w && y >= btn[i].y && y < btn[i].y + btn[i].h)
            return btn[i].cmd;
    return NULL;
}

/* Knopf im Menueband: beim Druecken hervorheben, beim Loslassen ausfuehren;
   daneben losgelassen: nichts */
static Btn pbtn;
static BOOL p_on;
static ULONG p_t0;
static BOOL press_in(LONG x, LONG y)
{
    return x >= pbtn.x && x < pbtn.x + pbtn.w && y >= pbtn.y && y < pbtn.y + pbtn.h;
}
static void press_show(BOOL on)
{
    if (on == p_on)
        return;
    p_on = on;
    if (on) {
        gfx_press(pbtn.x, pbtn.y, pbtn.w, pbtn.h);
        p_t0 = tmr_us();
    } else
        gfx_flush(pbtn.x, pbtn.y, pbtn.w, pbtn.h);
}
BOOL ui_press(LONG x, LONG y)
{
    LONG i;
    if (ui_focus || y < y_rib || y >= y_rib1)
        return FALSE;
    for (i = 0; i < nbtn; i++) {
        pbtn = btn[i];
        if (press_in(x, y)) {
            if (cur_tab == TAB_HOME && !doc_has_sel(D) && (!strcmp(pbtn.cmd, "edit.cut") || !strcmp(pbtn.cmd, "edit.copy")))
                return FALSE;           /* grau */
            p_on = FALSE;
            press_show(TRUE);
            return TRUE;
        }
    }
    return FALSE;
}
void ui_press_move(LONG x, LONG y)
{
    press_show(press_in(x, y));
}
void ui_press_up(LONG x, LONG y)
{
    const char *cmd = press_in(x, y) ? pbtn.cmd : NULL;
    if (cmd && p_on && tmr_us() - p_t0 < 80000)
        Delay(4);                       /* kurzer Klick: trotzdem sichtbar */
    press_show(FALSE);
    if (cmd)
        ui_run(cmd);
}

/* ---------- Befehle ---------- */
static void ar_touch(void);
static void after_edit(Pos oc, Pos oa, BOOL ok)
{
    if (ok) {
        view_changed(oc, oa);
        ar_touch();
    }
    view_ensure_caret();
    view_flush();
    ui_update();
    if (title_mod != D->modified)
        ui_title();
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
    if (c == '"' || c == '\'' || c == ')' || c == '.' || c == '>' || c == ' ') {
        oc = D->caret;                  /* AutoKorrektur: eigener Undo-Schritt */
        oa = D->anchor;
        if (doc_autocorrect(D, c, proof_lang == PL_DE))
            after_edit(oc, oa, TRUE);
    }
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
    if (D->p[D->caret.p]->tbl) {        /* Tabelle: naechste/vorige Zelle */
        LONG n = D->n;
        BOOL was = D->modified;
        if (!doc_next_cell(D, shift ? -1 : 1))
            return;
        if (D->n != n) {                /* neue Zeile angehaengt */
            after_edit(oc, oa, TRUE);
            if (was != D->modified)
                ui_title();
        } else {
            Pos na = D->anchor, nc = D->caret;
            D->caret = oc;
            D->anchor = oa;
            ui_set_sel(na, nc);
            view_ensure_caret();
            view_flush();
        }
        return;
    }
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
static int st_h3(Doc *d)       { return doc_set_style(d, ST_HEAD3); }
static int st_title(Doc *d)    { return doc_set_style(d, ST_TITLE); }
static int al_l(Doc *d)        { return doc_set_align(d, AL_LEFT); }
static int al_c(Doc *d)        { return doc_set_align(d, AL_CENTER); }
static int al_r(Doc *d)        { return doc_set_align(d, AL_RIGHT); }
static int al_j(Doc *d)        { return doc_set_align(d, AL_JUSTIFY); }

/* Zwischenablage: Text ins System, Formatierung intern merken */
static Frag *iclip;
static UBYTE *iclip_txt;
static LONG iclip_len;
static StyDef *iclip_sty;               /* Vorlagen beim Kopieren, sobald ein anderes Dokument offen ist */

/* vor dem Wechsel des Dokuments: die Vorlagen der Kopie aufheben */
static void iclip_keep(void)
{
    if (iclip && !iclip_sty && (iclip_sty = malloc(sizeof(StyDef) * ST_NUM)))
        memcpy(iclip_sty, doc_sty, sizeof(StyDef) * ST_NUM);
}
static void iclip_restyle(void)
{
    if (iclip && iclip_sty) {
        doc_sty_import(iclip, iclip_sty);
        free(iclip_sty);
        iclip_sty = NULL;
    }
}

static void copy_sel(void)
{
    Pos a, b;
    if (!doc_has_sel(D))
        return;
    doc_sel(D, &a, &b);
    frag_free(iclip);
    free(iclip_txt);
    free(iclip_sty);
    iclip_sty = NULL;
    iclip = frag_copy(D, a, b);
    iclip_txt = iclip ? frag_to_bytes(iclip, doc_enc8, (int32_t *)&iclip_len) : NULL;
    if (iclip_txt)
        clip_write(iclip_txt, iclip_len);
}

static void cmd_copy(void)
{
    if (doc_has_sel(D)) {
        copy_sel();
        ui_status_brief(T("Copied to the clipboard"));
    }
}
static void cmd_cut(void)
{
    if (doc_has_sel(D)) {
        copy_sel();
        edit(doc_delete_sel);
        ui_status_brief(T("Cut to the clipboard"));
    }
}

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
    if (own)
        iclip_restyle();
    if (f)
        after_edit(oc, oa, doc_insert_frag(D, f));
    else
        ui_status_brief(T("There is no text on the clipboard"));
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
static void cmd_sub(void)    { toggle(A_SUB); }
static void cmd_sup(void)    { toggle(A_SUP); }
static void cmd_h3(void)     { edit(st_h3); }
static int f_clear(Doc *d)   { return doc_clear_format(d); }
static void cmd_clear(void)  { edit(f_clear); }
static void cmd_sort(void)
{
    BOOL tbl = D->p[D->caret.p]->tbl != 0;
    LONG r = sys_ask(tbl ? T("Sort the table rows by the first column (a bold first row stays on top).")
                         : T("Sort the selected paragraphs (without a selection: the whole document)."),
                     T("Ascending"), T("Descending"), T("Cancel"));
    Pos oc = D->caret, oa = D->anchor;
    if (r == 0)
        return;
    after_edit(oc, oa, tbl ? doc_table_sort(D, r == 2) : doc_sort_paras(D, r == 2));
    view_draw_all();
    view_flush();
}
static void tog_fx(UBYTE fx)
{
    Pos oc = D->caret, oa = D->anchor;
    after_edit(oc, oa, doc_toggle_fx(D, fx));
}
static void cmd_caps(void)    { tog_fx(FX_CAPS); }
static void cmd_scaps(void)   { tog_fx(FX_SMALL); }
static void cmd_dunder(void)  { tog_fx(FX_DUNDER); }
static void cmd_dstrike(void) { tog_fx(FX_DSTRIKE); }
static void cmd_marks(void)
{
    view_show_marks = !view_show_marks;
    view_draw_all();
    ui_update();
}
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
static void set_hilite(LONG h)
{
    Pos oc = D->caret, oa = D->anchor;
    after_edit(oc, oa, doc_set_hilite(D, h));
}
static void cmd_hilite(void) { set_hilite(last_hilite); }

static void cmd_pagenum(void)
{
    D->pagenum = !D->pagenum;
    D->modified = 1;
    ar_touch();
    view_draw_all();
    ui_title();
}

static void cmd_titlepg(void)
{
    D->titlepg = !D->titlepg;
    D->modified = 1;
    ar_touch();
    view_draw_all();
    view_flush();
    ui_title();
}

BOOL ui_form(const char *title, LONG n, const char *const *label, char (*val)[256]);

/* Kopf-/Fusszeile: drei Spalten wie Words Vorlage "Leer (drei Spalten)" */
static void hf_edit(int which)
{
    static const char *const lab[3] = { N_("Left"), N_("Center"), N_("Right") };
    char v[3][256], *s, title[120];
    LONG i;
    for (i = 0; i < 3; i++)
        hf_col(D->hf[which], i, v[i], sizeof(v[i]));
    sprintf(title, "%s  ({PAGE}, {PAGES})", T(which ? "Edit Footer" : "Edit Header"));
    if (!ui_form(title, 3, lab, v))
        return;
    for (i = 0; i < 3; i++) {             /* Tabs gehoeren uns */
        char *q;
        for (q = v[i]; *q; q++)
            if (*q == '\t') *q = ' ';
    }
    if ((s = malloc(strlen(v[0]) + strlen(v[1]) + strlen(v[2]) + 3))) {
        sprintf(s, "%s\t%s\t%s", v[0], v[1], v[2]);
        doc_set_hf(D, which, s);
        free(s);
    }
    D->modified = 1;
    ar_touch();
    view_draw_all();
    ui_update();
    ui_title();
}
/* ---------- Hyperlinks ---------- */
static int unlink_sel(Doc *d) { return doc_set_link(d, NULL); }
static char link_url[256];
static int link_sel(Doc *d) { return doc_set_link(d, link_url); }

/* Wort-Adresse wie Word ergaenzen: www. -> http://, a@b -> mailto: */
static void fix_url(char *u)
{
    char t[256];
    if (!u[0] || strstr(u, "://") || !strncmp(u, "mailto:", 7) || u[0] == '#')
        return;
    if (strchr(u, '@') && !strchr(u, '/'))
        sprintf(t, "mailto:%.240s", u);
    else
        sprintf(t, "http://%.240s", u);
    strcpy(u, t);
}

static void w2u(char *o, LONG omax, const wch *s, LONG n);

static void cmd_link(void)
{
    static const char *const lab[2] = { N_("Text to display:"), N_("Address:") };
    char v[2][256], orig[256];
    Pos a, b, la, lb, oc = D->caret, oa = D->anchor;
    BOOL one;
    int id;
    v[0][0] = v[1][0] = 0;
    doc_sel(D, &a, &b);
    /* Schreibmarke oder Auswahl in einem Link: diesen bearbeiten */
    id = doc_link_range(D, a, &la, &lb);
    if (id && pos_cmp(b, lb) <= 0) {
        a = la;
        b = lb;
        strncpy(v[1], doc_link_url(id), 255);
        v[1][255] = 0;
    } else
        id = 0;
    one = a.p == b.p;
    if (one)
        w2u(v[0], sizeof(v[0]), D->p[a.p]->t + a.o, b.o - a.o);
    strcpy(orig, v[0]);
    if (!id && one && (!strncmp(v[0], "http", 4) || !strncmp(v[0], "www.", 4)))
        strcpy(v[1], v[0]);                 /* markierte Adresse */
    if (!ui_form(T("Insert Hyperlink"), one ? 2 : 1, one ? lab : lab + 1, one ? v : v + 1))
        return;
    fix_url(v[1]);
    strcpy(link_url, v[1]);
    if (!v[1][0] && !id)                    /* nichts zu tun */
        return;
    doc_set_caret(D, a, 0);
    doc_set_caret(D, b, 1);
    if (v[1][0] && one && (strcmp(v[0], orig) || pos_cmp(a, b) == 0)) {
        /* neuer Text (oder keine Auswahl): einsetzen und markieren */
        const char *txt = v[0][0] ? v[0] : v[1];
        Frag *f = frag_from_bytes((const UBYTE *)txt, strlen(txt), ENC_UTF8, NULL);
        UWORD at = pos_cmp(a, b) ? D->p[a.p]->a[a.o] : doc_attr_at_caret(D);
        LONG i, n;
        if (!f)
            return;
        n = f->p[0]->len;
        for (i = 0; i < n; i++)
            f->p[0]->a[i] = at;
        doc_insert_frag(D, f);
        frag_free(f);
        b = D->caret;
        a = b;
        a.o -= n;
        doc_set_caret(D, a, 0);
        doc_set_caret(D, b, 1);
    }
    after_edit(oc, oa, v[1][0] ? link_sel(D) : unlink_sel(D));
    doc_sel(D, &a, &b);
    ui_set_sel(b, b);                       /* Schreibmarke hinter den Link */
    ui_title();
}

static void cmd_unlink(void)
{
    Pos a, b, oc = D->caret, oa = D->anchor;
    doc_sel(D, &a, &b);
    if (!doc_has_sel(D)) {
        if (!doc_link_range(D, a, &a, &b))
            return;
        doc_set_caret(D, a, 0);
        doc_set_caret(D, b, 1);
    }
    after_edit(oc, oa, unlink_sel(D));
    ui_title();
}

static BOOL toc_jump(LONG pi);
/* Strg+Klick auf einen Link (main.c); TRUE: war einer */
/* ---------- Dokumenteigenschaften (Titel, Autor) ---------- */
static void cmd_properties(void)
{
    static const char *lab[2];
    char val[2][256];
    int i;
    lab[0] = T("Title:");
    lab[1] = T("Author:");
    for (i = 0; i < 2; i++) {
        strncpy(val[i], D->prop[i] ? D->prop[i] : "", 255);
        val[i][255] = 0;
    }
    if (!ui_form(T("Document Properties"), 2, lab, val))
        return;
    for (i = 0; i < 2; i++)
        if (strcmp(val[i], D->prop[i] ? D->prop[i] : "")) {
            doc_set_prop(D, i, val[i]);
            D->modified = 1;
            ar_touch();
        }
    ui_title();
}

/* ---------- Fussnoten ---------- */
static BOOL fn_edit(int id, BOOL en)
{
    static const char *lab[1];
    char val[1][256];
    lab[0] = en ? T("Endnote text:") : T("Footnote text:");
    strncpy(val[0], doc_fn_text(id), 255);
    val[0][255] = 0;
    if (!ui_form(en ? T("Edit Endnote") : T("Edit Footnote"), 1, lab, val))
        return FALSE;
    doc_fn_set(id, val[0]);
    D->modified = 1;
    ar_touch();
    view_draw_all();
    view_flush();
    ui_title();
    return TRUE;
}

static void note_insert(BOOL en)
{
    static const char *lab[1];
    char val[1][256];
    Pos oc = D->caret, oa = D->anchor;
    int id;
    lab[0] = en ? T("Endnote text:") : T("Footnote text:");
    val[0][0] = 0;
    if (!ui_form(en ? T("Insert Endnote") : T("Insert Footnote"), 1, lab, val))
        return;
    if (doc_has_sel(D)) {               /* wie Word: hinter die Markierung */
        Pos a, b;
        doc_sel(D, &a, &b);
        D->caret = D->anchor = b;
    }
    if (!(id = doc_fn_new(val[0])))
        return;
    D->undo_break = 1;
    after_edit(oc, oa, doc_type(D, en ? EN_CH(id) : FN_CH(id)));
    D->undo_break = 1;
    view_draw_all();
    view_flush();
}

static void cmd_footnote(void) { note_insert(FALSE); }
static void cmd_endnote(void) { note_insert(TRUE); }

/* Verweis an der Schreibmarke (davor oder dahinter) bearbeiten */
static void cmd_footnote_edit(void)
{
    Para *p = D->p[D->caret.p];
    LONG o = D->caret.o;
    if (o < p->len && IS_NOTE(p->t[o]))
        fn_edit(NOTE_ID(p->t[o]), IS_EN(p->t[o]));
    else if (o > 0 && IS_NOTE(p->t[o - 1]))
        fn_edit(NOTE_ID(p->t[o - 1]), IS_EN(p->t[o - 1]));
}

/* ---- Kommentare ---- */
static void cm_author(char *out, LONG n)
{
    out[0] = 0;
    if (GetVar((STRPTR)"AmiWordCraft/author", (STRPTR)out, n, GVF_GLOBAL_ONLY) <= 0) {
        if (D->prop[PR_AUTHOR]) {
            strncpy(out, D->prop[PR_AUTHOR], n - 1);
            out[n - 1] = 0;
        } else
            out[0] = 0;
    }
}

static BOOL cm_edit(int id)
{
    static const char *lab[1];
    char val[1][256];
    char title[200];
    lab[0] = T("Comment:");
    strncpy(val[0], doc_cm_text(id), 255);
    val[0][255] = 0;
    strncpy(title, T("Edit Comment"), 80);
    title[80] = 0;
    if (doc_cm_author(id)[0]) {         /* Autor im Titel (ECS hat keine Sprechblasen) */
        strcat(title, " - ");
        strncat(title, doc_cm_author(id), 100);
    }
    if (!ui_form(title, 1, lab, val))
        return FALSE;
    doc_cm_set(id, val[0]);
    D->modified = 1;
    ar_touch();
    view_draw_all();
    view_flush();
    ui_title();
    return TRUE;
}

/* Anker direkt an der Position (dahinter oder davor): Offset, sonst -1 */
static LONG cm_near(Pos at)
{
    Para *p = D->p[at.p];
    if (at.o > 0 && IS_CM(p->t[at.o - 1]))
        return at.o - 1;
    if (at.o < p->len && IS_CM(p->t[at.o]))
        return at.o;
    return -1;
}

static void cmd_comment_new(void)
{
    static const char *lab[2];
    char val[2][256];
    Pos oc = D->caret, oa = D->anchor;
    int id;
    lab[0] = T("Comment:");
    lab[1] = T("Author:");
    val[0][0] = 0;
    cm_author(val[1], sizeof(val[1]));
    if (!ui_form(T("New Comment"), 2, lab, val) || !val[0][0])
        return;
    if (val[1][0])
        SetVar((STRPTR)"AmiWordCraft/author", (STRPTR)val[1], -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
    if (doc_has_sel(D)) {               /* hinter die Markierung */
        Pos a, b;
        doc_sel(D, &a, &b);
        D->caret = D->anchor = b;
    }
    if (!(id = doc_cm_new(val[0], val[1])))
        return;
    D->undo_break = 1;                  /* eigener Undo-Schritt, nicht mit Tippen verschmolzen */
    after_edit(oc, oa, doc_type(D, CM_CH(id)));
    D->undo_break = 1;                  /* folgendes Tippen ist ein eigener Schritt */
    view_draw_all();
    view_flush();
}

static void cmd_comment_delete(void)
{
    Pos oc = D->caret, oa = D->anchor;
    LONG o = cm_near(D->caret);
    if (o < 0)
        return;
    D->anchor.p = D->caret.p;
    D->anchor.o = o;
    D->caret.o = o + 1;
    after_edit(oc, oa, doc_delete_sel(D));
    view_draw_all();
    view_flush();
}

/* naechster/vorheriger Anker; Schreibmarke dahinter, Text zeigen */
static BOOL is_cm_ch(wch c) { return IS_CM(c); }
static BOOL is_note_ch(wch c) { return IS_NOTE(c); }
static BOOL (*step_is)(wch) = is_cm_ch;
static void comment_step(int dir)
{
    LONG pi = D->caret.p, o = D->caret.o + (dir > 0 ? 0 : -2);
    Pos oc = D->caret;
    while (pi >= 0 && pi < D->n) {
        Para *p = D->p[pi];
        if (dir > 0) {
            for (; o < p->len; o++)
                if (o >= 0 && step_is(p->t[o]))
                    goto found;
            pi++;
            o = 0;
        } else {
            if (o >= p->len)
                o = p->len - 1;
            for (; o >= 0; o--)
                if (step_is(p->t[o]))
                    goto found;
            if (--pi >= 0)
                o = D->p[pi]->len - 1;
        }
    }
    DisplayBeep(NULL);
    return;
found:
    D->caret.p = D->anchor.p = pi;
    D->caret.o = D->anchor.o = o + 1;
    after_edit(oc, oc, FALSE);
    if (step_is == is_cm_ch && gfx_mode != GFX_RTG) /* ECS: keine Sprechblasen, Text gleich zeigen */
        cm_edit(CM_ID(D->p[pi]->t[o]));
}

static void cmd_comment_next(void) { step_is = is_cm_ch; comment_step(1); }
static void cmd_comment_prev(void) { step_is = is_cm_ch; comment_step(-1); }
static void cmd_note_next(void) { step_is = is_note_ch; comment_step(1); }

/* ---------- Textmarken ---------- */
#define PTXT_MAX 64
static const char *ptxt[PTXT_MAX];
static LONG popup_text(LONG x, LONG y, LONG n, LONG cur);
static BOOL bm_same(const char *a, const char *b)  /* wie Word: ohne Gross/klein */
{
    while (*a && *b && (*a | 0x20) == (*b | 0x20))
        a++, b++;
    return !*a && !*b;
}
static BOOL bm_find(const char *name, Pos *at)
{
    LONG i, j;
    for (i = 0; i < D->n; i++)
        for (j = 0; j < D->p[i]->len; j++)
            if (IS_BM(D->p[i]->t[j]) && bm_same(doc_bm_name(BM_ID(D->p[i]->t[j])), name)) {
                at->p = i;
                at->o = j + 1;
                return TRUE;
            }
    return FALSE;
}
static void bm_goto(Pos at)
{
    Pos oc = D->caret;
    D->caret = D->anchor = at;
    after_edit(oc, oc, FALSE);
}
static void cmd_bookmark(void)
{
    static const char *lab[1];
    static char nm[11][64];
    char val[1][256];
    Pos oc = D->caret, oa = D->anchor, at;
    LONG i, j, n = 0, r;
    sprintf(nm[0], "%s...", T("Add"));
    ptxt[n++] = nm[0];
    for (i = 0; i < D->n && n < 11; i++)
        for (j = 0; j < D->p[i]->len && n < 11; j++)
            if (IS_BM(D->p[i]->t[j])) {
                sprintf(nm[n], "%.60s", doc_bm_name(BM_ID(D->p[i]->t[j])));
                ptxt[n] = nm[n];
                n++;
            }
    r = n > 1 ? popup_text(bm_x, y_rib1 - 4, n, -1) : 0;
    if (r < 0)
        return;
    if (r > 0) {                            /* hinspringen */
        if (bm_find(nm[r], &at))
            bm_goto(at);
        return;
    }
    lab[0] = T("Bookmark name:");
    val[0][0] = 0;
    if (doc_has_sel(D) && D->caret.p == D->anchor.p) {  /* Vorschlag: markiertes Wort */
        Pos a, b;
        LONG k = 0;
        doc_sel(D, &a, &b);
        for (j = a.o; j < b.o && k < 40; j++) {
            wch c = D->p[a.p]->t[j];
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')
                val[0][k++] = (char)c;
            else if (c >= 0xC0 && c < 0x800 && c != 0xD7 && c != 0xF7) {    /* Buchstaben mit Akzent */
                val[0][k++] = (char)(0xC0 | (c >> 6));
                val[0][k++] = (char)(0x80 | (c & 63));
            } else if (c == ' ' && k)
                val[0][k++] = '_';
        }
        val[0][k] = 0;
    }
    if (!ui_form(T("Bookmark"), 1, lab, val) || !val[0][0])
        return;
    for (i = 0; val[0][i]; i++)             /* Word: keine Leerzeichen im Namen */
        if (val[0][i] == ' ')
            val[0][i] = '_';
    if (bm_find(val[0], &at)) {             /* gibt es schon: dorthin */
        DisplayBeep(NULL);
        bm_goto(at);
        return;
    }
    if (doc_has_sel(D)) {                   /* an den Anfang der Markierung */
        Pos a, b;
        doc_sel(D, &a, &b);
        D->caret = D->anchor = a;
    }
    if (!(i = doc_bm_new(val[0])))
        return;
    D->undo_break = 1;
    after_edit(oc, oa, doc_type(D, BM_CH(i)));
    D->undo_break = 1;
}

BOOL ui_footnote_at(Pos at)
{
    Para *p = D->p[at.p];
    if (cm_near(at) >= 0)
        return cm_edit(CM_ID(p->t[cm_near(at)]));
    if (at.o < p->len && IS_NOTE(p->t[at.o]))
        return fn_edit(NOTE_ID(p->t[at.o]), IS_EN(p->t[at.o]));
    if (at.o > 0 && IS_NOTE(p->t[at.o - 1]))
        return fn_edit(NOTE_ID(p->t[at.o - 1]), IS_EN(p->t[at.o - 1]));
    return FALSE;
}

BOOL ui_follow_link(Pos at)
{
    Pos a, b;
    int id = doc_link_range(D, at, &a, &b);
    const char *u;
    if (toc_jump(at.p))
        return TRUE;
    if (ui_footnote_at(at))
        return TRUE;
    if (!id || !(u = doc_link_url(id)))
        return FALSE;
    if (u[0] == '#') {                      /* Verweis auf eine Textmarke */
        Pos bp;
        if (bm_find(u + 1, &bp)) {
            bm_goto(bp);
            return TRUE;
        }
    }
    if (u[0] == '#' || !sys_open_url(u)) {
        char m[300];
        sprintf(m, "%.280s", u);
        ui_status_msg(m);
    }
    return TRUE;
}

static void cmd_open_link(void)
{
    Pos a, b;
    doc_sel(D, &a, &b);
    ui_follow_link(a);
}

/* ---------- Inhaltsverzeichnis ---------- */
static Para *para_utf8(const char *s, UWORD at, LONG extra)
{
    wch b[300];
    uint16_t a[300];
    LONG n = 0;
    while (*s && n < 300 - extra - 1) {
        b[n] = utf8_next(&s);
        if (b[n] == '\t' || b[n] == LBR) b[n] = ' ';
        a[n] = at;
        n++;
    }
    return para_new(b, a, n, ST_NORMAL);
}

/* Ebene im Inhaltsverzeichnis (wie Word: Ueberschrift 1 bis 3), 0 = kein Eintrag */
static LONG toc_level(const Para *h)
{
    return h->style >= ST_HEAD1 && h->style <= ST_HEAD3 && !h->toc && h->len ? h->style - ST_HEAD1 + 1 : 0;
}

/* Ueberschrift 1-3 -> Eintraege "Text<Tab>Seite" (Seiten aus dem aktuellen Umbruch) */
static Frag *toc_build(void)
{
    Frag *f = calloc(1, sizeof(Frag));
    LONG i, n = 0, nh = 0;
    Fmt tf;
    if (!f)
        return NULL;
    for (i = 0; i < D->n; i++)
        if (toc_level(D->p[i]))
            nh++;
    if (!(f->p = calloc(nh + 2, sizeof(Para *)))) {
        free(f);
        return NULL;
    }
    memset(&tf, 0, sizeof(tf));
    tf.size = 16;
    tf.color = 0x012F5496;              /* wie Words "Inhaltsverzeichnisueberschrift" */
    if ((f->p[n] = para_utf8(T("Contents"), fmt_id(&tf), 0))) {
        f->p[n]->toc = TOC_HEAD;
        f->p[n]->sb = 240;
        f->p[n]->sa = 120;
        n++;
    }
    for (i = 0; i < D->n; i++) {
        Para *h = D->p[i], *e;
        char u[300], pg[20];
        LONG lv;
        if (!(lv = toc_level(h)))
            continue;
        w2u(u, 280, h->t, h->len);
        pg[0] = '\t';
        doc_page_str(D, view_para_page(i), pg + 1);
        strcat(u, pg);
        if (!(e = para_utf8(u, 0, 0)))
            continue;
        {                               /* der Tab: para_utf8 macht Tabs zu Leerzeichen */
            LONG k = e->len;
            while (k > 0 && e->t[k - 1] != ' ') k--;
            if (k > 0) e->t[k - 1] = '\t';
        }
        e->toc = lv;
        e->lind = (lv - 1) * 220;
        e->sb = 0;
        e->sa = 100;
        f->p[n++] = e;
    }
    if (n == 1 && (f->p[n] = para_utf8(T("No table of contents entries found."), 0, 0))) {
        f->p[n]->toc = 1;
        n++;
    }
    f->n = n;
    return f;
}

/* Verzeichnis einfuegen (bzw. das vorhandene ersetzen) und Seitenzahlen nachziehen */
static void toc_make(BOOL insert)
{
    LONG t0, t1, pass;
    Pos oc = D->caret, oa = D->anchor;
    BOOL have = doc_toc_block(D, D->caret.p, (int32_t *)&t0, (int32_t *)&t1);
    if (!have && !insert)
        return;
    if (!have) {                        /* vor dem Absatz der Schreibmarke */
        t0 = D->caret.p;
        t1 = t0 - 1;
    }
    for (pass = 0; pass < 2; pass++) {
        Frag *f = toc_build();
        BOOL ok;
        if (!f)
            return;
        ok = doc_replace_paras(D, t0, t1 - t0 + 1, f);
        t1 = t0 + f->n - 1;
        frag_free(f);
        if (pass)
            doc_undo_squash(D);
        after_edit(oc, oa, ok);
        oc = D->caret;
        oa = D->anchor;
    }
    view_draw_all();                    /* Seitenzahlen/Schreibmarke ueberall frisch */
    view_flush();
    ui_title();
}

static void cmd_toc(void)        { toc_make(TRUE); }
static void cmd_toc_update(void) { toc_make(FALSE); }

static void cmd_toc_remove(void)
{
    LONG t0, t1;
    Pos oc = D->caret, oa = D->anchor;
    Frag f;
    Para *e;
    if (!doc_toc_block(D, D->caret.p, (int32_t *)&t0, (int32_t *)&t1))
        return;
    if (t0 > 0 || t1 < D->n - 1) {      /* Absaetze loeschen: Bereich durch den naechsten ersetzen */
        LONG nx = t1 + 1 < D->n ? t1 + 1 : t0 - 1;
        Para *keep = D->p[nx];
        f.p = &keep;
        f.n = 1;
        if (nx > t1)
            after_edit(oc, oa, doc_replace_paras(D, t0, t1 - t0 + 2, &f));
        else
            after_edit(oc, oa, doc_replace_paras(D, nx, t1 - nx + 1, &f));
    } else if ((e = para_new(NULL, NULL, 0, ST_NORMAL))) {
        f.p = &e;
        f.n = 1;
        after_edit(oc, oa, doc_replace_paras(D, 0, D->n, &f));
        para_free(e);
    }
    ui_title();
}

/* Strg+Klick auf einen Verzeichniseintrag: zur Ueberschrift */
static BOOL toc_jump(LONG pi)
{
    Para *p = D->p[pi];
    LONG i, n;
    if (!p->toc || p->toc == TOC_HEAD)
        return FALSE;
    for (n = 0; n < p->len && p->t[n] != '\t'; n++)
        ;
    for (i = 0; i < D->n; i++) {
        Para *h = D->p[i];
        LONG k;
        if (!toc_level(h) || h->len != n)
            continue;
        for (k = 0; k < n && (h->t[k] == p->t[k] || ((h->t[k] == '\t' || h->t[k] == LBR) && p->t[k] == ' ')); k++)
            ;
        if (k == n) {
            Pos a = { i, 0 };
            ui_set_sel(a, a);
            return TRUE;
        }
    }
    return FALSE;
}

static void cmd_header(void) { hf_edit(0); }
static void cmd_footer(void) { hf_edit(1); }

/* ---------- Klappliste ----------
 * Eigene kleine Ereignisschleife; danach wird der verdeckte Bereich neu gezeichnet. */
typedef void (*PopItem)(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot);

static LONG pop_rpc;                    /* Zeilen je Spalte */
static LONG pop_maxrows;                /* > 0: hoechstens so viele Zeilen (Raster) */
static void pop_row(PopItem fn, LONG i, LONG x, LONG y, LONG w, LONG ih, BOOL hot)
{
    LONG ry = y + 2 + (i % pop_rpc) * ih, rx = x + (i / pop_rpc) * w;
    gfx_fill(rx + 2, ry, w - 4, ih, hot ? C_SELBG : C_FIELD);
    fn(i, rx + 2, ry, w - 4, ih, hot);
}

/* w: Breite einer Spalte; laengere Listen werden auf Spalten verteilt */
static void pop_restore(LONG x, LONG y, LONG w, LONG h);
static LONG popup(LONG x, LONG y, LONG w, LONG n, LONG cur, PopItem fn)
{
    LONG ih = fui->lineh + 4, h, hot = cur, res = -1, cols, cw = w;
    BOOL done = FALSE;
    pop_rpc = (SH - y_tabs - 8) / ih;
    if (pop_maxrows > 0 && pop_rpc > pop_maxrows) pop_rpc = pop_maxrows;   /* Raster */
    if (pop_rpc > n) pop_rpc = n;
    if (pop_rpc < 1) pop_rpc = 1;
    cols = (n + pop_rpc - 1) / pop_rpc;
    w = cw * cols;
    h = pop_rpc * ih + 4;
    if (y + h > SH) y = SH - h;
    if (x + w > SW) x = SW - w;
    if (x < 0) x = 0;
    gfx_noclip();
    gfx_fill(x, y, w, h, C_UIDIM);
    gfx_fill(x + 1, y + 1, w - 2, h - 2, C_FIELD);
    for (res = 0; res < n; res++)
        pop_row(fn, res, x, y, cw, ih, res == hot);
    gfx_flush(x, y, w, h);
    res = -1;
    while (!done) {
        struct IntuiMessage *m;
        WaitPort(win->UserPort);
        while (!done && (m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            gfx_msg(m);
            ULONG cl = m->Class;
            UWORD code = m->Code;
            LONG mx = m->MouseX, my = m->MouseY;
            LONG row = mx >= x && mx < x + w && my >= y + 2 && my < y + h - 2 ?
                       (mx - x) / cw * pop_rpc + (my - y - 2) / ih : -1;
            ReplyMsg((struct Message *)m);
            if (row >= n) row = -1;
            if (cl == IDCMP_MOUSEMOVE && row != hot) {
                gfx_noclip();
                if (hot >= 0) pop_row(fn, hot, x, y, cw, ih, FALSE);
                if (row >= 0) pop_row(fn, row, x, y, cw, ih, TRUE);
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
    pop_restore(x, y, w, h);
    return res;
}

/* ---------- kleiner Eingabedialog im Stil der App ----------
   n Felder (1..3) mit Beschriftung; val[i]: UTF-8, rein und raus.
   Tab/Umschalt+Tab wechselt das Feld, Return = OK, Esc = Abbrechen */
#define FMAX 160
#define FFIELDS 8
static wch fv[FFIELDS][FMAX + 1];
static LONG fl[FFIELDS];

static void w2u(char *o, LONG omax, const wch *s, LONG n)
{
    LONG k = 0, i;
    for (i = 0; i < n && k < omax - 4; i++) {
        wch c = s[i];
        if (c < 0x80)
            o[k++] = c;
        else if (c < 0x800) {
            o[k++] = 0xC0 | (c >> 6);
            o[k++] = 0x80 | (c & 63);
        } else {
            o[k++] = 0xE0 | (c >> 12);
            o[k++] = 0x80 | ((c >> 6) & 63);
            o[k++] = 0x80 | (c & 63);
        }
    }
    o[k] = 0;
}

static LONG fw_upto(LONG f, LONG s, LONG e)       /* Breite von fv[f][s..e) */
{
    char b[FMAX * 3 + 4];
    w2u(b, sizeof(b), fv[f] + s, e - s);
    return font_textw(fui, b);
}

BOOL ui_form(const char *title, LONG n, const char *const *label, char (*val)[256])
{
    LONG u = fui->lineh, i, lw = 0, fwid, w, h, x, y, fx, ffy[FFIELDS], foc = 0, car, scroll[FFIELDS];
    LONG okx, okw, cax, caw, by;
    BOOL done = FALSE, ok = FALSE, ecs = gfx_mode == GFX_ECS;
    if (n > FFIELDS)
        n = FFIELDS;
    memset(scroll, 0, sizeof(scroll));
    for (i = 0; i < n; i++) {
        const char *s = val[i];
        fl[i] = 0;
        while (*s && fl[i] < FMAX)
            fv[i][fl[i]++] = utf8_next(&s);
        if (font_textw(fui, T(label[i])) > lw)
            lw = font_textw(fui, T(label[i]));
    }
    car = fl[0];
    fwid = ecs ? 300 : 420;
    w = lw + fwid + 40;
    h = u + 16 + n * (u + 12) + u + 18;
    x = (SW - w) / 2;
    y = vtop + 40;
    if (y + h > SH) y = SH - h;
    fx = x + lw + 30;
    for (i = 0; i < n; i++)
        ffy[i] = y + u + 14 + i * (u + 12);
    by = y + h - u - 12;
    okw = font_textw(fui, "OK") + 30;
    caw = font_textw(fui, T("Cancel")) + 20;
    cax = x + w - 12 - caw;
    okx = cax - 8 - okw;
    for (;;) {
        /* zeichnen */
        gfx_noclip();
        gfx_fill(x, y, w, h, C_UIDIM);
        gfx_fill(x + 1, y + 1, w - 2, h - 2, C_CHROME);
        font_text(fuib, x + 12, y + 6, title, C_UITEXT, -1);
        for (i = 0; i < n; i++) {
            char b[FMAX * 3 + 4];
            LONG cx;
            font_text(fui, x + 12, ffy[i] + 1, T(label[i]), C_UITEXT, -1);
            gfx_fill(fx - 1, ffy[i] - 2, fwid + 2, u + 6, i == foc ? C_ACCENT : C_UIDIM);
            gfx_fill(fx, ffy[i] - 1, fwid, u + 4, C_FIELD);
            if (i == foc) {                 /* Schreibmarke sichtbar halten */
                if (car < scroll[i]) scroll[i] = car;
                while (scroll[i] < car && fw_upto(i, scroll[i], car) > fwid - 12)
                    scroll[i]++;
            }
            w2u(b, sizeof(b), fv[i] + scroll[i], fl[i] - scroll[i]);
            gfx_clip(fx, ffy[i] - 1, fx + fwid - 2, ffy[i] + u + 3);
            font_text(fui, fx + 4, ffy[i] + 1, b, C_UITEXT, -1);
            if (i == foc) {
                cx = fx + 4 + fw_upto(i, scroll[i], car);
                gfx_fill(cx, ffy[i], ecs ? 2 : 1, u + 2, C_UITEXT);
            }
            gfx_noclip();
        }
        gfx_fill(okx, by, okw, u + 6, C_ACCENT);
        font_text(fui, okx + (okw - font_textw(fui, "OK")) / 2, by + 3, "OK", C_SELTEXT, -1);
        gfx_fill(cax, by, caw, u + 6, C_UIDIM);
        gfx_fill(cax + 1, by + 1, caw - 2, u + 4, C_FIELD);
        font_text(fui, cax + 10, by + 3, T("Cancel"), C_UITEXT, -1);
        gfx_flush(x, y, w, h);
        if (done)
            break;
        /* Ereignisse */
        WaitPort(win->UserPort);
        {
            struct IntuiMessage *m;
            while (!done && (m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
                gfx_msg(m);
                ULONG cl = m->Class;
                UWORD code = m->Code, q = m->Qualifier;
                LONG mx = m->MouseX, my = m->MouseY;
                ReplyMsg((struct Message *)m);
                if (cl == IDCMP_VANILLAKEY) {
                    if (code == 27)
                        done = TRUE;
                    else if (code == 13)
                        done = ok = TRUE;
                    else if (code == 9) {
                        foc = (foc + ((q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) ? n - 1 : 1)) % n;
                        car = fl[foc];
                    } else if (code == 8) {
                        if (car > 0) {
                            memmove(fv[foc] + car - 1, fv[foc] + car, (fl[foc] - car) * sizeof(wch));
                            car--, fl[foc]--;
                        }
                    } else if (code == 127) {
                        if (car < fl[foc]) {
                            memmove(fv[foc] + car, fv[foc] + car + 1, (fl[foc] - car - 1) * sizeof(wch));
                            fl[foc]--;
                        }
                    } else if (code >= 32 && (code < 127 || code >= 160) && fl[foc] < FMAX) {
                        memmove(fv[foc] + car + 1, fv[foc] + car, (fl[foc] - car) * sizeof(wch));
                        fv[foc][car++] = code;
                        fl[foc]++;
                    }
                } else if (cl == IDCMP_RAWKEY && !(code & IECODE_UP_PREFIX)) {
                    BOOL far = (q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT | IEQUALIFIER_LALT | IEQUALIFIER_RALT)) != 0;
                    if (code == 0x4F)
                        car = far ? 0 : car > 0 ? car - 1 : 0;
                    else if (code == 0x4E)
                        car = far ? fl[foc] : car < fl[foc] ? car + 1 : car;
                    else if (code == 0x4C && foc > 0)
                        car = fl[--foc];
                    else if (code == 0x4D && foc < n - 1)
                        car = fl[++foc];
                    else if (code == 0x42) {        /* Umschalt+Tab */
                        foc = (foc + n - 1) % n;
                        car = fl[foc];
                    }
                } else if (cl == IDCMP_MOUSEBUTTONS && code == SELECTDOWN) {
                    if (my >= by && my < by + u + 6 && mx >= okx && mx < okx + okw)
                        done = ok = TRUE;
                    else if (my >= by && my < by + u + 6 && mx >= cax && mx < cax + caw)
                        done = TRUE;
                    else
                        for (i = 0; i < n; i++)
                            if (mx >= fx && mx < fx + fwid && my >= ffy[i] - 2 && my < ffy[i] + u + 4) {
                                LONG k = scroll[i];
                                foc = i;
                                while (k < fl[i] && fx + 4 + fw_upto(i, scroll[i], k + 1) <= mx + 3)
                                    k++;
                                car = k;
                            }
                }
            }
        }
    }
    if (ok)
        for (i = 0; i < n; i++)
            w2u(val[i], 256, fv[i], fl[i]);
    pop_restore(x, y, w, h);
    return ok;
}

/* von einer Klappliste verdeckten Bereich wiederherstellen */
static void pop_restore(LONG x, LONG y, LONG w, LONG h)
{
    (void)x; (void)w;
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
        nav_draw();
    }
    gfx_noclip();
    gfx_flush(0, y < vtop ? y_tab0 : y, SW, h + (y < vtop ? y - y_tab0 : 0));
    if (y + h > y_stat)
        ui_status();
}

/* Schriftart: alle Familien alphabetisch */
static UBYTE font_ord[96];
static void font_item(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot)
{
    font_text(fui, x + 6, y + 2, fontdb_name(font_ord[i]), hot ? C_SELTEXT : C_UITEXT, hot ? -1 : C_CHROME);
    (void)w; (void)h;
}

static void cmd_font(void)
{
    LONG n = fontdb_count(), i, j, cur = -1, w = 60, r;
    Pos oc = D->caret, oa = D->anchor;
    const char *now = shown.face == 255 ? "" : shown.face ? doc_face_name(shown.face) : "Source Sans 3";
    if (n > (LONG)sizeof(font_ord))
        n = sizeof(font_ord);
    for (i = 0; i < n; i++) {               /* einfuegend sortieren */
        for (j = i; j > 0 && stricmp(fontdb_name(font_ord[j - 1]), fontdb_name(i)) > 0; j--)
            font_ord[j] = font_ord[j - 1];
        font_ord[j] = i;
    }
    for (i = 0; i < n; i++) {
        LONG tw = font_textw(fui, fontdb_name(font_ord[i])) + 20;
        if (tw > w) w = tw;
        if (!stricmp(fontdb_name(font_ord[i]), now)) cur = i;
    }
    r = popup(font_x, font_y, w, n, cur, font_item);
    if (r >= 0)
        after_edit(oc, oa, doc_set_face(D, doc_face_id(fontdb_name(font_ord[r]))));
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

/* einfache Textliste als Klappliste */
static void text_item(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot)
{
    font_text(fui, x + 6, y + 2, ptxt[i], hot ? C_SELTEXT : C_UITEXT, hot ? -1 : C_CHROME);
    (void)w; (void)h;
}
static LONG popup_text(LONG x, LONG y, LONG n, LONG cur)
{
    LONG i, w = 40;
    for (i = 0; i < n; i++)
        if (font_textw(fui, ptxt[i]) + 20 > w)
            w = font_textw(fui, ptxt[i]) + 20;
    return popup(x, y, w, n, cur, text_item);
}

/* Textmarker: Farben wie Word, 0 = kein Marker */
static const char *const hl_label[HL_NUM] = { N_("No Color"), N_("Yellow"), N_("Bright Green"), N_("Turquoise"),
    N_("Pink"), N_("Blue"), N_("Red"), N_("Dark Blue"), N_("Teal"), N_("Green"), N_("Violet"), N_("Dark Red"),
    N_("Dark Yellow"), N_("Gray 50%"), N_("Gray 25%"), N_("Black") };

static void hil_item(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot)
{
    LONG sw = h - 6;
    gfx_fill(x + 4, y + 3, sw, sw, C_UIDIM);
    gfx_fill(x + 5, y + 4, sw - 2, sw - 2, i ? GFX_RGB(hl_rgb[i]) : C_PAPER);
    font_text(fui, x + sw + 10, y + 2, T(hl_label[i]), hot ? C_SELTEXT : C_UITEXT, hot ? -1 : C_CHROME);
    (void)w;
}

static void cmd_hilitepick(void)
{
    LONG i, w = 0, r, n = !GFX_RICH ? 2 : HL_NUM;   /* 4 Farben: nur ein Grau */
    for (i = 0; i < n; i++)
        if (font_textw(fui, T(hl_label[i])) > w)
            w = font_textw(fui, T(hl_label[i]));
    r = popup(hil_x, color_y, w + fui->lineh + 20, n, -1, hil_item);
    if (r < 0)
        return;
    if (r > 0)
        last_hilite = r;
    set_hilite(r);
    draw_ribbon(2);
    gfx_flush(rx0, y_rib, rx1 - rx0, y_rib1 - y_rib);
}

/* ---------- Zoom ---------- */
static void set_zoom(LONG mode, LONG pct)
{
    char b[8];
    if (pct < 30) pct = 30;
    if (pct > 400) pct = 400;
    view_zoom_mode = mode;
    view_zoom = pct;
    if (mode == ZM_WIDTH) strcpy(b, "W");
    else if (mode == ZM_PAGE) strcpy(b, "P");
    else sprintf(b, "%ld", (long)pct);
    SetVar((STRPTR)"AmiWordCraft/zoom", (STRPTR)b, -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
    ui_draw_all();
    view_ensure_caret();
    view_flush();
}

/* Gespeicherten Zoom beim Start lesen */
void ui_load_zoom(void)
{
    char b[8];
    if (GetVar((STRPTR)"AmiWordCraft/zoom", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) <= 0)
        return;
    if (b[0] == 'W') view_zoom_mode = ZM_WIDTH;
    else if (b[0] == 'P') view_zoom_mode = ZM_PAGE;
    else if (atol(b) >= 30 && atol(b) <= 400) view_zoom = atol(b);
}

static void cmd_zoom100(void)    { set_zoom(ZM_PCT, 100); }
static void cmd_onepage(void)    { set_zoom(ZM_PAGE, view_zoom); }
static void cmd_pagewidth(void)  { set_zoom(ZM_WIDTH, view_zoom); }
/* +/- in 10-%-Schritten vom tatsaechlichen Wert aus; ueber "Seitenbreite" hinaus geht es nicht */
static void cmd_zoomin(void)
{
    LONG z = (view_zoom_eff / 10 + 1) * 10, old = view_zoom_eff;
    set_zoom(ZM_PCT, z);
    if (view_zoom_eff == old && view_zoom_eff < z)   /* schon maximal: Prozentwert nicht hochzaehlen */
        view_zoom = view_zoom_eff;
}
static void cmd_zoomout(void)    { set_zoom(ZM_PCT, (view_zoom_eff + 9) / 10 * 10 - 10); }

static void cmd_zoompick(void)
{
    static const UWORD pct[7] = { 50, 75, 100, 125, 150, 200, 300 };
    static char lb[7][8];
    LONG k, cur = -1, r, x = zoom_x, y = zoom_y;
    for (k = 0; k < 7; k++) {
        sprintf(lb[k], "%ld %%", (long)pct[k]);
        ptxt[k] = lb[k];
        if (view_zoom_mode == ZM_PCT && view_zoom == pct[k])
            cur = k;
    }
    ptxt[7] = T("Page Width");
    ptxt[8] = T("One Page");
    if (view_zoom_mode == ZM_WIDTH) cur = 7;
    if (view_zoom_mode == ZM_PAGE) cur = 8;
    if (ui_arg[0] == 's') {                 /* aus der Statusleiste: ueber dem Prozentwert */
        x = zs_pct;
        y = y_stat - 9 * (fui->lineh + 4) - 4;
    }
    r = popup_text(x, y, 9, cur);
    if (r < 0)
        return;
    if (r < 7)
        set_zoom(ZM_PCT, pct[r]);
    else
        set_zoom(r == 7 ? ZM_WIDTH : ZM_PAGE, view_zoom);
}

/* ---------- Tabellen ---------- */
/* Raster wie Word: Maus ueber die Zellen bestimmt Zeilen x Spalten */
static void cmd_tbl_fromtext(void)
{
    edit(doc_text_to_table);
    view_draw_all();
    view_flush();
}
static void cmd_table(void)
{
    enum { GC = 10, GR = 8 };
    LONG cs = gfx_mode == GFX_ECS ? 14 : 18, ih = fui->lineh + 6;
    LONG w = GC * cs + 12, h = ih + GR * cs + 10 + ih, x = table_x, y = table_y, hr = 0, hc = 0, res = 0;
    LONG fy = ih + GR * cs + 6;         /* Zeile "Text in Tabelle umwandeln" */
    const char *conv = T("Convert Text to Table");
    BOOL done = FALSE, redraw = TRUE, hot = FALSE;
    if (D->p[D->caret.p]->tbl)
        return;
    if (font_textw(fui, conv) + 16 > w)
        w = font_textw(fui, conv) + 16;
    if (x + w > SW) x = SW - w;
    if (y + h > SH) y = SH - h;
    while (!done) {
        struct IntuiMessage *m;
        if (redraw) {
            LONG r, c;
            char b[48], rb[8], cb[8];
            gfx_noclip();
            gfx_fill(x, y, w, h, C_UIDIM);
            gfx_fill(x + 1, y + 1, w - 2, h - 2, C_FIELD);
            if (hr && hc) {             /* "3 x 4 Tabelle" */
                sprintf(rb, "%ld", (long)hr);
                sprintf(cb, "%ld", (long)hc);
                sprintf(b, "%s x %s %s", cb, rb, T("Table"));
            } else
                strcpy(b, T("Insert Table"));
            font_text(fui, x + 6, y + 3, b, C_UITEXT, C_CHROME);
            for (r = 0; r < GR; r++)
                for (c = 0; c < GC; c++) {
                    LONG cx = x + 6 + c * cs, cy = y + ih + r * cs, on = r < hr && c < hc;
                    gfx_fill(cx, cy, cs - 2, cs - 2, on ? C_ACCENT : C_UIDIM);
                    if (!on)
                        gfx_fill(cx + 1, cy + 1, cs - 4, cs - 4, C_PAPER);
                }
            gfx_fill(x + 1, y + fy - 2, w - 2, 1, C_UIDIM);
            gfx_fill(x + 1, y + fy, w - 2, ih - 2, hot ? C_SELBG : C_FIELD);
            font_text(fui, x + 6, y + fy + 2, conv, hot ? C_SELTEXT : C_UITEXT, hot ? -1 : C_CHROME);
            gfx_flush(x, y, w, h);
            redraw = FALSE;
        }
        WaitPort(win->UserPort);
        while (!done && (m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            gfx_msg(m);
            ULONG cl = m->Class;
            UWORD code = m->Code;
            LONG mx = m->MouseX - x - 6, my = m->MouseY - y - ih, nr = 0, nc = 0;
            ReplyMsg((struct Message *)m);
            if (mx >= 0 && my >= 0 && mx < GC * cs && my < GR * cs) {
                nc = mx / cs + 1;
                nr = my / cs + 1;
            }
            {
                LONG ry = m->MouseY - y - fy, rx = m->MouseX - x;
                BOOL nh = ry >= 0 && ry < ih && rx >= 0 && rx < w;
                if (nh != hot) {
                    hot = nh;
                    redraw = TRUE;
                }
            }
            if (cl == IDCMP_MOUSEMOVE && (nr != hr || nc != hc)) {
                hr = nr;
                hc = nc;
                redraw = TRUE;
            } else if (cl == IDCMP_MOUSEBUTTONS && code == SELECTDOWN) {
                res = hot ? -1 : nr && nc ? nr * 100 + nc : 0;
                done = TRUE;
            } else if (cl == IDCMP_VANILLAKEY && code == 27)
                done = TRUE;
        }
    }
    pop_restore(x, y, w, h);
    if (res < 0) {
        cmd_tbl_fromtext();
        return;
    }
    if (res) {
        Pos oc = D->caret, oa = D->anchor;
        BOOL was = D->modified;
        after_edit(oc, oa, doc_insert_table(D, res / 100, res % 100));
        if (was != D->modified)
            ui_title();
    }
}

static LONG tbl_op;
static int f_tblop(Doc *d) { return doc_table_op(d, tbl_op); }
static void table_op(LONG op)
{
    if (!D->p[D->caret.p]->tbl)
        return;
    tbl_op = op;
    edit(f_tblop);
}
static void cmd_rowabove(void) { table_op(TB_ROW_ABOVE); }
static void cmd_rowbelow(void) { table_op(TB_ROW_BELOW); }
static void cmd_colleft(void)  { table_op(TB_COL_LEFT); }
static void cmd_colright(void) { table_op(TB_COL_RIGHT); }
static void cmd_delrow(void)   { table_op(TB_DEL_ROW); }
static void cmd_delcol(void)   { table_op(TB_DEL_COL); }
static void cmd_deltable(void) { table_op(TB_DEL_TABLE); }
static void cmd_tbl_totext(void)
{
    if (D->p[D->caret.p]->tbl) {
        edit(doc_table_to_text);
        view_draw_all();
        view_flush();
    }
}
static void cmd_tbl_distribute(void)
{
    if (D->p[D->caret.p]->tbl) {
        edit(doc_table_distribute);
        view_draw_all();
        view_flush();
    }
}
static void cmd_tabledel(void)
{
    LONG r;
    ptxt[0] = T("Delete Columns");
    ptxt[1] = T("Delete Rows");
    ptxt[2] = T("Delete Table");
    r = popup_text(del_x, del_y, 3, -1);
    if (r >= 0)
        table_op(r == 0 ? TB_DEL_COL : r == 1 ? TB_DEL_ROW : TB_DEL_TABLE);
}

/* aus dem Menue: Klapplisten oben im Dokument */
static LONG menu_px(void) { return SW / 3; }
static LONG menu_py(void) { return vtop + 16; }

static LONG tp_what, tp_val;
static int f_tblprop(Doc *d)  { return doc_table_prop(d, tp_what, tp_val); }
static int f_tblmerge(Doc *d) { return doc_table_merge(d); }
static int f_tblsplit(Doc *d) { return doc_table_split(d, tp_val); }
static void tbl_edit(int (*fn)(Doc *))
{
    BOOL was = D->modified;
    Pos oc = D->caret, oa = D->anchor;
    if (!D->p[D->caret.p]->tbl)
        return;
    if (!fn(D)) {
        DisplayBeep(NULL);
        return;
    }
    after_edit(oc, oa, TRUE);
    if (was != D->modified)
        ui_title();
    view_draw_all();                    /* Verbund und Rahmen reichen ueber die Zeile hinaus */
    view_flush();
}
static void table_prop(LONG what, LONG v)
{
    tp_what = what;
    tp_val = v;
    tbl_edit(f_tblprop);
}
static void cmd_tbl_merge(void)
{
    if (!D->p[D->caret.p]->tbl)
        return;
    if (!doc_has_sel(D)) {
        sys_ask(T("Select the cells to merge first."), "OK", NULL, NULL);
        return;
    }
    tbl_edit(f_tblmerge);
}
static void cmd_tbl_split(void)
{
    static const char *const lab[1] = { N_("Number of columns:") };
    char val[1][256];
    LONG i, r;
    Para *p = D->p[D->caret.p];
    if (!p->tbl)
        return;
    r = p->row;
    for (i = D->caret.p; i < D->n && D->p[i]->tbl && D->p[i]->row <= r + 1; i++)
        if (D->p[i]->row == r + 1 && D->p[i]->cx == p->cx && (D->p[i]->tfl & TF_VM))
            break;                          /* nach unten verbunden: nur loesen */
    tp_val = 2;
    if (!(i < D->n && D->p[i]->tbl && D->p[i]->row == r + 1)) {
        strcpy(val[0], "2");
        if (!ui_form(T("Split Cells"), 1, lab, val))
            return;
        tp_val = atol(val[0]);
    }
    tbl_edit(f_tblsplit);
}
static void cmd_tbl_borders(void)
{
    LONG r;
    if (!D->p[D->caret.p]->tbl)
        return;
    ptxt[0] = T("All Borders");
    ptxt[1] = T("No Border");
    if ((r = popup_text(menu_px(), menu_py(), 2, -1)) >= 0)
        table_prop(TP_BORDER, r == 0);
}
static void cmd_tbl_align(void)
{
    static const UBYTE v[3] = { 0, TF_CENTER, TF_BOTTOM };
    LONG r, f = D->p[D->caret.p]->tfl;
    if (!D->p[D->caret.p]->tbl)
        return;
    ptxt[0] = T("Top");
    ptxt[1] = T("Center");
    ptxt[2] = T("Bottom");
    r = popup_text(menu_px(), menu_py(), 3, f & TF_CENTER ? 1 : f & TF_BOTTOM ? 2 : 0);
    if (r >= 0)
        table_prop(TP_VALIGN, v[r]);
}
static BOOL parse_dec(const char *s, LONG scale, LONG *out);
static void cmd_tbl_height(void)
{
    static const char *const lab[1] = { N_("Height:") };
    char val[1][256];
    LONG v;
    if (!D->p[D->caret.p]->tbl)
        return;
    fmt_len(val[0], D->p[D->caret.p]->rht, FALSE);
    if (!ui_form(T("Table Row Height"), 1, lab, val))
        return;
    if (!val[0][0])
        v = 0;
    else if (!parse_dec(val[0], 567, &v) || v < 0 || v > 14000) {
        DisplayBeep(NULL);
        return;
    }
    table_prop(TP_HEIGHT, v);
}
static void cmd_tbl_header(void)
{
    if (D->p[D->caret.p]->tbl) {
        BOOL on = !(D->p[D->caret.p]->tfl & TF_HEAD);
        table_prop(TP_HEAD, on);
        ui_status_msg(on ? T("Header rows: repeat on every page") : T("Header rows: off"));
    }
}
static void table_sel(LONG what)
{
    Pos oc = D->caret, oa = D->anchor;
    if (doc_table_select(D, what)) {
        Pos na = D->anchor, nc = D->caret;
        D->caret = oc;
        D->anchor = oa;
        ui_set_sel(na, nc);
    }
}
static void cmd_selcell(void)  { table_sel(TS_CELL); }
static void cmd_selrow(void)   { table_sel(TS_ROW); }
static void cmd_seltable(void) { table_sel(TS_TABLE); }

/* Formatvorlage aus der Klappliste (schmales Menueband) */
static LONG pick_style;
static int f_style(Doc *d) { return doc_set_style(d, pick_style); }
static void cmd_stylepick(void)
{
    static const UBYTE ord[ST_USER] = { ST_NORMAL, ST_NOSPACING, ST_HEAD1, ST_HEAD2, ST_HEAD3, ST_HEAD4, ST_HEAD5,
                                        ST_HEAD6, ST_TITLE, ST_SUBTITLE, ST_QUOTE, ST_LISTPARA };
    UBYTE sts[ST_NUM];
    LONG k, n = 0, cur = -1, r;
    for (k = 0; k < ST_NUM; k++) {
        LONG st = k < ST_USER ? ord[k] : k;
        if (st >= ST_USER && !doc_sty_name(st)[0])
            continue;                       /* freier Platz */
        if (st == D->p[D->caret.p]->style)
            cur = n;
        ptxt[n] = style_name(st);
        sts[n++] = st;
    }
    r = style_y && cur_tab == TAB_HOME ? popup_text(style_x, style_y, n, cur)
                                       : popup_text(stmenu_x ? stmenu_x : menu_px(), y_rib1 - 4, n, cur);
    if (r >= 0) {
        pick_style = sts[r];
        edit(f_style);
    }
}
static void cmd_style_id(void)              /* para.style?n */
{
    pick_style = atol(ui_arg);
    edit(f_style);
}

/* Gross-/Kleinschreibung wie Word */
static LONG case_mode;
static int f_case(Doc *d) { return doc_change_case(d, case_mode); }
static void cmd_case(void)
{
    LONG r;
    ptxt[0] = T("Sentence case.");
    ptxt[1] = T("lowercase");
    ptxt[2] = T("UPPERCASE");
    ptxt[3] = T("Capitalize Each Word");
    ptxt[4] = T("tOGGLE cASE");
    r = popup_text(case_x, case_y, 5, -1);
    if (r < 0)
        return;
    case_mode = r;
    if (!doc_has_sel(D)) {              /* ohne Auswahl: das Wort an der Schreibmarke */
        Pos a, b;
        view_word_at(D->caret, &a, &b);
        if (a.o == b.o)
            return;
        D->anchor = a;
        D->caret = b;
    }
    edit(f_case);
}

/* Umschalt+F3: Klein -> GROSS -> Wortanfaenge gross, wie Word */
void ui_cycle_case(void)
{
    Pos a, b;
    LONG i, up = 0, low = 0;
    if (!doc_has_sel(D)) {
        view_word_at(D->caret, &a, &b);
        if (a.o == b.o)
            return;
        D->anchor = a;
        D->caret = b;
    }
    doc_sel(D, &a, &b);
    for (i = a.p; i <= b.p; i++) {
        Para *p = D->p[i];
        LONG j;
        for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : p->len); j++) {
            wch c = p->t[j];
            if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE)) low++;
            if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE)) up++;
        }
    }
    if (!low && !up)
        return;
    case_mode = !up ? CASE_UPPER : !low ? CASE_WORDS : CASE_LOWER;   /* klein -> GROSS -> Wort -> klein */
    edit(f_case);
}

/* ---------- Reiter-Befehle ---------- */

static void ribbon_redraw(void)
{
    draw_ribbon(RB_ALL);
    gfx_noclip();
    gfx_flush(0, y_tab0, SW, y_rib1 - y_tab0);
}

static void cmd_tab(void)
{
    cur_tab = atol(ui_arg);
    ribbon_redraw();
}

static int pbreak(Doc *d) { return doc_page_break(d); }
static void cmd_pagebreak(void) { edit(pbreak); }

/* ---------- Woerter zaehlen, Symbole, Gehe zu, Format uebertragen ---------- */
static void cmd_wordcount(void)
{
    LONG i, j, pg, npg, ch = 0, chs = 0, paras = 0, lines = 0;
    char msg[400], *q = msg;
    view_page(&pg, &npg);
    for (i = 0; i < D->n; i++) {
        Para *p = D->p[i];
        BOOL any = FALSE;
        for (j = 0; j < p->len; j++) {
            wch c = p->t[j];
            if (IS_IMG(c))
                continue;
            chs++;
            if (c != ' ' && c != '\t' && c != 0xA0)
                ch++, any = TRUE;
        }
        paras += any;
        lines += p->lnl > 0 ? p->lnl : 1;
    }
    sprintf(q, "%s: %ld\n", T("Pages"), (long)npg); q += strlen(q);
    sprintf(q, "%s: %ld\n", T("Words"), (long)doc_words(D)); q += strlen(q);
    sprintf(q, "%s: %ld\n", T("Characters (no spaces)"), (long)ch); q += strlen(q);
    sprintf(q, "%s: %ld\n", T("Characters (with spaces)"), (long)chs); q += strlen(q);
    sprintf(q, "%s: %ld\n", T("Paragraphs"), (long)paras); q += strlen(q);
    sprintf(q, "%s: %ld", T("Lines"), (long)lines);
    sys_ask(msg, "OK", NULL, NULL);
}

/* Symbole wie Words Schnellauswahl, nur Zeichen, die die mitgelieferten Schriften haben */
static const UWORD symtab[] = {
    0xA9, 0xAE, 0x2122, 0x20AC, 0xA3, 0xA5, 0xA7, 0xB6,
    0xB0, 0xB1, 0xD7, 0xF7, 0xB5, 0xBD, 0xBC, 0xBE,
    0xB2, 0xB3, 0xAB, 0xBB, 0x201E, 0x201C, 0x201D, 0x2019,
    0x2013, 0x2014, 0x2026, 0x2022, 0x2020, 0x2021, 0x2030, 0x2248,
    0x2190, 0x2192, 0x2191, 0x2193, 0x2260, 0x2264, 0x2265, 0x221E,
    0x221A, 0x3A9, 0x3C0, 0x394, 0x2713, 0x2211, 0x2202, 0x222B };
#define NSYM ((LONG)(sizeof(symtab) / sizeof(symtab[0])))
static LONG sym_x, sym_y;

static void sym_item(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot)
{
    char s[4];
    Glyph *g = font_glyph(fui, symtab[i]);
    LONG gw = g ? (g->adv + 63) >> 6 : 8;
    if (hot)
        gfx_fill(x + 1, y, w - 2, h, C_ACCENT);
    s[0] = 0;
    font_char(fui, (x + (w - gw) / 2) << 6, y + 2 + fui->ascent, symtab[i], hot ? C_SELTEXT : C_UITEXT, hot ? -1 : C_CHROME);
    (void)s;
}

static void cmd_symbol(void)
{
    LONG r, x = sym_x, y = sym_y;
    if (ui_arg && ui_arg[0] == 'r') {
        x = sym_bx;
        y = sym_by;
    } else if (!x && !y) {                     /* aus dem Menue: bei der Schreibmarke */
        LONG h;
        view_pos_xy(D->caret, &x, &y, &h);
        y += h + 2;
    }
    pop_maxrows = 6;
    r = popup(x, y, fui->lineh + 10, NSYM, -1, sym_item);
    pop_maxrows = 0;
    sym_x = sym_y = 0;
    if (r >= 0)
        ui_type(symtab[r]);
}

static void cmd_nbsp(void)     { ui_type(0xA0); }
static void cmd_nbhyphen(void) { ui_type(0x2011); }

static LONG goto_n;
static void page_item(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot)
{
    char s[40];
    sprintf(s, "%s %ld", T("Page"), (long)(i + 1));
    font_text(fui, x + 6, y + 2, s, hot ? C_SELTEXT : C_UITEXT, hot ? -1 : C_CHROME);
    (void)w; (void)h;
}

static void cmd_goto(void)
{
    LONG pg, npg, r, w;
    char s[40];
    view_page(&pg, &npg);
    goto_n = npg;
    sprintf(s, "%s %ld", T("Page"), (long)npg);
    w = font_textw(fui, s) + 20;
    r = popup(textx + 20, vtop + 10, w, npg, pg - 1, page_item);
    if (r >= 0) {
        view_goto_page(r + 1);
        ui_update();
        ui_status();
    }
}

/* Format uebertragen: Zeichen- und Absatzformat merken, beim naechsten Markieren anwenden */
static BOOL fp_have;
static UWORD fp_attr;
static Para fp_para;

static void fp_capture(void)
{
    Pos a, b;
    Para *p;
    doc_sel(D, &a, &b);
    p = D->p[a.p];
    fp_attr = doc_has_sel(D) && a.o < p->len ? p->a[a.o] : doc_attr_at_caret(D);
    fp_para = *p;                       /* nur die Formatfelder werden benutzt */
    fp_have = TRUE;
}

static int fp_apply(Doc *d) { return doc_paint_format(d, fp_attr, &fp_para); }

static void fp_paste(void)
{
    if (!fp_have)
        return;
    if (!doc_has_sel(D)) {              /* wie Word: das Wort unter der Schreibmarke */
        Pos a, b;
        view_word_at(D->caret, &a, &b);
        if (pos_cmp(a, b) == 0)
            return;
        doc_set_caret(D, a, 0);
        doc_set_caret(D, b, 1);
    }
    edit(fp_apply);
}

static void cmd_format_painter(void)
{
    fp_on = !fp_on;
    if (fp_on)
        fp_capture();
    draw_ribbon(RB_ALL);
    gfx_noclip();
    gfx_flush(0, y_rib, SW, y_rib1 - y_rib);
}

/* nach dem Loslassen der Maustaste im Text (main.c) */
void ui_mouse_up(void)
{
    if (!fp_on)
        return;
    fp_on = FALSE;
    fp_paste();
    draw_ribbon(RB_ALL);
    gfx_noclip();
    gfx_flush(0, y_rib, SW, y_rib1 - y_rib);
}

static void cmd_copy_format(void)  { fp_capture(); }
static void cmd_paste_format(void) { fp_paste(); }

static void cmd_paste_text(void)
{
    LONG len, i, j;
    UBYTE *s = clip_read(&len);
    Frag *f;
    Pos oc = D->caret, oa = D->anchor;
    UWORD at;
    if (!s && iclip_txt) {
        len = iclip_len;
        s = malloc(len + 1);
        if (s) memcpy(s, iclip_txt, len);
    }
    if (!s)
        return;
    f = frag_from_bytes(s, len, ENC_AUTO, NULL);
    free(s);
    if (!f)
        return;
    if (doc_has_sel(D)) {               /* Ziel-Format: das am Anfang der Auswahl */
        Pos a, b;
        doc_sel(D, &a, &b);
        at = a.o < D->p[a.p]->len ? D->p[a.p]->a[a.o] : doc_attr_at_caret(D);
    } else
        at = doc_attr_at_caret(D);
    for (i = 0; i < f->n; i++) {
        Para *p = f->p[i];
        for (j = 0; j < p->len; j++)
            p->a[j] = at;
        p->style = D->p[D->caret.p]->style;
    }
    after_edit(oc, oa, doc_insert_frag(D, f));
    frag_free(f);
    ui_title();
}

/* ---------- Rechtschreibung ---------- */
/* Woerterbuch da? Deutsch fehlt: nach Zustimmung herunterladen (GPL, nicht im Archiv) */
static BOOL offer_download(void)
{
    return proof_lang == PL_DE && !proof_have(PL_DE) &&
           sys_ask(T("German spelling needs the dictionary\nfrom LibreOffice (igerman98, GNU GPL,\nabout 4.4 MB from github.com).\nDownload it now?"),
                   T("Download"), T("Cancel"), NULL) == 1 && proof_download_de();
}

/* fuer F7: Woerterbuch muss da sein, notfalls laden bzw. herunterladen und warten */
static BOOL proof_ready(void)
{
    if (proof_wait())
        return TRUE;
    if (offer_download())
        return proof_wait() != NULL;
    return FALSE;
}

/* Sprache gewechselt oder Pruefung eingeschaltet: nur anstossen, nicht warten */
static void proof_start(void)
{
    if (!proof_get() && offer_download())
        proof_get();
}

static void redraw_text(void)
{
    view_draw_all();
    view_flush();
    ui_status();
}

static void relayout_all(void)
{
    LONG i;
    for (i = 0; i < D->n; i++)
        D->p[i]->nl = 0;
    view_draw_all();
}

static void set_lang(LONG l)
{
    proof_set_lang(l);
    proof_start();
    if (D->autohyph) {                  /* Trennmuster der neuen Sprache */
        sys_busy(TRUE);
        relayout_all();
        sys_busy(FALSE);
    } else
        redraw_text();
}

/* Layout > Silbentrennung: keine / automatisch (Dokumenteinstellung wie in Word) */
static void cmd_hyphenation(void)
{
    static char it[2][64];
    LONG r;
    sprintf(it[0], "%s  %s", !D->autohyph ? "\xE2\x9C\x93" : "  ", T("None"));
    sprintf(it[1], "%s  %s", D->autohyph ? "\xE2\x9C\x93" : "  ", T("Automatic"));
    ptxt[0] = it[0];
    ptxt[1] = it[1];
    r = popup_text(hyph_x, y_rib1 - 4, 2, -1);
    if (r < 0 || r == D->autohyph)
        return;
    D->autohyph = (int)r;
    D->modified = 1;
    ui_title();
    sys_busy(TRUE);
    relayout_all();
    sys_busy(FALSE);
    if (D->autohyph && !view_hyph_ok())
        sys_ask(T("The hyphenation patterns for this language are missing (dict folder)."), "OK", NULL, NULL);
}

static void cmd_proof_lang(void)
{
    LONG i, x = lang_x, y = lang_y, r;
    for (i = 0; i < PL_NUM; i++)
        ptxt[i] = proof_name[i];
    if (ui_arg && ui_arg[0] == 's') {   /* aus der Statusleiste: darueber aufklappen */
        x = st_lang0;
        y = y_stat - PL_NUM * (fui->lineh + 4) - 4;
    }
    r = popup_text(x, y, PL_NUM, proof_lang);
    if (r >= 0)
        set_lang(r);
}

static void cmd_proof_show(void)
{
    proof_show = !proof_show;
    if (proof_show) {
        DeleteVar((STRPTR)"AmiWordCraft/proofoff", GVF_GLOBAL_ONLY);
        proof_start();
    } else
        SetVar((STRPTR)"AmiWordCraft/proofoff", (STRPTR)"1", -1, GVF_GLOBAL_ONLY | LV_VAR);
    draw_ribbon(RB_ALL);
    gfx_noclip();
    gfx_flush(0, y_rib, SW, y_rib1 - y_rib);
    redraw_text();
}

/* naechster Fehler ab c (bis zum Ende), Ergebnis in s, e */
static BOOL next_error(Pos c, LONG upto_p, LONG *pi, LONG *s, LONG *e)
{
    LONG i;
    for (i = c.p; i < D->n && i <= upto_p; i++) {
        LONG o = i == c.p ? c.o : 0;
        while (proof_token(D->p[i], o, s, e)) {
            if (!proof_range_ok(D->p[i], *s, *e)) {
                *pi = i;
                return TRUE;
            }
            o = *e;
        }
    }
    return FALSE;
}

static void select_range(LONG pi, LONG s, LONG e)
{
    Pos oc = D->caret, oa = D->anchor;
    Pos a = { pi, s }, b = { pi, e };
    doc_set_caret(D, a, 0);
    doc_set_caret(D, b, 1);
    view_caret_moved(oc, oa);
    view_ensure_caret();
    view_flush();
    ui_update();
}

static void cmd_spelling(void)
{
    static char sug[6][SPELL_WMAX];
    Pos c, start;
    BOOL wrapped = FALSE;
    if (!proof_ready()) {
        if (!proof_have(proof_lang) || proof_lang != PL_DE)
            sys_ask(T("No dictionary is available for this language."), "OK", NULL, NULL);
        return;
    }
    start = c = doc_has_sel(D) ? (D->caret.o < D->anchor.o || D->caret.p < D->anchor.p ? D->caret : D->anchor) : D->caret;
    if (c.o > 0) {                      /* am Wortanfang beginnen */
        Pos a, b;
        view_word_at(c, &a, &b);
        if (a.p == c.p) c = start = a;
    }
    for (;;) {
        LONG pi, s, e, n, k, r, x, y, h, ns;
        UBYTE w[SPELL_WMAX];
        if (!next_error(c, wrapped ? start.p : D->n, &pi, &s, &e) ||
            (wrapped && (pi > start.p || (pi == start.p && s >= start.o)))) {
            if (!wrapped && (start.p > 0 || start.o > 0)) {
                wrapped = TRUE;
                c.p = c.o = 0;
                continue;
            }
            sys_ask(T("The spelling check is complete."), "OK", NULL, NULL);
            break;
        }
        select_range(pi, s, e);
        for (k = s; k < e; k++)
            w[k - s] = D->p[pi]->t[k] < 256 ? (UBYTE)D->p[pi]->t[k] : '?';
        sys_busy(TRUE);
        n = ns = proof_suggest(w, e - s, sug, 6);
        sys_busy(FALSE);
        for (k = 0; k < n; k++)
            ptxt[k] = sug[k];
        if (!n)
            ptxt[n++] = T("(No Spelling Suggestions)");
        ptxt[n] = T("Ignore Once");
        ptxt[n + 1] = T("Ignore All");
        ptxt[n + 2] = T("Add to Dictionary");
        view_pos_xy(D->caret, &x, &y, &h);
        y += h + 2;
        if (y > vbot - (n + 3) * (fui->lineh + 4))
            y -= h + 4 + (n + 3) * (fui->lineh + 4) + 4;
        r = popup_text(x, y, n + 3, 0);
        if (r < 0)
            break;
        if (r < ns) {
            const char *q;                  /* ersetzen: ein Rueckgaengig-Schritt */
            Pos oc = D->caret, oa = D->anchor;
            doc_break_undo(D);
            doc_delete_sel(D);
            for (q = sug[r]; *q; q++)
                doc_type(D, (UBYTE)*q);
            doc_break_undo(D);
            after_edit(oc, oa, TRUE);
            ui_title();
            c = D->caret;
            if (c.p == start.p && c.o < start.o)
                start.o += (LONG)strlen(sug[r]) - (e - s);
        } else if (r == n) {
            c.p = pi;
            c.o = e;
        } else if (r == n + 1 || r == n + 2) {
            if (r == n + 1)
                proof_ignore(w, e - s);
            else
                proof_add(w, e - s);
            c.p = pi;
            c.o = e;
            redraw_text();
        } else {                            /* "keine Vorschlaege": wie einmal ignorieren */
            c.p = pi;
            c.o = e;
        }
    }
    redraw_text();
}

/* Einfuegen > Bilder: Datei waehlen, Groesse bei 96 dpi, hoechstens so breit wie Text/Zelle */
static char pic_path[256];
static int pic_id;
static int ins_pic(Doc *d) { return doc_insert_image(d, pic_id); }
static void cmd_picture(void)
{
    char path[256];
    LONG len, w, h, maxw;
    UBYTE *b;
    int iw, ih, n;
    Para *p = D->p[D->caret.p];
    if (!sys_file_req(T("Insert Picture"), pic_path, path, FALSE))
        return;
    strcpy(pic_path, path);
    if (!(b = sys_load(path, &len)))
        return;
    if (iff_is_ilbm(b, len)) {          /* Amiga-Format: als PNG ablegen (DOCX, PDF, HTML) */
        int32_t pl = 0;
        UBYTE *png;
        sys_busy(TRUE);
        png = iff_to_png(b, len, &pl);
        sys_busy(FALSE);
        free(b);
        if (!png) {
            ui_status_msg(T("This picture format is not supported."));
            return;
        }
        b = png;
        len = pl;
    }
    if (!img_kind(b, len) || !stbi_info_from_memory(b, len, &iw, &ih, &n) || iw <= 0 || ih <= 0) {
        free(b);
        ui_status_msg(T("This picture format is not supported."));
        return;
    }
    w = (LONG)iw * 15;
    h = (LONG)ih * 15;
    maxw = p->tbl ? p->cw - 2 * 108 : D->pg_w - D->m_l - D->m_r - p->lind - p->rind;
    if (maxw < 720) maxw = 720;
    if (w > maxw) {
        h = h * (maxw / 16) / (w / 16);
        w = maxw;
    }
    if (h < 15) h = 15;
    if ((pic_id = doc_img_add(b, len, w, h)) < 0) {
        ui_status_msg(T("Not enough memory."));
        return;
    }
    edit(ins_pic);
}

static int blankpage(Doc *d)
{
    if (!doc_page_break(d))
        return 0;
    doc_break_undo(d);
    return doc_page_break(d);
}
static void cmd_blankpage(void)
{
    if (!blankpage(D))
        return;
    view_draw_all();                    /* zwei Schritte: komplett neu setzen */
    view_ensure_caret();
    view_flush();
    ui_update();
    ui_title();
}

/* heutiges Datum wie Word: "TT.MM.JJJJ" bzw. "M/T/JJJJ"; FALSE: geht nicht */
static BOOL today_str(char *out)
{
    struct DateStamp ds;
    struct DateTime dt;
    char day[16], date[24];
    LONG a, b, y;
    DateStamp(&ds);
    memset(&dt, 0, sizeof(dt));
    dt.dat_Stamp = ds;
    dt.dat_Format = lang_de ? FORMAT_CDN : FORMAT_USA;
    dt.dat_StrDate = (STRPTR)date;
    dt.dat_StrDay = (STRPTR)day;
    if (!DateToStr(&dt) || strlen(date) < 8)
        return FALSE;
    a = atol(date), b = atol(date + 3), y = atol(date + 6);
    y += y < 78 ? 2000 : 1900;
    if (lang_de)
        sprintf(out, "%02ld.%02ld.%ld", (long)a, (long)b, (long)y);
    else
        sprintf(out, "%ld/%ld/%ld", (long)a, (long)b, (long)y);
    return TRUE;
}

/* Deckblatt: Titel, Untertitel, Autor, Datum; der bisherige Anfang beginnt auf Seite 2 */
static void cm_author(char *out, LONG n);
static void cmd_coverpage(void)
{
    char t[600], au[128], dt[40];
    Frag *f;
    Fmt fm;
    Pos oc = D->caret, oa = D->anchor;
    LONG i;
    uint16_t sub, small;
    cm_author(au, sizeof(au));
    if (!today_str(dt))
        dt[0] = 0;
    sprintf(t, "\n\n\n\n\n\n%.200s\n%.100s\n\n%.120s\n%s", D->prop[PR_TITLE] ? D->prop[PR_TITLE] : T("Document Title"),
            T("Subtitle"), au[0] ? au : "AmiWordCraft", dt);
    if (!(f = frag_from_bytes((const UBYTE *)t, strlen(t), ENC_UTF8, NULL)))
        return;
    memset(&fm, 0, sizeof(fm));
    fm.size = 16;
    fm.color = 0x01595959;
    sub = fmt_id(&fm);
    fm.size = 12;
    small = fmt_id(&fm);
    if (f->n >= 10) {                       /* 6 Leerzeilen: Titel im oberen Drittel */
        f->p[6]->style = ST_TITLE;
        for (i = 0; i < f->p[7]->len; i++)
            f->p[7]->a[i] = sub;
        for (i = 9; i < f->n; i++) {
            LONG k;
            for (k = 0; k < f->p[i]->len; k++)
                f->p[i]->a[k] = small;
            f->p[i]->sa = 0;
        }
    }
    {                                       /* bisheriger erster Absatz: neue Seite */
        Para **np = realloc(f->p, (f->n + 1) * sizeof(Para *));
        if (!np || !(np[f->n] = para_dup(D->p[0]))) {
            if (np) f->p = np;
            frag_free(f);
            return;
        }
        f->p = np;
        f->p[f->n]->pbb = 1;
        f->n++;
    }
    D->caret.p = D->anchor.p = 0;
    D->caret.o = D->anchor.o = 0;
    after_edit(oc, oa, doc_replace_paras(D, 0, 1, f));
    frag_free(f);
    if (D->n > 6) {                         /* Titel markiert: gleich ueberschreiben */
        D->anchor.p = D->caret.p = 6;
        D->anchor.o = 0;
        D->caret.o = D->p[6]->len;
    }
    view_draw_all();
    view_flush();
}

static void cmd_datetime(void)
{
    struct DateStamp ds;
    struct DateTime dt;
    char day[16], date[24], *s;
    DateStamp(&ds);
    memset(&dt, 0, sizeof(dt));
    dt.dat_Stamp = ds;
    dt.dat_Format = lang_de ? FORMAT_CDN : FORMAT_USA;     /* TT-MM-JJ bzw. MM-TT-JJ */
    dt.dat_StrDate = (STRPTR)date;
    dt.dat_StrDay = (STRPTR)day;
    if (!DateToStr(&dt) || strlen(date) < 8)
        return;
    /* "TT-MM-JJ" / "MM-TT-JJ" -> "TT.MM.JJJJ" bzw. "M/T/JJJJ" wie Word */
    {
        char out[40];
        LONG a = atol(date), b = atol(date + 3), y = atol(date + 6);
        y += y < 78 ? 2000 : 1900;
        if (lang_de)
            sprintf(out, "%02ld.%02ld.%ld", (long)a, (long)b, (long)y);
        else
            sprintf(out, "%ld/%ld/%ld", (long)a, (long)b, (long)y);
        for (s = out; *s; s++)
            ui_type((UBYTE)*s);
    }
}


static void page_changed(void)
{
    D->modified = 1;
    ui_title();
    ui_draw_all();
}

static void cmd_margins(void)
{
    static const WORD m[5][4] = {           /* oben, unten, links, rechts (Twips) */
        { 1440, 1440, 1440, 1440 }, { 720, 720, 720, 720 }, { 1440, 1440, 1080, 1080 },
        { 1440, 1440, 2880, 2880 }, { 1440, 1440, 1800, 1800 } };
    static char b0[40], b1[40];
    char len[16];
    LONG i, cur = -1, r;
    BOOL land = D->pg_w > D->pg_h;
    fmt_len(len, 1440, FALSE);
    sprintf(b0, "%s  %s", T("Normal"), len);
    fmt_len(len, 720, FALSE);
    sprintf(b1, "%s  %s", T("Narrow"), len);
    ptxt[0] = b0; ptxt[1] = b1; ptxt[2] = T("Moderate"); ptxt[3] = T("Wide"); ptxt[4] = T("Office 2003 Default");
    for (i = 0; i < 5; i++)
        if (m[i][0] == (land ? D->m_l : D->m_t) && m[i][2] == (land ? D->m_t : D->m_l))
            cur = i;
    r = popup_text(margins_x, y_rib1 - 4, 5, cur);
    if (r < 0)
        return;
    D->m_t = m[r][land ? 2 : 0]; D->m_b = m[r][land ? 3 : 1];
    D->m_l = m[r][land ? 0 : 2]; D->m_r = m[r][land ? 1 : 3];
    page_changed();
}

static void cmd_orientation(void)
{
    LONG r, t;
    BOOL land = D->pg_w > D->pg_h;
    ptxt[0] = T("Portrait");
    ptxt[1] = T("Landscape");
    r = popup_text(margins_x, y_rib1 - 4, 2, land);
    if (r < 0 || r == land)
        return;
    t = D->pg_w; D->pg_w = D->pg_h; D->pg_h = t;        /* Raender mitdrehen */
    t = D->m_t; D->m_t = D->m_l; D->m_l = D->m_b; D->m_b = D->m_r; D->m_r = t;
    page_changed();
}

static void cmd_pagesize(void)
{
    static const LONG sz[4][2] = { { 11906, 16838 }, { 12240, 15840 }, { 8391, 11906 }, { 12240, 20160 } };
    LONG i, r, cur = -1;
    BOOL land = D->pg_w > D->pg_h;
    ptxt[0] = "A4  21 x 29,7 cm"; ptxt[1] = "Letter  21,59 x 27,94 cm";
    ptxt[2] = "A5  14,8 x 21 cm"; ptxt[3] = "Legal  21,59 x 35,56 cm";
    for (i = 0; i < 4; i++)
        if (sz[i][0] == (land ? D->pg_h : D->pg_w) && sz[i][1] == (land ? D->pg_w : D->pg_h))
            cur = i;
    r = popup_text(margins_x, y_rib1 - 4, 4, cur);
    if (r < 0)
        return;
    D->pg_w = sz[r][land]; D->pg_h = sz[r][!land];
    page_changed();
}

/* para.indents?l+ / l- / r+ / r-, para.spacing?b+ / b- / a+ / a- */
static void cmd_indents(void)
{
    Pos oc = D->caret, oa = D->anchor;
    Para *p = D->p[D->caret.p];
    LONG v = ui_arg[0] == 'r' ? p->rind : p->lind;
    v += ui_arg[1] == '+' ? 142 : -142;
    if (v < 0) v = 0;
    after_edit(oc, oa, doc_set_pf(D, ui_arg[0] == 'r' ? PF_RIND : PF_LIND, v));
}

static void cmd_spacing(void)
{
    Pos oc = D->caret, oa = D->anchor;
    Para *p = D->p[D->caret.p];
    BOOL b = ui_arg[0] == 'b';
    LONG v = b ? (p->sb >= 0 ? p->sb : doc_style_sb(p->style)) : (p->sa >= 0 ? p->sa : doc_style_sa(p->style));
    v = (v + (ui_arg[1] == '+' ? 120 : -1)) / 120 * 120;    /* 6-pt-Schritte wie Word */
    if (ui_arg[1] == '-' && v > 0 && v % 120 == 0 && v == (b ? p->sb : p->sa)) v -= 120;
    if (v < 0) v = 0;
    after_edit(oc, oa, doc_set_pf(D, b ? PF_SB : PF_SA, v));
}

/* Zahl mit Komma oder Punkt, mal scale (z. B. "1,25" * 100 = 125); FALSE: keine Zahl */
static BOOL parse_dec(const char *s, LONG scale, LONG *out)
{
    LONG v = 0, f = 0, fd = 1;
    BOOL neg = FALSE, any = FALSE, frac = FALSE;
    while (*s == ' ') s++;
    if (*s == '-') { neg = TRUE; s++; }
    for (; *s; s++) {
        if (*s >= '0' && *s <= '9') {
            any = TRUE;
            if (frac) { if (fd < 10000) { f = f * 10 + *s - '0'; fd *= 10; } }
            else if (v < 100000) v = v * 10 + *s - '0';
        } else if ((*s == ',' || *s == '.') && !frac)
            frac = TRUE;
        else
            break;                          /* Einheit dahinter ("cm", "pt") */
    }
    if (!any)
        return FALSE;
    v = v * scale + (f * scale + fd / 2) / fd;
    *out = neg ? -v : v;
    return TRUE;
}

/* Zeilenabstand als Text: Vielfaches ("1,15"), genau ("14 pt") oder mindestens ("min. 14 pt") */
static void fmt_lsp(char *b, LONG lsp, LONG lex)
{
    if (lex) {
        b[0] = 0;
        if (lex < 0)
            strcpy(b, "min. ");
        fmt_len(b + strlen(b), lex < 0 ? -lex : lex, TRUE);
        return;
    }
    if (!lsp) lsp = 100;
    sprintf(b, "%ld%s%02ld", (long)(lsp / 100), lang_de ? "," : ".", (long)(lsp % 100));
}
static BOOL parse_lsp(const char *s, LONG *lsp, LONG *lex)
{
    BOOL least = FALSE, pt = FALSE;
    const char *q;
    LONG v;
    while (*s == ' ') s++;
    if (*s == 'm' || *s == 'M' || *s == 'a' || *s == 'A' || *s == '>')
        least = TRUE;
    while (*s && !(*s >= '0' && *s <= '9')) s++;
    for (q = s; *q; q++)
        if (*q == 'p' || *q == 'P')
            pt = TRUE;
    if (!parse_dec(s, least || pt ? 20 : 100, &v))
        return FALSE;
    *lsp = *lex = 0;
    if (least || pt) {
        if (v < 14 || v > 31680)
            return FALSE;
        *lex = least ? -v : v;
    } else
        *lsp = v == 100 ? 0 : v < 50 ? 50 : v > 255 ? 255 : v;
    return TRUE;
}

/* mehrere Absatzwerte aus einem Dialog: ein Undo-Schritt */
static BOOL pf_done;
static void pf_set(BOOL ok)
{
    if (ok && pf_done)
        doc_undo_squash(D);
    pf_done |= ok;
}

/* Absatzformat: Einzuege (cm), Abstaende (pt), Zeilenabstand (Vielfaches) */
static void cmd_paradlg(void)
{
    static const char *lab[6];
    char val[6][256];
    Para *p = D->p[D->caret.p];
    Pos oc = D->caret, oa = D->anchor;
    LONG v[6], k, lsp, lex, sb = p->sb >= 0 ? p->sb : doc_style_sb(p->style), sa = p->sa >= 0 ? p->sa : doc_style_sa(p->style);
    BOOL sel = doc_has_sel(D);
    lab[0] = T("Left:"); lab[1] = T("Right:"); lab[2] = T("First line:");
    lab[3] = T("Before:"); lab[4] = T("After:"); lab[5] = T("Line spacing:");
    fmt_len(val[0], p->lind > 0 ? p->lind : 0, FALSE);
    fmt_len(val[1], p->rind > 0 ? p->rind : 0, FALSE);
    fmt_len(val[2], p->find, FALSE);
    fmt_len(val[3], p->sb >= 0 ? p->sb : doc_style_sb(p->style), TRUE);
    fmt_len(val[4], p->sa >= 0 ? p->sa : doc_style_sa(p->style), TRUE);
    fmt_lsp(val[5], p->lsp, p->lex);
    if (!ui_form(T("Paragraph Settings"), 6, lab, val))
        return;
    for (k = 0; k < 6; k++)
        if (k < 5 ? !parse_dec(val[k], k < 3 ? 567 : 20, &v[k]) : !parse_lsp(val[k], &lsp, &lex)) {
            DisplayBeep(NULL);
            return;
        }
    if (v[0] < 0) v[0] = 0;
    if (v[1] < 0) v[1] = 0;
    if (v[0] > 15000) v[0] = 15000;
    if (v[1] > 15000) v[1] = 15000;
    if (v[2] < -v[0]) v[2] = -v[0];         /* haengend nicht ueber den linken Rand hinaus */
    if (v[2] > 15000) v[2] = 15000;
    if (v[3] < 0) v[3] = 0;
    if (v[4] < 0) v[4] = 0;
    if (v[3] > 31680) v[3] = 31680;         /* 1584 pt wie Word */
    if (v[4] > 31680) v[4] = 31680;
    doc_break_undo(D);
    pf_done = FALSE;
    pf_set(doc_set_indents(D, v[0], v[2], v[1]));
    if (v[3] != sb || sel)
        pf_set(doc_set_pf(D, PF_SB, v[3]));
    if (v[4] != sa || sel)
        pf_set(doc_set_pf(D, PF_SA, v[4]));
    pf_set(lex ? doc_set_pf(D, PF_LEX, lex) : doc_set_pf(D, PF_LSP, lsp));
    after_edit(oc, oa, pf_done);
}

/* ---------- Formatvorlagen aendern ---------- */
/* Vorlage des (ersten markierten) Absatzes an das Format dort anpassen, wie Words
   "... aktualisieren, um der Auswahl zu entsprechen" */
static LONG style_capture(StyDef *t)      /* liefert die Vorlage dort */
{
    Pos a, b;
    Para *p;
    StyDef nd;
    const Fmt *f;
    doc_sel(D, &a, &b);
    p = D->p[a.p];
    f = fmt_get(doc_has_sel(D) && a.o < p->len ? p->a[a.o] : doc_attr_at_caret(D));
    nd = doc_sty[p->style < ST_NUM ? p->style : 0];
    if (f->size) nd.pt = f->size;
    if (f->face) nd.face = f->face;
    if (f->color) nd.color = f->color;
    if (f->flags & A_BOLD) nd.fl |= SF_BOLD;
    if (f->flags & A_ITALIC) nd.fl |= SF_ITALIC;
    if (p->sb >= 0) nd.sb = p->sb;
    if (p->sa >= 0) nd.sa = p->sa;
    nd.align = p->align;
    nd.lsp = p->lsp;
    nd.lex = p->lex;
    nd.keep = p->keep;
    nd.tabs = p->tabs;
    nd.rind = p->rind;
    if (!p->list) {                     /* Listeneinzuege kommen aus der Ebene */
        nd.lind = p->lind;
        nd.find = p->find;
    }
    *t = nd;
    return p->style < ST_NUM ? p->style : 0;
}
static void cmd_style_update(void)
{
    Pos oc = D->caret, oa = D->anchor;
    StyDef nd;
    LONG st = style_capture(&nd);
    after_edit(oc, oa, doc_style_set(D, st, &nd));
}

static BOOL yes_word(const char *s)
{
    while (*s == ' ') s++;
    return *s == 'j' || *s == 'J' || *s == 'y' || *s == 'Y' || *s == '1' || *s == 'x' || *s == 'X';
}

static void trim(char *s)
{
    LONG n = strlen(s), i = 0;
    while (n > 0 && s[n - 1] == ' ') s[--n] = 0;
    while (s[i] == ' ') i++;
    if (i) memmove(s, s + i, n - i + 1);
}

/* Vorlage des Absatzes mit der Schreibmarke: Schrift, Groesse, Fett, Kursiv, Farbe, Abstaende */
static void cmd_style_modify(void)
{
    static const char *lab[8];
    char val[8][256], title[200];
    Pos oc = D->caret, oa = D->anchor;
    LONG st = D->p[D->caret.p]->style < ST_NUM ? D->p[D->caret.p]->style : 0, v, sb, sa, f, lsp, lex;
    StyDef nd = doc_sty[st];
    char *c;
    lab[0] = T("Font:"); lab[1] = T("Size:"); lab[2] = T("Bold:"); lab[3] = T("Italic:");
    lab[4] = T("Color:"); lab[5] = T("Before:"); lab[6] = T("After:");
    lab[7] = T("Line spacing:");
    fmt_lsp(val[7], nd.lsp, nd.lex);
    strncpy(val[0], nd.face && doc_face_name(nd.face) ? doc_face_name(nd.face) : fontdb_name(0), 255);
    val[0][255] = 0;
    sprintf(val[1], "%ld", (long)nd.pt);
    strcpy(val[2], nd.fl & SF_BOLD ? T("Yes") : T("No"));
    strcpy(val[3], nd.fl & SF_ITALIC ? T("Yes") : T("No"));
    if (nd.color)
        sprintf(val[4], "#%06lX", (long)(nd.color & 0xFFFFFF));
    else
        strcpy(val[4], T("Automatic"));
    fmt_len(val[5], nd.sb, TRUE);
    fmt_len(val[6], nd.sa, TRUE);
    sprintf(title, "%s: %.100s", T("Modify Style"), style_name(st));
    if (!ui_form(title, 8, lab, val))
        return;
    /* Schrift: leer oder Standardschrift = aus der Vorlage */
    trim(val[0]);
    if (!val[0][0] || !stricmp(val[0], fontdb_name(0)))
        nd.face = 0;
    else if ((f = fontdb_find(val[0])) < 0) {
        sys_ask(T("This font is not installed."), "OK", NULL, NULL);
        return;
    } else if (!(nd.face = doc_face_id(fontdb_name(f)))) {
        DisplayBeep(NULL);
        return;
    }
    if (!parse_dec(val[1], 1, &v) || v < 1 || v > 255 || !parse_dec(val[5], 20, &sb) || !parse_dec(val[6], 20, &sa) ||
        !parse_lsp(val[7], &lsp, &lex)) {
        DisplayBeep(NULL);
        return;
    }
    nd.pt = v;
    nd.fl = (yes_word(val[2]) ? SF_BOLD : 0) | (yes_word(val[3]) ? SF_ITALIC : 0);
    /* Farbe: #RRGGBB oder RRGGBB, sonst automatisch */
    trim(val[4]);
    c = val[4][0] == '#' ? val[4] + 1 : val[4];
    if (strlen(c) == 6 && strspn(c, "0123456789abcdefABCDEF") == 6)
        nd.color = 0x01000000 | (strtoul(c, NULL, 16) & 0xFFFFFF);
    else if (!val[4][0] || !stricmp(val[4], T("Automatic")) || !strnicmp(val[4], "auto", 4))
        nd.color = 0;
    else {
        DisplayBeep(NULL);
        return;
    }
    nd.sb = sb < 0 ? 0 : sb > 31680 ? 31680 : sb;
    nd.sa = sa < 0 ? 0 : sa > 31680 ? 31680 : sa;
    nd.lsp = lsp;
    nd.lex = lex;
    after_edit(oc, oa, doc_style_set(D, st, &nd));
}

/* neue Vorlage aus dem Format an der Schreibmarke, gleich zugewiesen */
static void cmd_style_create(void)
{
    static const char *const lab[1] = { N_("Name:") };
    char val[1][256];
    Pos oc = D->caret, oa = D->anchor;
    StyDef nd;
    LONG st;
    BOOL ok;
    val[0][0] = 0;
    if (!ui_form(T("Create a Style"), 1, lab, val))
        return;
    trim(val[0]);
    if (!val[0][0])
        return;
    for (st = 0; st < ST_USER; st++)        /* auch der deutsche Name einer eingebauten ist vergeben */
        if (same_name(style_name(st), val[0]))
            break;
    style_capture(&nd);
    ok = st == ST_USER && (nd.name = doc_sname_id(val[0])) && doc_style_new(D, &nd);
    if (!ok) {
        sys_ask(T("This name is already in use, or there are too many styles."), "OK", NULL, NULL);
        return;
    }
    after_edit(oc, oa, TRUE);
    ui_title();
}
static void cmd_style_delete(void)
{
    Pos oc = D->caret, oa = D->anchor;
    LONG st = D->p[D->caret.p]->style;
    if (st >= ST_USER)
        after_edit(oc, oa, doc_style_delete(D, st));
}

/* Pfeil der Gruppe Formatvorlagen */
static void cmd_stylemenu(void)
{
    LONG r, n = 4;
    ptxt[0] = T("Apply Styles");
    ptxt[1] = T("Update Style to Match Selection");
    ptxt[2] = T("Modify Style...");
    ptxt[3] = T("Create a Style");
    if (D->p[D->caret.p]->style >= ST_USER)
        ptxt[n++] = T("Delete Style");
    r = popup_text(stmenu_x, y_rib1 - 4, n, -1);
    switch (r) {
    case 0: cmd_stylepick(); break;
    case 1: cmd_style_update(); break;
    case 2: cmd_style_modify(); break;
    case 3: cmd_style_create(); break;
    case 4: cmd_style_delete(); break;
    }
}

/* ---------- Tabstopps ---------- */
static const char *const tab_als[TA_NUM] = { N_("Left"), N_("Center"), N_("Right"), N_("Decimal") };
static const char *const tab_lds[TL_NUM] = { "", ".....", "-----", "_____" };

static void tabs_set(const TabSet *ts)
{
    Pos oc = D->caret, oa = D->anchor;
    after_edit(oc, oa, doc_set_pf(D, PF_TABS, doc_tabs_id(ts)));
}

/* Ausrichtung und Fuellzeichen eines Stopps, oder ihn loeschen */
static void tab_edit(LONG pos)
{
    static char it[TL_NUM][64];
    TabSet ts = *doc_tabs(D->p[D->caret.p]->tabs);
    TabStop *s = NULL;
    LONG i, r, n = 0;
    for (i = 0; i < ts.n; i++)
        if (ts.t[i].pos == pos)
            s = &ts.t[i];
    if (!s)
        return;
    for (i = 0; i < TA_NUM; i++)
        ptxt[n++] = T(tab_als[i]);
    for (i = 0; i < TL_NUM; i++) {
        sprintf(it[i], "%s: %s", T("Leader"), i ? tab_lds[i] : T("None"));
        ptxt[n++] = it[i];
    }
    ptxt[n++] = T("Clear");
    r = popup_text(textx + view_tw(pos), ui_show_ruler ? y_ruler + fui->lineh + 2 : menu_py(), n, s->al);
    if (r < 0)
        return;
    if (r < TA_NUM)
        s->al = tab_al = r;
    else if (r < TA_NUM + TL_NUM)
        s->ld = r - TA_NUM;
    else
        doc_tabs_del(&ts, pos);
    tabs_set(&ts);
}

/* Format > Tabstopps: Liste, neuer Stopp, alle loeschen */
static void cmd_tabs(void)
{
    static char it[TABS_MAX][48];
    static const char *const lab[1] = { N_("Position:") };
    char val[1][256];
    TabSet ts = *doc_tabs(D->p[D->caret.p]->tabs);
    LONG i, r, v, n = 0;
    for (i = 0; i < ts.n; i++) {
        fmt_len(it[i], ts.t[i].pos, FALSE);
        strcat(it[i], "  ");
        strcat(it[i], T(tab_als[ts.t[i].al]));
        strcat(it[i], " ");
        strcat(it[i], tab_lds[ts.t[i].ld]);
        ptxt[n++] = it[i];
    }
    if (ts.n < TABS_MAX)
        ptxt[n++] = T("New tab stop...");
    if (ts.n)
        ptxt[n++] = T("Clear all tab stops");
    r = ts.n ? popup_text(menu_px(), menu_py(), n, -1) : 0;     /* noch keine: gleich das Eingabefeld */
    if (r < 0)
        return;
    if (r < ts.n) {
        tab_edit(ts.t[r].pos);
        return;
    }
    if (ts.n && r == n - 1) {
        ts.n = 0;
        tabs_set(&ts);
        return;
    }
    val[0][0] = 0;
    if (!ui_form(T("Tabs"), 1, lab, val))
        return;
    if (!parse_dec(val[0], 567, &v) || v < 1 || v > 31680 || !doc_tabs_put(&ts, v, tab_al, TL_NONE)) {
        DisplayBeep(NULL);
        return;
    }
    tabs_set(&ts);
    tab_edit(v);
}

/* ---------- Listenformate ---------- */
static LONG lf_type, lf_fmt;
static int f_listfmt(Doc *d) { return doc_set_listfmt(d, lf_type, lf_fmt); }
static int f_nstart(Doc *d)  { return doc_set_nstart(d, lf_fmt); }
static void cmd_restart(void)
{
    lf_fmt = 2;                             /* Nummer + 1 */
    edit(f_nstart);
}
static void cmd_numcont(void)
{
    lf_fmt = NS_CONT;
    edit(f_nstart);
}
static void cmd_numvalue(void)
{
    static const char *const lab[1] = { N_("Start at:") };
    char val[1][256];
    LONG v;
    if (D->p[D->caret.p]->list != LI_NUMBER)
        return;
    sprintf(val[0], "%ld", (long)D->p[D->caret.p]->num);
    if (!ui_form(T("Set Numbering Value"), 1, lab, val))
        return;
    if (!parse_dec(val[0], 1, &v) || v < 0 || v > 32000) {
        DisplayBeep(NULL);
        return;
    }
    lf_fmt = v + 1;
    edit(f_nstart);
}
static void cmd_listlib(void)
{
    static const struct { UBYTE type, fmt; const char *n; } lf[] = {
        { LI_BULLET, NB_DISC, "\xE2\x80\xA2" }, { LI_BULLET, NB_CIRC, "o" }, { LI_BULLET, NB_SQUARE, "\xE2\x96\xAA" },
        { LI_BULLET, NB_DASH, "\xE2\x80\x93" }, { LI_BULLET, NB_RAQUO, "\xC2\xBB" },
        { LI_NUMBER, NF_DEC, "1.  2.  3." }, { LI_NUMBER, NF_DEC | NF_PAREN, "1)  2)  3)" },
        { LI_NUMBER, NF_DEC | NF_PAREN2, "(1)  (2)  (3)" },
        { LI_NUMBER, NF_LALPHA, "a.  b.  c." }, { LI_NUMBER, NF_LALPHA | NF_PAREN, "a)  b)  c)" },
        { LI_NUMBER, NF_UALPHA, "A.  B.  C." }, { LI_NUMBER, NF_LROMAN, "i.  ii.  iii." },
        { LI_NUMBER, NF_UROMAN, "I.  II.  III." }, { LI_NUMBER, 0, "1.  a.  i." }, { LI_NUMBER, NF_LEGAL, "1.  1.1.  1.1.1." },
    };
    enum { NLF = sizeof(lf) / sizeof(lf[0]) };
    Para *p = D->p[D->caret.p];
    LONG i, r, n = 0, cur = -1;
    for (i = 0; i < NLF; i++) {
        if (p->list == lf[i].type && p->nfmt == lf[i].fmt)
            cur = i;
        ptxt[n++] = lf[i].n;
    }
    if (p->list == LI_NUMBER) {
        ptxt[n++] = T("Restart at 1");
        ptxt[n++] = T("Continue Numbering");
        ptxt[n++] = T("Set Numbering Value");
    }
    if (ui_arg[0] == 'm' || !list_x || cur_tab != TAB_HOME)
        r = popup_text(menu_px(), menu_py(), n, cur);
    else
        r = popup_text(list_x, linesp_y, n, cur);
    if (r < 0)
        return;
    if (r < NLF) {
        lf_type = lf[r].type;
        lf_fmt = lf[r].fmt;
        edit(f_listfmt);
    } else if (r == NLF)
        cmd_restart();
    else if (r == NLF + 1)
        cmd_numcont();
    else
        cmd_numvalue();
}

/* ---------- Absaetze verschieben, haengender Einzug, Woerter loeschen ---------- */
static int f_pup(Doc *d)   { return doc_move_paras(d, -1); }
static int f_pdown(Doc *d) { return doc_move_paras(d, 1); }
static void cmd_paraup(void)   { edit(f_pup); }
static void cmd_paradown(void) { edit(f_pdown); }
static void cmd_hanging(void)
{
    Pos oc = D->caret, oa = D->anchor;
    Para *p = D->p[D->caret.p];
    if (!p->list)
        after_edit(oc, oa, p->find < 0 ? doc_set_indents(D, p->lind + p->find > 0 ? p->lind + p->find : 0, 0, p->rind)
                                       : doc_set_indents(D, p->lind + 720, -720, p->rind));
}
static void cmd_linebreak(void) { ui_type(LBR); }
static void cmd_emdash(void)    { ui_type(0x2014); }
static void del_word(LONG dir)
{
    if (!doc_has_sel(D)) {
        Pos n = view_move(dir);
        if (pos_cmp(n, D->caret) == 0)
            return;
        if (n.p != D->caret.p) {            /* Absatzgrenze: nur die Marke */
            ui_key_edit(dir == MV_WORDLEFT ? 0 : 1);
            return;
        }
        ui_set_sel(D->caret, n);
    }
    edit(doc_delete_sel);
}
static void cmd_delwordl(void) { del_word(MV_WORDLEFT); }
static void cmd_delwordr(void) { del_word(MV_WORDRIGHT); }

/* Zeilen- und Seitenumbruch: Schalter fuer die markierten Absaetze */
static void cmd_keep(void)
{
    static const char *const nm[4] = { N_("Keep with Next"), N_("Keep Lines Together"), N_("Page Break Before"),
                                       N_("Don't add space between paragraphs of the same style") };
    static char item[4][120];
    Para *p = D->p[D->caret.p];
    Pos oc = D->caret, oa = D->anchor;
    BOOL on[4];
    LONG r, i;
    on[0] = (p->keep & KP_NEXT) != 0;
    on[1] = (p->keep & KP_LINES) != 0;
    on[2] = p->pbb != 0;
    on[3] = (p->keep & KP_CTX) != 0;
    for (i = 0; i < 4; i++) {               /* Haken als Zeichen davor */
        sprintf(item[i], "%s  %s", on[i] ? "\xE2\x9C\x93" : "  ", T(nm[i]));
        ptxt[i] = item[i];
    }
    r = popup_text(keep_x, y_rib1 - 4, 4, -1);
    if (r < 0)
        return;
    if (r == 2)
        after_edit(oc, oa, doc_set_pf(D, PF_PBB, !on[2]));
    else
        after_edit(oc, oa, doc_set_pf(D, PF_KEEP, p->keep ^ (r == 0 ? KP_NEXT : r == 1 ? KP_LINES : KP_CTX)));
}

static void cmd_linesp(void)
{
    static const UBYTE l[6] = { 100, 115, 150, 200, 250, 0 };
    Pos oc = D->caret, oa = D->anchor;
    LONG r, i, cur = 0;
    ptxt[0] = "1,0"; ptxt[1] = "1,15"; ptxt[2] = "1,5"; ptxt[3] = "2,0"; ptxt[4] = "2,5";
    if (!lang_de) { ptxt[0] = "1.0"; ptxt[1] = "1.15"; ptxt[2] = "1.5"; ptxt[3] = "2.0"; ptxt[4] = "2.5"; }
    for (i = 0; i < 5; i++)
        if (l[i] == (D->p[D->caret.p]->lsp ? D->p[D->caret.p]->lsp : 100))
            cur = i;
    if (D->p[D->caret.p]->lex)
        cur = -1;                           /* genau/mindestens */
    ptxt[5] = T("Line Spacing Options...");
    ptxt[6] = T("Add Space Before Paragraph");
    ptxt[7] = T("Remove Space After Paragraph");
    r = popup_text(linesp_x, linesp_y, 8, cur);
    if (r == 5)
        cmd_paradlg();
    else if (r == 6)
        after_edit(oc, oa, doc_set_pf(D, PF_SB, 240));
    else if (r == 7)
        after_edit(oc, oa, doc_set_pf(D, PF_SA, 0));
    else if (r >= 0)
        after_edit(oc, oa, doc_set_pf(D, PF_LSP, l[r] == 100 ? 0 : l[r]));
}

/* Rahmenlinien (Start > Absatz) */
static void cmd_hline(void);
static void cmd_borders(void)
{
    static const UBYTE bits[6] = { BD_BOTTOM, BD_TOP, BD_LEFT, BD_RIGHT, 0, BD_BOX };
    Pos oc = D->caret, oa = D->anchor;
    LONG r;
    ptxt[0] = T("Bottom Border"); ptxt[1] = T("Top Border"); ptxt[2] = T("Left Border");
    ptxt[3] = T("Right Border"); ptxt[4] = T("No Border"); ptxt[5] = T("Outside Borders");
    ptxt[6] = T("Horizontal Line");
    r = popup_text(bdr_x, linesp_y, 7, -1);
    if (r < 0)
        return;
    if (r == 6) {
        cmd_hline();
        return;
    }
    after_edit(oc, oa, r == 4 || r == 5 ? doc_set_border(D, bits[r], 0) : doc_set_border(D, bits[r], 1));
    view_draw_all();
    view_flush();
}
/* Horizontale Linie: eigener leerer Absatz mit unterem Rahmen, danach ein leerer Absatz */
static void cmd_hline(void)
{
    Pos oc = D->caret, oa = D->anchor;
    Para *cur = D->p[D->caret.p], *pp[2];
    Frag f;
    LONG at = D->caret.p;
    BOOL ok;
    if (cur->tbl)
        return;
    pp[0] = para_new(NULL, NULL, 0, ST_NORMAL);
    pp[1] = para_new(NULL, NULL, 0, ST_NORMAL);
    if (!pp[0] || !pp[1]) {
        if (pp[0]) para_free(pp[0]);
        if (pp[1]) para_free(pp[1]);
        return;
    }
    pp[0]->bdr = BD_BOTTOM;
    pp[0]->sa = 120;
    f.p = pp;
    f.n = 2;
    if (cur->len)                       /* hinter den Absatz der Schreibmarke */
        ok = doc_replace_paras(D, at + 1, 0, &f);
    else
        ok = doc_replace_paras(D, at, 1, &f);
    para_free(pp[0]);
    para_free(pp[1]);
    if (ok) {
        D->caret.p = (cur->len ? at + 1 : at) + 1;
        D->caret.o = 0;
        D->anchor = D->caret;
    }
    after_edit(oc, oa, ok);
    view_draw_all();
    view_flush();
}

static void cmd_border_bottom(void)
{
    Pos oc = D->caret, oa = D->anchor;
    after_edit(oc, oa, doc_set_border(D, BD_BOTTOM, 1));
    view_draw_all();
    view_flush();
}

static const struct { ULONG rgb; const char *n; } scolors[] = {
    { 0, N_("No Color") }, { 0xD9D9D9, N_("Gray 15%") }, { 0xBFBFBF, N_("Gray 25%") },
    { 0xFFF2CC, N_("Light Yellow") }, { 0xE2EFD9, N_("Light Green") }, { 0xDEEAF6, N_("Light Blue") },
    { 0xFBE4D5, N_("Light Orange") }, { 0xFFFF00, N_("Yellow") },
};
static void shd_item(LONG i, LONG x, LONG y, LONG w, LONG h, BOOL hot)
{
    LONG sw = h - 6;
    gfx_fill(x + 4, y + 3, sw, sw, C_UIDIM);
    gfx_fill(x + 5, y + 4, sw - 2, sw - 2, i ? GFX_RGB(scolors[i].rgb) : C_PAPER);
    font_text(fui, x + sw + 10, y + 2, T(scolors[i].n), hot ? C_SELTEXT : C_UITEXT, hot ? -1 : C_CHROME);
    (void)w;
}
static void set_shading(ULONG rgb)
{
    Pos oc = D->caret, oa = D->anchor;
    after_edit(oc, oa, doc_set_shading(D, rgb));
    view_draw_all();
    view_flush();
}
static void cmd_shading(void) { set_shading(last_shd); }
static void cmd_pagecolor(void)
{
    LONG i, w = 0, r, n = sizeof(scolors) / sizeof(scolors[0]);
    for (i = 0; i < n; i++)
        if (font_textw(fui, T(scolors[i].n)) > w)
            w = font_textw(fui, T(scolors[i].n));
    r = popup(pc_x, pc_y, w + fui->lineh + 20, n, -1, shd_item);
    if (r < 0)
        return;
    D->pagecolor = r ? 0x01000000 | scolors[r].rgb : 0;
    D->modified = 1;
    ar_touch();
    ui_draw_all();
}
/* Seitenzahlen formatieren: Zahlenformat, dann "Beginnen bei" */
static void cmd_pagefmt(void)
{
    static const char *lab[1];
    char val[1][256];
    LONG r, st;
    ptxt[0] = "1, 2, 3, ...";
    ptxt[1] = "i, ii, iii, ...";
    ptxt[2] = "I, II, III, ...";
    ptxt[3] = "a, b, c, ...";
    ptxt[4] = "A, B, C, ...";
    r = popup_text(pgf_x, y_rib1 - 4, 5, D->pgfmt);
    if (r < 0)
        return;
    lab[0] = T("Start at:");
    sprintf(val[0], "%ld", (long)(D->pgstart > 0 ? D->pgstart : 1));
    if (!ui_form(T("Format Page Numbers"), 1, lab, val))
        return;
    st = atol(val[0]);
    if (st < 1 || st > 9999)
        st = 1;
    if (r != D->pgfmt || st != (D->pgstart > 0 ? D->pgstart : 1)) {
        D->pgfmt = r;
        D->pgstart = st;
        D->modified = 1;
        ar_touch();
    }
    ui_draw_all();
    ui_title();
}

/* Wasserzeichen: Vorgaben, eigener Text oder entfernen */
static void cmd_watermark(void)
{
    static const char *const pre[4] = { N_("CONFIDENTIAL"), N_("DRAFT"), N_("DO NOT COPY"), N_("URGENT") };
    static const char *lab[1];
    char val[1][256];
    LONG r, i;
    for (i = 0; i < 4; i++)
        ptxt[i] = T(pre[i]);
    ptxt[4] = T("Custom Watermark");
    ptxt[5] = T("Remove Watermark");
    r = popup_text(wm_x, y_rib1 - 4, 6, -1);
    if (r < 0)
        return;
    if (r < 4)
        doc_set_wmark(D, T(pre[r]));
    else if (r == 5)
        doc_set_wmark(D, NULL);
    else {
        lab[0] = T("Text:");
        strncpy(val[0], D->wmark ? D->wmark : "", 200);
        val[0][200] = 0;
        if (!ui_form(T("Custom Watermark"), 1, lab, val))
            return;
        doc_set_wmark(D, val[0]);
    }
    D->wmdiag = 0;                      /* neu gesetzt: waagerecht, wie angezeigt */
    D->modified = 1;
    ar_touch();
    ui_draw_all();
    ui_title();
}

/* ---- Serienbrief ---- */
static LONG ask_save(void);
static void ar_clear(void);
extern BOOL lossy;
static void cmd_mm_recipients(void)
{
    char path[256];
    LONG len;
    UBYTE *s;
    MergeData n;
    if (!sys_file_req(T("Select Recipients"), "", path, FALSE) || !(s = sys_load(path, &len)))
        return;
    if (!merge_parse(&n, (const char *)s, len)) {
        free(s);
        sys_ask(T("The file could not be opened."), "OK", NULL, NULL);
        return;
    }
    free(s);
    if (!n.nr) {
        merge_free(&n);
        sys_ask(T("The recipient list has no entries."), "OK", NULL, NULL);
        return;
    }
    merge_free(&mm);
    mm = n;
    ui_draw_all();
}

static void cmd_mm_field(void)
{
    static const char *lab[1];
    char val[1][256];
    const char *f;
    Pos oc = D->caret, oa = D->anchor;
    BOOL ok = TRUE;
    LONG i, r;
    if (!mm.nf) {
        sys_ask(T("Select a recipient list first."), "OK", NULL, NULL);
        return;
    }
    if (mm.nf <= 12) {                  /* Auswahl, sonst Name eintippen */
        for (i = 0; i < mm.nf; i++)
            ptxt[i] = mm.f[i];
        if ((r = popup_text(mf_x, y_rib1 - 4, mm.nf, -1)) < 0)
            return;
        f = mm.f[r];
    } else {
        lab[0] = T("Field:");
        val[0][0] = 0;
        if (!ui_form(T("Insert Merge Field"), 1, lab, val) || !val[0][0])
            return;
        f = val[0];
    }
    D->undo_break = 1;
    ok = doc_type(D, 0xAB);
    while (ok && *f)
        ok = doc_type(D, utf8_next(&f));
    if (ok)
        ok = doc_type(D, 0xBB);
    after_edit(oc, oa, ok);
    D->undo_break = 1;
}

static void cmd_mm_finish(void)
{
    Doc *n;
    if (!mm.nr) {
        sys_ask(T("Select a recipient list first."), "OK", NULL, NULL);
        return;
    }
    if (!ask_save())
        return;
    sys_busy(TRUE);
    n = doc_merge(D, &mm);
    sys_busy(FALSE);
    if (!n) {
        sys_ask(T("Not enough memory."), "OK", NULL, NULL);
        return;
    }
    doc_free(D);
    D = n;
    ui_file[0] = 0;
    lossy = FALSE;
    scrolly = 0;
    ar_clear();
    ui_draw_all();
    ui_title();
}

static void cmd_linenumbers(void)
{
    LONG r;
    ptxt[0] = T("None");
    ptxt[1] = T("Continuous");
    ptxt[2] = T("Restart Each Page");
    r = popup_text(lnum_x, y_rib1 - 4, 3, D->lnnum);
    if (r < 0 || r == D->lnnum)
        return;
    D->lnnum = r;
    D->modified = 1;
    ar_touch();
    ui_draw_all();
    ui_title();
}

static void cmd_pageborders(void)
{
    D->pgborder = !D->pgborder;
    D->modified = 1;
    ar_touch();
    ui_draw_all();
}
static void cmd_shadepick(void)
{
    LONG i, w = 0, r, n = sizeof(scolors) / sizeof(scolors[0]);
    for (i = 0; i < n; i++)
        if (font_textw(fui, T(scolors[i].n)) > w)
            w = font_textw(fui, T(scolors[i].n));
    r = popup(shd_x, linesp_y, w + fui->lineh + 20, n, -1, shd_item);
    if (r < 0)
        return;
    if (r > 0)
        last_shd = 0x01000000 | scolors[r].rgb;
    set_shading(r ? last_shd : 0);
    draw_ribbon(2);
    gfx_flush(rx0, y_rib, rx1 - rx0, y_rib1 - y_rib);
}

static void ui_layout(void)
{
    if (ui_focus)
        view_area(gfx_mode == GFX_ECS ? 4 : 16, SH);
    else
        view_area(ui_show_ruler ? y_ruler + fui->lineh + 2 : y_rib1 + 2, y_stat);
}

static void cmd_focus(void)
{
    ui_focus = !ui_focus;
    ui_layout();
    ui_draw_all();
}

static void cmd_navpane(void) { nav_show(!navw); }

static void cmd_ruler(void)
{
    ui_show_ruler = !ui_show_ruler;
    ui_layout();
    ui_draw_all();
}

static void cmd_dark(void)
{
    gfx_darkmode(!gfx_dark);
    if (gfx_dark)
        SetVar((STRPTR)"AmiWordCraft/dark", (STRPTR)"1", -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
    else {
        DeleteVar((STRPTR)"AmiWordCraft/dark", GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
        DeleteVar((STRPTR)"AmiWordCraft/dark", GVF_GLOBAL_ONLY);
    }
    view_draw_all();
    ui_draw_all();
}

/* Einstellung bleibt in ENVARC:AmiWordCraft/contrast */
static void cmd_contrast(void)
{
    gfx_contrast(!gfx_hicontrast);
    if (gfx_hicontrast)
        SetVar((STRPTR)"AmiWordCraft/contrast", (STRPTR)"1", -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
    else {
        DeleteVar((STRPTR)"AmiWordCraft/contrast", GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
        DeleteVar((STRPTR)"AmiWordCraft/contrast", GVF_GLOBAL_ONLY);
    }
    ui_draw_all();
}

static LONG ask_save(void);

/* Bildschirmmodus: gespeichert in ENVARC:AmiWordCraft/screenmode (hex, 0 = automatisch) */
BOOL ui_mode_changed;
void ui_save_mode(ULONG id)
{
    char b[16];
    sprintf(b, "%lx", (unsigned long)(id == (ULONG)INVALID_ID ? 0 : id));
    SetVar((STRPTR)"AmiWordCraft/screenmode", (STRPTR)b, -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
}

/* Fenster auf der Workbench <-> eigener Bildschirm (ENV screenmode "wb"), nach Neustart */
static void cmd_wbwin(void)
{
    if (gfx_inwin)
        ui_save_mode(INVALID_ID);       /* automatisch: eigener RTG-Bildschirm */
    else
        SetVar((STRPTR)"AmiWordCraft/screenmode", (STRPTR)"wb", -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
    if (sys_ask(T("The change is used after a restart.\nRestart AmiWordCraft now?"),
                T("Restart"), T("Later"), NULL) == 1 && ask_save()) {
        ui_mode_changed = TRUE;
        upd_restart = TRUE;
        ui_quit_req = TRUE;
    }
    ui_draw_all();
}

static void cmd_screenmode(void)
{
    ULONG id = gfx_choose_mode(gfx_modeid, T("AmiWordCraft: Screen Mode"), T("OK"), T("Cancel"));
    ui_draw_all();
    if (id == (ULONG)INVALID_ID || id == gfx_modeid)
        return;
    ui_save_mode(id);
    if (sys_ask(T("The new screen mode is used after a restart.\nRestart AmiWordCraft now?"),
                T("Restart"), T("Later"), NULL) == 1 && ask_save()) {
        ui_mode_changed = TRUE;
        upd_restart = TRUE;
        ui_quit_req = TRUE;
    }
}

/* Farbzahl des Chipsatz-Bildschirms: ENVARC:AmiWordCraft/colors, nach Neustart */
static void cmd_colors(void)
{
    static char nm[7][48];
    char b[16];
    LONG i, r, n = gfx_max_planes() - 1;
    if (gfx_mode != GFX_ECS)
        return;
    if (n > 7) n = 7;
    for (i = 0; i < n; i++) {
        fmt1(nm[i], i ? T("{n} Colors") : T("{n} Colors (fastest)"), "{n}", 4L << i);
        ptxt[i] = nm[i];
    }
    r = popup_text(cur_tab == TAB_VIEW && !ui_focus ? colr_x : 80, y_rib1 - 4, n, gfx_planes - 2);
    if (r < 0 || r == gfx_planes - 2)
        return;
    sprintf(b, "%ld", (long)(4L << r));
    SetVar((STRPTR)"AmiWordCraft/colors", (STRPTR)b, -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
    if (sys_ask(T("The new number of colors is used after a restart.\nMore colors look better, but AmiWordCraft gets slower.\nRestart AmiWordCraft now?"),
                T("Restart"), T("Later"), NULL) == 1 && ask_save()) {
        upd_restart = TRUE;
        ui_quit_req = TRUE;
    }
}

static void cmd_nothing(void) { }

/* ---------- Dateien ---------- */
BOOL ui_quit_req;

LONG ui_ask_save(void);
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

BOOL lossy;                             /* geladene DOCX hatte Unbekanntes */

/* ---------- Automatisch speichern (wie Words AutoWiederherstellen) ----------
   Nach einer Aenderung und 3 s Ruhe, hoechstens alle 3 Minuten, eine Kopie nach
   PROGDIR:; regulaeres Speichern, Neu, Oeffnen und Beenden loeschen sie. */
#define AR_FILE "PROGDIR:AutoRecover.docx"
#define AR_NAME "PROGDIR:AutoRecover.txt"
#define AR_EVERY (3 * 60 * 10)              /* IntuiTicks (10 je Sekunde) */
static ULONG ar_ticks, ar_edit, ar_saved;
static BOOL ar_dirty, ar_loading;

static void ar_touch(void)
{
    ar_dirty = TRUE;
    ar_edit = ar_ticks;
}

static void ar_clear(void)
{
    ar_dirty = FALSE;
    DeleteFile((STRPTR)AR_FILE);
    DeleteFile((STRPTR)AR_NAME);
}

void ui_tick(void)
{
    UBYTE *s;
    LONG len;
    ar_ticks++;
    if (smsg_t && !--smsg_t)
        ui_status_msg(NULL);
    if (!ar_dirty || !D->modified || ar_ticks - ar_edit < 30 || (ar_saved && ar_ticks - ar_saved < AR_EVERY))
        return;
    ar_dirty = FALSE;
    ar_saved = ar_ticks;
    sys_busy(TRUE);
    if ((s = docx_write(D, (int32_t *)&len))) {
        if (sys_save(AR_FILE, s, len))
            sys_save(AR_NAME, (const UBYTE *)ui_file, strlen(ui_file));
        free(s);
    }
    sys_busy(FALSE);
}

static void load_into(const char *path);
/* beim Start: liegt noch eine Kopie da, war das Programm nicht sauber beendet.
   Kein Requester (Start soll direkt gehen): die Kopie wird beiseitegelegt, die
   Statusleiste weist darauf hin, Datei > "Wiederherstellen..." holt sie zurueck. */
#define AR_OLD  "PROGDIR:AutoRecover.old.docx"
#define AR_OLDN "PROGDIR:AutoRecover.old.txt"

static BOOL ar_exists(const char *path)
{
    BPTR l = Lock((STRPTR)path, ACCESS_READ);
    if (l)
        UnLock(l);
    return l != 0;
}

void ui_recover_check(void)
{
    if (ar_exists(AR_FILE)) {           /* neuer Absturz: ersetzt eine aeltere Kopie */
        DeleteFile((STRPTR)AR_OLD);
        DeleteFile((STRPTR)AR_OLDN);
        Rename((STRPTR)AR_FILE, (STRPTR)AR_OLD);
        Rename((STRPTR)AR_NAME, (STRPTR)AR_OLDN);
    }
    ar_old = ar_exists(AR_OLD);
    if (ar_old)
        ui_status();
}

static void ar_old_drop(void)
{
    DeleteFile((STRPTR)AR_OLD);
    DeleteFile((STRPTR)AR_OLDN);
    ar_old = FALSE;
    ui_status();
}

static void cmd_recover(void)
{
    char name[256], prev[sizeof(ui_file)];
    LONG n = 0, r;
    BPTR fh;
    if (!ar_old) {
        sys_ask(T("There is no automatically saved document."), "OK", NULL, NULL);
        return;
    }
    r = sys_ask(T("AmiWordCraft was not closed properly.\nRestore the automatically saved document?"),
                T("Restore"), T("Discard"), T("Cancel"));
    if (r == 2)
        ar_old_drop();
    if (r != 1 || !ask_save())
        return;
    name[0] = 0;
    if ((fh = Open((STRPTR)AR_OLDN, MODE_OLDFILE))) {
        n = Read(fh, name, sizeof(name) - 1);
        Close(fh);
    }
    name[n > 0 ? n : 0] = 0;
    strcpy(prev, ui_file);
    ui_file[0] = 0;
    ar_loading = TRUE;
    load_into(AR_OLD);
    ar_loading = FALSE;
    if (strcmp(ui_file, AR_OLD)) {      /* nicht geladen: Kopie behalten */
        strcpy(ui_file, prev);
        return;
    }
    strcpy(ui_file, name);              /* Original (oder unbenannt); Speichern schreibt dorthin */
    D->modified = 1;
    ar_touch();                         /* gleich wieder als AutoRecover sichern */
    ar_old_drop();
    ui_title();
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
    if (docx_sniff(s, len)) {
        DocxPage pg;
        f = docx_read(s, len, &pg);
        free(s);
        if (!f) {
            sys_ask(T("The file could not be opened."), "OK", NULL, NULL);
            return;
        }
        doc_replace_all(D, f);
        frag_free(f);
        iclip_keep();
        doc_sty_load(pg.sty);
        D->enc = ENC_UTF8;
        D->pg_w = pg.pg_w; D->pg_h = pg.pg_h;
        D->m_t = pg.m_t; D->m_b = pg.m_b; D->m_l = pg.m_l; D->m_r = pg.m_r;
        D->pagenum = pg.pagenum;
        D->titlepg = pg.titlepg;
        D->pagecolor = pg.pagecolor;
        D->pgborder = pg.pgborder;
        D->lnnum = pg.lnnum;
        D->pgfmt = pg.pgfmt;
        D->pgstart = pg.pgstart;
        doc_set_wmark(D, pg.wmark);
        D->wmdiag = pg.wmdiag;
        D->autohyph = pg.autohyph;
        D->track = pg.track;
        if (D->track) {
            static char au[128];
            cm_author(au, sizeof(au));
            doc_rev_user = au[0] ? au : "AmiWordCraft";
        }
        doc_set_hf(D, 0, pg.hf[0]);
        doc_set_hf(D, 1, pg.hf[1]);
        doc_set_prop(D, PR_TITLE, pg.prop[PR_TITLE]);
        doc_set_prop(D, PR_AUTHOR, pg.prop[PR_AUTHOR]);
        docx_page_free(&pg);
        lossy = pg.lossy;
        goto loaded;
    }
    lossy = FALSE;
    f = len ? frag_from_bytes(s, len, ENC_AUTO, &enc) : NULL;
    free(s);
    if (!f && len) {
        sys_ask(T("The file could not be opened."), "OK", NULL, NULL);
        return;
    }
    iclip_keep();
    doc_sty_reset();                    /* Text hat keine Vorlagen */
    if (f) {
        doc_replace_all(D, f);
        frag_free(f);
        D->enc = enc;
        D->titlepg = 0;
        D->pagecolor = 0;
        D->pgborder = 0;
        D->lnnum = 0;
        D->pgfmt = D->pgstart = 0;
        doc_set_wmark(D, NULL);
        doc_set_hf(D, 0, NULL);
        doc_set_hf(D, 1, NULL);
        doc_set_prop(D, PR_TITLE, NULL);
        doc_set_prop(D, PR_AUTHOR, NULL);
    } else {
        Doc *n = doc_new();
        if (!n) return;
        doc_free(D);
        D = n;
    }
loaded:
    strncpy(ui_file, path, sizeof(ui_file) - 1);
    if (!ar_loading) {
        bs_recent_add(ui_file);
        ar_clear();
    }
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

/* Einfuegen > Text aus Datei: DOCX mit Formatierung, sonst Text */
static void cmd_insert_file(void)
{
    char path[256];
    LONG len;
    UBYTE *s;
    Frag *f = NULL;
    Pos oc = D->caret, oa = D->anchor;
    if (!sys_file_req(T("Text from File"), ui_file, path, FALSE) || !(s = sys_load(path, &len)))
        return;
    if (docx_sniff(s, len)) {
        DocxPage pg;
        if ((f = docx_read(s, len, &pg))) {
            doc_sty_import(f, pg.sty);
            docx_page_free(&pg);
        }
    } else if (len)
        f = frag_from_bytes(s, len, ENC_AUTO, NULL);
    free(s);
    if (!f) {
        if (len)
            sys_ask(T("The file could not be opened."), "OK", NULL, NULL);
        return;
    }
    after_edit(oc, oa, doc_insert_frag(D, f));
    frag_free(f);
    view_draw_all();
    view_flush();
}

void ui_open_file(const char *path)
{
    load_into(path);
}

static BOOL is_docx(const char *p)
{
    LONG n = strlen(p);
    return n > 5 && !stricmp(p + n - 5, ".docx");
}

BOOL ui_save(BOOL as)
{
    char path[256];
    Frag *f;
    UBYTE *s;
    LONG len;
    BOOL ok = FALSE;
    if (as || !ui_file[0]) {
        char cur[256];
        if (ui_file[0])
            strcpy(cur, ui_file);
        else {
            strcpy(cur, T("Document1"));
            strcat(cur, ".docx");
        }
        if (!sys_file_req(T("Save As"), cur, path, TRUE))
            return FALSE;
    } else
        strcpy(path, ui_file);
    if (lossy && !stricmp(path, ui_file)) {
        if (sys_ask(T("This document contains content AmiWordCraft cannot show yet\n(tables, pictures, comments or similar).\nSaving will remove it from the file."),
                    T("Save"), T("Cancel"), NULL) != 1)
            return FALSE;
    }
    if (is_docx(path)) {
        f = NULL;
        if ((s = docx_write(D, (int32_t *)&len))) {
            ok = sys_save(path, s, len);
            free(s);
        }
    } else {
        f = doc_all(D);
        if (f && !frag_fits(f, D->enc))     /* lieber UTF-8 als Fragezeichen */
            D->enc = ENC_UTF8;
        if (f && (s = frag_to_bytes(f, D->enc, (int32_t *)&len))) {
            ok = sys_save(path, s, len);
            free(s);
        }
        frag_free(f);
    }
    if (!ok) {
        sys_ask(T("The file could not be saved."), "OK", NULL, NULL);
        return FALSE;
    }
    strncpy(ui_file, path, sizeof(ui_file) - 1);
    bs_recent_add(ui_file);
    lossy = FALSE;
    D->modified = 0;
    ar_clear();
    ui_title();
    return TRUE;
}

LONG ui_ask_save(void) { return ask_save(); }
void ui_after_edit(Pos oc, Pos oa, BOOL ok) { after_edit(oc, oa, ok); ui_title(); }

/* PDF: Seiten ueber den Druckweg, die Zeichenbefehle gehen an pdf.c */
static UBYTE *make_pdf(LONG *len)
{
    static ULONG dummy;
    LONG pages, w, h, pg;
    UBYTE *r;
    sys_busy(TRUE);
    gfx_target(&dummy, 1, 1);           /* Schriften im RTG-Format, nichts landet auf dem Schirm */
    pages = view_print_begin(PDF_DPI, &w, &h);
    if (!pdf_begin()) {
        pdf_abort();
        r = NULL;
    } else {
        for (pg = 0; pg < pages; pg++) {
            pdf_page_begin(D->pg_w, D->pg_h);
            view_print_band(pg, 0, h);
            pdf_page_end();
        }
        r = pdf_finish(len);
    }
    gfx_target(NULL, 0, 0);
    view_print_end();
    sys_busy(FALSE);
    view_draw_all();
    view_flush();
    return r;
}

/* Test aus der Shell: AmiWordCraft PDFTEST <datei> - PDF des Dokuments schreiben, Zeit messen */
BOOL ui_pdf_test(const char *path)
{
    LONG len = 0;
    ULONG t = tmr_us();
    UBYTE *s;
    printf("pdf: %ld paragraphs\n", (long)D->n);
    fflush(stdout);
    s = make_pdf(&len);
    printf("pdf: %ld bytes in %lu ms\n", (long)len, (unsigned long)((tmr_us() - t) / 1000));
    fflush(stdout);
    if (!s)
        return FALSE;
    t = sys_save(path, s, len);
    free(s);
    return t != 0;
}

/* Exportieren: Kopie in einem anderen Format, der Dokumentname bleibt */
void ui_export(LONG kind)
{
    static const char *const ext[6] = { ".docx", ".txt", ".md", ".rtf", ".pdf", ".html" };
    char cur[256], path[256];
    UBYTE *s = NULL;
    LONG len = 0;
    BOOL ok = FALSE;
    char *dot;
    if (kind < 0 || kind > 5)
        return;
    strcpy(cur, ui_file[0] ? ui_file : T("Document1"));
    dot = strrchr(cur, '.');
    if (dot && dot > (char *)FilePart((STRPTR)cur))
        *dot = 0;
    strcat(cur, ext[kind]);
    if (!sys_file_req(T("Export"), cur, path, TRUE))
        return;
    if (kind == 0)
        s = docx_write(D, (int32_t *)&len);
    else if (kind == 4)
        s = make_pdf(&len);
    else if (kind == 2)
        s = export_md(D, (int32_t *)&len);
    else if (kind == 3)
        s = export_rtf(D, (int32_t *)&len);
    else if (kind == 5)
        s = export_html(D, (int32_t *)&len);
    else {
        Frag *f = doc_all(D);
        if (f)
            s = frag_to_bytes(f, frag_fits(f, D->enc) ? D->enc : ENC_UTF8, (int32_t *)&len);
        frag_free(f);
    }
    if (s) {
        ok = sys_save(path, s, len);
        free(s);
    }
    if (!ok)
        sys_ask(T("The file could not be saved."), "OK", NULL, NULL);
}

/* Neues Dokument aus einer Vorlage: 0 leer, 1 Beispiel, 2 Brief */
void ui_new_from(LONG kind)
{
    Doc *n = doc_new();
    if (!n)
        return;
    if (kind == 1)
        tpl_sample(n);
    else if (kind == 2)
        tpl_letter(n, lang_de);
    doc_free(D);
    D = n;
    iclip_keep();
    doc_sty_reset();
    ui_file[0] = 0;
    lossy = FALSE;
    scrolly = 0;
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
    iclip_keep();
    doc_sty_reset();
    ui_file[0] = 0;
    lossy = FALSE;
    scrolly = 0;
    ar_clear();
    ui_draw_all();
}

static void cmd_updates(void) { upd_check(TRUE); }
/* ---------- Aenderungsverfolgung ---------- */
static void rev_user(void)
{
    static char au[128];
    cm_author(au, sizeof(au));
    doc_rev_user = au[0] ? au : "AmiWordCraft";
}

static void cmd_track(void)
{
    rev_user();
    D->track = !D->track;
    D->modified = 1;
    ui_title();
    ui_status_msg(D->track ? T("Track Changes is on") : T("Track Changes is off"));
    ui_draw_all();
}

static void sel_moved(Pos oc, Pos oa)
{
    view_caret_moved(oc, oa);
    view_ensure_caret();
    view_flush();
    ui_update();
}

static void rev_resolve(int accept)
{
    static char it[2][64];
    Pos oc = D->caret, oa = D->anchor;
    LONG r;
    strcpy(it[0], T(accept ? "Accept This Change" : "Reject This Change"));
    strcpy(it[1], T(accept ? "Accept All Changes" : "Reject All Changes"));
    ptxt[0] = it[0];
    ptxt[1] = it[1];
    if (ui_arg && ui_arg[0] == 'a')         /* aus dem Menue: ohne Auswahlliste */
        r = 1;
    else if (ui_arg && ui_arg[0] == 'o')
        r = 0;
    else
        r = popup_text(accept ? acc_x : rej_x, y_rib1 - 4, 2, -1);
    if (r < 0)
        return;
    if (r == 1)
        sys_busy(TRUE);
    if (!doc_rev_resolve(D, (int)r, accept)) {
        if (r == 1)
            sys_busy(FALSE);
        ui_status_msg(T("No changes"));
        return;
    }
    after_edit(oc, oa, TRUE);
    if (r == 1)
        sys_busy(FALSE);
    oc = D->caret;
    oa = D->anchor;
    if (r == 0 && doc_rev_next(D, 1))       /* wie Word: weiter zur naechsten */
        sel_moved(oc, oa);
    ui_title();
}
static void cmd_rev_accept(void) { rev_resolve(1); }
static void cmd_rev_reject(void) { rev_resolve(0); }

static void rev_step(int dir)
{
    Pos oc = D->caret, oa = D->anchor;
    if (!doc_rev_next(D, dir)) {
        ui_status_msg(T("No changes"));
        DisplayBeep(NULL);
        return;
    }
    sel_moved(oc, oa);
    {
        const Fmt *f = fmt_get(D->p[D->caret.p]->a[D->anchor.o]);
        char m[120];
        sprintf(m, "%s: %.60s", T(f->rev == REV_INS ? "Inserted" : "Deleted"), doc_rev_author(f->rau));
        ui_status_msg(m);
    }
}
static void cmd_rev_next(void) { rev_step(1); }
static void cmd_rev_prev(void) { rev_step(-1); }

/* AutoKorrektur ein/aus, bleibt in ENVARC:AmiWordCraft/autocorrect ("0" = aus) */
static void cmd_autocorr(void)
{
    doc_autocorr = !doc_autocorr;
    if (doc_autocorr) {
        DeleteVar((STRPTR)"AmiWordCraft/autocorrect", GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
        DeleteVar((STRPTR)"AmiWordCraft/autocorrect", GVF_GLOBAL_ONLY);
    } else
        SetVar((STRPTR)"AmiWordCraft/autocorrect", (STRPTR)"0", -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
    ui_status_msg(doc_autocorr ? T("AutoCorrect is on") : T("AutoCorrect is off"));
    ui_draw_all();
}
static void cmd_help(void)
{
    static const char *const ln[] = {
        N_("Ctrl+N / O / S: new, open, save"), N_("Ctrl+Z / Y: undo, redo"),
        N_("Ctrl+X / C / V: cut, copy, paste"), N_("Ctrl+A: select all"),
        N_("Ctrl+B / I / U: bold, italic, underline"),
        N_("Ctrl+L / E / R / J: left, centered, right, justified"),
        N_("Ctrl+1 / 2 / 3: heading 1 to 3, Ctrl+Shift+N: normal"),
        N_("Ctrl+< / >: smaller, larger font"), N_("Ctrl+F / H: find, replace"),
        N_("Ctrl+*: formatting marks"), N_("Tab / Shift+Tab: list level"),
        N_("Shift+Return: line break"), N_("Alt+Backspace / Alt+Del: delete a word"),
        N_("Ctrl+Alt+cursor up / down: previous, next paragraph"),
        N_("Ctrl+Alt+Shift+cursor up / down: move the paragraph"),
        N_("F3: find next, F5: go to, F7: spelling"),
        N_("Double click on a note or comment: edit it"),
        N_("Right mouse button: menus"), N_("Ctrl+Q: quit"),
        N_("Right Amiga + key: the shortcuts shown in the menus"),
    };
    char b[1800];
    LONG i;
    strcpy(b, T("Keyboard Shortcuts"));
    strcat(b, "\n\n");
    for (i = 0; i < (LONG)(sizeof(ln) / sizeof(ln[0])); i++) {
        if (strlen(b) + strlen(T(ln[i])) + 2 >= sizeof(b))
            break;
        strcat(b, T(ln[i]));
        strcat(b, "\n");
    }
    sys_ask(b, "OK", NULL, NULL);
}
/* Anleitung im AmigaGuide-Format mit MultiView, ohne auf das Schliessen zu warten */
static void cmd_guide(void)
{
    char path[300], cmd[400];
    const char *name = lang_de ? "AmiWordCraft_DE.guide" : "AmiWordCraft.guide";
    BPTR l, in, out;
    strcpy(path, "PROGDIR:");
    strcat(path, name);
    if (!(l = Lock((STRPTR)path, ACCESS_READ))) {
        strcpy(path, "PROGDIR:AmiWordCraft.guide");
        l = Lock((STRPTR)path, ACCESS_READ);
    }
    if (!l || !NameFromLock(l, (STRPTR)path, sizeof(path))) {
        if (l) UnLock(l);
        sys_ask(T("The user guide AmiWordCraft.guide was not found\nin the program drawer."), "OK", NULL, NULL);
        return;
    }
    UnLock(l);
    sprintf(cmd, "SYS:Utilities/MultiView \"%s\"", path);
    in = Open((STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((STRPTR)"NIL:", MODE_NEWFILE);
    if (!in || !out || SystemTags((STRPTR)cmd, SYS_Input, in, SYS_Output, out, SYS_Asynch, TRUE, TAG_DONE) == -1) {
        if (in) Close(in);
        if (out) Close(out);
        sys_ask(T("MultiView could not be started."), "OK", NULL, NULL);
    }
}
static void cmd_about(void) { bs_start = 1; bs_run(); }

static void cmd_quit(void)
{
    if (ask_save()) {
        ui_quit_req = TRUE;
        ar_clear();
    }
}

static const struct { const char *id; void (*fn)(void); } cmds[] = {
    { "file.new", cmd_new }, { "file.open", cmd_open }, { "file.save", cmd_save },
    { "file.saveAs", cmd_saveas }, { "file.exit", cmd_quit }, { "file.recover", cmd_recover }, { "help.checkUpdates", cmd_updates }, { "help.help", cmd_help }, { "help.guide", cmd_guide }, { "review.autoCorrect", cmd_autocorr }, { "review.trackChanges", cmd_track }, { "review.accept", cmd_rev_accept }, { "review.reject", cmd_rev_reject }, { "review.nextChange", cmd_rev_next }, { "review.previousChange", cmd_rev_prev }, { "layout.hyphenation", cmd_hyphenation }, { "help.about", cmd_about },
    { "edit.undo", cmd_undo }, { "edit.redo", cmd_redo },
    { "edit.cut", cmd_cut }, { "edit.copy", cmd_copy }, { "edit.paste", cmd_paste },
    { "select.all", cmd_selall },
    { "format.bold", cmd_bold }, { "format.italic", cmd_italic },
    { "format.underline", cmd_under }, { "format.strikethrough", cmd_strike },
    { "format.subscript", cmd_sub }, { "format.superscript", cmd_sup }, { "format.clear", cmd_clear },
    { "para.sort", cmd_sort }, { "design.pageColor", cmd_pagecolor }, { "design.pageBorders", cmd_pageborders }, { "layout.lineNumbers", cmd_linenumbers }, { "design.watermark", cmd_watermark },
    { "mailings.recipients", cmd_mm_recipients }, { "mailings.insertField", cmd_mm_field },
    { "mailings.finish", cmd_mm_finish },
    { "review.newComment", cmd_comment_new }, { "review.deleteComment", cmd_comment_delete },
    { "review.previousComment", cmd_comment_prev }, { "review.nextComment", cmd_comment_next }, { "insert.pageNumberFormat", cmd_pagefmt }, { "view.focus", cmd_focus }, { "para.borders", cmd_borders }, { "insert.horizontalLine", cmd_hline }, { "para.bottomBorder", cmd_border_bottom },
    { "para.shading", cmd_shading }, { "para.shadingPicker", cmd_shadepick }, { "layout.differentFirstPage", cmd_titlepg }, { "insert.textFromFile", cmd_insert_file },
    { "format.allCaps", cmd_caps }, { "format.smallCaps", cmd_scaps },
    { "format.doubleUnderline", cmd_dunder }, { "format.doubleStrikethrough", cmd_dstrike },
    { "format.highlight", cmd_hilite }, { "format.highlightPicker", cmd_hilitepick },
    { "view.zoom", cmd_zoompick }, { "view.zoom100", cmd_zoom100 }, { "view.onePage", cmd_onepage },
    { "view.pageWidth", cmd_pagewidth }, { "view.zoomIn", cmd_zoomin }, { "view.zoomOut", cmd_zoomout },
    { "insert.table", cmd_table }, { "table.insertAbove", cmd_rowabove }, { "table.insertBelow", cmd_rowbelow },
    { "table.insertLeft", cmd_colleft }, { "table.insertRight", cmd_colright }, { "table.delete", cmd_tabledel },
    { "table.deleteRows", cmd_delrow }, { "table.deleteColumns", cmd_delcol }, { "table.deleteTable", cmd_deltable },
    { "table.toText", cmd_tbl_totext }, { "table.fromText", cmd_tbl_fromtext }, { "table.distributeColumns", cmd_tbl_distribute },
    { "format.changeCase", cmd_case }, { "para.stylePicker", cmd_stylepick }, { "para.heading3", cmd_h3 }, { "view.formattingMarks", cmd_marks },
    { "para.normal", cmd_normal }, { "para.noSpacing", cmd_nosp },
    { "para.styleUpdate", cmd_style_update }, { "para.styleModify", cmd_style_modify },
    { "para.styleMenu", cmd_stylemenu }, { "styles.create", cmd_style_create }, { "styles.delete", cmd_style_delete },
    { "para.style", cmd_style_id }, { "para.tabs", cmd_tabs }, { "para.multilevel", cmd_listlib },
    { "para.restartNumbering", cmd_restart }, { "para.continueNumbering", cmd_numcont },
    { "para.setNumberingValue", cmd_numvalue }, { "para.moveUp", cmd_paraup }, { "para.moveDown", cmd_paradown },
    { "para.hangingIndent", cmd_hanging }, { "text.lineBreak", cmd_linebreak }, { "text.emDash", cmd_emdash },
    { "text.deleteWordBack", cmd_delwordl }, { "text.deleteWordForward", cmd_delwordr },
    { "table.merge", cmd_tbl_merge }, { "table.split", cmd_tbl_split }, { "table.borders", cmd_tbl_borders },
    { "table.cellAlign", cmd_tbl_align }, { "table.rowHeight", cmd_tbl_height },
    { "table.repeatHeader", cmd_tbl_header }, { "table.selectCell", cmd_selcell },
    { "table.selectRow", cmd_selrow }, { "table.selectTable", cmd_seltable },
    { "para.heading1", cmd_h1 }, { "para.heading2", cmd_h2 }, { "para.title", cmd_title },
    { "para.alignLeft", cmd_al }, { "para.alignCenter", cmd_ac },
    { "para.alignRight", cmd_ar }, { "para.justify", cmd_aj },
    { "format.size", cmd_size }, { "format.font", cmd_font }, { "format.growFont", cmd_grow }, { "format.shrinkFont", cmd_shrink },
    { "format.color", cmd_color }, { "format.colorPicker", cmd_colorpick },
    { "para.bullets", cmd_bullets }, { "para.numbering", cmd_numbering },
    { "para.indent", cmd_indent }, { "para.outdent", cmd_outdent },
    { "references.footnote", cmd_footnote }, { "references.endnote", cmd_endnote }, { "references.nextFootnote", cmd_note_next }, { "file.properties", cmd_properties }, { "references.editFootnote", cmd_footnote_edit },
    { "references.toc", cmd_toc }, { "references.updateToc", cmd_toc_update },
    { "references.removeToc", cmd_toc_remove },
    { "insert.link", cmd_link }, { "insert.removeLink", cmd_unlink }, { "insert.openLink", cmd_open_link },
    { "insert.pageNumber", cmd_pagenum }, { "insert.header", cmd_header }, { "insert.footer", cmd_footer },
    { "file.backstage", bs_run }, { "ui.tab", cmd_tab }, { "insert.pageBreak", cmd_pagebreak }, { "insert.blankPage", cmd_blankpage }, { "insert.coverPage", cmd_coverpage }, { "insert.bookmark", cmd_bookmark },
    { "insert.dateTime", cmd_datetime }, { "review.spelling", cmd_spelling },
    { "proof.lang", cmd_proof_lang }, { "proof.show", cmd_proof_show },
    { "review.wordCount", cmd_wordcount }, { "insert.symbol", cmd_symbol },
    { "text.nbsp", cmd_nbsp }, { "text.nbHyphen", cmd_nbhyphen }, { "edit.goto", cmd_goto },
    { "edit.formatPainter", cmd_format_painter }, { "edit.copyFormat", cmd_copy_format },
    { "edit.pasteFormat", cmd_paste_format }, { "edit.pasteText", cmd_paste_text }, { "insert.picture", cmd_picture }, { "layout.margins", cmd_margins },
    { "layout.orientation", cmd_orientation }, { "layout.size", cmd_pagesize },
    { "para.dialog", cmd_paradlg }, { "para.keep", cmd_keep },
    { "para.indents", cmd_indents }, { "para.spacing", cmd_spacing }, { "para.lineSpacing", cmd_linesp },
    { "view.ruler", cmd_ruler }, { "view.screenMode", cmd_screenmode }, { "view.colors", cmd_colors }, { "view.wbWindow", cmd_wbwin }, { "view.contrast", cmd_contrast }, { "view.darkMode", cmd_dark }, { "view.printLayout", cmd_nothing },
    { "view.navigationPane", cmd_navpane }, { "nav.find", nav_find }, { "edit.findNext", nav_next }, { "nav.replace", nav_replace },
};

/* "id?arg": Parameter landet in ui_arg (wie die JSON-Parameter upstream) */
BOOL ui_run(const char *id)
{
    LONG i, n;
    const char *q = strchr(id, '?');
    n = q ? q - id : (LONG)strlen(id);
    ui_arg = q ? q + 1 : "";
    for (i = 0; i < (LONG)(sizeof(cmds) / sizeof(cmds[0])); i++)
        if (!strncmp(cmds[i].id, id, n) && !cmds[i].id[n]) {
            cmds[i].fn();
            return TRUE;
        }
    return FALSE;
}

/* ---------- Menues (rechte Maustaste) ---------- */
static struct Menu *menu;
static APTR vi;
static struct NewMenu nm[256];

static void nmadd(UBYTE type, const char *label, const char *key, const char *cmd)
{
    static LONG n;
    if (!type) { n = 0; return; }
    nm[n].nm_Type = type;
    nm[n].nm_Label = label ? (STRPTR)label : NM_BARLABEL;
    nm[n].nm_CommKey = (STRPTR)key;
    nm[n].nm_UserData = (APTR)cmd;
    if (n < (LONG)(sizeof(nm) / sizeof(nm[0])) - 2)
        n++;
    nm[n].nm_Type = NM_END;
}

/* Menuetexte: UTF-8 -> Latin-1 (Intuition kennt kein UTF-8) */
static char mbuf[6144];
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
    nmadd(NM_ITEM, L1(T("Properties")), 0, "file.properties");
    nmadd(NM_ITEM, L1(T("Restore Unsaved Document...")), 0, "file.recover");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Quit")), "Q", "file.exit");
    nmadd(NM_TITLE, L1(T("Edit")), 0, 0);
    nmadd(NM_ITEM, L1(T("Undo")), "Z", "edit.undo");
    nmadd(NM_ITEM, L1(T("Redo")), "Y", "edit.redo");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Cut")), "X", "edit.cut");
    nmadd(NM_ITEM, L1(T("Copy")), "C", "edit.copy");
    nmadd(NM_ITEM, L1(T("Paste")), "V", "edit.paste");
    nmadd(NM_ITEM, L1(T("Paste Text Only")), 0, "edit.pasteText");
    nmadd(NM_ITEM, L1(T("Format Painter")), 0, "edit.formatPainter");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Select All")), "A", "select.all");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Find")), "F", "nav.find");
    nmadd(NM_ITEM, L1(T("Spelling & Grammar")), 0, "review.spelling");
    nmadd(NM_ITEM, L1(T("Replace")), "H", "nav.replace");
    nmadd(NM_ITEM, L1(T("Go To")), "G", "edit.goto");
    nmadd(NM_ITEM, L1(T("Word Count")), 0, "review.wordCount");
    nmadd(NM_ITEM, L1(T("AutoCorrect")), 0, "review.autoCorrect");
    nmadd(NM_ITEM, L1(T("Select Recipients")), 0, "mailings.recipients");
    nmadd(NM_ITEM, L1(T("Insert Merge Field")), 0, "mailings.insertField");
    nmadd(NM_ITEM, L1(T("Finish & Merge")), 0, "mailings.finish");
    nmadd(NM_ITEM, L1(T("New Comment")), 0, "review.newComment");
    nmadd(NM_ITEM, L1(T("Delete Comment")), 0, "review.deleteComment");
    nmadd(NM_ITEM, L1(T("Previous Comment")), 0, "review.previousComment");
    nmadd(NM_ITEM, L1(T("Next Comment")), 0, "review.nextComment");
    nmadd(NM_ITEM, L1(T("Track Changes")), 0, "review.trackChanges");
    nmadd(NM_ITEM, L1(T("Accept This Change")), 0, "review.accept?one");
    nmadd(NM_ITEM, L1(T("Accept All Changes")), 0, "review.accept?all");
    nmadd(NM_ITEM, L1(T("Reject This Change")), 0, "review.reject?one");
    nmadd(NM_ITEM, L1(T("Reject All Changes")), 0, "review.reject?all");
    nmadd(NM_ITEM, L1(T("Previous Change")), 0, "review.previousChange");
    nmadd(NM_ITEM, L1(T("Next Change")), 0, "review.nextChange");
    nmadd(NM_TITLE, L1(T("Insert")), 0, 0);
    nmadd(NM_ITEM, L1(T("Insert Footnote")), 0, "references.footnote");
    nmadd(NM_ITEM, L1(T("Insert Endnote")), 0, "references.endnote");
    nmadd(NM_ITEM, L1(T("Next Footnote")), 0, "references.nextFootnote");
    nmadd(NM_ITEM, L1(T("Edit Footnote")), 0, "references.editFootnote");
    nmadd(NM_ITEM, L1(T("Table of Contents")), 0, "references.toc");
    nmadd(NM_ITEM, L1(T("Update Table")), 0, "references.updateToc");
    nmadd(NM_ITEM, L1(T("Remove Table of Contents")), 0, "references.removeToc");
    nmadd(NM_ITEM, L1(T("Text from File")), 0, "insert.textFromFile");
    nmadd(NM_ITEM, L1(T("Cover Page")), 0, "insert.coverPage");
    nmadd(NM_ITEM, L1(T("Insert Hyperlink")), "K", "insert.link");
    nmadd(NM_ITEM, L1(T("Open Hyperlink")), 0, "insert.openLink");
    nmadd(NM_ITEM, L1(T("Remove Hyperlink")), 0, "insert.removeLink");
    nmadd(NM_ITEM, L1(T("Bookmark")), 0, "insert.bookmark");
    nmadd(NM_ITEM, L1(T("Edit Header")), 0, "insert.header");
    nmadd(NM_ITEM, L1(T("Edit Footer")), 0, "insert.footer");
    nmadd(NM_ITEM, L1(T("Page numbering")), 0, "insert.pageNumber");
    nmadd(NM_ITEM, L1(T("Format Page Numbers")), 0, "insert.pageNumberFormat");
    nmadd(NM_ITEM, L1(T("Different First Page")), 0, "layout.differentFirstPage");
    nmadd(NM_ITEM, L1(T("Page Color")), 0, "design.pageColor");
    nmadd(NM_ITEM, L1(T("Page Borders")), 0, "design.pageBorders");
    nmadd(NM_ITEM, L1(T("Watermark")), 0, "design.watermark");
    nmadd(NM_ITEM, L1(T("Line Numbers")), 0, "layout.lineNumbers");
    nmadd(NM_ITEM, L1(T("Hyphenation")), 0, "layout.hyphenation");
    nmadd(NM_ITEM, L1(T("Insert Picture")), 0, "insert.picture");
    nmadd(NM_ITEM, L1(T("Symbol")), 0, "insert.symbol");
    nmadd(NM_ITEM, L1(T("Horizontal Line")), 0, "insert.horizontalLine");
    nmadd(NM_ITEM, L1(T("Line Break")), 0, "text.lineBreak");
    nmadd(NM_ITEM, L1(T("Em Dash")), 0, "text.emDash");
    nmadd(NM_ITEM, L1(T("Nonbreaking Space")), 0, "text.nbsp");
    nmadd(NM_ITEM, L1(T("Nonbreaking Hyphen")), 0, "text.nbHyphen");
    nmadd(NM_TITLE, L1(T("Table")), 0, 0);
    nmadd(NM_ITEM, L1(T("Insert Table")), 0, "insert.table");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Insert Above")), 0, "table.insertAbove");
    nmadd(NM_ITEM, L1(T("Insert Below")), 0, "table.insertBelow");
    nmadd(NM_ITEM, L1(T("Insert Left")), 0, "table.insertLeft");
    nmadd(NM_ITEM, L1(T("Insert Right")), 0, "table.insertRight");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Delete Rows")), 0, "table.deleteRows");
    nmadd(NM_ITEM, L1(T("Delete Columns")), 0, "table.deleteColumns");
    nmadd(NM_ITEM, L1(T("Delete Table")), 0, "table.deleteTable");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Select Cell")), 0, "table.selectCell");
    nmadd(NM_ITEM, L1(T("Select Row")), 0, "table.selectRow");
    nmadd(NM_ITEM, L1(T("Select Table")), 0, "table.selectTable");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Merge Cells")), 0, "table.merge");
    nmadd(NM_ITEM, L1(T("Split Cells")), 0, "table.split");
    nmadd(NM_ITEM, L1(T("Table Borders")), 0, "table.borders");
    nmadd(NM_ITEM, L1(T("Vertical Alignment")), 0, "table.cellAlign");
    nmadd(NM_ITEM, L1(T("Table Row Height")), 0, "table.rowHeight");
    nmadd(NM_ITEM, L1(T("Repeat Header Rows")), 0, "table.repeatHeader");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Distribute Columns")), 0, "table.distributeColumns");
    nmadd(NM_ITEM, L1(T("Convert to Text")), 0, "table.toText");
    nmadd(NM_ITEM, L1(T("Convert Text to Table")), 0, "table.fromText");
    nmadd(NM_TITLE, L1(T("Format")), 0, 0);
    nmadd(NM_ITEM, L1(T("Bold")), "B", "format.bold");
    nmadd(NM_ITEM, L1(T("Italic")), "I", "format.italic");
    nmadd(NM_ITEM, L1(T("Underline")), "U", "format.underline");
    nmadd(NM_ITEM, L1(T("Double Underline")), 0, "format.doubleUnderline");
    nmadd(NM_ITEM, L1(T("Strikethrough")), 0, "format.strikethrough");
    nmadd(NM_ITEM, L1(T("Double Strikethrough")), 0, "format.doubleStrikethrough");
    nmadd(NM_ITEM, L1(T("Small Caps")), 0, "format.smallCaps");
    nmadd(NM_ITEM, L1(T("All Caps")), 0, "format.allCaps");
    nmadd(NM_ITEM, L1(T("Subscript")), 0, "format.subscript");
    nmadd(NM_ITEM, L1(T("Superscript")), 0, "format.superscript");
    nmadd(NM_ITEM, L1(T("Text Highlight Color")), 0, "format.highlightPicker");
    nmadd(NM_ITEM, L1(T("Change Case")), 0, "format.changeCase");
    nmadd(NM_ITEM, L1(T("Clear All Formatting")), 0, "format.clear");
    nmadd(NM_ITEM, L1(T("Sort")), 0, "para.sort");
    nmadd(NM_ITEM, L1(T("Borders")), 0, "para.borders");
    nmadd(NM_ITEM, L1(T("Shading")), 0, "para.shadingPicker");
    nmadd(NM_ITEM, L1(T("Grow Font")), ">", "format.growFont");
    nmadd(NM_ITEM, L1(T("Shrink Font")), "<", "format.shrinkFont");
    nmadd(NM_ITEM, L1(T("Font Color")), 0, "format.colorPicker");
    nmadd(NM_TITLE, L1(T("Paragraph")), 0, 0);
    nmadd(NM_ITEM, L1(T("Styles")), 0, 0);
    nmadd(NM_SUB, L1(T("Normal")), 0, "para.normal");
    nmadd(NM_SUB, L1(T("Heading 1")), "1", "para.heading1");
    nmadd(NM_SUB, L1(T("Heading 2")), "2", "para.heading2");
    nmadd(NM_SUB, L1(T("Heading 3")), "3", "para.heading3");
    nmadd(NM_SUB, L1(T("Title")), 0, "para.title");
    nmadd(NM_SUB, L1(T("Apply Styles")), 0, "para.stylePicker");
    nmadd(NM_SUB, 0, 0, 0);
    nmadd(NM_SUB, L1(T("Update Style to Match Selection")), 0, "para.styleUpdate");
    nmadd(NM_SUB, L1(T("Modify Style...")), 0, "para.styleModify");
    nmadd(NM_SUB, L1(T("Create a Style")), 0, "styles.create");
    nmadd(NM_SUB, L1(T("Delete Style")), 0, "styles.delete");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Align Left")), "L", "para.alignLeft");
    nmadd(NM_ITEM, L1(T("Center")), "E", "para.alignCenter");
    nmadd(NM_ITEM, L1(T("Align Right")), "R", "para.alignRight");
    nmadd(NM_ITEM, L1(T("Justify")), "J", "para.justify");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Bullets")), 0, "para.bullets");
    nmadd(NM_ITEM, L1(T("Numbering")), 0, "para.numbering");
    nmadd(NM_ITEM, L1(T("List Format")), 0, "para.multilevel?m");
    nmadd(NM_ITEM, L1(T("Restart at 1")), 0, "para.restartNumbering");
    nmadd(NM_ITEM, L1(T("Continue Numbering")), 0, "para.continueNumbering");
    nmadd(NM_ITEM, L1(T("Set Numbering Value")), 0, "para.setNumberingValue");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Increase Indent")), 0, "para.indent");
    nmadd(NM_ITEM, L1(T("Decrease Indent")), 0, "para.outdent");
    nmadd(NM_ITEM, L1(T("Hanging Indent")), "T", "para.hangingIndent");
    nmadd(NM_ITEM, L1(T("Tabs")), 0, "para.tabs");
    nmadd(NM_ITEM, L1(T("Paragraph Settings")), 0, "para.dialog");
    nmadd(NM_ITEM, L1(T("Line and Page Breaks")), 0, "para.keep");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Move Paragraph Up")), 0, "para.moveUp");
    nmadd(NM_ITEM, L1(T("Move Paragraph Down")), 0, "para.moveDown");
    nmadd(NM_TITLE, L1(T("View")), 0, 0);
    nmadd(NM_ITEM, L1(T("Focus")), 0, "view.focus");
    nmadd(NM_ITEM, L1(T("Ruler")), 0, "view.ruler");
    nmadd(NM_ITEM, L1(T("Navigation Pane")), 0, "view.navigationPane");
    nmadd(NM_ITEM, L1(T("Formatting Marks")), "*", "view.formattingMarks");
    nmadd(NM_ITEM, 0, 0, 0);
    nmadd(NM_ITEM, L1(T("Zoom In")), "+", "view.zoomIn");
    nmadd(NM_ITEM, L1(T("Zoom Out")), "-", "view.zoomOut");
    nmadd(NM_ITEM, L1("100%"), 0, "view.zoom100");
    nmadd(NM_ITEM, L1(T("Page Width")), 0, "view.pageWidth");
    nmadd(NM_ITEM, L1(T("One Page")), 0, "view.onePage");
    if (gfx_mode == GFX_RTG) {
        nmadd(NM_ITEM, L1(T("High Contrast")), 0, "view.contrast");
        nmadd(NM_ITEM, L1(T("Dark Mode")), 0, "view.darkMode");
    }
    nmadd(NM_ITEM, L1(T("Screen Mode...")), 0, "view.screenMode");
    if (gfx_mode == GFX_ECS)
        nmadd(NM_ITEM, L1(T("Number of Colors...")), 0, "view.colors");
    if (gfx_inwin || (gfx_mode == GFX_RTG && gfx_wb_ok()))
        nmadd(NM_ITEM, L1(T("Workbench Window")), 0, "view.wbWindow");
    nmadd(NM_TITLE, L1(T("Help")), 0, 0);
    nmadd(NM_ITEM, L1(T("User Guide")), 0, "help.guide");
    nmadd(NM_ITEM, L1(T("Keyboard Shortcuts")), 0, "help.help");
    nmadd(NM_ITEM, L1(T("About")), 0, "help.about");
    nmadd(NM_ITEM, L1(T("Check for Updates...")), 0, "help.checkUpdates");
    if (!(vi = GetVisualInfoA(scr, NULL)   /* Varargs-Form: 27 s beim ersten Aufruf auf dem 030 */))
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
    free(iclip_sty);
    iclip_sty = NULL;
    frag_free(iclip);
    iclip = NULL;
    free(iclip_txt);
    iclip_txt = NULL;
}

/* Menuekuerzel bei griechischer Tastaturbelegung */
BOOL ui_menukey(const struct IntuiMessage *m)
{
    UWORD code = menu ? kbd_menu(m, menu) : MENUNULL;
    if (code == MENUNULL)
        return FALSE;
    {                                   /* nur diesen Punkt: NextSelect gilt hier nicht */
        struct MenuItem *it = ItemAddress(menu, code);
        if (it && GTMENUITEM_USERDATA(it))
            ui_run((const char *)GTMENUITEM_USERDATA(it));
    }
    return TRUE;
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
