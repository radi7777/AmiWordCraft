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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "awc.h"
#include "doc.h"
#include "view.h"
#include "fontdb.h"
#include "stb_image.h"
#include "pdf.h"
#include "proof.h"
#include "hyph.h"

Doc *D;
LONG pagex, pagew, textx, textw, vtop, vbot, sbx, sbw, caretw, hl;
LONG scrolly;
static LONG gap, tmargin, bmargin, doc_h;
static void geom(void);
LONG navw;                           /* Breite des Navigationsbereichs links (0 = aus) */
static LONG pageh, pstride;         /* Seitenhoehe, Seitenabstand (Seite + Luecke) */
static LONG sc_num = 1, sc_den = 1;  /* Bildschirmpixel je Twip = sc_num / sc_den */
static LONG basew;                   /* Seitenbreite in Pixeln fuer A4 hoch bei 100 % */
LONG view_zoom = 100, view_zoom_mode = ZM_PCT;  /* gewaehlter Zoom */
LONG view_zoom_eff = 100;            /* tatsaechlicher Zoom in Prozent */

/* Twips -> Pixel bzw. 1/64 Pixel (Seitenmasse: Raender, Einzuege, Tabs) */
LONG view_tw(LONG t)   { return t * sc_num / sc_den; }
static LONG tw64(LONG t) { return (t * sc_num << 6) / sc_den; }
LONG view_px2tw(LONG px) { return px * sc_den / sc_num; }
static LONG npages = 1, maxlh;
static LONG goalx = -1;
static BOOL keep_goal;
static LONG numdirty[16], nnumdirty;

/* ---------- Schriften ---------- */
/* Varianten: 0 normal, 1 fett, 2 kursiv, 3 fett-kursiv,
   4 halbfett (Ueberschrift), 5 halbfett-kursiv; Dateien aus fontdb.c */
typedef struct FE { UBYTE fam, var, px; Font *f; } FE;
#define NFC 128
static FE fc[NFC];
static LONG nfc;
static LONG memo_s = -1, memo_a = -1;
static Font *memo_f;
static LONG af_s = -1, af_a = -1;      /* adv(): Schrift des zuletzt gemessenen Formats */
static int  sty_seen = -1;              /* doc_sty_gen, fuer den die Merker gelten */
static Font *af_f;                      /* NULL: Format braucht den langsamen Weg */

/* Formatvorlage geaendert: gemerkte Schriften gelten nicht mehr */
static void sty_check(void)
{
    if (sty_seen != doc_sty_gen) {
        sty_seen = doc_sty_gen;
        memo_f = NULL;
        af_a = -1;
    }
}

static BOOL first_use(LONG i);

static Font *get_font(LONG fam, LONG var, LONG px)
{
    LONG i;
    BOOL fake;
    Font *f;
    for (i = 0; i < nfc; i++)
        if (fc[i].fam == fam && fc[i].var == var && fc[i].px == px)
            return fc[i].f;
    if (nfc == NFC) {                   /* voll: alles freigeben, Zeilen neu setzen lassen */
        for (i = nfc - 1; i >= 0; i--)
            if (first_use(i))
                font_free(fc[i].f);
        nfc = 0;
        memo_s = memo_a = -1;
        memo_f = NULL;
        af_a = -1;
    }
    f = font_load(fontdb_file(fam, var, &fake), px);
    if (f && fake)
        f->fakebold = TRUE;
    if (!f)
        f = var ? get_font(fam, 0, px) : fam ? get_font(0, 0, px) : NULL;
    if (f && nfc < NFC) {
        fc[nfc].fam = fam;
        fc[nfc].var = var;
        fc[nfc].px = px;
        fc[nfc].f = f;
        nfc++;
    }
    return f;
}

static BOOL heading(LONG s) { return ST_IS_HEAD(s); }

/* Pixel fuer 11 pt; die Anzeige ist bewusst groesser als 1:1, damit
   der Text auf 640x512 und 1080p gut lesbar bleibt */
static LONG pr_px11;                 /* Drucken: Pixel fuer 11 pt, sonst 0 */
static BOOL printing;
static LONG px11(void)
{
    LONG b;
    if (pr_px11)
        return pr_px11;
    b = gfx_mode == GFX_ECS ? 14 : SH >= 1000 ? 17 : 16;
    b = (b * view_zoom_eff + 50) / 100;
    return b > 4 ? b : 4;
}

LONG view_pt_px(LONG pt)
{
    return (pt * px11() + 5) / 11;
}

/* Font fuer Vorlage + Zeichenformat, bei Bedarf laden */
static wch up_ch(wch c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7))
        return c - 0x20;
    if (c == 0xFF) return 0x178;
    if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) return c - 0x20;  /* griechisch */
    if (c >= 0x430 && c <= 0x44F) return c - 0x20;                 /* kyrillisch */
    return c;
}

/* angezeigtes Zeichen: Grossbuchstaben/Kapitaelchen (FX_*) */
static wch dch(Para *p, LONG i)
{
    wch c = p->t[i];
    return fmt_get(p->a[i])->fx & (FX_CAPS | FX_SMALL) ? up_ch(c) : c;
}

/* Kapitaelchen: Kleinbuchstaben als kleinere Grossbuchstaben */
static BOOL small_ch(Para *p, LONG i)
{
    const Fmt *fm = fmt_get(p->a[i]);
    return (fm->fx & FX_SMALL) && !(fm->fx & FX_CAPS) && up_ch(p->t[i]) != p->t[i];
}

static LONG memo_sc;
static Font *view_font_sc(LONG s, LONG a, BOOL sc);
Font *view_font(LONG s, LONG a) { return view_font_sc(s, a, FALSE); }
static Font *cfont(Para *p, LONG i) { return view_font_sc(p->style, p->a[i], small_ch(p, i)); }

static Font *view_font_sc(LONG s, LONG a, BOOL sc)
{
    const Fmt *fm;
    LONG var, px;
    BOOL b, it;
    const StyDef *sd;
    sty_check();
    if (s == memo_s && a == memo_a && sc == memo_sc && memo_f)
        return memo_f;
    fm = fmt_get(a);
    sd = &doc_sty[s >= 0 && s < ST_NUM ? s : 0];
    b = (fm->flags & A_BOLD) || (sd->fl & SF_BOLD);
    it = (fm->flags & A_ITALIC) || (sd->fl & SF_ITALIC);
    var = it ? (b ? 3 : heading(s) ? 5 : 2) : b ? 1 : heading(s) ? 4 : 0;
    px = view_pt_px(fm->size ? fm->size : doc_style_pt(s));
    if (fm->flags & (A_SUB | A_SUP))            /* hoch/tief: zwei Drittel wie Word */
        px = px * 2 / 3 > 4 ? px * 2 / 3 : 4;
    if (sc)
        px = px * 4 / 5 > 4 ? px * 4 / 5 : 4;
    if (px > 250) px = 250;
    memo_s = s;
    memo_a = a;
    memo_sc = sc;
    return memo_f = get_font(fm->face ? fontdb_for_face(fm->face) : sd->face ? fontdb_for_face(sd->face) : 0,
                             var, px);
}

/* Grundlinienversatz fuer hoch-/tiefgestellte Zeichen (px, negativ = nach oben) */
static LONG vshift(LONG s, LONG a)
{
    const Fmt *fm = fmt_get(a);
    LONG px;
    if (!(fm->flags & (A_SUB | A_SUP)))
        return 0;
    px = view_pt_px(fm->size ? fm->size : doc_style_pt(s));
    return fm->flags & A_SUP ? -px / 3 : px / 6;
}

BOOL view_show_marks;               /* Formatierungszeichen anzeigen */

static BOOL dark_hilite(LONG a)
{
    UBYTE h = fmt_get(a)->hilite;
    ULONG c = hl_rgb[h];
    return h && gfx_mode == GFX_RTG && ((c >> 16 & 255) + (c >> 8 & 255) + (c & 255)) < 384;
}

static LONG scol(LONG s, LONG a)
{
    const Fmt *fm = fmt_get(a);
    const StyDef *sd = &doc_sty[s >= 0 && s < ST_NUM ? s : 0];
    if (fm->color)
        return GFX_RGB(fm->color & 0xFFFFFF);
    if (sd->color)
        return GFX_RGB(sd->color & 0xFFFFFF);
    if (dark_hilite(a))
        return C_PAPER;                     /* automatische Farbe auf dunklem Marker: weiss */
    return heading(s) ? C_HEADING : C_TEXT;
}
static LONG smid(LONG s, LONG a)
{
    return heading(s) || fmt_get(a)->color || doc_sty[s >= 0 && s < ST_NUM ? s : 0].color ? -1 : C_CHROME;
}
static LONG nlh(void) { return view_font(ST_NORMAL, 0)->lineh; }
/* Abstaende in Twips wie Schriftgroessen skalieren (20 Twips = 1 pt) */
static LONG sp_px(LONG t) { return (t * px11() + 110) / 220; }

static LONG before(Para *p)
{
    if (p->cs & 1)
        return 0;
    return sp_px(p->sb >= 0 ? p->sb : doc_style_sb(p->style));
}
static LONG after(Para *p)
{
    if (p->cs & 2)
        return 0;
    return sp_px(p->sa >= 0 ? p->sa : doc_style_sa(p->style));
}

/* Leinwand-y: 0 = Oberkante der ersten Seite */
static inline LONG sy(LONG cy) { return vtop + gap + cy - scrolly; }

/* ---------- Umbruch ---------- */
static LONG tabw64(void) { return tw64(709); }    /* 1,25 cm */

/* Einzug links fuer Zeile l (1/64 px relativ zu textx): Absatzeinzug,
   Erstzeileneinzug, Listen wie Word (Zeichen bei 1,27 cm je Ebene, Text 0,63 cm weiter) */
/* Tabellenzellen: Innenabstand links/rechts wie Word (0,19 cm) */
#define CPAD 108
static LONG cell_l64(Para *p) { return p->tbl ? tw64(p->cx + CPAD) : 0; }
static LONG cell_r64(Para *p) { return p->tbl ? tw64(p->cx + p->cw - CPAD) : textw << 6; }

static LONG pind(Para *p, LONG l)
{
    LONG t = p->lind + (p->list ? 720 * p->level + 360 : l == 0 ? p->find : 0);
    LONG x = cell_l64(p) + tw64(t > 0 ? t : 0) + (l == 0 && p->list ? p->mko : 0), max = cell_r64(p) - (24 << 6);
    if (max < cell_l64(p)) max = cell_l64(p);
    return x < max ? x : max;
}
/* Listenzeichen: haengt um -find (sonst 0,63 cm) vor dem Text */
static LONG bullet_tw(const Para *p)
{
    LONG t = p->lind + 720 * p->level + 360 + (p->find < 0 ? p->find : -360);
    return t > 0 ? t : 0;
}
static LONG bullet_x(Para *p) { return cell_l64(p) + tw64(bullet_tw(p)); }
/* rechte Grenze der Zeilen (1/64 px relativ zu textx) */
static LONG pright(Para *p)
{
    LONG r = cell_r64(p) - tw64(p->rind > 0 ? p->rind : 0), m = cell_l64(p) + (16 << 6);
    return r > m ? r : m;
}

/* Tabellenzeilen: Absaetze derselben Zeile stehen nebeneinander */
static BOOL same_row(const Para *a, const Para *b)
{
    return a->tbl && b->tbl && a->row == b->row && b->col >= a->col;
}
static LONG row_start(LONG i)
{
    while (i > 0 && same_row(D->p[i - 1], D->p[i]))
        i--;
    return i;
}
static LONG row_end(LONG i)
{
    while (i < D->n - 1 && same_row(D->p[i], D->p[i + 1]))
        i++;
    return i;
}
static BOOL cell_first(LONG i) { return i == 0 || !same_cell(D->p[i - 1], D->p[i]); }
static LONG cell_last(LONG i)
{
    while (i < D->n - 1 && D->p[i]->tbl && same_cell(D->p[i], D->p[i + 1]))
        i++;
    return i;
}
/* erste Zelle (erster Absatz) der Zeile s..e unter Bildschirm-x */
static LONG cell_at(LONG s, LONG e, LONG x)
{
    LONG xt = view_px2tw(x - textx), i, best = s;
    for (i = s; i <= e; i++)
        if (cell_first(i) && D->p[i]->cx <= xt)
            best = i;
    return best;
}

/* Vorschub von Zeichen i an x (1/64 px relativ zu textx) */
/* ---------- Bilder ---------- */
/* dekodiert und auf Anzeigegroesse gebracht; wenige Eintraege, der aelteste fliegt */
typedef struct IC { int id; LONG w, h; ULONG *px, tick; BOOL bad; } IC;
#define NIC 6
static IC ic[NIC];
static ULONG ic_tick;

static void img_cache_free(void)
{
    LONG i;
    for (i = 0; i < NIC; i++) {
        free(ic[i].px);
        ic[i].px = NULL;
        ic[i].w = 0;
        ic[i].bad = FALSE;
    }
}

/* ARGB w*h oder NULL (nicht dekodierbar / kein Speicher) */
static const ULONG *img_px(int id, LONG w, LONG h)
{
    Img *im = doc_img(id);
    IC *e = NULL;
    LONG i, x, y;
    int iw, ih, n;
    unsigned char *src;
    if (!im || w <= 0 || h <= 0)
        return NULL;
    for (i = 0; i < NIC; i++)
        if ((ic[i].px || ic[i].bad) && ic[i].id == id && ic[i].w == w && ic[i].h == h) {
            ic[i].tick = ++ic_tick;
            return ic[i].px;
        }
    for (i = 0; i < NIC; i++) {         /* freier Platz, sonst der aelteste */
        if (!ic[i].px && !ic[i].bad) {
            e = &ic[i];
            break;
        }
        if (!e || ic[i].tick < e->tick)
            e = &ic[i];
    }
    free(e->px);
    e->px = NULL;
    e->id = id;
    e->w = w;
    e->h = h;
    e->tick = ++ic_tick;
    e->bad = TRUE;
    src = stbi_load_from_memory(im->data, im->len, &iw, &ih, &n, 4);
    if (!src)
        return NULL;
    if ((e->px = malloc(w * h * 4))) {
        e->bad = FALSE;
        for (y = 0; y < h; y++) {           /* Flaechenmittel (verkleinern) bzw. naechster (vergroessern) */
            LONG sy0 = y * ih / h, sy1 = (y + 1) * ih / h;
            if (sy1 <= sy0) sy1 = sy0 + 1;
            for (x = 0; x < w; x++) {
                LONG sx0 = x * iw / w, sx1 = (x + 1) * iw / w, sx, sy, cnt = 0;
                ULONG r = 0, g = 0, b = 0;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                for (sy = sy0; sy < sy1; sy++) {
                    const unsigned char *q = src + (sy * iw + sx0) * 4;
                    for (sx = sx0; sx < sx1; sx++, q += 4) {
                        ULONG a = q[3];     /* auf Weiss */
                        r += (q[0] * a + 255 * (255 - a)) / 255;
                        g += (q[1] * a + 255 * (255 - a)) / 255;
                        b += (q[2] * a + 255 * (255 - a)) / 255;
                        cnt++;
                    }
                }
                e->px[y * w + x] = 0xFF000000 | ((r / cnt) << 16) | ((g / cnt) << 8) | (b / cnt);
            }
        }
    }
    stbi_image_free(src);
    return e->px;
}

/* ---------- Fussnoten ---------- */
static UWORD fnnum[FN_MAX];             /* laufende Nummer je Fussnote (Reihenfolge im Text) */
static LONG fn_seen;                    /* Anzahl Verweise beim letzten Zaehlen */
static uint8_t fn_isen[FN_MAX];         /* Endnote (Nummer i, ii, iii ...) */
static UWORD enord[FN_MAX];             /* Endnoten in Textreihenfolge */
static LONG nen, eny[FN_MAX], en_sepy = -1;    /* Anzahl, Lage (Dokument-y) */

/* Nummer als Text: Fussnote 1, 2, 3; Endnote i, ii, iii (wie Word) */
static void fn_label(int id, char *out)
{
    static const char *const r1[10] = { "", "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix" };
    static const char *const r10[10] = { "", "x", "xx", "xxx", "xl", "l", "lx", "lxx", "lxxx", "xc" };
    LONG n = fnnum[id];
    if (!fn_isen[id]) {
        sprintf(out, "%ld", n);
        return;
    }
    out[0] = 0;
    if (n >= 100) {
        LONG k;
        for (k = n / 100; k > 0 && k < 10; k--)
            strcat(out, "c");
        n %= 100;
    }
    strcat(out, r10[n / 10]);
    strcat(out, r1[n % 10]);
}
static BOOL fn_changed;                 /* Fussnotenbereich einer Seite hat sich geaendert */
#define FNP 1024
static LONG fnh[FNP];                   /* Hoehe der Fussnoten je Seite (ohne Trennlinie) */

/* neu durchzaehlen; TRUE, wenn sich Nummern oder Anzahl geaendert haben */
static BOOL fn_renumber(void)
{
    LONG i, j, n = 0, m = 0;
    BOOL ch = FALSE;
    for (i = 0; i < D->n; i++) {
        Para *p = D->p[i];
        for (j = 0; j < p->len; j++)
            if (IS_FN(p->t[j])) {
                int id = FN_ID(p->t[j]);
                if (fnnum[id] != ++n || fn_isen[id])
                    ch = TRUE;
                fnnum[id] = n;
                fn_isen[id] = 0;
            } else if (IS_EN(p->t[j]) && m < FN_MAX) {
                int id = EN_ID(p->t[j]);
                if (fnnum[id] != ++m || !fn_isen[id] || enord[m - 1] != id)
                    ch = TRUE;
                fnnum[id] = m;
                fn_isen[id] = 1;
                enord[m - 1] = id;
            }
    }
    if (n + m * 1000 != fn_seen)
        ch = TRUE;
    fn_seen = n + m * 1000;
    nen = m;
    return ch;
}

static uint16_t fn_attr(BOOL sup)
{
    Fmt f;
    memset(&f, 0, sizeof(f));
    f.size = 10;                        /* Words "Funotentext": 10 pt */
    f.flags = sup ? A_SUP : 0;
    return fmt_id(&f);
}
static uint16_t sup_attr(uint16_t a)
{
    Fmt f = *fmt_get(a);
    f.flags = (f.flags | A_SUP) & ~A_SUB;
    f.link = 0;
    return fmt_id(&f);
}
static LONG digits64(Font *f, int id)
{
    char b[24], *s;
    LONG w = 0;
    fn_label(id, b);
    for (s = b; *s; s++) {
        Glyph *g = font_glyph(f, (UBYTE)*s);
        w += g ? g->adv : 0;
    }
    return w;
}
static LONG fn_sep(void) { return view_font(ST_NORMAL, fn_attr(FALSE))->lineh; }

/* Fussnote id umbrechen (Breite textw); zeichnen, wenn draw; liefert die Hoehe */
static LONG fn_wrap(int id, LONG y, BOOL draw)
{
    Font *nf = view_font(ST_NORMAL, fn_attr(FALSE)), *sf = view_font(ST_NORMAL, fn_attr(TRUE));
    const char *s = doc_fn_text(id);
    wch b[400];
    LONG n = 0, i, lines = 1, x, max = textw << 6, ws = 0, wx = 0, base = y + nf->ascent;
    LONG x0 = digits64(sf, id) + (4 << 6);
    while (*s && n < 399)
        b[n++] = utf8_next(&s);
    if (draw) {
        char nb[24], *q;
        LONG dx = textx << 6;
        fn_label(id, nb);
        for (q = nb; *q; q++)
            dx += font_char(sf, dx, base - nf->ascent / 3, (UBYTE)*q, C_TEXT, -1);
    }
    x = x0;
    /* Woerter: bis zum naechsten Leerzeichen messen, dann ggf. umbrechen */
    for (i = 0; i <= n; i++) {
        if (i == n || b[i] == ' ') {
            LONG k;
            if (x + wx > max && x > x0) {
                lines++;
                base += nf->lineh;
                x = x0;
            }
            if (draw)
                for (k = ws; k < i; k++) {
                    font_char(nf, (textx << 6) + x, base, b[k], C_TEXT, -1);
                    { Glyph *g = font_glyph(nf, b[k]); x += g ? g->adv : 0; }
                }
            else
                x += wx;
            if (i < n) {
                Glyph *g = font_glyph(nf, ' ');
                x += g ? g->adv : 0;
            }
            ws = i + 1;
            wx = 0;
        } else {
            Glyph *g = font_glyph(nf, b[i]);
            wx += g ? g->adv : 0;
        }
    }
    return lines * nf->lineh;
}

/* Hoehe der Fussnoten, deren Verweise in Zeile l stehen */
static LONG fn_line_h(Para *p, LONG l)
{
    LONG i, h = 0;
    if (p->tbl)
        return 0;
    for (i = p->ls[l]; i < p->ls[l + 1]; i++)
        if (IS_FN(p->t[i]))
            h += fn_wrap(FN_ID(p->t[i]), 0, FALSE);
    return h;
}
static LONG fn_area(LONG pg) { return pg >= 0 && pg < FNP && fnh[pg] ? fnh[pg] + fn_sep() : 0; }

static LONG cm_w(Font *f) { return f->ascent / 2 + 3; }
static LONG cm_col(void) { return gfx_mode == GFX_RTG ? GFX_RGB(0xE8A317) : C_ACCENT; }

/* Breite des Textes ab Zeichen i bis zum naechsten Tabulator/Umbruch; dec: nur bis zum
   letzten Komma oder Punkt darin (Dezimaltabulator) */
static LONG adv(Para *p, LONG i, LONG x);
static LONG chunk_w(Para *p, LONG i, BOOL dec, LONG max)
{
    LONG k, w = 0, dw = -1;
    for (k = i; k < p->len && p->t[k] != '\t' && p->t[k] != LBR && w < max; k++) {
        if (dec && (p->t[k] == ',' || p->t[k] == '.') && k > i && p->t[k - 1] >= '0' && p->t[k - 1] <= '9')
            dw = w;
        w += adv(p, k, 0);
    }
    return dec && dw >= 0 ? dw : w;
}

/* Tabulator i an x: eigene Stopps, der haengende Einzug, dahinter das Raster zu 1,25 cm.
   tab_ld: Fuellzeichen des benutzten Stopps */
static LONG tab_ld;
static LONG tab_adv(Para *p, LONG i, LONG x)
{
    LONG o = cell_l64(p), rx = x - o, tw = tabw64(), k, r = pright(p), hang = -1, w;
    const TabSet *ts;
    tab_ld = TL_NONE;
    if (p->toc && p->toc != TOC_HEAD) {     /* Verzeichnis: letzter Tab rechtsbuendig bis zum Rand */
        LONG rest = 0;
        for (k = i + 1; k < p->len && p->t[k] != '\t'; k++)
            rest += adv(p, k, 0);
        tab_ld = TL_DOT;
        if (k == p->len && r - x - rest > 0)
            return r - x - rest;
    }
    if (p->list || p->find < 0) {
        LONG t = p->lind + (p->list ? 720 * p->level + 360 : 0);
        if (t > 0 && tw64(t) > rx)
            hang = tw64(t);
    }
    ts = doc_tabs(p->tabs);
    for (k = 0; k < ts->n; k++) {
        LONG pos = tw64(ts->t[k].pos);
        if (pos <= rx)
            continue;
        if (hang >= 0 && hang < pos)
            break;
        if (pos > r - o && ts->t[k].al != TA_LEFT)
            pos = r - o;                    /* rechts vom Rand: bis an den Rand */
        w = pos - rx;
        if (ts->t[k].al != TA_LEFT)
            w -= ts->t[k].al == TA_CENTER ? chunk_w(p, i + 1, FALSE, 2 * w) / 2 : chunk_w(p, i + 1, ts->t[k].al == TA_DEC, w);
        tab_ld = ts->t[k].ld;
        return w > 0 ? w : 0;
    }
    if (hang >= 0)
        return hang - rx;
    if (rx < 0)
        rx = 0;
    return (rx / tw + 1) * tw - rx;
}

static LONG adv(Para *p, LONG i, LONG x)
{
    Glyph *g;
    wch c = p->t[i];
    /* schneller Weg: gewoehnliches Zeichen, Schrift je Format nur einmal suchen
       (der 68030 braucht sonst rund 25 us je Zeichen fuer die Aufrufkette) */
    if (c < 0xE000 && c != '\t' && c != LBR) {
        if (p->a[i] != af_a || p->style != af_s) {
            const Fmt *fm = fmt_get(p->a[i]);
            af_f = fm->fx & (FX_CAPS | FX_SMALL) ? NULL : view_font(p->style, p->a[i]);
            af_a = p->a[i];
            af_s = p->style;
        }
        if (af_f) {
            Glyph **pg = af_f->pg[c >> 8];
            if (pg && (g = pg[c & 255]))
                return g->adv;
        }
    }
    if (IS_IMG(p->t[i])) {
        Img *im = doc_img(IMG_ID(p->t[i]));
        return im ? tw64(im->w) : 0;
    }
    if (IS_NOTE(p->t[i]))
        return digits64(view_font(p->style, sup_attr(p->a[i])), NOTE_ID(p->t[i]));
    if (IS_BM(p->t[i]))                 /* Textmarke: unsichtbar */
        return 0;
    if (IS_CM(p->t[i]))                 /* Kommentaranker: kleines Faehnchen, nicht gedruckt */
        return printing || pdf_on ? 0 : cm_w(cfont(p, i)) << 6;
    if (c == LBR)
        return 0;
    if (c == '\t')
        return tab_adv(p, i, x);
    g = font_glyph(cfont(p, i), dch(p, i));
    return g ? g->adv : 0;
}

static BOOL lines_room(Para *p, LONG n)
{
    int32_t *ls, *ly;
    int16_t *lh, *la;
    uint8_t *hy;
    if (n <= p->lcap)
        return TRUE;
    n += 8;
    hy = realloc(p->lhy, n);
    if (hy) p->lhy = hy;
    ls = realloc(p->ls, n * sizeof(*ls));
    if (ls) p->ls = ls;
    ly = realloc(p->ly, n * sizeof(*ly));
    if (ly) p->ly = ly;
    lh = realloc(p->lh, n * sizeof(*lh));
    if (lh) p->lh = lh;
    la = realloc(p->la, n * sizeof(*la));
    if (la) p->la = la;
    if (!ls || !ly || !lh || !la || !hy)
        return FALSE;
    p->lcap = n;
    return TRUE;
}

/* Hoehe und Grundlinie der Zeile aus den groessten Zeichen */
static void line_metrics(Para *p, LONG l)
{
    LONG i, asc = 0, desc = 0, s = p->ls[l], e = p->ls[l + 1];
    Font *f;
    if (s == e) {
        f = view_font(p->style, s > 0 ? p->a[s - 1] : 0);
        asc = f->ascent;
        desc = f->lineh - f->ascent;
    }
    for (i = s; i < e; i++) {
        LONG v;
        if (i > s && p->a[i] == p->a[i - 1] && !IS_IMG(p->t[i]))
            continue;                   /* gleiches Format wie davor: gleiche Hoehen (68030) */
        v = vshift(p->style, p->a[i]);
        f = view_font(p->style, p->a[i]);
        if (IS_IMG(p->t[i])) {          /* Bild steht auf der Grundlinie */
            Img *im = doc_img(IMG_ID(p->t[i]));
            LONG ih = im ? view_tw(im->h) : 0;
            if (ih > asc) asc = ih;
            if (f->lineh - f->ascent > desc) desc = f->lineh - f->ascent;
            continue;
        }
        if (f->ascent - v > asc) asc = f->ascent - v;
        if (f->lineh - f->ascent + v > desc) desc = f->lineh - f->ascent + v;
    }
    desc += asc;
    if (p->lex) {                       /* genau/mindestens: die Schrift steht unten in der Zeile */
        LONG h = sp_px(p->lex > 0 ? p->lex : -p->lex);
        if (h < 2)
            h = 2;
        if (p->lex > 0 ? !p->len || !IS_IMG(p->t[s < p->len ? s : 0]) : h > desc) {
            asc += h - desc;
            desc = h;
        }
    } else if (p->lsp > 100)
        desc = desc * p->lsp / 100;
    else if (p->lsp && p->lsp < 100) {
        LONG h = desc * p->lsp / 100;
        asc += h - desc;
        desc = h;
    }
    p->la[l] = asc;
    p->lh[l] = desc;
    if (desc > maxlh)
        maxlh = desc;
}

/* ---------- Silbentrennung ---------- */
UBYTE *sys_load(const char *path, LONG *len);
static Hyph *hy_tab[PL_NUM];
static struct { Hyph *h; UBYTE n; uint32_t w[64]; uint8_t pts[65]; } hc[32];   /* Wort-Zwischenspeicher */
static LONG hc_next;
static BOOL hy_tried[PL_NUM];
static Hyph *hy_get(void)
{
    LONG l = proof_lang;
    if (l < 0 || l >= PL_NUM)
        return NULL;
    if (!hy_tried[l]) {                 /* beim ersten Bedarf laden (030: etwa 1 s) */
        LONG n;
        UBYTE *b = sys_load(l == PL_DE ? "PROGDIR:dict/de/hyphenation.pat" : "PROGDIR:dict/en-us/hyphenation.pat", &n);
        hy_tried[l] = TRUE;
        if (b) {
            hy_tab[l] = hyph_load(b, n);
            free(b);
        }
    }
    return hy_tab[l];
}
BOOL view_hyph_ok(void) { return hy_get() != NULL; }
void view_hyph_free(void)
{
    LONG i;
    memset(hc, 0, sizeof(hc));
    for (i = 0; i < PL_NUM; i++) {
        hyph_free(hy_tab[i]);
        hy_tab[i] = NULL;
        hy_tried[i] = FALSE;
    }
}
static BOOL hy_letter(wch c)
{
    return ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || (c >= 0xC0 && c <= 0xFF && c != 0xD7 && c != 0xF7);
}
static LONG hy_w(Para *p, LONG i)       /* Breite des Trennstrichs nach Zeichen i */
{
    Glyph *g = font_glyph(cfont(p, i), '-');
    return g ? g->adv : 0;
}
/* Wort ab ws (Zeilenanfang oder nach Leerzeichen, an x0) passt nicht ganz:
   letzte Trennstelle, bis zu der es samt Strich passt; 0 = keine */
static LONG hy_fit(Hyph *h, Para *p, LONG ws, LONG x0, LONG w64)
{
    uint32_t w[64];
    uint8_t pts[65];
    LONG s = ws, e, n, k, i, x;
    while (s < p->len && !hy_letter(p->t[s]) && p->t[s] != ' ' && s - ws < 3)
        s++;                            /* Anfuehrungszeichen, Klammer davor */
    for (e = s; e < p->len && hy_letter(p->t[e]); e++)
        ;
    n = e - s;
    if (n < 5 || n > 64)
        return 0;
    for (i = 0; i < n; i++)
        w[i] = p->t[s + i];
    {                                   /* Zwischenspeicher: beim Tippen kommen dieselben Woerter wieder */
        LONG c;
        for (c = 0; c < 32; c++)
            if (hc[c].h == h && hc[c].n == n && !memcmp(hc[c].w, w, n * sizeof(uint32_t)))
                break;
        if (c < 32)
            memcpy(pts, hc[c].pts, n + 1);
        else {
            hyph_word(h, w, n, 2, proof_lang == PL_DE ? 2 : 3, pts);
            c = hc_next++ & 31;
            hc[c].h = h;
            hc[c].n = (UBYTE)n;
            memcpy(hc[c].w, w, n * sizeof(uint32_t));
            memcpy(hc[c].pts, pts, n + 1);
        }
    }
    for (k = n - 1; k > 0; k--) {
        if (!pts[k])
            continue;
        x = x0;
        for (i = ws; i < s + k; i++)
            x += adv(p, i, x);
        if (x + hy_w(p, s + k - 1) <= w64)
            return s + k;
    }
    return 0;
}

static void layout(Para *p)
{
    LONG w64 = pright(p), start = 0, nl = 0, hard;
    Hyph *h = D->autohyph && !ST_IS_HEAD(p->style) && p->style != ST_TITLE ? hy_get() : NULL;
    sty_check();
    p->mkv = 0;
    do {
        LONG x = pind(p, nl), j = start, brk = -1, xb = x, hyb = 0;
        hard = 0;
        while (j < p->len) {
            LONG a;
            if (p->t[j] == LBR) {       /* Umschalt+Return */
                j++;
                hard = 1;
                break;
            }
            a = adv(p, j, x);
            if (p->t[j] == ' ' || p->t[j] == '\t') {
                x += a;
                brk = ++j;
                xb = x;
                continue;
            }
            if (x + a > w64 && j > start) {
                LONG k = h ? hy_fit(h, p, brk > start ? brk : start, brk > start ? xb : pind(p, nl), w64) : 0;
                if (k > start) {
                    j = k;
                    hyb = 1;
                } else if (brk > start)
                    j = brk;
                break;
            }
            x += a;
            j++;
            if (p->t[j - 1] == '-' && j - 1 > start && j < p->len && hy_letter(p->t[j]) && hy_letter(p->t[j - 2])) {
                brk = j;                /* nach einem Bindestrich darf umbrochen werden */
                xb = x;
            }
        }
        if (!lines_room(p, nl + 2))
            break;
        p->lhy[nl] = (UBYTE)hyb;
        p->ls[nl++] = start;
        start = j;
    } while (start < p->len || hard);   /* Umbruch am Ende: leere Zeile danach */
    p->nl = p->lnl = nl;
    p->ls[nl] = p->len;
    for (nl = 0; nl < p->lnl; nl++)
        line_metrics(p, nl);
}

static LONG text_w64(Font *f, const char *s)
{
    LONG w = 0;
    Glyph *g;
    for (; *s; s++)
        w += (g = font_glyph(f, (UBYTE)*s)) ? g->adv : 0;
    return w;
}

/* Abstand zwischen Absaetzen derselben Vorlage entfaellt (KP_CTX) */
static BOOL ctx_pair(const Para *a, const Para *b)
{
    return a->style == b->style && (a->tbl || b->tbl ? a->tbl && b->tbl && same_cell(a, b) : TRUE);
}
static void ctx_set(LONG i)
{
    Para *p = D->p[i];
    p->cs &= 4;
    if (!(p->keep & KP_CTX))
        return;
    if (i > 0 && ctx_pair(D->p[i - 1], p)) p->cs |= 1;
    if (i + 1 < D->n && ctx_pair(p, D->p[i + 1])) p->cs |= 2;
}

/* Absatz i nummerieren; geaenderte Zeichen merken (numdirty), Text neu setzen, wenn ein
   breites Zeichen ihn verschiebt */
static LONG num_lv;                     /* Ebene, auf der sich in diesem Durchlauf eine Nummer geaendert hat */
static void number(LONG i, int32_t *cnt)
{
    Para *p = D->p[i];
    LONG on = p->num;
    BOOL ch, legal = p->list == LI_NUMBER && (p->nfmt & NF_LEGAL);
    para_count(D->p, i, cnt);
    if (!p->list) {
        num_lv = 99;
        p->mko = 0;
        return;
    }
    ch = on != p->num;
    if (ch && p->level < num_lv)
        num_lv = p->level;
    else if (!ch && p->level <= num_lv)
        num_lv = 99;
    if (legal && p->level > num_lv)     /* 1.2: auch wenn sich nur die 1 aendert */
        ch = TRUE;
    if (ch) {
        if (nnumdirty < 16)
            numdirty[nnumdirty++] = i;
        else
            fn_changed = TRUE;
    }
    if (p->list == LI_NUMBER && (ch || !p->mkv)) {
        char s[64];
        Font *f = view_font(p->style, p->len ? p->a[0] : 0);
        LONG mo;
        doc_marker(D->p, i, s);
        mo = bullet_x(p) + text_w64(f, s) + f->px * 14 - cell_l64(p) - tw64(p->lind + 720 * p->level + 360);
        if (mo < 0)
            mo = 0;
        if (mo != p->mko) {
            LONG on2 = p->lnl;
            p->mko = mo;
            layout(p);
            if (on2 != p->lnl || i > D->chg.p0 + D->chg.n_new)
                fn_changed = TRUE;
        }
        p->mkv = 1;
    } else if (p->list != LI_NUMBER)
        p->mko = 0;
}

static LONG ctop_of(LONG pg) { return pg * pstride + tmargin; }
static LONG cbot_of(LONG pg) { return pg * pstride + pageh - bmargin; }

static LONG last_bottom(Para *p)
{
    return p->ly[p->lnl - 1] + p->lh[p->lnl - 1];
}

/* Zeilen auf Seiten verteilen, ab Absatz from */
/* Ueberschriften bleiben mit dem naechsten Absatz zusammen (wie Word) */
static BOOL keepnext(const Para *p) { return ST_IS_HEAD(p->style) || (p->keep & KP_NEXT); }

static LONG fn_prev[FNP];
static void fn_old_save(const LONG *old) { memcpy(fn_prev, old, sizeof(fn_prev)); }
static void fn_old_cmp(void)
{
    if (memcmp(fn_prev, fnh, sizeof(fn_prev)))
        fn_changed = TRUE;
}

/* so viele Zeilen (Hoehe) eines Absatzes bleiben am Seitenende mindestens zusammen */
static LONG first_h(Para *p)
{
    LONG k, h = 0, n = p->lnl <= 3 || (p->keep & KP_LINES) ? p->lnl : 2;
    for (k = 0; k < n; k++)
        h += p->lh[k];
    return h;
}

/* Hoehe ab Absatz i, die wegen "Nicht vom naechsten Absatz trennen" zusammenbleibt */
static LONG chain_h(LONG i)
{
    LONG k, n = 0, h = 0;
    for (;; i++) {
        Para *p = D->p[i];
        if (!p->nl)
            layout(p);
        if (p->tbl)
            return h + nlh();
        if (!keepnext(p) || i + 1 >= D->n || ++n > 8)
            return h + first_h(p);
        for (k = 0; k < p->lnl; k++)
            h += p->lh[k];
        ctx_set(i);
        ctx_set(i + 1);
        h += after(p) + (D->p[i + 1]->tbl ? 0 : before(D->p[i + 1]));
    }
}

/* ---- Tabellen: senkrecht verbundene Zellen ---- */
static BOOL row_vm(LONG s, LONG e)      /* Zeile s..e enthaelt Fortsetzungen? */
{
    for (; s <= e; s++)
        if (D->p[s]->tfl & TF_VM)
            return TRUE;
    return FALSE;
}
/* erster Absatz der obersten Zelle des Verbunds */
static LONG vm_origin(LONG i)
{
    while (i > 0 && (D->p[i]->tfl & TF_VM) && D->p[i]->tbl && D->p[i]->row > 0) {
        LONG r = D->p[i]->row - 1, cx = D->p[i]->cx, k = i - 1, hit = -1;
        for (; k >= 0 && D->p[k]->tbl && D->p[k]->row >= r; k--)
            if (D->p[k]->row == r && D->p[k]->cx == cx)
                hit = k;
        if (hit < 0)
            break;
        i = hit;
    }
    return i;
}
/* Zeile, ab der gezeichnet/gesetzt werden muss, damit Verbuende vollstaendig sind */
static LONG vm_row(LONG i)
{
    i = row_start(i);
    while (i > 0 && D->p[i]->tbl && row_vm(i, row_end(i)) && D->p[i - 1]->tbl)
        i = row_start(i - 1);
    return i;
}

/* Kopfzeilen der Tabelle von Zeile i: erster Absatz in *s, letzter in *e, Rueckgabe ihre Hoehe.
   0: keine, i gehoert selbst dazu, oder sie sind zu hoch bzw. ueber zwei Seiten verteilt */
static LONG hdr_rows(LONG i, LONG *s, LONG *e)
{
    LONG a = row_start(i), b, h;
    if (D->p[i]->tfl & TF_HEAD)
        return 0;
    while (a > 0 && D->p[a - 1]->tbl && D->p[a - 1]->row <= D->p[a]->row)
        a--;
    if (!(D->p[a]->tfl & TF_HEAD))
        return 0;
    for (b = row_end(a); b + 1 < i && D->p[b + 1]->tbl && (D->p[b + 1]->tfl & TF_HEAD); )
        b = row_end(b + 1);
    if (b >= i)
        return 0;
    h = D->p[b]->rtop + D->p[b]->rh - D->p[a]->rtop;
    if (h <= 0 || h > (pageh - tmargin - bmargin) / 2 || D->p[a]->rtop / pstride != D->p[b]->rtop / pstride)
        return 0;
    *s = a;
    *e = b;
    return h;
}
/* steht ueber Zeile i (erste der Seite) eine Wiederholung der Kopfzeilen? */
static LONG hdr_above(LONG i, LONG *s, LONG *e)
{
    Para *p = D->p[i];
    LONG h, at = p->rtop % pstride - tmargin;
    if (at <= 0 || i == 0 || !p->row || (p->tfl & TF_HEAD) || !D->p[i - 1]->tbl || !cell_first(i) ||
        D->p[i - 1]->row == p->row || D->p[i - 1]->rtop / pstride == p->rtop / pstride)
        return 0;
    h = hdr_rows(i, s, e);
    return h == at ? h : 0;
}

static LONG bottom(LONG pi);
static LONG lnfirst[FNP];              /* Zeilennummern: fortlaufende Nummer der ersten Zeile je Seite */
static void tops(LONG from)
{
    LONG i, l, y, pg = 0, s, ln = 0, lastpg = -1, onp = npages;
    int32_t cnt[LI_LEVELS];
    memset(cnt, 0, sizeof(cnt));
    num_lv = 99;
    while (from > 0 && keepnext(D->p[from - 1]))
        from--;
    from = vm_row(from);
    if (from > 0)
        ctx_set(from - 1);
    if (D->lnnum) {                     /* Zaehler aus dem letzten Absatz davor */
        for (s = from - 1; s >= 0 && (D->p[s]->tbl || !D->p[s]->lnl); s--)
            ;
        if (s >= 0) {
            ln = D->p[s]->lnum + D->p[s]->lnl;
            lastpg = D->p[s]->ly[D->p[s]->lnl - 1] / pstride;
        }
        fn_changed = TRUE;              /* Nummern darunter verschieben sich: alles neu zeichnen */
    }
    for (s = from; s > 0 && D->p[s - 1]->list; s--)
        ;
    for (; s < from; s++)
        para_count(D->p, s, cnt);
    if (from > 0)
        y = bottom(from - 1);
    else
        y = ctop_of(0);
    nnumdirty = 0;
    if (doc_fn_count()) {               /* Fussnoten der Seite vor from neu zusammenzaehlen */
        LONG pg0 = y / pstride, k, old[FNP];
        memcpy(old, fnh, sizeof(old));
        for (k = pg0 < 0 ? 0 : pg0; k < FNP; k++)
            fnh[k] = 0;
        for (k = from - 1; k >= 0 && pg0 >= 0 && pg0 < FNP; k--) {
            Para *q = D->p[k];
            if (!q->lnl || q->tbl)
                continue;
            if (q->ly[q->lnl - 1] / pstride < pg0)
                break;
            for (l = 0; l < q->lnl; l++)
                if (q->ly[l] / pstride == pg0)
                    fnh[pg0] += fn_line_h(q, l);
        }
        fn_old_save(old);
    }
    for (i = from; i < D->n; i++) {
        Para *p = D->p[i];
        BOOL forced = FALSE;
        if (!p->nl)
            layout(p);
        ctx_set(i);
        if (p->tbl) {                   /* ganze Tabellenzeile: Zellen nebeneinander */
            LONG e = row_end(i), k, rt, rb = 0, try, minh = nlh();
            BOOL own = row_vm(i, e);
            for (k = i; k <= e; k++) {
                Para *q = D->p[k];
                if (!q->nl)
                    layout(q);
                ctx_set(k);
                q->cs &= 3;
                q->lnum = ln;                   /* Tabellen zaehlen nicht mit */
                number(k, cnt);
                if (q->rht && view_tw(q->rht) > minh)
                    minh = view_tw(q->rht);
            }
            if (e + 1 < D->n && D->p[e + 1]->tbl && D->p[e + 1]->row == p->row + 1) {
                LONG e2 = row_end(e + 1), m;
                if (row_vm(e + 1, e2))
                    for (m = e + 1; m <= e2; m++)
                        if (D->p[m]->tfl & TF_VM)
                            for (k = i; k <= e; k++)
                                if (D->p[k]->cx == D->p[m]->cx)
                                    D->p[k]->cs |= 4;
            }
            pg = y / pstride;
            rt = y < ctop_of(pg) ? ctop_of(pg) : y;
            if (p->pbb && i > 0 && rt > ctop_of(pg)) {
                LONG a, b;
                rt = ctop_of(++pg);
                if (p->row)
                    rt += hdr_rows(i, &a, &b);
            }
            for (try = 0; try < 2; try++) {
                LONG cy = 0;
                rb = rt + minh;
                for (k = i; k <= e; k++) {
                    Para *q = D->p[k];
                    if (k == i || !same_cell(D->p[k - 1], q))   /* oben Rahmen nur in Zeile 0 und am Seitenanfang */
                        cy = rt + (q->row == 0 || rt == ctop_of(pg) ? hl : 0) + 1;
                    else
                        cy += before(q);
                    for (l = 0; l < q->lnl; l++) {
                        q->ly[l] = cy;
                        cy += q->lh[l];
                    }
                    q->top = q->ly[0];
                    cy += after(q);
                    q->vmh = cy + 1 + hl - rt;
                    if ((q->cs & 4) && !(q->tfl & TF_VM))
                        continue;               /* reicht in die Zeilen darunter */
                    if (own && (q->tfl & TF_VM)) {
                        LONG o;                 /* letzte Zeile des Verbunds: Rest seines Textes */
                        if (q->cs & 4)
                            continue;
                        o = cell_last(vm_origin(k));
                        cy = D->p[o]->rtop + D->p[o]->vmh - 1 - hl;
                    }
                    if (cy + 1 + hl > rb)
                        rb = cy + 1 + hl;               /* unterer Rahmen liegt in der Zeile */
                }
                /* passt nicht mehr auf die Seite: ganze Zeile auf die naechste */
                if (try || rb <= cbot_of(pg) || rt <= ctop_of(pg))
                    break;
                rt = ctop_of(++pg);
                if (p->row) {                   /* Platz fuer die wiederholten Kopfzeilen */
                    LONG a, b;
                    rt += hdr_rows(i, &a, &b);
                }
            }
            for (k = i; k <= e; k++) {
                D->p[k]->rtop = rt;
                D->p[k]->rh = rb - rt;
            }
            for (k = i; k <= e; k++) {          /* senkrecht mittig/unten */
                LONG o = own && (D->p[k]->tfl & TF_VM) ? vm_origin(k) : k, le = cell_last(o), d;
                if (cell_first(k) && (D->p[o]->tfl & (TF_CENTER | TF_BOTTOM)) && !(D->p[k]->cs & 4) &&
                    (d = rb - D->p[o]->rtop - D->p[le]->vmh) > 0) {
                    if (D->p[o]->tfl & TF_CENTER)
                        d /= 2;
                    for (; o <= le; o++) {
                        for (l = 0; l < D->p[o]->lnl; l++)
                            D->p[o]->ly[l] += d;
                        D->p[o]->top = D->p[o]->ly[0];
                    }
                }
            }
            y = rb;
            i = e;
            continue;
        }
        number(i, cnt);
        for (l = 0; l < p->lnl; l++) {
            LONG h = p->lh[l], yy, lf = doc_fn_count() ? fn_line_h(p, l) : 0;
            pg = y / pstride;
            if (y < ctop_of(pg))
                y = ctop_of(pg);
            yy = l == 0 && y != ctop_of(pg) ? y + before(p) : y;
            if ((yy + h > cbot_of(pg) - (lf ? fn_area(pg) + lf + (fn_area(pg) ? 0 : fn_sep()) : fn_area(pg)) ||
                 (l == 0 && p->pbb && i > 0) || forced) && yy > ctop_of(pg)) {
                if (l > 0 && !forced) {             /* keine einzelne Zeile oben oder unten (wie Word) */
                    LONG m = l == p->lnl - 1 ? l - 1 : l, k;
                    if (m == 1)
                        m = 0;
                    if (m < l && p->ly[m] > ctop_of(pg) && p->ly[m] / pstride == pg) {
                        for (k = m; lf + fn_area(pg) && k < l; k++)
                            if (pg < FNP)
                                fnh[pg] -= fn_line_h(p, k);
                        y = p->ly[m];
                        l = m - 1;
                        forced = TRUE;
                        continue;
                    }
                }
                forced = FALSE;
                pg++;
                yy = ctop_of(pg);
            } else if (l == 0 && (p->keep & KP_LINES) && !keepnext(p) && p->lnl > 1 && yy > ctop_of(pg)) {
                LONG hs = 0, k;                     /* Zeilen nicht trennen: ganz auf die naechste Seite */
                for (k = 0; k < p->lnl; k++)
                    hs += p->lh[k];
                if (yy + hs > cbot_of(pg) - fn_area(pg) && hs <= cbot_of(pg) - ctop_of(pg)) {
                    pg++;
                    yy = ctop_of(pg);
                }
            } else if (l == 0 && keepnext(p) && i + 1 < D->n && yy > ctop_of(pg)) {
                LONG hs = chain_h(i);
                if (yy + hs > cbot_of(pg) - fn_area(pg) && hs <= cbot_of(pg) - ctop_of(pg)) {
                    pg++;
                    yy = ctop_of(pg);
                }
            }
            p->ly[l] = yy;
            y = yy + h;
            if (lf && yy / pstride < FNP)
                fnh[yy / pstride] += lf;
            if (yy / pstride != lastpg) {           /* erste Zeile der Seite */
                lastpg = yy / pstride;
                if (lastpg < FNP)
                    lnfirst[lastpg] = ln + l;
            }
        }
        p->lnum = ln;
        ln += p->lnl;
        p->top = p->ly[0];
        y += after(p);
    }
    if (doc_fn_count())
        fn_old_cmp();
    y = D->p[D->n - 1]->tbl ? bottom(D->n - 1) : last_bottom(D->p[D->n - 1]);
    if (nen && doc_fn_count()) {        /* Endnoten hinter dem letzten Absatz, je Note ungeteilt */
        LONG k, oy = en_sepy, sep = fn_sep();
        y += sep;
        en_sepy = y - sep / 2;
        for (k = 0; k < nen; k++) {
            LONG h = fn_wrap(enord[k], 0, FALSE), epg = y / pstride;
            if (y < ctop_of(epg))
                y = ctop_of(epg);
            if (y + h > cbot_of(epg) - fn_area(epg) && y > ctop_of(epg))
                y = ctop_of(epg + 1);
            if (eny[k] != y)
                fn_changed = TRUE;          /* Endnoten verschoben: alles neu zeichnen */
            eny[k] = y;
            y += h;
        }
        if (oy != en_sepy)
            fn_changed = TRUE;
    } else
        en_sepy = -1;
    pg = (y - 1) / pstride;
    npages = pg + 1;
    if (npages != onp && ((D->hf[0] && strstr(D->hf[0], "{PAGES}")) || (D->hf[1] && strstr(D->hf[1], "{PAGES}"))))
        fn_changed = TRUE;              /* Seitenzahl gesamt steht auf jeder Seite */
    doc_h = npages * pstride;
}

static LONG bottom(LONG pi)
{
    Para *p = D->p[pi];
    if (p->tbl)
        return p->rtop + p->rh;
    return last_bottom(p) + after(p);
}

/* Beginn des Absatzbereichs (mit Abstand davor, ausser am Seitenanfang); Tabelle: Zeile */
static LONG ptop(Para *p)
{
    if (p->tbl)
        return p->rtop;
    return p->top % pstride == tmargin ? p->top : p->top - before(p);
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
typedef struct LG { LONG x0, sh, extra, rem, end; } LG;

static void line_geom(Para *p, LONG l, LG *g)
{
    LONG s = p->ls[l], e = p->ls[l + 1], i, ind = pind(p, l), x = ind, ns = 0, fr;
    BOOL hard = e > s && p->t[e - 1] == LBR;
    if (hard)
        e--;
    while (e > s && p->t[e - 1] == ' ')
        e--;
    for (i = s; i < e; i++) {
        x += adv(p, i, x);
        if (p->t[i] == ' ')
            ns++;
    }
    if (p->lhy && p->lhy[l] && e > s)   /* Platz fuer den Trennstrich */
        x += hy_w(p, e - 1);
    fr = pright(p) - x;
    g->x0 = ind;
    g->sh = g->extra = g->rem = 0;
    g->end = e;
    if (fr <= 0)
        return;
    switch (p->align) {
    case AL_CENTER: g->sh = fr / 2; break;
    case AL_RIGHT:  g->sh = fr; break;
    case AL_JUSTIFY:
        if (l < p->lnl - 1 && ns && !hard) {
            g->extra = fr / ns;
            g->rem = fr % ns;
        }
    }
    g->x0 += g->sh;
}

/* Breite von Zeichen i an x inkl. Blocksatz-Zusatz */
static inline LONG step(Para *p, LONG i, LONG x, LG *g, LONG *k)
{
    LONG w = adv(p, i, x - g->sh);
    if (p->t[i] == ' ' && i < g->end) {
        w += g->extra + (*k < g->rem);
        (*k)++;
    }
    return w;
}

/* x (1/64 px relativ zu textx) vor Zeichen off in Zeile l */
static LONG char_x(Para *p, LONG l, LONG off)
{
    LG g;
    LONG i, x, k = 0;
    line_geom(p, l, &g);
    x = g.x0;
    for (i = p->ls[l]; i < off && i < p->ls[l + 1]; i++)
        x += step(p, i, x, &g, &k);
    return x;
}

/* ---------- Zeichnen ---------- */
static LONG dy0 = 0x7FFFFFFF, dy1;

static void dirty(LONG y0, LONG y1)
{
    if (y0 < dy0) dy0 = y0;
    if (y1 > dy1) dy1 = y1;
}

/* waagrechte Zusatzgrenze beim Neuzeichnen eines Zeilenstuecks (sonst ganz) */
static LONG clx0 = 0, clx1 = 0x7FFFFFF;
static void page_clip(void)
{
    LONG x0 = pagex, x1 = pagex + pagew + 2;
    if (clx0 > x0) x0 = clx0;
    if (clx1 < x1) x1 = clx1;
    gfx_clip(x0, vtop, x1, vbot);
}

/* Kommentare als Sprechblasen rechts neben der Seite (nur RTG und wenn Platz ist).
   Neu gezeichnet, wenn sich Lage oder Inhalt der sichtbaren Anker aendern */
static ULONG bal_sig;
static LONG bal_x0, bal_x1;
static void bal_text(Font *f, LONG x, LONG *y, LONG w, const char *s, LONG col, LONG maxl)
{
    char line[256], word[256];
    LONG n = 0, k;
    line[0] = 0;
    while (*s && maxl > 0) {
        for (k = 0; s[k] && s[k] != ' ' && k < 200; k++)
            word[k] = s[k];
        word[k] = 0;
        s += k;
        while (*s == ' ')
            s++;
        if (n && (n + 1 + k >= (LONG)sizeof(line) || font_textw(f, line) + font_textw(f, " ") + font_textw(f, word) > w)) {
            font_text(f, x, *y, line, C_TEXT, -1);
            *y += f->lineh;
            maxl--;
            n = 0;
            line[0] = 0;
        }
        if (maxl <= 0)
            break;
        if (n)
            line[n++] = ' ';
        memcpy(line + n, word, k + 1);
        n += k;
    }
    if (n && maxl > 0) {
        font_text(f, x, *y, line, C_TEXT, -1);
        *y += f->lineh;
    }
}

static void draw_balloons(void)
{
    LONG x0 = pagex + pagew + 24, w = sbx - 12 - x0, i, l, j, lasty = vtop, pass;
    ULONG sig = 7;
    Fmt fm;
    Font *f, *fb;
    if (gfx_mode != GFX_RTG || printing || pdf_on || !doc_cm_count()) {
        bal_sig = 0;
        return;
    }
    if (w > 300)
        w = 300;
    memset(&fm, 0, sizeof(fm));
    fm.size = 9;
    f = view_font(ST_NORMAL, fmt_id(&fm));
    fm.flags = A_BOLD;
    fb = view_font(ST_NORMAL, fmt_id(&fm));
    for (pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            if (sig == bal_sig && x0 == bal_x0 && x0 + w == bal_x1)
                return;
            if (bal_x1 > bal_x0) {          /* alte Spalte loeschen */
                gfx_clip(bal_x0 - 21, vtop, bal_x1, vbot);
                gfx_fill(bal_x0 - 21, vtop, bal_x1 - bal_x0 + 21, vbot - vtop, C_CANVAS);
                gfx_flush(bal_x0 - 21, vtop, bal_x1 - bal_x0 + 21, vbot - vtop);
            }
            bal_sig = sig;
            bal_x0 = x0;
            bal_x1 = w >= 120 ? x0 + w : x0;
            if (w < 120)
                return;
            gfx_clip(x0 - 21, vtop, x0 + w, vbot);
        }
        for (i = 0; i < D->n; i++) {
            Para *p = D->p[i];
            for (l = 0; l < p->lnl; l++) {
                LONG ly = sy(p->ly[l]);
                if (ly + p->lh[l] < vtop || ly > vbot)
                    continue;
                for (j = p->ls[l]; j < p->ls[l + 1] && j < p->len; j++) {
                    int id;
                    LONG by, y, h;
                    if (!IS_CM(p->t[j]))
                        continue;
                    id = CM_ID(p->t[j]);
                    if (pass == 0) {
                        sig = sig * 31 + id * 977 + ly + (ULONG)doc_cm_text(id) + strlen(doc_cm_text(id));
                        continue;
                    }
                    /* Hoehe vorab: Text unsichtbar setzen geht nicht, also grob schaetzen */
                    by = ly > lasty ? ly : lasty;
                    y = by + 4;
                    gfx_fill(pagex + pagew + 3, ly + p->lh[l] / 2, by - ly > 0 ? 19 : x0 - pagex - pagew - 3, 1, cm_col());
                    if (by > ly) {                  /* Knick nach unten zur Blase */
                        gfx_fill(pagex + pagew + 21, ly + p->lh[l] / 2, 1, by + 8 - ly - p->lh[l] / 2, cm_col());
                        gfx_fill(pagex + pagew + 21, by + 8, x0 - pagex - pagew - 21, 1, cm_col());
                    }
                    h = 8 + fb->lineh;
                    {                               /* Hoehe: Zeilen zaehlen (ohne zu zeichnen) */
                        LONG ty = 0;
                        gfx_clip(0, 0, 0, 0);
                        bal_text(f, x0 + 8, &ty, w - 14, doc_cm_text(id), C_TEXT, 8);
                        gfx_clip(x0 - 21, vtop, x0 + w, vbot);
                        h += ty;
                    }
                    gfx_fill(x0, by, w, h, GFX_RGB(0xC8C8C8));
                    gfx_fill(x0 + 1, by + 1, w - 2, h - 2, C_PAPER);
                    gfx_fill(x0 + 1, by + 1, 3, h - 2, cm_col());
                    font_text(fb, x0 + 8, y, doc_cm_author(id)[0] ? doc_cm_author(id) : "?", C_TEXT, -1);
                    y += fb->lineh;
                    bal_text(f, x0 + 8, &y, w - 14, doc_cm_text(id), C_TEXT, 8);
                    lasty = by + h + 6;
                }
            }
        }
    }
    gfx_flush(x0 - 21, vtop, w + 21, vbot - vtop);
    page_clip();
}

void view_flush(void)
{
    if (dy0 < vtop) dy0 = vtop;
    if (dy1 > vbot) dy1 = vbot;
    if (dy1 > dy0) {
        page_clip();
        gfx_flush(pagex, dy0, pagew + 2, dy1 - dy0);
    }
    dy0 = 0x7FFFFFFF;
    dy1 = 0;
    if (doc_cm_count())
        draw_balloons();
}

/* Aufzaehlungszeichen bzw. Nummer vor der ersten Zeile */
static void draw_marker(LONG pi, LONG base)
{
    static const UWORD bul[5] = { 0x2022, 'o', 0, 0x2013, 0xBB };
    Para *p = D->p[pi];
    UWORD a0 = p->len ? p->a[0] : 0;
    Font *f = view_font(p->style, a0);
    LONG x = textx + (bullet_x(p) >> 6), col = scol(p->style, a0), mid = smid(p->style, a0), x64 = x << 6;
    char nb[64];
    const char *s = nb;
    if (p->list == LI_BULLET) {
        LONG d = f->px / 4 + 1, k = NF_KIND(p->nfmt);
        k = k >= 1 && k <= 5 ? k - 1 : p->level % 3;
        if (bul[k])
            font_char(f, x64, base, bul[k], col, mid);
        else
            gfx_fill(x + 1, base - f->ascent / 2 - d / 2 + 1, d, d, col);
        return;
    }
    doc_marker(D->p, pi, nb);
    while (*s)
        x64 += font_char(f, x64, base, (UBYTE)*s++, col, mid);
}

/* Papier: Seitenfarbe nur auf dem RTG-Bildschirm (Word druckt sie auch nicht) */
static LONG paper(void)
{
    return D->pagecolor && gfx_mode == GFX_RTG && !printing && !pdf_on ? GFX_RGB(D->pagecolor & 0xFFFFFF) : C_PAPER;
}

/* Rahmen/Schattierung: gleiche Nachbarn bilden einen Kasten (wie Word) */
static BOOL same_box(Para *p, Para *q)
{
    return q && !q->tbl && (q->bdr || q->shd) && q->bdr == p->bdr && q->shd == p->shd &&
           q->lind == p->lind && q->rind == p->rind;
}
#define BPAD view_tw(80)                /* Abstand Rahmen - Text (4 pt wie Word) */

/* Farbe einer Schattierung (ECS: Grau, sehr helle Toene bleiben Papier) */
static void draw_wmark(LONG pg, LONG y0, LONG y1);
static LONG shd_col(const Para *p)
{
    if (!p->shd)
        return paper();
    return gfx_mode == GFX_RTG || pdf_on || printing ? GFX_RGB(p->shd & 0xFFFFFF) :
           (p->shd & 0xFFFFFF) >= 0xE0E0E0 ? C_PAPER : C_CHROME;
}

static void draw_box(LONG pi, LONG l, LONG y, LONG lh)
{
    Para *p = D->p[pi], *pv = pi > 0 ? D->p[pi - 1] : NULL, *nx = pi + 1 < D->n ? D->p[pi + 1] : NULL;
    LONG li = p->list ? bullet_tw(p) : p->lind + (p->find < 0 ? p->find : 0);
    LONG x0 = textx + (tw64(li > 0 ? li : 0) >> 6) - BPAD, x1 = textx + (pright(p) >> 6) + BPAD;
    LONG lw = view_tw(10) > 1 ? view_tw(10) : 1, gy = y, y1 = y + lh;
    LONG c = C_TEXT;
    BOOL first = l == 0, last = l == p->lnl - 1;
    if (first && same_box(p, pv) && pv->lnl > 0) {      /* Luecke zum Vorgaenger fuellen */
        LONG py = sy(pv->ly[pv->lnl - 1] + pv->lh[pv->lnl - 1]);
        if (py < y && y - py < view_tw(1440))
            gy = py;
        dirty(gy, y);
    }
    if (p->shd)
        gfx_fill(x0, gy, x1 - x0, y1 - gy, shd_col(p));
    if ((p->bdr & BD_TOP) && first && !same_box(p, pv))
        gfx_fill(x0, y, x1 - x0, lw, c);
    if ((p->bdr & BD_BOTTOM) && last && !same_box(p, nx))
        gfx_fill(x0, y1 - lw, x1 - x0, lw, c);
    if (p->bdr & BD_LEFT)
        gfx_fill(x0, gy, lw, y1 - gy, c);
    if (p->bdr & BD_RIGHT)
        gfx_fill(x1 - lw, gy, lw, y1 - gy, c);
}

/* Aenderungen: Farbe je Autor wie Word */
static LONG rev_col(UWORD at)
{
    static const ULONG pal[8] = { 0xC00000, 0x2E75B6, 0x00A050, 0x7030A0, 0xC55A11, 0x0070C0, 0x806000, 0xD6006F };
    if (gfx_mode != GFX_RTG && !pdf_on && !printing)
        return C_ACCENT;
    return GFX_RGB(pal[(fmt_get(at)->rau + 7) & 7]);
}

/* x der Zeichen der gerade gezeichneten Zeile (spart char_x je Fehlerwort) */
#define LXS 400
static LONG lxs[LXS];
static LONG lx(Para *p, LONG l, LONG off)
{
    off -= p->ls[l];
    return off >= 0 && off < LXS && off <= p->ls[l + 1] - p->ls[l] ? lxs[off] : char_x(p, l, off + p->ls[l]);
}
static BOOL hdr_copy;                   /* draw_hdr: Kopfzeile als Wiederholung, ohne Schreibmarke */
static void draw_line(LONG pi, LONG l)
{
    Para *p = D->p[pi];
    LONG lh, y, base, i, x, k = 0, s0 = -1, s1 = -1;
    BOOL eol = FALSE;
    Pos a, b;
    LG g;
    if (l >= p->lnl || (p->tbl && (p->tfl & TF_VM)))
        return;
    lh = p->lh[l];
    y = sy(p->ly[l]);
    if (y >= vbot || y + lh <= vtop)
        return;
    page_clip();
    if (p->tbl) {                       /* nur das Zellinnere, Rahmen bleiben */
        LONG x0 = textx + view_tw(p->cx) + (printing || pdf_on ? hl : 1), x1 = textx + view_tw(p->cx + p->cw);
        gfx_fill(x0, y, x1 - x0, lh, shd_col(p));
    } else if (!printing && !pdf_on)    /* Druck/PDF: Seite ist schon weiss (und traegt das Wasserzeichen) */
        gfx_fill(textx - 4 - BPAD, y, textw + 8 + caretw + 2 * BPAD, lh, paper());
    if (D->wmark && !printing && !pdf_on) { /* Wasserzeichen hinter der Zeile wiederherstellen */
        draw_wmark(p->ly[l] / pstride, y, y + lh);
        page_clip();
    }
    if (D->lnnum && !p->tbl) {          /* Zeilennummer 1/4 Zoll links vom Text (Word: "Auto") */
        LONG pg = p->ly[l] / pstride, n = p->lnum + l + 1, x0 = textx - view_tw(720), dx;
        Font *nf = view_font(ST_NORMAL, 0);
        char nb[12], *q;
        if (D->lnnum == LN_PAGE && pg < FNP)
            n -= lnfirst[pg];
        if (x0 < pagex + 1)
            x0 = pagex + 1;
        if (textx - 4 - BPAD > x0)
            gfx_fill(x0, y, textx - 4 - BPAD - x0, lh, paper());
        sprintf(nb, "%ld", (long)n);
        dx = (textx - view_tw(360)) << 6;
        for (q = nb; *q; q++) {
            Glyph *g = font_glyph(nf, (UBYTE)*q);
            dx -= g ? g->adv : 0;
        }
        for (q = nb; *q; q++)
            dx += font_char(nf, dx, y + p->la[l], (UBYTE)*q, C_TEXT, -1);
    }
    if (!p->tbl && (p->bdr || p->shd))
        draw_box(pi, l, y, lh);
    {                                   /* Aenderungsstrich am linken Rand */
        LONG bx = textx - view_tw(300) - 2;
        if (bx > pagex && !printing && !pdf_on)
            gfx_fill(bx, y, 2, lh, paper());
        UWORD la_ = 0xFFFF;
        for (i = p->ls[l]; i < p->ls[l + 1]; i++)
            if (p->a[i] != la_ && fmt_get(la_ = p->a[i])->rev) {
                if (bx > pagex)
                    gfx_fill(bx, y, hl > 1 ? hl : 1, lh, C_TEXT);
                break;
            }
    }
    dirty(y, y + lh);
    base = y + p->la[l];
    if (p->lex > 0 || (p->lsp && p->lsp < 100)) {   /* enger als die Schrift: nichts in die Nachbarzeile */
        LONG x0 = pagex > clx0 ? pagex : clx0, x1 = pagex + pagew + 2 < clx1 ? pagex + pagew + 2 : clx1;
        gfx_clip(x0, y > vtop ? y : vtop, x1, y + lh < vbot ? y + lh : vbot);
    }
    if (!printing && doc_has_sel(D)) {
        doc_sel(D, &a, &b);
        if (pi >= a.p && pi <= b.p) {
            s0 = pi == a.p ? a.o : 0;
            s1 = pi == b.p ? b.o : p->len;
            eol = pi < b.p && l == p->lnl - 1;
        }
    }
    line_geom(p, l, &g);
    /* 0. Textmarker (ECS: Grau) */
    {
        UWORD la_ = 0xFFFF;
        BOOL any = FALSE;
        for (i = p->ls[l]; i < p->ls[l + 1] && !any; i++)
            if (p->a[i] != la_ && fmt_get(la_ = p->a[i])->hilite)
                any = TRUE;
        x = g.x0;
        i = any ? p->ls[l] : p->ls[l + 1];
    }
    for (k = 0; i < p->ls[l + 1]; i++) {
        LONG w = step(p, i, x, &g, &k), h = fmt_get(p->a[i])->hilite;
        if (h && !(i >= s0 && i < s1) && (i < g.end || p->t[i] != ' '))
            gfx_fill(textx + (x >> 6), y, ((x + w) >> 6) - (x >> 6), lh,
                     gfx_mode == GFX_RTG ? GFX_RGB(hl_rgb[h]) : C_CHROME);
        x += w;
    }
    /* 1. Auswahl-Hintergrund */
    if (s1 > s0 || eol) {
        x = g.x0;
        for (i = p->ls[l], k = 0; i < p->ls[l + 1]; i++) {
            LONG w = step(p, i, x, &g, &k);
            if (i >= s0 && i < s1)
                gfx_fill(textx + (x >> 6), y, ((x + w) >> 6) - (x >> 6), lh, C_SELBG);
            x += w;
        }
        if (eol)
            gfx_fill(textx + (x >> 6), y, nlh() / 3 + 2, lh, C_SELBG);
    }
    /* 2. Listenzeichen */
    if (l == 0 && p->list)
        draw_marker(pi, base);
    /* 3. Text, Unter-/Durchstreichung */
    x = g.x0;
    {
    /* Formatwerte je Formatlauf, nicht je Zeichen (68030) */
    LONG r_a = -1, r_fl = 0, r_fx = 0, r_col = 0, r_bs = 0, r_mid = 0;
    const Fmt *r_fm = NULL;
    Font *r_f = NULL;
    for (i = p->ls[l], k = 0; i < p->ls[l + 1]; i++) {
        UWORD at = p->a[i];
        BOOL sel = i >= s0 && i < s1;
        if (i - p->ls[l] < LXS)
            lxs[i - p->ls[l]] = x;      /* fuer Wellenlinie und Schreibmarke */
        LONG w = step(p, i, x, &g, &k), fl, fx, col, bs, mid, ld = tab_ld;
        Font *f;
        if (at != r_a) {
            r_a = at;
            r_fm = fmt_get(at);
            r_fl = r_fm->flags;
            r_fx = r_fm->fx;
            r_f = r_fx & FX_SMALL ? NULL : cfont(p, i);
            r_col = r_fm->rev ? rev_col(at) : scol(p->style, at);
            r_bs = base + vshift(p->style, at);
            r_mid = r_fm->hilite ? -1 : smid(p->style, at);
        }
        fl = r_fl;
        fx = r_fx;
        f = r_f ? r_f : cfont(p, i);
        col = sel ? C_SELTEXT : r_col;
        bs = r_bs;
        mid = sel ? -1 : r_mid;
        if (IS_IMG(p->t[i])) {
            Img *im = doc_img(IMG_ID(p->t[i]));
            LONG iw = im ? view_tw(im->w) : 0, ih = im ? view_tw(im->h) : 0;
            LONG ix = textx + (x >> 6), iy = base - ih;
            const ULONG *px = !pdf_on && iy < vbot && iy + ih > vtop ? img_px(IMG_ID(p->t[i]), iw, ih) : NULL;
            if (pdf_on)
                pdf_image(IMG_ID(p->t[i]), ix, iy, iw, ih);
            else if (px)
                gfx_image(ix, iy, iw, ih, px);
            else if (iw > 0 && ih > 0) {    /* Platzhalter */
                gfx_fill(ix, iy, iw, 1, C_UIDIM);
                gfx_fill(ix, iy + ih - 1, iw, 1, C_UIDIM);
                gfx_fill(ix, iy, 1, ih, C_UIDIM);
                gfx_fill(ix + iw - 1, iy, 1, ih, C_UIDIM);
            }
            if (sel) {                      /* ausgewaehlt: Rahmen */
                gfx_fill(ix, iy, iw, 2, C_ACCENT);
                gfx_fill(ix, iy + ih - 2, iw, 2, C_ACCENT);
                gfx_fill(ix, iy, 2, ih, C_ACCENT);
                gfx_fill(ix + iw - 2, iy, 2, ih, C_ACCENT);
            }
            x += w;
            continue;
        }
        if (p->t[i] == LBR) {           /* Zeilenumbruch: Haken bei Formatierungszeichen */
            if (view_show_marks && !printing && !pdf_on) {
                LONG bx = textx + (x >> 6) + 1, bw = f->px / 2, by = base - f->ascent / 3;
                gfx_fill(bx, by, bw, hl, C_UIDIM);
                gfx_fill(bx + bw - 1, by - f->ascent / 3, 1, f->ascent / 3, C_UIDIM);
                gfx_fill(bx + 1, by - hl, 1, 3 * hl, C_UIDIM);
                gfx_fill(bx + 2, by - 2 * hl, 1, 5 * hl, C_UIDIM);
            }
            continue;
        }
        if (p->t[i] == '\t' && ld != TL_NONE) {     /* Fuellzeichen bis zum Tabstopp */
            UWORD lc = ld == TL_DASH ? '-' : '.';
            Glyph *dg = font_glyph(f, lc);
            LONG st = dg && dg->adv > 0 ? dg->adv * 2 : 256, dx;
            if (ld == TL_LINE)
                gfx_fill(textx + (x >> 6), base + 1, ((x + w) >> 6) - (x >> 6), hl, col);
            else
                for (dx = (x / st + 1) * st; dx + st <= x + w; dx += st)
                    font_char(f, (textx << 6) + dx, bs, lc, col, mid);
        }
        if (p->t[i] == 0xA0 && view_show_marks && !printing) {     /* geschuetztes Leerzeichen: ° */
            Glyph *mg = font_glyph(f, 0xB0);
            font_char(f, (textx << 6) + x + (mg ? (w - mg->adv) / 2 : 0), base, 0xB0, C_UIDIM, -1);
        } else if (IS_BM(p->t[i])) {      /* Textmarke: graue I-Marke bei Formatierungszeichen */
            if (view_show_marks && !printing && !pdf_on) {
                LONG bx = textx + (x >> 6);
                gfx_fill(bx, base - f->ascent, 1, f->ascent + 2, C_UIDIM);
                gfx_fill(bx - 1, base - f->ascent, 3, 1, C_UIDIM);
                gfx_fill(bx - 1, base + 1, 3, 1, C_UIDIM);
            }
        } else if (IS_CM(p->t[i])) {      /* Kommentaranker: Faehnchen ueber der Grundlinie */
            if (!printing && !pdf_on) {
                LONG cx = textx + (x >> 6) + 1, ch = f->ascent * 2 / 3, cw = cm_w(f) - 2;
                gfx_fill(cx, base - f->ascent, 2, f->ascent, cm_col());
                gfx_fill(cx, base - f->ascent, cw, ch / 2 + 1, cm_col());
            }
        } else if (IS_NOTE(p->t[i])) {    /* Fuss-/Endnotenverweis: hochgestellte Nummer */
            char nb[24], *q;
            LONG dx = (textx << 6) + x;
            UWORD sa = sup_attr(at);
            Font *sf = view_font(p->style, sa);
            fn_label(NOTE_ID(p->t[i]), nb);
            for (q = nb; *q; q++)
                dx += font_char(sf, dx, base + vshift(p->style, sa), (UBYTE)*q, col, mid);
        } else if (p->t[i] != '\t' && p->t[i] != ' ')
            font_char(f, (textx << 6) + x, bs, dch(p, i), col, mid);
        else if (view_show_marks && !printing) {   /* Leerzeichen als Punkt, Tab als Pfeil */
            UWORD mc = p->t[i] == ' ' ? 0xB7 : 0x2192;
            Glyph *mg = font_glyph(f, mc);
            LONG mx = p->t[i] == ' ' && mg ? x + (w - mg->adv) / 2 : x;
            font_char(f, (textx << 6) + mx, base, mc, C_UIDIM, -1);
        }
        if (pdf_on && r_fm->link)
            pdf_link(textx + (x >> 6), base - f->ascent, ((x + w) >> 6) - (x >> 6), f->lineh, r_fm->link);
        if (r_fm->rev == REV_INS && !(fl & A_UNDER))
            fl |= A_UNDER;                  /* eingefuegt: unterstrichen */
        else if (r_fm->rev == REV_DEL)
            fl |= A_STRIKE, fx &= ~FX_DSTRIKE;  /* geloescht: durchgestrichen */
        if ((fl & (A_UNDER | A_STRIKE)) || (fx & (FX_DUNDER | FX_DSTRIKE))) {
            LONG x0 = textx + (x >> 6), ww = ((x + w) >> 6) - (x >> 6);
            LONG uy = base + (f->lineh - f->ascent > 4 ? 2 : 1), sy = base - f->ascent * 3 / 10;
            if (small_ch(p, i)) {           /* Linien in Hoehe/Staerke der normalen Schrift */
                Font *nf = view_font(p->style, at);
                sy = base - nf->ascent * 3 / 10;
            }
            if ((fl & A_UNDER) || (fx & FX_DUNDER))
                gfx_fill(x0, uy, ww, hl, col);
            if (fx & FX_DUNDER)
                gfx_fill(x0, uy + hl + 1, ww, hl, col);
            if ((fl & A_STRIKE) && !(fx & FX_DSTRIKE))
                gfx_fill(x0, sy, ww, hl, col);
            if (fx & FX_DSTRIKE) {
                gfx_fill(x0, sy - hl, ww, hl, col);
                gfx_fill(x0, sy + hl, ww, hl, col);
            }
        }
        x += w;
    }
    }
    if (p->ls[l + 1] - p->ls[l] < LXS)
        lxs[p->ls[l + 1] - p->ls[l]] = x;
    if (p->lhy && p->lhy[l] && p->ls[l + 1] > p->ls[l]) {  /* Trennstrich am Zeilenende */
        LONG li = p->ls[l + 1] - 1;
        UWORD at = p->a[li];
        BOOL sel = li >= s0 && li < s1;
        font_char(cfont(p, li), (textx << 6) + x, base + vshift(p->style, at), '-',
                  sel ? C_SELTEXT : scol(p->style, at), sel || fmt_get(at)->hilite ? -1 : smid(p->style, at));
    }
    /* Rechtschreibfehler: Wellenlinie (nicht unter dem Wort, das gerade getippt wird) */
    if (proof_show && !printing) {
        LONG k2, ls0 = p->ls[l], ls1 = p->ls[l + 1];
        proof_para(p);
        for (k2 = 0; k2 + 1 < p->nsp; k2 += 2) {
            LONG s = p->sp[k2], e = p->sp[k2 + 1], x0, x1, px, wy = base + (hl > 1 ? 3 : 2);
            LONG wc = gfx_mode == GFX_RTG ? GFX_RGB(0xE81123) : C_ACCENT;
            if (wy + 2 * hl > y + lh)
                wy = y + lh - 2 * hl;
            if (e <= ls0 || s >= ls1)
                continue;
            if (pi == D->caret.p && !doc_has_sel(D) && D->caret.o >= s && D->caret.o <= e)
                continue;
            x0 = textx + (lx(p, l, s > ls0 ? s : ls0) >> 6);
            x1 = textx + (lx(p, l, e < ls1 ? e : ls1) >> 6);
            for (px = x0; px < x1; px += 2)     /* Zickzack, 2 Pixel je Schritt */
                gfx_fill(px, wy + ((px - x0) >> 1 & 1) * hl, px + 2 <= x1 ? 2 : 1, hl, wc);
        }
    }
    page_clip();
    /* Absatzmarke am Ende der letzten Zeile */
    if (view_show_marks && !printing && l == p->lnl - 1) {
        UWORD al = p->len ? p->a[p->len - 1] : 0;
        font_char(view_font(p->style, al), (textx << 6) + x, base, 0xB6, C_UIDIM, -1);
    }
    /* 4. Schreibmarke */
    if (!printing && !hdr_copy && !doc_has_sel(D) && pi == D->caret.p && line_of(p, D->caret.o) == l)
        gfx_fill(textx + ((lx(p, l, D->caret.o) + 32) >> 6), y, caretw, lh, C_TEXT);
}

static LONG find_para(LONG cy)
{
    LONG lo = 0, hi = D->n - 1;
    while (lo < hi) {
        LONG m = (lo + hi + 1) >> 1;
        if (ptop(D->p[m]) <= cy)
            lo = m;
        else
            hi = m - 1;
    }
    return lo;
}

/* Wasserzeichen: waagerecht, halbe Seitenbreite, auf den Satzspiegel zentriert, hellgrau;
   zeichnet nur den Streifen y0..y1 (Bildschirm) */
static void draw_wmark(LONG pg, LONG y0, LONG y1)
{
    static LONG msz = -1, mw;
    static char mtext[208];
    Fmt f;
    Font *fo;
    LONG sz, top, cy, col, w;
    if (!D->wmark || pg < 0 || pg >= npages)
        return;
    memset(&f, 0, sizeof(f));
    if (msz < 0 || strcmp(mtext, D->wmark) || mw != pagew) {   /* Groesse nur bei Aenderung neu */
        f.size = 20;
        w = font_textw(view_font(ST_NORMAL, fmt_id(&f)), D->wmark);
        sz = w > 0 ? 20 * view_tw(D->pg_w / 2) / w : 20;
        /* Groesse in Punkt: view_font skaliert mit dem Zoom, also auf 100 % zurueckrechnen */
        msz = sz < 8 ? 8 : sz > 250 ? 250 : sz;
        strncpy(mtext, D->wmark, sizeof(mtext) - 1);
        mtext[sizeof(mtext) - 1] = 0;
        mw = pagew;
    }
    f.size = (uint8_t)msz;
    fo = view_font(ST_NORMAL, fmt_id(&f));
    cy = sy(pg * pstride) + view_tw(D->m_t + (D->pg_h - D->m_t - D->m_b) / 2);
    top = cy - fo->lineh / 2;
    if (top >= y1 || top + fo->lineh <= y0)
        return;
    col = gfx_mode == GFX_RTG || printing || pdf_on ? GFX_RGB(0xE4E4E4) : C_CHROME;
    if (pdf_on && view_pt_px(msz) > fo->px && fo->px > 0) {
        /* PDF: Schrift ist auf 250 px begrenzt; Vektortext einfach groesser setzen */
        LONG want = view_pt_px(msz), x64;
        const char *s = D->wmark;
        pdf_tscale = want * 256 / fo->px;
        x64 = (textx << 6) + ((textw << 6) - (font_textw(fo, D->wmark) << 6) * pdf_tscale / 256) / 2;
        top = cy - fo->lineh * pdf_tscale / 512;
        while (*s)
            x64 += font_char(fo, x64, top + fo->ascent * pdf_tscale / 256, utf8_next(&s), col, -1) * pdf_tscale / 256;
        pdf_tscale = 256;
        return;
    }
    gfx_clip(pagex, y0, pagex + pagew, y1);
    font_text(fo, textx + (textw - font_textw(fo, D->wmark)) / 2, top, D->wmark, col, -1);
}

/* Fussnoten am Fuss der Seite pg: Trennlinie, dann die Noten in Verweisreihenfolge */
static void draw_fns(LONG pg)
{
    LONG y = cbot_of(pg) - fn_area(pg), i, l, j, sep = fn_sep();
    gfx_fill(textx, sy(y) + sep / 2, textw / 3, hl, C_TEXT);
    y += sep;
    for (i = find_para(ctop_of(pg)); i < D->n; i++) {
        Para *p = D->p[i];
        if (p->tbl || !p->lnl)
            continue;
        if (p->ly[0] / pstride > pg)
            break;
        for (l = 0; l < p->lnl; l++) {
            if (p->ly[l] / pstride != pg)
                continue;
            for (j = p->ls[l]; j < p->ls[l + 1]; j++)
                if (IS_FN(p->t[j]))
                    y += fn_wrap(FN_ID(p->t[j]), sy(y), TRUE);
        }
    }
}

/* Endnoten auf Seite pg (Trennlinie vor der ersten) */
static void draw_ens(LONG pg)
{
    LONG k;
    if (en_sepy / pstride == pg)
        gfx_fill(textx, sy(en_sepy), textw / 3, hl, C_TEXT);
    for (k = 0; k < nen; k++)
        if (eny[k] / pstride == pg)
            fn_wrap(enord[k], sy(eny[k]), TRUE);
}

/* Seiten (Papier, Schatten, Seitenzahl) im Bildschirmbereich y0..y1 */
static void draw_hf(int which, LONG pg, LONG fy, LONG y0, LONG y1);
static void draw_pages(LONG y0, LONG y1)
{
    LONG pg, rtg = gfx_mode == GFX_RTG;
    gfx_clip(pagex, y0, pagex + pagew + 2, y1);
    if (!pdf_on)                        /* PDF: weisses Papier wird nicht gemalt, also auch kein Grau */
        gfx_fill(pagex, y0, pagew + 2, y1 - y0, C_CANVAS);
    for (pg = (y0 - sy(0)) / pstride - 1; pg <= (y1 - sy(0)) / pstride; pg++) {
        LONG t = sy(pg * pstride);
        if (pg < 0 || pg >= npages || t >= y1 || t + pageh + 2 <= y0)
            continue;
        gfx_fill(pagex, t, pagew, pageh, paper());
        if (D->wmark) {
            draw_wmark(pg, t > y0 ? t : y0, t + pageh < y1 ? t + pageh : y1);
            gfx_clip(pagex, y0, pagex + pagew + 2, y1);
        }
        if (D->pgborder) {              /* Seitenrahmen 24 pt vom Blattrand */
            LONG o = view_tw(480), lw = view_tw(10) > 1 ? view_tw(10) : 1;
            gfx_fill(pagex + o, t + o, pagew - 2 * o, lw, C_TEXT);
            gfx_fill(pagex + o, t + pageh - o - lw, pagew - 2 * o, lw, C_TEXT);
            gfx_fill(pagex + o, t + o, lw, pageh - 2 * o, C_TEXT);
            gfx_fill(pagex + pagew - o - lw, t + o, lw, pageh - 2 * o, C_TEXT);
        }
        if (rtg && !printing) {
            gfx_fill(pagex + pagew, t + 3, 2, pageh, C_SHADOW);
            gfx_fill(pagex + 3, t + pageh, pagew - 1, 2, C_SHADOW);
        }
        if (fn_area(pg))
            draw_fns(pg);
        if (nen && en_sepy >= 0)
            draw_ens(pg);
        draw_hf(0, pg, t + tmargin / 2 - view_font(ST_NORMAL, 0)->lineh / 2, y0, y1);
        draw_hf(1, pg, t + pageh - bmargin / 2 - view_font(ST_NORMAL, 0)->lineh / 2, y0, y1);
    }
}

/* Kopf- (which 0) bzw. Fusszeile (1) einer Seite: drei Spalten wie Words
   Vorlage "Leer (drei Spalten)"; die Seitenzahl steht in der Fusszeile in der
   Mitte bzw. rechts, wenn die Mitte belegt ist */
static void draw_hf(int which, LONG pg, LONG fy, LONG y0, LONG y1)
{
    Font *f = view_font(ST_NORMAL, 0);
    char col[3][400], raw[120];
    LONG i, c = printing ? C_TEXT : C_UIDIM;
    BOOL tok = (D->hf[0] && strstr(D->hf[0], "{PAGE}")) || (D->hf[1] && strstr(D->hf[1], "{PAGE}"));
    if (fy >= y1 || fy + f->lineh <= y0 || (pg == 0 && D->titlepg))
        return;
    for (i = 0; i < 3; i++) {           /* {PAGE} -> Seitenzahl (bzw. nichts, wenn aus) */
        char *o = col[i], *q;
        const char *s = raw;
        hf_col(D->hf[which], i, raw, sizeof(raw));
        while ((q = strstr(s, "{PAGE"))) {
            if (!strncmp(q, "{PAGE}", 6) || !strncmp(q, "{PAGES}", 7)) {
                memcpy(o, s, q - s);
                o += q - s;
                if (q[5] == 'S')
                    sprintf(o, "%ld", (long)npages), o += strlen(o);
                else if (D->pagenum)
                    doc_page_str(D, pg + 1, o), o += strlen(o);
                s = q + (q[5] == 'S' ? 7 : 6);
            } else {
                memcpy(o, s, q + 5 - s);
                o += q + 5 - s;
                s = q + 5;
            }
        }
        strcpy(o, s);
    }
    if (which == 1 && D->pagenum && !tok) {
        i = !col[1][0] ? 1 : 2;
        if (col[i][0])
            strcat(col[i], "  ");
        doc_page_str(D, pg + 1, col[i] + strlen(col[i]));
    }
    if (col[0][0])
        font_text(f, textx, fy, col[0], c, C_CHROME);
    if (col[1][0])
        font_text(f, textx + (textw - font_textw(f, col[1])) / 2, fy, col[1], c, C_CHROME);
    if (col[2][0])
        font_text(f, textx + textw - font_textw(f, col[2]), fy, col[2], c, C_CHROME);
}

/* Rahmen einer Tabellenzelle (Raster wie Words "Tabellenraster") */
static void draw_cell(LONG i, LONG y0, LONG y1)
{
    Para *p = D->p[i];
    LONG x0 = textx + view_tw(p->cx), x1 = textx + view_tw(p->cx + p->cw), k;
    LONG t = sy(p->rtop), b = sy(p->rtop + p->rh), col = printing ? C_TEXT : C_UIDIM;
    LONG vw = printing || pdf_on ? hl : 1;      /* Druck/PDF: senkrecht so dick wie waagerecht */
    BOOL vm = (p->tfl & TF_VM) != 0, ptp = p->row == 0 || p->rtop % pstride == tmargin;
    gfx_clip(pagex, y0 > vtop || printing ? y0 : vtop, pagex + pagew + 2, y1);
    if (p->shd)                         /* Zellschattierung: ganze Zelle, bei Verbund alle Zeilen */
        gfx_fill(x0 + vw, vm ? t - hl : t, x1 - x0 - vw, vm ? b - t + hl : b - t, shd_col(D->p[vm_origin(i)]));
    for (k = 0; k < 4; k++) {           /* unsichtbare Linien: blass, wenn Formatierungszeichen an sind */
        static const UBYTE bit[4] = { BD_TOP, BD_BOTTOM, BD_LEFT, BD_RIGHT };
        LONG c = col;
        if ((k == 0 && vm) || (k == 1 && (p->cs & 4)))
            continue;
        if (p->bdr & bit[k]) {
            if (!view_show_marks || printing || pdf_on)
                continue;
            c = C_CHROME;
            if (k == 0 && p->row > 0)
                continue;
        }
        if (k == 0) gfx_fill(x0, ptp ? t : t - hl, x1 - x0 + vw, hl, c);
        else if (k == 1) gfx_fill(x0, b - hl, x1 - x0 + vw, hl, c);
        else gfx_fill(k == 2 ? x0 : x1, t, vw, b - t, c);
    }
}

/* Kopfzeilen (Absaetze s..e) um d verschoben noch einmal zeichnen */
static void draw_hdr(LONG s, LONG e, LONG d, LONG y0, LONG y1)
{
    LONG i, l;
    hdr_copy = TRUE;
    for (i = s; i <= e; i++) {
        Para *p = D->p[i];
        p->rtop += d;
        for (l = 0; l < p->lnl; l++)
            p->ly[l] += d;
    }
    for (i = s; i <= e; i++) {
        Para *p = D->p[i];
        if (cell_first(i))
            draw_cell(i, y0, y1);
        for (l = 0; l < p->lnl; l++)
            if (sy(p->ly[l]) + p->lh[l] > y0 && sy(p->ly[l]) < y1)
                draw_line(i, l);
    }
    for (i = s; i <= e; i++) {
        Para *p = D->p[i];
        p->rtop -= d;
        for (l = 0; l < p->lnl; l++)
            p->ly[l] -= d;
    }
    hdr_copy = FALSE;
}

/* Bildschirmbereich y0..y1 der Seitenspalte komplett neu */
static void draw_area(LONG y0, LONG y1)
{
    LONG i, l;
    if (y0 < vtop) y0 = vtop;
    if (y1 > vbot) y1 = vbot;
    if (y0 >= y1)
        return;
    draw_pages(y0, y1);
    dirty(y0, y1);
    for (i = vm_row(find_para(y0 - sy(0))); i < D->n; i++) {
        Para *p = D->p[i];
        if (p->tbl) {
            LONG s, e, h = hdr_above(i, &s, &e);
            if (h && sy(p->rtop - h) < y1 && sy(p->rtop) > y0)
                draw_hdr(s, e, p->rtop - h - D->p[s]->rtop, y0, y1);
        }
        if (sy(p->tbl ? p->rtop : p->ly[0]) >= y1)
            break;
        if (p->tbl && cell_first(i) && sy(p->rtop) < y1 && sy(p->rtop + p->rh) > y0)
            draw_cell(i, y0, y1);
        for (l = 0; l < p->lnl; l++) {
            LONG ly = sy(p->ly[l]);
            if (ly + p->lh[l] > y0 && ly < y1)
                draw_line(i, l);
        }
    }
}

static LONG total_h(void) { return gap + doc_h; }

void view_draw_scrollbar(void)
{
    LONG vh = vbot - vtop, total = total_h(), th, ty;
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
    view_geom();
    if (doc_fn_count() && fn_renumber())
        for (i = 0; i < D->n; i++)
            D->p[i]->nl = 0;
    maxlh = 0;
    for (i = 0; i < D->n; i++)
        if (!D->p[i]->nl)
            layout(D->p[i]);
    tops(0);
    if (scrolly > total_h() - (vbot - vtop))
        scrolly = total_h() - (vbot - vtop) > 0 ? total_h() - (vbot - vtop) : 0;
    draw_area(vtop, vbot);
    fn_changed = FALSE;
    bal_sig = 0;                        /* Sprechblasen neu (Flaeche wurde evtl. uebermalt) */
    view_flush();
    view_draw_scrollbar();
}

void view_redraw(LONG y0, LONG y1)
{
    draw_area(y0, y1);
    view_flush();
}

void view_page(LONG *cur, LONG *tot)
{
    Para *p = D->p[D->caret.p];
    *cur = p->nl ? p->ly[line_of(p, D->caret.o)] / pstride + 1 : 1;
    *tot = npages;
}

/* ---------- Scrollen ---------- */
static LONG max_scroll(void)
{
    LONG m = total_h() - (vbot - vtop);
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
        gfx_scroll(pagex, vtop, pagew + 2, vh, -d);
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
    LONG l = line_of(p, D->caret.o), lh = p->lh[l];
    LONG y0 = sy(p->ly[l]), y1 = y0 + lh;
    if (y0 < vtop)
        view_scroll_by(y0 - vtop - lh);
    else if (y1 > vbot)
        view_scroll_by(y1 - vbot + lh);
}

/* ---------- Aenderungen ---------- */
/* Inhalt unterhalb von oldb nach newb (Leinwand-y) verschieben.
 * Seiten bleiben stehen: nur der Textbereich der Seite wird verschoben,
 * was ueber das Seitenende rutscht (oder nachrueckt), wird neu gezeichnet. */
static void shift_below(LONG oldb, LONG newb)
{
    LONG d = newb - oldb, ad = d > 0 ? d : -d, pg, r0, r1, rd;
    if (!d)
        return;
    pg = (newb - 1) / pstride;
    r0 = sy(d > 0 ? oldb : newb);
    if ((oldb - 1) / pstride != pg || r0 < vtop) {
        draw_area(sy(d > 0 ? oldb : newb), vbot);
        return;
    }
    r1 = sy(cbot_of(pg));
    if (r1 > vbot) r1 = vbot;
    if (r1 - r0 > ad) {
        page_clip();
        gfx_scroll(pagex, r0, pagew + 2, r1 - r0, d);
    }
    rd = sy(cbot_of(pg)) - ad - maxlh - nlh();
    if (d < 0 && r1 + d < rd)
        rd = r1 + d;
    if (rd < r0)
        rd = r0;
    draw_area(rd, vbot);
}

/* Zeile l nur zwischen den Bildschirm-x x0..x1 neu zeichnen (68030: Glyphen sind teuer) */
static void draw_line_part(LONG pi, LONG l, LONG x0, LONG x1)
{
    clx0 = x0;
    clx1 = x1;
    draw_line(pi, l);
    clx0 = 0;
    clx1 = 0x7FFFFFF;
    page_clip();
}

/* Schreibmarke an c loeschen oder zeichnen: nur ein schmaler Streifen,
   dazu ein Fehlerwort, dessen Wellenlinie von der Marke abhaengt */
static void redraw_caret(Pos c)
{
    Para *p;
    LONG l, s, e, k;
    if (c.p < 0 || c.p >= D->n)
        return;
    p = D->p[c.p];
    if (!p->nl)
        return;
    if (c.o > p->len)
        c.o = p->len;
    l = line_of(p, c.o);
    s = e = c.o;
    /* Fehlerwort an der Marke: dessen Wellenlinie haengt an der Marke */
    for (k = 0; k + 1 < p->nsp; k += 2)
        if (c.o >= p->sp[k] && c.o <= p->sp[k + 1]) {
            if (p->sp[k] < s) s = p->sp[k];
            if (p->sp[k + 1] > e) e = p->sp[k + 1];
        }

    if (p->tbl || s < p->ls[l] || e > p->ls[l + 1]) {
        draw_line(c.p, l);
        return;
    }
    draw_line_part(c.p, l, textx + (char_x(p, l, s) >> 6) - 1,
                   textx + ((char_x(p, l, e) + 32) >> 6) + caretw + 1);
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
        if (sy(p->tbl ? p->rtop : p->ly[0]) >= vbot)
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
        redraw_caret(oc);
        redraw_caret(D->caret);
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
static WORD olh[512];
static LONG oly[512];

static void redraw_numbers(void)
{
    LONG i;
    for (i = 0; i < nnumdirty; i++)
        if (numdirty[i] < D->n)
            draw_line(numdirty[i], 0);
    nnumdirty = 0;
}

/* Aenderung in oder an einer Tabelle? */
static BOOL tbl_near(const Change *c)
{
    LONG i;
    for (i = c->p0 - 1; i <= c->p0 + c->n_new; i++)
        if (i >= 0 && i < D->n && D->p[i]->tbl)
            return TRUE;
    return FALSE;
}

/* Tabelle: ab der (neuen) Zeile von p0 alles neu setzen und zeichnen */
static void tbl_changed(const Change *c, LONG oldtop)
{
    LONG i, p0 = c->p0 < D->n ? c->p0 : D->n - 1, y;
    for (i = c->p0; i < c->p0 + c->n_new && i < D->n; i++)
        layout(D->p[i]);
    tops(p0);
    p0 = row_start(p0);
    y = p0 > 0 ? bottom(p0 - 1) : 0;
    if (ptop(D->p[p0]) < y)
        y = ptop(D->p[p0]);
    if (oldtop < y)
        y = oldtop;
    draw_area(sy(y), vbot);
    redraw_numbers();
}

void view_changed(Pos oc, Pos oa)
{
    Change c = D->chg;
    LONG oldb, i, l;
    BOOL tb = tbl_near(&c);
    /* Absaetze ab p0 sind neu (ohne Lage): die Zeile davor ist unveraendert */
    LONG otop = c.p0 > 0 && c.p0 - 1 < D->n ? ptop(D->p[row_start(c.p0 - 1)]) : 0;
    LONG kp = c.p0 > 0 && c.p0 <= D->n && keepnext(D->p[c.p0 - 1]) ? c.p0 - 1 : -1, kt;
    BOOL fnc = doc_fn_count() && fn_renumber();
    while (kp > 0 && keepnext(D->p[kp - 1]))
        kp--;
    kt = kp >= 0 ? D->p[kp]->top : 0;
    if (c.inplace) {
        Para *p = D->p[c.p0];
        LONG oldnl = p->lnl, ocl = oc.p == c.p0 && oldnl ? 0 : -1;
        if (oldnl && oldnl < 511) {
            BOOL same = TRUE;
            memcpy(ols, p->ls, (oldnl + 1) * sizeof(LONG));
            for (l = 0; l < oldnl; l++) {
                olh[l] = p->lh[l];
                oly[l] = p->ly[l];
            }
            if (ocl == 0)
                for (ocl = oldnl - 1; ocl > 0 && oc.o < ols[ocl]; ocl--)
                    ;
            oldb = bottom(c.p0);
            layout(p);
            if (p->lnl == oldnl)
                for (l = 0; l < oldnl; l++)
                    if (olh[l] != p->lh[l])
                        same = FALSE;
            if (p->lnl == oldnl && same && !fnc) {
                LONG ncl = line_of(p, D->caret.o);
                for (l = 0; l < p->lnl; l++) {
                    LONG a = ols[l] > c.pos ? ols[l] + c.delta : ols[l];
                    LONG b = ols[l + 1] > c.pos ? ols[l + 1] + c.delta : ols[l + 1];
                    if (a == p->ls[l] && b == p->ls[l + 1] && ols[l] <= c.pos && c.pos <= ols[l + 1] &&
                        (l == ocl || ocl < 0) && (l == ncl || ncl == ocl) && !p->tbl && !p->toc && !p->tabs &&
                        (p->align == AL_LEFT || (p->align == AL_JUSTIFY && l == p->lnl - 1))) {
                        /* Zeilenumbruch gleich, linksbuendig: nur ab dem Wort an der Aenderung */
                        LONG ws = c.pos < p->ls[l + 1] ? c.pos : p->ls[l + 1];
                        while (ws > p->ls[l] && p->t[ws - 1] != ' ' && p->t[ws - 1] != '\t')
                            ws--;
                        draw_line_part(c.p0, l, textx + (char_x(p, l, ws) >> 6) - 2, 0x7FFFFFF);
                    } else if (a != p->ls[l] || b != p->ls[l + 1] || (ols[l] <= c.pos && c.pos <= ols[l + 1]) ||
                        l == ocl || l == ncl)
                        draw_line(c.p0, l);
                }
                if ((p->tfl & TF_HEAD) && p->tbl && sy((p->rtop / pstride + 1) * pstride) < vbot)
                    draw_area(sy((p->rtop / pstride + 1) * pstride), vbot);     /* Wiederholung auf der Folgeseite */
                goto done;
            }
            if (tb) {
                tbl_changed(&c, otop);
                goto done;
            }
            /* Zeilen geaendert: ab der Zeile davor neu, Rest verschieben */
            tops(c.p0);
            shift_below(oldb, bottom(c.p0));
            l = ocl > 0 && ocl - 1 < p->lnl ? ocl - 1 : 0;
            for (i = 0; i < l && i < oldnl && oly[i] == p->ly[i]; i++)
                ;
            if (i < l)                          /* Schusterjunge/Hurenkind: Zeilen davor sind mitgewandert */
                l = i;
            draw_area(sy(l < oldnl && oly[l] < p->ly[l] ? oly[l] : p->ly[l]), sy(bottom(c.p0)));
            redraw_numbers();
            goto done;
        }
        p->nl = 0;
    }
    if (tb) {
        tbl_changed(&c, otop);
        goto redraw_sel;
    }
    if (c.p0 + c.n_new < D->n)
        oldb = ptop(D->p[c.p0 + c.n_new]);
    else
        oldb = doc_h;
    for (i = c.p0; i < c.p0 + c.n_new; i++)
        layout(D->p[i]);
    tops(c.p0);
    i = c.p0 + c.n_new - 1;
    if (i >= D->n) i = D->n - 1;
    shift_below(oldb, bottom(i));
    draw_area(sy(c.p0 ? bottom(c.p0 - 1) : 0), sy(bottom(i)));
    redraw_numbers();
redraw_sel:
    if (pos_cmp(oc, oa))
        redraw_between(oc, oa);     /* alte Auswahl ausserhalb des Bereichs */
    else
        redraw_pos(oc);
done:
    if (fnc)                            /* Nummern verschoben: alle Absaetze neu messen */
        for (i = 0; i < D->n; i++)
            if (!D->p[i]->tbl)
                D->p[i]->nl = 0;
    if (fnc) {
        tops(0);
        fn_changed = TRUE;
    }
    if ((kp >= 0 && D->p[kp]->top != kt) || fn_changed) {     /* Ueberschrift ist mitgewandert */
        fn_changed = FALSE;
        draw_area(vtop, vbot);
    }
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
        LONG a = step(p, i, cur, &g, &k);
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
    LONG cy = y - sy(0), l;
    Pos r;
    Para *p;
    r.p = find_para(cy);
    p = D->p[r.p];
    if (p->tbl) {                       /* Zelle unter x, darin der Absatz unter y */
        LONG k = cell_at(row_start(r.p), row_end(r.p), x), e = cell_last(k);
        if (D->p[k]->tfl & TF_VM) {
            k = vm_origin(k);
            e = cell_last(k);
        }
        r.p = k;
        while (r.p < e && D->p[r.p + 1]->ly[0] <= cy)
            r.p++;
        p = D->p[r.p];
    }
    for (l = p->lnl - 1; l > 0 && p->ly[l] > cy; l--)
        ;
    r.o = offset_at(p, l, x);
    return r;
}

/* verdeckte Zelle eines senkrechten Verbunds -> letzter Absatz der Zelle darueber */
static LONG vm_vis(LONG i) { return D->p[i]->tbl && (D->p[i]->tfl & TF_VM) ? cell_last(vm_origin(i)) : i; }
#define SPC(c) ((c) == ' ' || (c) == '\t' || (c) == LBR)

static BOOL wordch(wch c)
{
    return c > ' ' && !strchr(".,;:!?()[]\"'", c < 128 ? (int)c : 'a');
}

void view_pos_xy(Pos c, LONG *x, LONG *y, LONG *h)
{
    Para *p = D->p[c.p];
    LONG l;
    if (!p->nl) {                       /* noch nicht gesetzt: ungefaehr */
        *x = textx;
        *y = vtop;
        *h = 0;
        return;
    }
    l = line_of(p, c.o);
    *x = textx + (char_x(p, l, c.o) >> 6);
    *y = sy(p->ly[l]);
    *h = p->lh[l];
}

LONG view_para_page(LONG i)
{
    Para *p = D->p[i];
    return (p->nl > 0 ? p->ly[0] : p->top) / pstride + 1;
}

void view_goto_page(LONG pg)
{
    LONG i, l, top = (pg - 1) * pstride;
    Pos oc = D->caret, oa = D->anchor, c = { D->n - 1, D->p[D->n - 1]->len };
    for (i = 0; i < D->n; i++) {        /* erste Zeile, die auf dieser Seite beginnt */
        Para *p = D->p[i];
        for (l = 0; l < p->lnl; l++)
            if (p->ly[l] >= top) {
                c.p = i;
                c.o = p->ls[l];
                goto found;
            }
    }
found:
    doc_set_caret(D, c, 0);
    view_caret_moved(oc, oa);
    view_scroll_to(top);
    view_ensure_caret();
    view_flush();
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
        else if (c.p > 0) { c.p--; goto skip_back; }
        break;
    skip_back:
        while (c.p > 0 && D->p[c.p]->tbl && (D->p[c.p]->tfl & TF_VM))
            c.p--;
        c.o = D->p[c.p]->len;
        break;
    case MV_RIGHT:
        if (c.o < p->len) c.o++;
        else if (c.p < D->n - 1) { c.p++; goto skip_fwd; }
        break;
    skip_fwd:
        while (c.p < D->n - 1 && D->p[c.p]->tbl && (D->p[c.p]->tfl & TF_VM))
            c.p++;
        c.o = 0;
        break;
    case MV_WORDLEFT:
        if (c.o == 0 && c.p > 0) { c.p--; goto skip_back; }
        while (c.o > 0 && SPC(p->t[c.o - 1])) c.o--;
        while (c.o > 0 && !SPC(p->t[c.o - 1])) c.o--;
        break;
    case MV_WORDRIGHT:
        if (c.o == p->len && c.p < D->n - 1) { c.p++; goto skip_fwd; }
        while (c.o < p->len && !SPC(p->t[c.o])) c.o++;
        while (c.o < p->len && SPC(p->t[c.o])) c.o++;
        break;
    case MV_PARAUP:                     /* Anfang dieses bzw. des vorigen Absatzes */
        if (c.o == 0 && c.p > 0)
            for (c.p--; c.p > 0 && D->p[c.p]->tbl && (D->p[c.p]->tfl & TF_VM); c.p--)
                ;
        c.o = 0;
        break;
    case MV_PARADOWN:
        if (c.p < D->n - 1) { c.p++; goto skip_fwd; }
        c.o = p->len;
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
        LONG n = dir == MV_UP || dir == MV_DOWN ? 1 : (vbot - vtop) / nlh() - 1;
        LONG keep = goalx;
        if (goalx < 0)
            goalx = textx + (char_x(p, l, c.o) >> 6);
        while (n-- > 0) {
            if (dir == MV_UP || dir == MV_PGUP) {
                /* nicht "if (--l < 0)": gcc 16 (m68k) macht daraus subq/dbmi/jle,
                   jle springt auch bei l == 0 -> Sprung an den Dokumentanfang */
                if (l > 0)
                    l--;
                else {
                    LONG q = c.p;
                    if (p->tbl && !cell_first(q))
                        q--;                            /* Absatz davor in der Zelle */
                    else {
                        q = (p->tbl ? row_start(q) : q) - 1;
                        if (q < 0) { l = 0; break; }
                        if (D->p[q]->tbl)               /* Zeile darueber: Zelle unter x */
                            q = vm_vis(cell_last(cell_at(row_start(q), row_end(q), goalx)));
                    }
                    p = D->p[c.p = q];
                    l = p->lnl - 1;
                }
            } else if (++l >= p->lnl) {
                LONG q = c.p;
                if (p->tbl && q < D->n - 1 && D->p[q + 1]->tbl && same_cell(p, D->p[q + 1]))
                    q++;
                else {
                    q = (p->tbl ? row_end(q) : q) + 1;
                    if (q >= D->n) { l = p->lnl - 1; break; }
                    while (D->p[q]->tbl) {              /* Zeile darunter: Zelle unter x */
                        LONG k = cell_at(q, row_end(q), goalx);
                        if (!(D->p[k]->tfl & TF_VM) || row_end(q) + 1 >= D->n) {
                            q = vm_vis(k);
                            break;
                        }
                        q = row_end(q) + 1;             /* Fortsetzung eines Verbunds: ueberspringen */
                    }
                }
                p = D->p[c.p = q];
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
    basew = ecs ? SW - 80 : (SW - 80 < 816 ? SW - 80 : 816);
    gap = ecs ? 6 : 14;
    scrolly = 0;
}

void view_resize(LONG bot)
{
    sbx = SW - sbw;
    vbot = bot;
    basew = SW - 80 < 816 ? SW - 80 : 816;
}

void view_area(LONG top, LONG bot)
{
    vtop = top;
    vbot = bot;
}

/* Seitengeometrie aus der Seiteneinrichtung des Dokuments */
static void geom(void)
{
    LONG room = SW - sbw - navw - 16, vh = vbot - vtop - 2 * gap;
    BOOL fit = TRUE;
    switch (view_zoom_mode) {
    case ZM_WIDTH: sc_num = room; sc_den = D->pg_w; break;
    case ZM_PAGE:  sc_num = vh > 50 ? vh : 50; sc_den = D->pg_h; break;
    default:       sc_num = basew * view_zoom / 100; sc_den = 11906; fit = FALSE;
    }
    if (D->pg_w * sc_num / sc_den > room) {     /* breiter als der Platz: einpassen */
        sc_num = room;
        sc_den = D->pg_w;
        fit = TRUE;
    }
    if (fit)        /* Prozent fuer Anzeige und Schriftgroesse; Ueberlauf vermeiden */
        view_zoom_eff = (sc_num * 100000 / sc_den) * 11906 / (basew * 1000);
    else
        view_zoom_eff = view_zoom;
    pagew = view_tw(D->pg_w);
    pageh = view_tw(D->pg_h);
    pagex = navw + (SW - sbw - navw - pagew) / 2;
    textx = pagex + view_tw(D->m_l);
    textw = pagew - view_tw(D->m_l) - view_tw(D->m_r);
    tmargin = view_tw(D->m_t);
    bmargin = view_tw(D->m_b);
    pstride = pageh + gap;
}

void view_geom(void)
{
    LONG i, ow = textw, on = sc_num, od = sc_den, oz = view_zoom_eff;
    geom();
    if (ow != textw || on != sc_num || od != sc_den || oz != view_zoom_eff) {
        memo_s = memo_a = -1;               /* Schriftgroessen haengen am Zoom */
        memo_f = NULL;
        af_a = -1;
        img_cache_free();
        for (i = 0; i < D->n; i++)
            D->p[i]->nl = 0;
        if (oz != view_zoom_eff && oz > 0)   /* ungefaehr an derselben Stelle bleiben */
            scrolly = scrolly * view_zoom_eff / oz;
    }
}

static void reset_fonts(void)
{
    memo_s = memo_a = -1;
    memo_f = NULL;
    af_a = -1;
}

/* jeden Font genau einmal (Ersatz-Eintraege teilen sich einen) */
static BOOL first_use(LONG i)
{
    LONG j;
    for (j = 0; j < i; j++)
        if (fc[j].f == fc[i].f)
            return FALSE;
    return fc[i].f != NULL;
}

void view_fonts_flush(void)
{
    LONG i;
    for (i = 0; i < nfc; i++)
        if (first_use(i))
            font_flush(fc[i].f);
    reset_fonts();
    for (i = 0; i < D->n; i++)
        D->p[i]->nl = 0;
}

void view_fonts_free(void)
{
    LONG i;
    img_cache_free();
    for (i = nfc - 1; i >= 0; i--)
        if (first_use(i))
            font_free(fc[i].f);
    nfc = 0;
    reset_fonts();
}

LONG view_scrollbar_hit(LONG y)
{
    LONG vh = vbot - vtop, total = total_h(), th, ty;
    if (total <= vh)
        return 0;
    th = vh * vh / total;
    if (th < 16) th = 16;
    ty = vtop + (vh - th) * scrolly / (total - vh);
    return y < ty ? -1 : y >= ty + th ? 1 : 0;
}

LONG view_thumb_drag(LONG dys)
{
    LONG vh = vbot - vtop, total = total_h(), th;
    if (total <= vh)
        return 0;
    th = vh * vh / total;
    if (th < 16) th = 16;
    return vh - th > 0 ? dys * (total - vh) / (vh - th) : 0;
}

/* ---------- Drucken ----------
 * Eigener Massstab (dpi), eigene Schriften; Seite pg wird in Streifen
 * gezeichnet (Ziel per gfx_target). Danach alles fuer den Schirm zurueck. */
static struct {
    LONG sc_num, sc_den, gap, pagex, pagew, pageh, pstride, textx, textw, tmargin, bmargin;
    LONG vtop, vbot, scrolly, hl, npages, doc_h, maxlh, nfc;
    FE fc[NFC];
} sv;

static void relayout_all(void)
{
    LONG i;
    memo_s = memo_a = -1;
    memo_f = NULL;
    af_a = -1;
    for (i = 0; i < D->n; i++)
        D->p[i]->nl = 0;
    maxlh = 0;
    for (i = 0; i < D->n; i++)
        layout(D->p[i]);
    tops(0);
}

LONG view_print_begin(LONG dpi, LONG *w, LONG *h)
{
    sv.sc_num = sc_num; sv.sc_den = sc_den; sv.gap = gap; sv.pagex = pagex; sv.pagew = pagew;
    sv.pageh = pageh; sv.pstride = pstride; sv.textx = textx; sv.textw = textw;
    sv.tmargin = tmargin; sv.bmargin = bmargin; sv.vtop = vtop; sv.vbot = vbot;
    sv.scrolly = scrolly; sv.hl = hl; sv.npages = npages; sv.doc_h = doc_h; sv.maxlh = maxlh;
    memcpy(sv.fc, fc, sizeof(fc));
    sv.nfc = nfc;
    nfc = 0;                            /* Druckschriften getrennt halten */
    printing = TRUE;
    pr_px11 = (11 * dpi + 36) / 72;
    sc_num = dpi;
    sc_den = 1440;
    gap = 0;
    pagex = 0;
    pagew = view_tw(D->pg_w);
    pageh = view_tw(D->pg_h);
    textx = view_tw(D->m_l);
    textw = pagew - textx - view_tw(D->m_r);
    tmargin = view_tw(D->m_t);
    bmargin = view_tw(D->m_b);
    pstride = pageh;
    hl = dpi >= 200 ? 2 : 1;
    relayout_all();
    *w = pagew;
    *h = pageh;
    return npages;
}

/* Streifen y0..y0+h der Seite pg ins aktuelle Ziel (Breite pagew) */
void view_print_band(LONG pg, LONG y0, LONG h)
{
    vtop = 0;
    vbot = h;
    scrolly = pg * pstride + y0;
    gfx_noclip();
    gfx_fill(0, 0, pagew, h, C_PAPER);
    draw_area(0, h);
    dy0 = 0x7FFFFFFF;
    dy1 = 0;
}

void view_print_end(void)
{
    LONG i;
    img_cache_free();                   /* Druckgroesse: viel Speicher */
    for (i = 0; i < nfc; i++)
        if (first_use(i))
            font_free(fc[i].f);
    memcpy(fc, sv.fc, sizeof(fc));
    nfc = sv.nfc;
    printing = FALSE;
    pr_px11 = 0;
    sc_num = sv.sc_num; sc_den = sv.sc_den; gap = sv.gap; pagex = sv.pagex; pagew = sv.pagew;
    pageh = sv.pageh; pstride = sv.pstride; textx = sv.textx; textw = sv.textw;
    tmargin = sv.tmargin; bmargin = sv.bmargin; vtop = sv.vtop; vbot = sv.vbot;
    scrolly = sv.scrolly; hl = sv.hl;
    relayout_all();
}
