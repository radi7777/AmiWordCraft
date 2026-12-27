/*
 * gfx.c - Bildschirm und Zeichnen, zwei Backends
 *
 * RTG: ARGB32-Hintergrundpuffer im Fast-RAM, Uebertragung per
 *      p96WritePixelArray (Fallback CyberGraphX WritePixelArray).
 *      Auch als Fenster auf einer RTG-Workbench (gfx_inwin): dann wird
 *      um den Rahmen versetzt uebertragen, Mauskoordinaten per gfx_msg().
 * ECS: eigener Screen PAL Hires-Interlace 640x512, 2 Bitplanes (4 Farben);
 *      auf Wunsch bis 4 (ECS) bzw. 8 (AGA) Bitplanes, das ist langsamer.
 *      Die Farben 0-3 sind in jeder Tiefe gleich.
 *      Gezeichnet wird planar in einen Puffer im Fast-RAM, gflusht werden
 *      nur geaenderte Rechtecke (Worte) per CPU ins Chip-RAM.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <graphics/modeid.h>
#include <graphics/displayinfo.h>
#include <devices/timer.h>
#include <libraries/Picasso96.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/timer.h>
#include <proto/Picasso96.h>
#include <proto/cybergraphics.h>
#include <libraries/asl.h>
#include <proto/asl.h>
#include <clib/alib_protos.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <proto/dos.h>
#include "awc.h"
#include "pdf.h"

LONG SW, SH, gfx_mode;
struct Window *win;
struct Library *P96Base, *CyberGfxBase;
static struct Screen *scr;
static struct Screen *wbs;          /* Workbench, solange das Fenster darauf liegt */
static LONG ox, oy;                 /* Innenbereich im Fenster (Rahmen) */
BOOL gfx_inwin;

static LONG cx0, cy0, cx1, cy1;     /* Clip, x1/y1 exklusiv */

/* ---- Farben ---- */
static ULONG rtg_col[C_NUM] = {
    0xFFF3F3F3, /* C_CHROME */
    0xFFE6E6E6, /* C_CANVAS */
    0xFFFFFFFF, /* C_PAPER */
    0xFF1A1A1A, /* C_TEXT */
    0xFF242424, /* C_UITEXT */
    0xFF616161, /* C_UIDIM */
    0xFF185ABD, /* C_ACCENT */
    0xFF0F4761, /* C_HEADING */
    0xFFFFFFFF, /* C_FIELD */
    0xFFD1D1D1, /* C_SEP */
    0xFFC8C8C8, /* C_SHADOW */
    0xFFF3F3F3, /* C_STATUS */
    0xFFC6DAF6, /* C_SELBG */
    0xFF1A1A1A, /* C_SELTEXT */
    0xFFC5D7EE, /* C_BTNON */
    0xFFB4B4B4, /* C_THUMB */
    0xFF3B5BDB, /* C_SIDE */
    0xFF5D79E6, /* C_SIDEHOT */
    0xFF9FB0F0, /* C_SIDEDIM */
};
/* Mehr Kontrast fuer Monitore, die sehr helle Grautoene zu Weiss machen */
static const struct { UBYTE c; ULONG std, hi; } hc_tab[] = {
    { C_CHROME, 0xFFF3F3F3, 0xFFD2D2D2 }, { C_CANVAS, 0xFFE6E6E6, 0xFFB9B9B9 },
    { C_STATUS, 0xFFF3F3F3, 0xFFD2D2D2 }, { C_SEP, 0xFFD1D1D1, 0xFF9E9E9E },
    { C_SHADOW, 0xFFC8C8C8, 0xFF8C8C8C }, { C_THUMB, 0xFFB4B4B4, 0xFF8A8A8A },
    { C_UIDIM, 0xFF616161, 0xFF4A4A4A }, { C_BTNON, 0xFFC5D7EE, 0xFFA9C4EA },
    { C_SELBG, 0xFFC6DAF6, 0xFFA6C4F0 },
};
BOOL gfx_hicontrast, gfx_dark;
/* Dunkler Modus: nur die Oberflaeche, die Seite bleibt weiss (wie Word mit weisser Seite) */
static const struct { UBYTE c; ULONG v; } dk_tab[] = {
    { C_CHROME, 0xFF292929 }, { C_CANVAS, 0xFF1B1B1B }, { C_UITEXT, 0xFFE8E8E8 },
    { C_UIDIM, 0xFFA8A8A8 }, { C_ACCENT, 0xFF6CA6F0 }, { C_SEP, 0xFF4A4A4A },
    { C_SHADOW, 0xFF0A0A0A }, { C_STATUS, 0xFF292929 }, { C_BTNON, 0xFF2F4F78 },
    { C_THUMB, 0xFF6A6A6A }, { C_SIDE, 0xFF1F3A7A }, { C_SIDEHOT, 0xFF3355A8 },
    { C_SIDEDIM, 0xFF6F82B8 }, { C_FIELD, 0xFF3A3A3A },
};
static ULONG std_col[C_NUM];

static void apply_cols(void)
{
    LONG i;
    if (!std_col[C_PAPER])
        memcpy(std_col, rtg_col, sizeof(std_col));
    memcpy(rtg_col, std_col, sizeof(rtg_col));
    if (gfx_hicontrast)
        for (i = 0; i < (LONG)(sizeof(hc_tab) / sizeof(hc_tab[0])); i++)
            rtg_col[hc_tab[i].c] = hc_tab[i].hi;
    if (gfx_dark)
        for (i = 0; i < (LONG)(sizeof(dk_tab) / sizeof(dk_tab[0])); i++)
            rtg_col[dk_tab[i].c] = dk_tab[i].v;
}
void gfx_contrast(BOOL on)
{
    gfx_hicontrast = on;
    apply_cols();
}
void gfx_darkmode(BOOL on)
{
    gfx_dark = on;
    apply_cols();
}

/* ECS-Index: 0 Hellgrau, 1 Schwarz, 2 Weiss, 3 Blau */
static const UBYTE ecs_col[C_NUM] = {
    0, 0, 2, 1, 1, 1, 3, 3, 2, 2, 0, 0, 3, 2, 2, 2, 3, 3, 0
};
/* Farben 0-3 immer, 4-7 ab 8 Farben, 8-15 ab 16; darueber: siehe make_pal() */
static ULONG ecs_rgb[256] = { 0xB8B8B8, 0x000000, 0xFFFFFF, 0x2A5BB0, 0xC00000, 0x00A050, 0xFFE000, 0x505050,
    0xC6DAF6, 0x0F4761, 0xFFA800, 0x7030A0, 0x80E060, 0x00B4E0, 0xF080C0, 0xE0E0E0 };
LONG gfx_planes = 2;
#define SPR0 16                     /* 16-19 gehoeren ab 32 Farben dem Mauszeiger: nicht anfassen */
#define SPR1 20

/* ab 32 Farben: Farbwuerfel plus Graustufen */
static void make_pal(void)
{
    static const UBYTE dim[4][3] = { { 2, 3, 2 }, { 3, 4, 3 }, { 4, 5, 5 }, { 6, 7, 5 } };
    LONG n = 1L << gfx_planes, i = SPR1, r, g, b, k, ng;
    const UBYTE *d;
    if (gfx_planes < 5)
        return;
    d = dim[gfx_planes - 5];
    for (r = 0; r < d[0]; r++)
        for (g = 0; g < d[1]; g++)
            for (b = 0; b < d[2]; b++)
                ecs_rgb[i++] = (ULONG)(r * 255 / (d[0] - 1)) << 16 | (ULONG)(g * 255 / (d[1] - 1)) << 8 |
                               (ULONG)(b * 255 / (d[2] - 1));
    ng = n - i;
    for (k = 1; i < n; k++)
        ecs_rgb[i++] = (ULONG)(k * 255 / (ng + 1)) * 0x010101;
}

/* aehnlichste Farbe der Palette */
static LONG near_pen(LONG r, LONG g, LONG b)
{
    LONG n = 1L << gfx_planes, i, best = 0, bd = 0x7FFFFFFF;
    for (i = 0; i < n; i++) {
        LONG dr, dg, db, e;
        if (i == SPR0)
            i = SPR1;
        dr = r - (LONG)(ecs_rgb[i] >> 16 & 255);
        dg = g - (LONG)(ecs_rgb[i] >> 8 & 255);
        db = b - (LONG)(ecs_rgb[i] & 255);
        e = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
        if (e < bd) {
            bd = e;
            best = i;
        }
    }
    return best;
}
static UWORD lut[4096];             /* Bilder: RGB 4:4:4 -> Farbe + 1, bei Bedarf gefuellt */
static inline LONG lut_pen(LONG r, LONG g, LONG b)
{
    LONG k = (r >> 4) << 8 | (g >> 4) << 4 | b >> 4;
    if (!lut[k])
        lut[k] = near_pen((r >> 4) * 17, (g >> 4) * 17, (b >> 4) * 17) + 1;
    return lut[k] - 1;
}

/* Farbe: logisch (< C_NUM) oder direkt 0x01RRGGBB (GFX_RGB) */
static inline ULONG rcol(LONG c)
{
    return c < C_NUM ? rtg_col[c] : (ULONG)c | 0xFF000000;
}

/* ECS: dunkle Farben schwarz, sonst Akzentblau (Weiss waere auf Papier unsichtbar) */
static __attribute__((noinline)) LONG ecol_more(LONG c)
{
    static LONG key[16];                /* die letzten 16 direkten Farben */
    static UBYTE pen[16];
    LONG k = (c ^ c >> 7 ^ c >> 13) & 15;
    if (c < C_NUM)
        return c == C_UIDIM ? 7 : c == C_HEADING && gfx_planes > 3 ? 9 : ecs_col[c];
    if (key[k] != c) {
        pen[k] = near_pen(c >> 16 & 255, c >> 8 & 255, c & 255);
        key[k] = c;
    }
    return pen[k];
}
static LONG ecol(LONG c)
{
    ULONG r, g, b;
    if (gfx_planes > 2)
        return ecol_more(c);
    if (c < C_NUM)
        return ecs_col[c];
    r = (c >> 16) & 255; g = (c >> 8) & 255; b = c & 255;
    return r * 3 + g * 6 + b < 1000 && (r < 90 && g < 90 && b < 90) ? 1 : 3;
}

/* ======================= RTG ======================= */
static ULONG *bb;

static void rtg_fill(LONG x0, LONG y0, LONG x1, LONG y1, ULONG c)
{
    LONG y, x;
    for (y = y0; y < y1; y++) {
        ULONG *p = bb + y * SW + x0;
        for (x = x1 - x0; x > 0; x--)
            *p++ = c;
    }
}

static void rtg_glyph(LONG x, LONG y, Glyph *g, ULONG c)
{
    LONG i, j, i0 = 0, j0 = 0, i1 = g->w, j1 = g->h;
    LONG cr = (c >> 16) & 255, cg = (c >> 8) & 255, cb = c & 255;
    if (x < cx0) i0 = cx0 - x;
    if (y < cy0) j0 = cy0 - y;
    if (x + i1 > cx1) i1 = cx1 - x;
    if (y + j1 > cy1) j1 = cy1 - y;
    for (j = j0; j < j1; j++) {
        const UBYTE *s = g->cov + j * g->w;
        ULONG *d = bb + (y + j) * SW + x;
        for (i = i0; i < i1; i++) {
            LONG a = s[i], r, gg, b;
            ULONG v;
            if (!a)
                continue;
            if (a == 255) {
                d[i] = c;
                continue;
            }
            v = d[i];
            r = (v >> 16) & 255; gg = (v >> 8) & 255; b = v & 255;
            r  += ((cr - r) * a) >> 8;
            gg += ((cg - gg) * a) >> 8;
            b  += ((cb - b) * a) >> 8;
            d[i] = 0xFF000000 | ((ULONG)r << 16) | ((ULONG)gg << 8) | (ULONG)b;
        }
    }
}

static void rtg_flush(LONG x, LONG y, LONG w, LONG h)
{
    if (P96Base) {
        struct RenderInfo ri;
        ri.Memory = bb;
        ri.BytesPerRow = SW * 4;
        ri.pad = 0;
        ri.RGBFormat = RGBFB_A8R8G8B8;
        p96WritePixelArray(&ri, x, y, win->RPort, x + ox, y + oy, w, h);
    } else
        WritePixelArray(bb, x, y, SW * 4, win->RPort, x + ox, y + oy, w, h, RECTFMT_ARGB);
}

/* ======================= ECS ======================= */
static UBYTE *pl[8];        /* planarer Puffer im Fast-RAM */
static LONG bpr;            /* Bytes pro Zeile im Puffer */

/* erlaubte Bits des Wortes wi nach Clip */
static inline UWORD clipw(LONG wi)
{
    LONG lo = wi << 4;
    UWORD m = 0xFFFF;
    if (lo >= cx1 || lo + 16 <= cx0)
        return 0;
    if (cx0 > lo)
        m &= 0xFFFF >> (cx0 - lo);
    if (cx1 < lo + 16)
        m &= (UWORD)(0xFFFF << (lo + 16 - cx1));
    return m;
}

/* Bitplanes ab 2: eigene Funktionen, damit der Weg mit 4 Farben so schnell bleibt wie ohne sie */
#define MORE static __attribute__((noinline)) void
MORE put_more(LONG y, LONG wi, UWORD m, LONG c)
{
    LONG k;
    for (k = 2; k < gfx_planes; k++) {
        UWORD *p = (UWORD *)(pl[k] + y * bpr) + wi;
        if (c >> k & 1) *p |= m; else *p &= ~m;
    }
}

static inline void put(LONG y, LONG wi, UWORD m, LONG c)
{
    UWORD *p0 = (UWORD *)(pl[0] + y * bpr) + wi;
    UWORD *p1 = (UWORD *)(pl[1] + y * bpr) + wi;
    if (c & 1) *p0 |= m; else *p0 &= ~m;
    if (c & 2) *p1 |= m; else *p1 &= ~m;
    if (gfx_planes > 2)
        put_more(y, wi, m, c);
}

MORE fill_more(LONG x0, LONG y0, LONG x1, LONG y1, LONG c, UWORD pat, LONG c2)
{
    LONG k, y, wi, w0 = x0 >> 4, w1 = (x1 - 1) >> 4, st = bpr >> 1;
    UWORD ml = 0xFFFF >> (x0 & 15), mr = (UWORD)(0xFFFF << (15 - ((x1 - 1) & 15)));
    if (w0 == w1)
        ml &= mr;
    for (k = 2; k < gfx_planes; k++) {
        UWORD v = (c >> k & 1 ? ~pat : 0) | (c2 >> k & 1 ? pat : 0);
        UWORD *r = (UWORD *)(pl[k] + y0 * bpr);
        for (y = y0; y < y1; y++, r += st) {
            r[w0] = (r[w0] & ~ml) | (v & ml);
            if (w1 > w0) {
                for (wi = w0 + 1; wi < w1; wi++)
                    r[wi] = v;
                r[w1] = (r[w1] & ~mr) | (v & mr);
            }
        }
    }
}

/* pat: Pixel mit Farbe c2 statt c (senkrechte Streifen, flimmern im Interlace nicht).
   Rechteck ist schon geclippt (gfx_fill); zeilenweise mit Zeigern (68030) */
static void ecs_fill2(LONG x0, LONG y0, LONG x1, LONG y1, LONG c, UWORD pat, LONG c2)
{
    LONG y, wi, w0 = x0 >> 4, w1 = (x1 - 1) >> 4, st = bpr >> 1;
    UWORD ml = 0xFFFF >> (x0 & 15), mr = (UWORD)(0xFFFF << (15 - ((x1 - 1) & 15)));
    UWORD v0 = (c & 1 ? ~pat : 0) | (c2 & 1 ? pat : 0), v1 = (c & 2 ? ~pat : 0) | (c2 & 2 ? pat : 0);
    UWORD *r0, *r1;
    if (w0 == w1)
        ml &= mr;
    r0 = (UWORD *)(pl[0] + y0 * bpr);
    r1 = (UWORD *)(pl[1] + y0 * bpr);
    for (y = y0; y < y1; y++, r0 += st, r1 += st) {
        r0[w0] = (r0[w0] & ~ml) | (v0 & ml);
        r1[w0] = (r1[w0] & ~ml) | (v1 & ml);
        if (w1 > w0) {
            for (wi = w0 + 1; wi < w1; wi++) {
                r0[wi] = v0;
                r1[wi] = v1;
            }
            r0[w1] = (r0[w1] & ~mr) | (v0 & mr);
            r1[w1] = (r1[w1] & ~mr) | (v1 & mr);
        }
    }
    if (gfx_planes > 2)
        fill_more(x0, y0, x1, y1, c, pat, c2);
}

static void ecs_fill(LONG x0, LONG y0, LONG x1, LONG y1, LONG c)
{
    ecs_fill2(x0, y0, x1, y1, c, 0, c);
}

/* eine Maskenzeile (32 Pixel, MSB links) an x setzen */
static inline void ecs_row(LONG y, LONG x, ULONG mask, LONG c)
{
    LONG wi = x >> 4, sh = x & 15;
    ULONG hi = mask >> sh;
    UWORD m;
    if (!mask)
        return;
    if ((m = (UWORD)(hi >> 16) & clipw(wi)))
        put(y, wi, m, c);
    if ((m = (UWORD)hi & clipw(wi + 1)))
        put(y, wi + 1, m, c);
    if (sh && (m = (UWORD)(mask << (16 - sh)) & clipw(wi + 2)))
        put(y, wi + 2, m, c);
}

/* ein Wort beider Planes: F = Vordergrund, M = Halbton */
#define PUT2(k, F, M) do { UWORD f_ = (F), m_ = (M), a_ = f_ | m_; \
        if (a_) { \
            r0[k] = (r0[k] & ~a_) | (f_ & c0) | (m_ & h0); \
            r1[k] = (r1[k] & ~a_) | (f_ & c1) | (m_ & h1); } } while (0)

#define PUT1(k, F) do { UWORD f_ = (F); \
        if (f_) { \
            r0[k] = (r0[k] & ~f_) | (f_ & c0); \
            r1[k] = (r1[k] & ~f_) | (f_ & c1); } } while (0)

/* die Bitplanes ab 2 fuer ecs_strip(): Zeilen j0..j1, x liegt ganz im Clip */
MORE strip_more(LONG x, LONG y, LONG j0, LONG j1, const ULONG *mf, const ULONG *mm, LONG c, LONG mid)
{
    LONG k, j, wi = x >> 4, sh = x & 15, st = bpr >> 1;
    for (k = 2; k < gfx_planes; k++) {
        UWORD *r = (UWORD *)(pl[k] + (y + j0) * bpr) + wi;
        UWORD cc = c >> k & 1 ? 0xFFFF : 0, hc = mid >= 0 && (mid >> k & 1) ? 0xFFFF : 0;
        for (j = j0; j < j1; j++, r += st) {
            ULONG f = mf[j], m = mid >= 0 ? mm[j] & ~f : 0, a = f | m, v;
            UWORD w;
            if (!a)
                continue;
            v = (cc ? f : 0) | (hc ? m : 0);
            if ((w = a >> sh >> 16))
                r[0] = (r[0] & ~w) | (UWORD)(v >> sh >> 16);
            if ((w = a >> sh))
                r[1] = (r[1] & ~w) | (UWORD)(v >> sh);
            if (sh && (w = a << (16 - sh)))
                r[2] = (r[2] & ~w) | (UWORD)(v << (16 - sh));
        }
    }
}

/* ein 32 Pixel breiter Streifen eines Glyphs (h+1 Zeilen) */
static void ecs_strip(LONG x, LONG y, LONG h, LONG gw, const ULONG *mf, const ULONG *mm, LONG c, LONG mid)
{
    LONG j, wi = x >> 4, sh = x & 15;
    UWORD c0 = c & 1 ? 0xFFFF : 0, c1 = c & 2 ? 0xFFFF : 0;
    UWORD h0 = mid & 1 ? 0xFFFF : 0, h1 = mid & 2 ? 0xFFFF : 0;
    if (x < cx0 || x + gw > cx1) {          /* Rand: langsamer Weg mit Clip */
        for (j = 0; j <= h; j++) {
            LONG yy = y + j;
            if (yy < cy0 || yy >= cy1)
                continue;
            if (mid >= 0)
                ecs_row(yy, x, mm[j], mid);
            ecs_row(yy, x, mf[j], c);
        }
        return;
    }
    {
        /* schneller Weg: Zeilen vorab clippen, Zeiger weiterzaehlen (68030: keine Multiplikation je Zeile) */
        LONG j0 = cy0 > y ? cy0 - y : 0, j1 = y + h + 1 > cy1 ? cy1 - y : h + 1, st = bpr >> 1;
        UWORD *r0, *r1;
        if (j0 >= j1)
            return;
        if (gfx_planes > 2)
            strip_more(x, y, j0, j1, mf, mm, c, mid);
        r0 = (UWORD *)(pl[0] + (y + j0) * bpr) + wi;
        r1 = (UWORD *)(pl[1] + (y + j0) * bpr) + wi;
        mf += j0;
        if (mid < 0) {                  /* ohne Halbton (Auswahl, Ueberschriften) */
            for (j = j0; j < j1; j++, r0 += st, r1 += st) {
                ULONG f = *mf++, fh;
                if (!f)
                    continue;
                fh = f >> sh;
                PUT1(0, fh >> 16);
                PUT1(1, fh);
                if (sh)
                    PUT1(2, f << (16 - sh));
            }
            return;
        }
        mm += j0;
        for (j = j0; j < j1; j++, r0 += st, r1 += st) {
            ULONG f = *mf++, m = *mm++, fh, mh;
            if (!(f | m))
                continue;
            fh = f >> sh;
            mh = m >> sh;
            PUT2(0, fh >> 16, mh >> 16);
            PUT2(1, fh, mh);
            if (sh)
                PUT2(2, f << (16 - sh), m << (16 - sh));
        }
    }
}

static void ecs_glyph(LONG x, LONG y, Glyph *g, LONG c, LONG mid)
{
    LONG k, n = g->h + 1, ns = GLYPH_NS(g);
    ULONG *mf = mid >= 0 ? g->m_full : g->m_mono, *mm = g->m_mid;
    for (k = 0; k < ns; k++) {
        LONG gw = g->w - 32 * k;
        ecs_strip(x + 32 * k, y, g->h, gw > 32 ? 32 : gw, mf + k * n, mm + k * n, c, mid);
    }
}

/* Bildschirm ist keine echte 2-Bitplane-BitMap (z. B. von Picasso96 auf die
   Grafikkarte umgeleitet): Bitplanes dann nicht direkt beschreiben, sondern
   je Zeile in Stiftnummern wandeln und mit WriteChunkyPixels uebertragen */
static UBYTE *chk;

static void ecs_flush_chunky(LONG x, LONG y, LONG w, LONG h)
{
    LONG i, j, k;
    for (j = y; j < y + h; j++) {
        const UBYTE *p0 = pl[0] + j * bpr, *p1 = pl[1] + j * bpr;
        for (i = 0; i < w; i++) {
            LONG xx = x + i, b = 7 - (xx & 7), o = xx >> 3;
            chk[i] = ((p0[o] >> b) & 1) | (((p1[o] >> b) & 1) << 1);
            for (k = 2; k < gfx_planes; k++)
                chk[i] |= ((pl[k][j * bpr + o] >> b) & 1) << k;
        }
        WriteChunkyPixels(win->RPort, x, j, x + w - 1, j, chk, w);
    }
}

/* zeilenweise ueber alle Bitplanes: sonst blitzen kurz falsche Farben auf */
MORE flush_more(LONG b0, LONG b1, LONG y, LONG h)
{
    struct BitMap *bm = scr->RastPort.BitMap;
    LONG j, k, n0 = (b1 - b0) >> 1;
    for (j = y; j < y + h; j++)
        for (k = 0; k < gfx_planes; k++) {
            ULONG *s = (ULONG *)(pl[k] + j * bpr + b0);
            ULONG *d = (ULONG *)(bm->Planes[k] + j * bm->BytesPerRow + b0);
            LONG n = n0;
            while (n >= 2) { *d++ = *s++; n -= 2; }
            if (n)
                *(UWORD *)d = *(UWORD *)s;
        }
}

static void ecs_flush(LONG x, LONG y, LONG w, LONG h)
{
    struct BitMap *bm = scr->RastPort.BitMap;
    LONG k, j, b0 = (x >> 4) << 1, b1 = ((x + w + 15) >> 4) << 1;
    if (chk) {
        ecs_flush_chunky(x, y, w, h);
        return;
    }
    WaitBlit();
    if (gfx_planes > 2) {
        flush_more(b0, b1, y, h);
        return;
    }
    for (k = 0; k < 2; k++)
        for (j = y; j < y + h; j++) {
            ULONG *s = (ULONG *)(pl[k] + j * bpr + b0);
            ULONG *d = (ULONG *)(bm->Planes[k] + j * bm->BytesPerRow + b0);
            LONG n = (b1 - b0) >> 1;    /* Worte */
            while (n >= 2) { *d++ = *s++; n -= 2; }
            if (n)
                *(UWORD *)d = *(UWORD *)s;
        }
}

/* ======================= Druckziel ======================= */
/* Zeichnen voruebergehend in einen ARGB-Puffer w*h umleiten (NULL: zurueck).
 * Glyphen, die dabei neu entstehen, haben das RTG-Format. */
static ULONG *sv_bb;
static LONG sv_sw, sv_sh, sv_mode, sv_c[4];
static BOOL redirected;

void gfx_target(ULONG *buf, LONG w, LONG h)
{
    if (buf) {
        if (!redirected) {
            sv_bb = bb; sv_sw = SW; sv_sh = SH; sv_mode = gfx_mode;
            sv_c[0] = cx0; sv_c[1] = cy0; sv_c[2] = cx1; sv_c[3] = cy1;
            redirected = TRUE;
        }
        bb = buf; SW = w; SH = h; gfx_mode = GFX_RTG;
        gfx_noclip();
    } else if (redirected) {
        bb = sv_bb; SW = sv_sw; SH = sv_sh; gfx_mode = sv_mode;
        cx0 = sv_c[0]; cy0 = sv_c[1]; cx1 = sv_c[2]; cy1 = sv_c[3];
        redirected = FALSE;
    }
}

/* ======================= gemeinsam ======================= */
void gfx_clip(LONG x0, LONG y0, LONG x1, LONG y1)
{
    cx0 = x0 < 0 ? 0 : x0;
    cy0 = y0 < 0 ? 0 : y0;
    cx1 = x1 > SW ? SW : x1;
    cy1 = y1 > SH ? SH : y1;
}

void gfx_noclip(void)
{
    gfx_clip(0, 0, SW, SH);
}

ULONG gfx_rgb(LONG col) { return rcol(col) & 0xFFFFFF; }

void gfx_fill(LONG x, LONG y, LONG w, LONG h, LONG col)
{
    LONG x1 = x + w, y1 = y + h;
    if (pdf_on) {                       /* PDF: Papier ist weiss, nur der Rest zaehlt */
        if (col != C_PAPER)
            pdf_rect(x, y, w, h, gfx_rgb(col));
        return;
    }
    if (x < cx0) x = cx0;
    if (y < cy0) y = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x >= x1 || y >= y1)
        return;
    if (gfx_mode == GFX_RTG)
        rtg_fill(x, y, x1, y1, rcol(col));
    else if (col == C_CANVAS)       /* heller als das Ribbon: Grau/Weiss im Wechsel */
        ecs_fill2(x, y, x1, y1, ecs_col[C_CANVAS], 0x5555, 2);
    else
        ecs_fill(x, y, x1, y1, ecol(col));
}

void gfx_glyph(LONG x, LONG y, Glyph *g, LONG col, LONG mid)
{
    if (x >= cx1 || x + g->w <= cx0 || y >= cy1 || y + g->h + 1 <= cy0)
        return;                         /* ganz ausserhalb: nichts zu tun */
    if (gfx_mode == GFX_RTG) {
        if (g->cov)
            rtg_glyph(x, y, g, rcol(col));
    } else if (g->m_full)
        ecs_glyph(x, y, g, ecol(col), mid >= 0 ? ecol(mid) : -1);
}

void gfx_image(LONG x, LONG y, LONG w, LONG h, const ULONG *px)
{
    LONG i, j, i0 = 0, j0 = 0, i1 = w, j1 = h;
    if (x < cx0) i0 = cx0 - x;
    if (y < cy0) j0 = cy0 - y;
    if (x + i1 > cx1) i1 = cx1 - x;
    if (y + j1 > cy1) j1 = cy1 - y;
    if (i0 >= i1 || j0 >= j1)
        return;
    if (gfx_mode == GFX_RTG) {
        for (j = j0; j < j1; j++)
            memcpy(bb + (y + j) * SW + x + i0, px + j * w + i0, (i1 - i0) * 4);
        return;
    }
    /* ECS: geordnetes Raster; je zwei Zeilen gleich, damit Interlace nicht flimmert */
    {
        static const UBYTE bay[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
        if (gfx_planes > 2) {               /* farbig: Raster um die aehnlichste Farbe, wortweise */
            static const UBYTE amp[9] = { 0, 0, 0, 12, 10, 7, 5, 4, 3 };
            LONG am = amp[gfx_planes], k;
            for (j = j0; j < j1; j++) {
                const ULONG *s = px + j * w;
                LONG yy = y + j;
                const UBYTE *bt = bay[(yy >> 1) & 3];
                UWORD acc[8], m = 0;
                memset(acc, 0, sizeof(acc));
                for (i = i0; i < i1; i++) {
                    ULONG v = s[i];
                    LONG xx = x + i, t = (bt[xx & 3] * 2 - 15) * am / 2, c;
                    LONG r = (LONG)(v >> 16 & 255) + t, g = (LONG)(v >> 8 & 255) + t, b = (LONG)(v & 255) + t;
                    UWORD bit = 0x8000 >> (xx & 15);
                    if (r < 0) r = 0; else if (r > 255) r = 255;
                    if (g < 0) g = 0; else if (g > 255) g = 255;
                    if (b < 0) b = 0; else if (b > 255) b = 255;
                    c = lut_pen(r, g, b);
                    m |= bit;
                    for (k = 0; c; k++, c >>= 1)
                        if (c & 1)
                            acc[k] |= bit;
                    if ((xx & 15) == 15 || i == i1 - 1) {
                        for (k = 0; k < gfx_planes; k++) {
                            UWORD *p = (UWORD *)(pl[k] + yy * bpr) + (xx >> 4);
                            *p = (*p & ~m) | acc[k];
                            acc[k] = 0;
                        }
                        m = 0;
                    }
                }
            }
            return;
        }
        for (j = j0; j < j1; j++) {
            const ULONG *s = px + j * w;
            LONG yy = y + j;
            const UBYTE *bt = bay[(yy >> 1) & 3];
            for (i = i0; i < i1; i++) {
                ULONG v = s[i];
                LONG xx = x + i, t = bt[xx & 3];
                LONG l = (((v >> 16) & 255) * 77 + ((v >> 8) & 255) * 150 + (v & 255) * 29) >> 8;
                LONG c;
                if (l < 184)
                    c = (l * 16 / 184) > t ? 0 : 1;           /* Schwarz..Grau */
                else
                    c = ((l - 184) * 16 / 72) > t ? 2 : 0;    /* Grau..Weiss */
                put(yy, xx >> 4, (UWORD)(0x8000 >> (xx & 15)), c);
            }
        }
    }
}

void gfx_flush(LONG x, LONG y, LONG w, LONG h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SW) w = SW - x;
    if (y + h > SH) h = SH - y;
    if (w <= 0 || h <= 0)
        return;
    if (gfx_mode == GFX_RTG)
        rtg_flush(x, y, w, h);
    else
        ecs_flush(x, y, w, h);
}

void gfx_scroll(LONG x, LONG y, LONG w, LONG h, LONG dy)
{
    LONG j, n, ad = dy < 0 ? -dy : dy;
    if (x < cx0) { w -= cx0 - x; x = cx0; }
    if (x + w > cx1) w = cx1 - x;
    if (y < 0) { h += y; y = 0; }
    if (y + h > SH) h = SH - y;
    if (w <= 0 || ad >= h)
        return;
    n = h - ad;                             /* bewegte Zeilen */
    if (gfx_mode == GFX_RTG) {
        for (j = 0; j < n; j++) {
            LONG r = dy > 0 ? n - 1 - j : j;    /* Reihenfolge je Richtung */
            LONG src = dy > 0 ? y + r : y + ad + r, dst = src + dy;
            memmove(bb + dst * SW + x, bb + src * SW + x, w * 4);
        }
        /* PiStorm-RTG: Blitter (ClipBlit) war langsamer als neu uebertragen */
        rtg_flush(x, dy > 0 ? y + ad : y, w, n);
        return;
    } else {
        LONG b0 = (x >> 4) << 1, b1 = ((x + w + 15) >> 4) << 1, k;
        for (k = 0; k < gfx_planes; k++)
            for (j = 0; j < n; j++) {
                LONG r = dy > 0 ? n - 1 - j : j;
                LONG src = dy > 0 ? y + r : y + ad + r, dst = src + dy;
                memmove(pl[k] + dst * bpr + b0, pl[k] + src * bpr + b0, b1 - b0);
            }
        /* der Blitter arbeitet auf ganzen Worten: Rand mitnehmen */
        w = (b1 - b0) << 3;
        x = b0 << 3;
        if (gfx_planes > 2) {           /* viele Farben: die Anzeige belegt das Chip-RAM, nur schreiben ist schneller */
            ecs_flush(x, dy > 0 ? y + ad : y, w, n);
            return;
        }
    }
    ClipBlit(win->RPort, x, dy > 0 ? y : y + ad, win->RPort, x, dy > 0 ? y + ad : y, w, n, 0xC0);
}

/* gedrueckter Knopf: nur auf dem Schirm hervorheben, der Puffer bleibt wie er war;
   gfx_flush() ueber dieselbe Flaeche nimmt es zurueck */
void gfx_press(LONG x, LONG y, LONG w, LONG h)
{
    LONG i, j;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SW) w = SW - x;
    if (y + h > SH) h = SH - y;
    if (w <= 0 || h <= 0)
        return;
    if (gfx_mode == GFX_RTG) {
        ULONG *sv = malloc(w * h * 4), acc = rcol(C_ACCENT), half = (acc >> 1) & 0x7F7F7F;
        if (!sv)
            return;
        for (j = 0; j < h; j++) {
            ULONG *p = bb + (y + j) * SW + x;
            memcpy(sv + j * w, p, w * 4);
            for (i = 0; i < w; i++)
                p[i] = !i || !j || i == w - 1 || j == h - 1 ? acc : (((p[i] >> 1) & 0x7F7F7F) + half) | 0xFF000000;
        }
        rtg_flush(x, y, w, h);
        for (j = 0; j < h; j++)
            memcpy(bb + (y + j) * SW + x, sv + j * w, w * 4);
        free(sv);
    } else {
        LONG k, n;
        WaitBlit();
        for (n = 0; n < 2; n++) {           /* umkehren, zeigen, wieder umkehren */
            for (k = 0; k < 2; k++)
                for (j = y; j < y + h; j++) {
                    UBYTE *p = pl[k] + j * bpr;
                    LONG b0 = x >> 3, b1 = (x + w - 1) >> 3;
                    UBYTE m0 = 0xFF >> (x & 7), m1 = 0xFF << (7 - ((x + w - 1) & 7));
                    if (b0 == b1)
                        p[b0] ^= m0 & m1;
                    else {
                        p[b0] ^= m0;
                        for (i = b0 + 1; i < b1; i++)
                            p[i] ^= 0xFF;
                        p[b1] ^= m1;
                    }
                }
            if (!n)
                ecs_flush(x, y, w, h);
        }
    }
}

struct Screen *gfx_screen(void)
{
    return scr ? scr : wbs;
}

const char *gfx_name(void)
{
    if (gfx_mode == GFX_ECS)
        return "ECS";
    if (gfx_inwin)
        return P96Base ? "P96 Workbench" : "CGX Workbench";
    return P96Base ? "RTG P96" : "RTG CGX";
}

/* Mauskoordinaten einer Nachricht auf den Innenbereich beziehen */
void gfx_msg(struct IntuiMessage *m)
{
    kbd_fix(m);
    if (gfx_inwin) {
        m->MouseX -= ox;
        m->MouseY -= oy;
    }
}

/* Fenstergroesse geaendert? Dann neuer Puffer, TRUE: alles neu zeichnen */
BOOL gfx_resized(void)
{
    LONG w, h;
    ULONG *n;
    if (!gfx_inwin)
        return FALSE;
    w = win->Width - win->BorderLeft - win->BorderRight;
    h = win->Height - win->BorderTop - win->BorderBottom;
    if ((w == SW && h == SH) || w < 64 || h < 64)
        return FALSE;
    if (!(n = AllocVec(w * h * 4, MEMF_ANY)))
        return FALSE;
    FreeVec(bb);
    bb = n;
    SW = w;
    SH = h;
    ox = win->BorderLeft;
    oy = win->BorderTop;
    gfx_noclip();
    return TRUE;
}

static BOOL open_window(void)
{
    win = OpenWindowTags(NULL,
        WA_CustomScreen, (ULONG)scr,
        WA_Left, 0, WA_Top, 0, WA_Width, SW, WA_Height, SH,
        WA_Backdrop, TRUE, WA_Borderless, TRUE,
        WA_Activate, TRUE, WA_ReportMouse, TRUE, WA_NewLookMenus, TRUE,
        WA_IDCMP, IDCMP_VANILLAKEY | IDCMP_RAWKEY | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE |
                  IDCMP_MENUPICK | IDCMP_INTUITICKS,
        TAG_DONE);
    return win != NULL;
}

static BOOL wb_is_rtg(void);
#define wb_is_rtg_any wb_is_rtg
static void open_libs(void);

/* Kann AmiWordCraft als Fenster auf der Workbench laufen? (nur Grafikkarte, > 8 Bit) */
BOOL gfx_wb_ok(void)
{
    open_libs();
    return (P96Base || CyberGfxBase) && wb_is_rtg();
}
ULONG gfx_modeid = INVALID_ID;       /* tatsaechlich geoeffneter Modus */

/* Nominale Groesse eines Modus */
static BOOL mode_size(ULONG id, LONG *w, LONG *h)
{
    struct DimensionInfo di;
    if (!GetDisplayInfoData(NULL, (UBYTE *)&di, sizeof(di), DTAG_DIMS, id))
        return FALSE;
    *w = di.Nominal.MaxX - di.Nominal.MinX + 1;
    *h = di.Nominal.MaxY - di.Nominal.MinY + 1;
    return TRUE;
}

/* Grafikkarten-Modus? Dann Tiefe in *depth */
static BOOL mode_rtg(ULONG id, LONG *depth)
{
    *depth = 0;
    if (P96Base && p96GetModeIDAttr(id, P96IDA_ISP96)) {
        *depth = p96GetModeIDAttr(id, P96IDA_DEPTH);
        return TRUE;
    }
    if (CyberGfxBase && IsCyberModeID(id)) {
        *depth = GetCyberIDAttr(CYBRIDATTR_DEPTH, id);
        return TRUE;
    }
    return FALSE;
}

static void open_libs(void)
{
    if (!P96Base && !CyberGfxBase) {
        P96Base = OpenLibrary("Picasso96API.library", 2);
        if (!P96Base)
            CyberGfxBase = OpenLibrary("cybergraphics.library", 41);
    }
}

/* Gibt es 32-Bit-Modi? Dann die gleichen Aufloesungen in 24 Bit nicht doppelt anbieten */
static BOOL have32(void)
{
    static LONG known = -1;
    ULONG id = INVALID_ID;
    LONG d;
    if (known >= 0)
        return known;
    known = 0;
    while ((id = NextDisplayInfo(id)) != (ULONG)INVALID_ID)
        if (mode_rtg(id, &d) && d == 32) {
            known = 1;
            break;
        }
    return known;
}

/* Nur sinnvolle Modi: Grafikkarte mit 15/16/24/32 Bit ab 800x600,
   ohne Grafikkarte Chipsatz-Modi ab 640x400 mit 4 Farben */
BOOL gfx_mode_ok(ULONG id)
{
    LONG w, h, d;
    ULONG mon = id & MONITOR_ID_MASK;
    if (id == (ULONG)INVALID_ID || ModeNotAvailable(id) || !mode_size(id, &w, &h))
        return FALSE;
    open_libs();
    if (mode_rtg(id, &d))
        return (d == 32 || d == 16 || d == 15 || (d == 24 && !have32())) &&
               w >= 800 && h >= 600 && w <= 2560 && h <= 1600;
    if (P96Base || CyberGfxBase)
        if (wb_is_rtg_any())
            return FALSE;                   /* mit Grafikkarte: nur RTG anbieten */
    {   /* Chipsatz: jeder Monitortreiber (PAL, NTSC, DblPAL, Multiscan, HighGFX ...)
           mit mindestens 640x400 und 4 Farben; kein HAM/EHB/Dual-Playfield */
        struct DimensionInfo di;
        struct DisplayInfo dinf;
        (void)mon;
        if (!GetDisplayInfoData(NULL, (UBYTE *)&di, sizeof(di), DTAG_DIMS, id) || di.MaxDepth < 2)
            return FALSE;
        if (GetDisplayInfoData(NULL, (UBYTE *)&dinf, sizeof(dinf), DTAG_DISP, id) &&
            (dinf.PropertyFlags & (DIPF_IS_HAM | DIPF_IS_EXTRAHALFBRITE | DIPF_IS_DUALPF)))
            return FALSE;
        return w >= 640 && h >= 400 && w <= 2048 && h <= 1600;
    }
}

static ULONG mode_filter(struct Hook *h, struct ScreenModeRequester *req, ULONG id)
{
    (void)h; (void)req;
    return gfx_mode_ok(id);
}

/* asl-Requester; INVALID_ID bei Abbruch. Ohne eigenen Bildschirm auf der Workbench */
ULONG gfx_choose_mode(ULONG initial, const char *title, const char *ok, const char *cancel)
{
    struct Library *AslBase = OpenLibrary("asl.library", 38);
    struct ScreenModeRequester *rq;
    struct Hook hook;
    ULONG res = INVALID_ID;
    if (!AslBase)
        return res;
    open_libs();
    memset(&hook, 0, sizeof(hook));
    hook.h_Entry = (HOOKFUNC)HookEntry;
    hook.h_SubEntry = (HOOKFUNC)mode_filter;
    rq = AllocAslRequestTags(ASL_ScreenModeRequest,
        ASLSM_TitleText, (ULONG)title, ASLSM_PositiveText, (ULONG)ok, ASLSM_NegativeText, (ULONG)cancel,
        ASLSM_InitialDisplayID, initial != (ULONG)INVALID_ID ? initial : 0,
        ASLSM_FilterFunc, (ULONG)&hook,
        scr ? ASLSM_Screen : TAG_IGNORE, (ULONG)scr,
        ASLSM_InitialHeight, scr && scr->Height < 500 ? scr->Height - 40 : 360,
        TAG_DONE);
    if (rq) {
        if (AslRequestTags(rq, TAG_DONE) && gfx_mode_ok(rq->sm_DisplayID))
            res = rq->sm_DisplayID;
        FreeAslRequest(rq);
    }
    CloseLibrary(AslBase);
    return res;
}

static LONG mode_planes(ULONG id)
{
    struct DimensionInfo di;
    if (id == (ULONG)INVALID_ID || !GetDisplayInfoData(NULL, (UBYTE *)&di, sizeof(di), DTAG_DIMS, id))
        return 2;
    return di.MaxDepth > 8 ? 8 : di.MaxDepth < 2 ? 2 : di.MaxDepth;
}
LONG gfx_max_planes(void) { return mode_planes(gfx_modeid); }

static BOOL open_ecs(ULONG want_id)
{
    static UWORD pens[] = { (UWORD)~0 };
    static ULONG pal[256 * 3 + 3];      /* zwei Abschnitte: 0-15 und ab 20 */
    ULONG id = PAL_MONITOR_ID | HIRESLACE_KEY;
    LONG i, h = 512, w;
    if (want_id != (ULONG)INVALID_ID && mode_size(want_id, &w, &h))
        id = want_id;
    else if (ModeNotAvailable(id)) {
        id = HIRESLACE_KEY;
        h = 400;
    }
    w = 640;
    {   /* Groesse wie in den Overscan-Prefs (Text-Overscan), sonst passt das Bild nicht auf den Monitor */
        struct Rectangle r;
        if (QueryOverscan(id, &r, OSCAN_TEXT)) {
            w = r.MaxX - r.MinX + 1;
            h = r.MaxY - r.MinY + 1;
        }
        if (w < 320) w = 640;
        if (h < 200) h = 400;
        w &= ~15;                       /* Puffer arbeitet in 16-Pixel-Worten */
    }
    if (gfx_planes > mode_planes(id))
        gfx_planes = mode_planes(id);
    if (gfx_planes < 2)
        gfx_planes = 2;
again:                                  /* zu wenig Chip-RAM: mit weniger Farben noch einmal */
    {
        ULONG *p = pal;
        LONG n = 1L << gfx_planes;
        make_pal();
        memset(lut, 0, sizeof(lut));
        for (i = 0; i < n; i++) {
            if (i == SPR0)
                i = SPR1;
            if (i == 0 || i == SPR1)
                *p++ = (i ? n - SPR1 : n < SPR0 ? n : SPR0) << 16 | i;
            *p++ = ((ecs_rgb[i] >> 16) & 255) * 0x01010101;
            *p++ = ((ecs_rgb[i] >> 8) & 255) * 0x01010101;
            *p++ = (ecs_rgb[i] & 255) * 0x01010101;
        }
        *p = 0;
    }
    scr = OpenScreenTags(NULL,
        SA_DisplayID, id,
        SA_Width, w, SA_Height, h, SA_Depth, gfx_planes,
        SA_Overscan, OSCAN_TEXT,
        SA_Colors32, (ULONG)pal,
        SA_Quiet, TRUE, SA_ShowTitle, FALSE,
        SA_Type, CUSTOMSCREEN, SA_Draggable, FALSE,
        SA_Interleaved, FALSE,
        SA_Pens, (ULONG)pens,       /* Standard-Stifte: Requester im OS-Look */
        SA_Title, (ULONG)"AmiWordCraft",
        TAG_DONE);
    if (!scr && gfx_planes > 2) {
        gfx_planes--;
        goto again;
    }
    if (!scr)
        return FALSE;
    SW = scr->Width & ~15;
    SH = scr->Height;
    bpr = SW >> 3;
    {   /* nur eine echte planare Chipsatz-BitMap darf direkt beschrieben werden */
        struct BitMap *bm = scr->RastPort.BitMap;
        BOOL planar = GetBitMapAttr(bm, BMA_DEPTH) == (ULONG)gfx_planes;
        if (P96Base && p96GetBitMapAttr(bm, P96BMA_ISP96))
            planar = FALSE;
        if (CyberGfxBase && GetCyberMapAttr(bm, CYBRMATTR_ISCYBERGFX))
            planar = FALSE;
        if (!planar && !(chk = AllocVec(SW, MEMF_ANY)))
            return FALSE;
    }
    for (i = 0; i < gfx_planes; i++)
        if (!(pl[i] = AllocVec(bpr * SH, MEMF_ANY | MEMF_CLEAR)))
            return FALSE;
    gfx_mode = GFX_ECS;
    gfx_modeid = id;
    return open_window();
}

static BOOL open_rtg(ULONG want_id)
{
    struct Screen *wb;
    struct TagItem t[5];
    ULONG id;
    if (want_id != (ULONG)INVALID_ID && mode_size(want_id, &SW, &SH)) {
        id = want_id;
        goto have;
    }
    if (!(wb = LockPubScreen(NULL)))
        return FALSE;
    SW = wb->Width > 1920 ? 1920 : wb->Width;
    SH = wb->Height > 1080 ? 1080 : wb->Height;
    UnlockPubScreen(NULL, wb);
    /* 32 Bit, sonst 24 oder 16 Bit (Karten mit wenig Speicher, z. B. CyberVision PPC
       bei 1920x1080); notfalls kleinere Aufloesungen. p96WritePixelArray wandelt. */
    {
        static const UWORD sz[][2] = { { 0, 0 }, { 1280, 1024 }, { 1024, 768 }, { 800, 600 } };
        static const UBYTE dep[] = { 32, 24, 16, 15 };
        LONG s, d, w0 = SW, h0 = SH;
        id = INVALID_ID;
        for (s = 0; s < 4 && id == (ULONG)INVALID_ID; s++) {
            if (s) {
                if (sz[s][0] > w0 || sz[s][1] > h0)
                    continue;
                SW = sz[s][0];
                SH = sz[s][1];
            }
            for (d = 0; d < 4 && id == (ULONG)INVALID_ID; d++) {
                if (P96Base) {
                    t[0].ti_Tag = P96BIDTAG_NominalWidth;  t[0].ti_Data = SW;
                    t[1].ti_Tag = P96BIDTAG_NominalHeight; t[1].ti_Data = SH;
                    t[2].ti_Tag = P96BIDTAG_Depth;         t[2].ti_Data = dep[d];
                    t[3].ti_Tag = P96BIDTAG_FormatsAllowed;
                    t[3].ti_Data = RGBFF_TRUEALPHA | RGBFF_TRUECOLOR | RGBFF_HICOLOR;
                    t[4].ti_Tag = TAG_DONE;
                    id = p96BestModeIDTagList(t);
                } else {
                    t[0].ti_Tag = CYBRBIDTG_NominalWidth;  t[0].ti_Data = SW;
                    t[1].ti_Tag = CYBRBIDTG_NominalHeight; t[1].ti_Data = SH;
                    t[2].ti_Tag = CYBRBIDTG_Depth;         t[2].ti_Data = dep[d];
                    t[3].ti_Tag = TAG_DONE;
                    id = BestCModeIDTagList(t);
                }
                if (id != (ULONG)INVALID_ID) {     /* BestModeID liefert auch tiefere Modi */
                    LONG md;
                    if (!mode_rtg(id, &md) || md < 15)
                        id = INVALID_ID;
                }
            }
        }
    }
    if (id == (ULONG)INVALID_ID)
        return FALSE;
have:
    {
        LONG md = 24;
        if (!mode_rtg(id, &md) || md < 15)
            md = 24;
        scr = OpenScreenTags(NULL,
        SA_DisplayID, id,
        SA_Width, SW, SA_Height, SH, SA_Depth, md,
        SA_Quiet, TRUE, SA_ShowTitle, FALSE,
        SA_Type, CUSTOMSCREEN,
        SA_Title, (ULONG)"AmiWordCraft",
        SA_LikeWorkbench, TRUE,
        TAG_DONE);
    }
    if (!scr)
        return FALSE;
    SW = scr->Width;
    SH = scr->Height;
    if (!(bb = AllocVec(SW * SH * 4, MEMF_ANY)))
        return FALSE;
    gfx_mode = GFX_RTG;
    gfx_modeid = id;
    return open_window();
}

/* Workbench auf RTG? (dann gibt es eine Grafikkarte) */
static BOOL wb_is_rtg(void)
{
    struct Screen *wb = LockPubScreen(NULL);
    BOOL r = FALSE;
    if (wb) {
        r = GetBitMapAttr(wb->RastPort.BitMap, BMA_DEPTH) > 8;
        UnlockPubScreen(NULL, wb);
    }
    return r;
}

/* Fenster auf der Workbench; Lage und Groesse in ENVARC:AmiWordCraft/window ("x y b h") */
/* Warum das Workbench-Fenster nicht aufging (leer: ging auf oder nicht versucht) */
char gfx_wb_err[160];

static BOOL open_wbwin(void)
{
    LONG l, t, w, h, top;
    char b[48];
    if (!(wbs = LockPubScreen(NULL))) {
        strcpy(gfx_wb_err, "no default public screen");
        return FALSE;
    }
    sprintf(gfx_wb_err, "screen %ldx%ld, %ld bit", (long)wbs->Width, (long)wbs->Height,
            (long)GetBitMapAttr(wbs->RastPort.BitMap, BMA_DEPTH));
    if (GetBitMapAttr(wbs->RastPort.BitMap, BMA_DEPTH) <= 8) {
        strcat(gfx_wb_err, ": 15 bit or more needed");
        return FALSE;
    }
    top = wbs->BarHeight + 1;
    w = wbs->Width * 9 / 10;
    h = (wbs->Height - top) * 9 / 10;
    l = (wbs->Width - w) / 2;
    t = top + (wbs->Height - top - h) / 2;
    if (GetVar((STRPTR)"AmiWordCraft/window", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) > 0) {
        char *p = b;
        l = strtol(p, &p, 10); t = strtol(p, &p, 10);
        w = strtol(p, &p, 10); h = strtol(p, &p, 10);
    }
    if (w > wbs->Width) w = wbs->Width;
    if (h > wbs->Height - top) h = wbs->Height - top;
    if (w < 800) w = wbs->Width < 800 ? wbs->Width : 800;
    if (h < 600) h = wbs->Height - top < 600 ? wbs->Height - top : 600;
    if (l < 0 || l + w > wbs->Width) l = wbs->Width - w;
    if (t < top || t + h > wbs->Height) t = wbs->Height - h;
    win = OpenWindowTags(NULL,
        WA_PubScreen, (ULONG)wbs,
        WA_Left, l, WA_Top, t, WA_Width, w, WA_Height, h,
        WA_Title, (ULONG)"AmiWordCraft", WA_ScreenTitle, (ULONG)"AmiWordCraft",
        WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE,
        WA_SizeGadget, TRUE, WA_SizeBBottom, TRUE,
        WA_MinWidth, 640, WA_MinHeight, 480, WA_MaxWidth, ~0, WA_MaxHeight, ~0,
        WA_SmartRefresh, TRUE, WA_NoCareRefresh, TRUE,
        WA_Activate, TRUE, WA_ReportMouse, TRUE, WA_NewLookMenus, TRUE,
        WA_IDCMP, IDCMP_VANILLAKEY | IDCMP_RAWKEY | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE |
                  IDCMP_MENUPICK | IDCMP_INTUITICKS | IDCMP_CLOSEWINDOW | IDCMP_NEWSIZE,
        TAG_DONE);
    if (!win) {
        sprintf(gfx_wb_err + strlen(gfx_wb_err), ": window %ldx%ld at %ld,%ld refused", (long)w, (long)h, (long)l, (long)t);
        return FALSE;
    }
    ox = win->BorderLeft;
    oy = win->BorderTop;
    SW = win->Width - ox - win->BorderRight;
    SH = win->Height - oy - win->BorderBottom;
    if (!(bb = AllocVec(SW * SH * 4, MEMF_ANY))) {
        sprintf(gfx_wb_err + strlen(gfx_wb_err), ": not enough memory (%ld KB in one block)", (long)(SW * SH * 4 / 1024));
        return FALSE;
    }
    gfx_wb_err[0] = 0;
    gfx_inwin = TRUE;
    gfx_mode = GFX_RTG;
    gfx_modeid = INVALID_ID;
    return TRUE;
}

/* Titel des Workbench-Fensters (Dokumentname); s muss gueltig bleiben */
void gfx_title(const char *s)
{
    if (gfx_inwin)
        SetWindowTitles(win, (UBYTE *)s, (UBYTE *)~0);
}

/* want: -1 automatisch, GFX_ECS/GFX_RTG/GFX_WB; modeid: gewaehlter Modus oder INVALID_ID */
BOOL gfx_open(LONG want, ULONG modeid)
{
    LONG d;
    open_libs();
    if (want == GFX_WB) {
        if (!P96Base && !CyberGfxBase)
            strcpy(gfx_wb_err, "neither Picasso96 nor CyberGraphX found");
        else if (open_wbwin())
            goto ok;
        gfx_close();                    /* keine RTG-Workbench: eigener Bildschirm */
        open_libs();
        want = -1;
    }
    if (modeid != (ULONG)INVALID_ID && want < 0 && gfx_mode_ok(modeid))
        want = mode_rtg(modeid, &d) ? GFX_RTG : GFX_ECS;
    else
        modeid = INVALID_ID;
    if (want < 0)
        want = (P96Base || CyberGfxBase) && wb_is_rtg() ? GFX_RTG : GFX_ECS;
    if (want == GFX_RTG && (P96Base || CyberGfxBase)) {
        if (open_rtg(modeid))
            goto ok;
        gfx_close();
        open_libs();
        modeid = INVALID_ID;
    }
    if (!open_ecs(want == GFX_ECS ? modeid : INVALID_ID))
        return FALSE;
ok:
    gfx_noclip();
    return TRUE;
}

void gfx_close(void)
{
    LONG i;
    if (win && gfx_inwin) {             /* Lage und Groesse fuer den naechsten Start */
        char b[48];
        sprintf(b, "%ld %ld %ld %ld", (long)win->LeftEdge, (long)win->TopEdge, (long)win->Width, (long)win->Height);
        SetVar((STRPTR)"AmiWordCraft/window", (STRPTR)b, -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
    }
    if (win) { CloseWindow(win); win = NULL; }
    if (wbs) { UnlockPubScreen(NULL, wbs); wbs = NULL; }
    gfx_inwin = FALSE;
    ox = oy = 0;
    if (scr) { CloseScreen(scr); scr = NULL; }
    if (bb) { FreeVec(bb); bb = NULL; }
    if (chk) { FreeVec(chk); chk = NULL; }
    for (i = 0; i < 8; i++)
        if (pl[i]) { FreeVec(pl[i]); pl[i] = NULL; }
    if (P96Base) { CloseLibrary(P96Base); P96Base = NULL; }
    if (CyberGfxBase) { CloseLibrary(CyberGfxBase); CyberGfxBase = NULL; }
}

/* ======================= Zeit ======================= */
struct Device *TimerBase;
static struct timerequest tr;
static ULONG efreq;

BOOL tmr_open(void)
{
    struct EClockVal ev;
    if (OpenDevice("timer.device", UNIT_ECLOCK, (struct IORequest *)&tr, 0))
        return FALSE;
    TimerBase = tr.tr_node.io_Device;
    efreq = ReadEClock(&ev);
    return TRUE;
}

void tmr_close(void)
{
    if (TimerBase) {
        CloseDevice((struct IORequest *)&tr);
        TimerBase = NULL;
    }
}

ULONG tmr_us(void)
{
    struct EClockVal ev;
    unsigned long long t;
    if (!TimerBase)
        return 0;
    ReadEClock(&ev);
    t = ((unsigned long long)ev.ev_hi << 32) | ev.ev_lo;
    return (ULONG)(t * 1000000ULL / efreq);
}
