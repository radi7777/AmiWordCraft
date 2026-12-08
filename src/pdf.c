/*
 * pdf.c - PDF-Export ueber den Druckweg
 *
 * view_print_* zeichnet die Seiten bei 288 dpi (1 Pixel = 1/4 Punkt);
 * solange pdf_on gilt, landen font_char, gfx_fill und Bilder hier als
 * PDF-Operatoren statt als Pixel. Schriften werden ganz eingebettet
 * (Type0/Identity-H, Glyphen-IDs, ToUnicode fuer Suchen und Kopieren),
 * JPEGs unveraendert (DCTDecode), alles andere als Flate-RGB.
 */
#include <exec/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "awc.h"
#include "doc.h"
#include "pdf.h"
#include "view.h"
#include "zlib.h"
#include "stb_truetype.h"
#include "stb_image.h"

BOOL pdf_on;
LONG pdf_tscale = 256;

typedef struct Buf { char *b; LONG n, cap; BOOL err; } Buf;

static void bput(Buf *s, const void *p, LONG n)
{
    if (s->err)
        return;
    if (s->n + n + 1 > s->cap) {
        LONG c = s->cap * 2 + n + 4096;
        char *nb = realloc(s->b, c);
        if (!nb) { s->err = TRUE; return; }
        s->b = nb;
        s->cap = c;
    }
    memcpy(s->b + s->n, p, n);
    s->n += n;
}
static void bs(Buf *s, const char *t) { bput(s, t, strlen(t)); }
static void bl(Buf *s, long v) { char t[16]; sprintf(t, "%ld", v); bs(s, t); }
/* Hundertstel als Dezimalzahl */
static void bh(Buf *s, long v)
{
    char t[24];
    if (v < 0) { bs(s, "-"); v = -v; }
    if (v % 100)
        sprintf(t, "%ld.%02ld ", v / 100, v % 100);
    else
        sprintf(t, "%ld ", v / 100);
    bs(s, t);
}

/* ---- Objekte ---- */
#define MAXOBJ 4096
static Buf out;
static LONG ooff[MAXOBJ], nobj;     /* Objekt n: ooff[n] (0 = noch nicht geschrieben) */
static LONG reserve(void) { return nobj + 1 < MAXOBJ ? ++nobj : 0; }
static void obj_begin(LONG n) { if (n > 0 && n < MAXOBJ) ooff[n] = out.n; bl(&out, n); bs(&out, " 0 obj\n"); }
static void obj_end(void) { bs(&out, "\nendobj\n"); }

/* Strom, mit zlib gepackt, wenn es sich lohnt; extra: weitere Eintraege im Woerterbuch */
/* zlib-Strom (mit Kopf, wie FlateDecode ihn erwartet); 0 bei Fehler */
static LONG pack(const void *d, LONG len, UBYTE **out_c)
{
    z_stream s;
    LONG r = 0;
    UBYTE *c;
    memset(&s, 0, sizeof(s));
    *out_c = NULL;
    if (deflateInit(&s, 6) != Z_OK)
        return 0;
    if ((c = malloc(deflateBound(&s, len)))) {
        s.next_in = (Bytef *)d;
        s.avail_in = len;
        s.next_out = c;
        s.avail_out = deflateBound(&s, len);
        if (deflate(&s, Z_FINISH) == Z_STREAM_END) {
            r = s.total_out;
            *out_c = c;
        } else
            free(c);
    }
    deflateEnd(&s);
    return r;
}

static void stream(LONG n, const void *d, LONG len, const char *extra, BOOL zip)
{
    UBYTE *c = NULL;
    LONG cl = zip ? pack(d, len, &c) : 0;
    BOOL z = c && cl > 0 && cl < len;
    obj_begin(n);
    bs(&out, "<< /Length ");
    bl(&out, z ? (long)cl : (long)len);
    if (z) bs(&out, " /Filter /FlateDecode");
    if (extra) bs(&out, extra);
    bs(&out, " >>\nstream\n");
    bput(&out, z ? (const void *)c : d, z ? (LONG)cl : len);
    bs(&out, "\nendstream");
    obj_end();
    free(c);
}

/* ---- Schriften ---- */
typedef struct PF {
    const UBYTE *data;
    LONG len, obj, upem;
    stbtt_fontinfo *fi;
    char name[48];
    UWORD *gid, *uni;           /* benutzte Glyphen mit ihrem Zeichen */
    LONG ng, cap;
} PF;
#define NPF 24
static PF pf[NPF];
static LONG npf;

/* ---- Bilder ---- */
static LONG imobj[IMG_MAX];

/* ---- Seiten ---- */
static Buf pg;                  /* Inhalt der aktuellen Seite */
static LONG pages[1024], npages, page_hh;  /* Seitenobjekte; Seitenhoehe in 1/100 pt */
#define MAXLNK 256
static struct { LONG x, y, w, h; int id; } lnk[MAXLNK];  /* Links der Seite (Pixel) */
static LONG nlnk;

/* Hyperlink-Flaeche; gleich lange Stuecke derselben Zeile werden zusammengefasst */
void pdf_link(LONG x, LONG y, LONG w, LONG h, int id)
{
    const char *u = doc_link_url(id);
    if (!u || u[0] == '#' || w <= 0)
        return;
    if (nlnk && lnk[nlnk - 1].id == id && lnk[nlnk - 1].y == y && lnk[nlnk - 1].x + lnk[nlnk - 1].w >= x - 2) {
        lnk[nlnk - 1].w = x + w - lnk[nlnk - 1].x;
        return;
    }
    if (nlnk < MAXLNK) {
        lnk[nlnk].x = x; lnk[nlnk].y = y; lnk[nlnk].w = w; lnk[nlnk].h = h; lnk[nlnk].id = id;
        nlnk++;
    }
}
static LONG pages_obj, res_obj;
static LONG cur_font, cur_size;
static ULONG cur_rgb;
static BOOL in_bt;

static PF *font_of(Font *f)
{
    LONG i;
    stbtt_fontinfo *fi = f->info;
    const char *nm;
    for (i = 0; i < npf; i++)
        if (pf[i].data == f->data)
            return &pf[i];
    if (npf == NPF || !f->len)
        return NULL;
    memset(&pf[npf], 0, sizeof(PF));
    pf[npf].data = f->data;
    pf[npf].len = f->len;
    pf[npf].fi = fi;
    pf[npf].obj = reserve();
    pf[npf].upem = (fi->data[fi->head + 18] << 8) | fi->data[fi->head + 19];
    if (pf[npf].upem <= 0)
        pf[npf].upem = 1000;
    /* Name aus der Datei, nur Buchstaben und Ziffern */
    nm = strrchr(f->path, '/');
    if (!nm) nm = strrchr(f->path, ':');
    nm = nm ? nm + 1 : f->path;
    {
        LONG k = 0;
        for (; *nm && *nm != '.' && k < 40; nm++)
            if ((*nm >= 'A' && *nm <= 'Z') || (*nm >= 'a' && *nm <= 'z') || (*nm >= '0' && *nm <= '9') || *nm == '-')
                pf[npf].name[k++] = *nm;
        pf[npf].name[k] = 0;
        if (!k)
            sprintf(pf[npf].name, "Font%ld", (long)npf);
    }
    return &pf[npf++];
}

static LONG use_glyph(PF *p, UWORD c)
{
    LONG g = stbtt_FindGlyphIndex(p->fi, c), i;
    for (i = 0; i < p->ng; i++)
        if (p->gid[i] == g)
            return g;
    if (p->ng == p->cap) {
        LONG nc = p->cap * 2 + 64;
        UWORD *a = realloc(p->gid, nc * 2), *b = a ? realloc(p->uni, nc * 2) : NULL;
        if (a) p->gid = a;
        if (!a || !b)
            return g;
        p->uni = b;
        p->cap = nc;
    }
    p->gid[p->ng] = g;
    p->uni[p->ng++] = c;
    return g;
}

static void set_rgb(ULONG rgb, BOOL stroke)
{
    LONG k;
    for (k = 16; k >= 0; k -= 8)
        bh(&pg, ((rgb >> k) & 255) * 100 / 255);
    bs(&pg, stroke ? "RG\n" : "rg\n");
}

void pdf_text(Font *f, LONG x64, LONG y, UWORD c, ULONG rgb)
{
    PF *p = f ? font_of(f) : NULL;
    LONG g, fi;
    char hx[8];
    if (!p || c == ' ' || c == '\t')
        return;
    g = use_glyph(p, c);
    fi = p - pf;
    if (!in_bt) {
        bs(&pg, "BT\n");
        in_bt = TRUE;
        cur_font = -1;
    }
    if (rgb != cur_rgb) {
        set_rgb(rgb, FALSE);
        set_rgb(rgb, TRUE);
        cur_rgb = rgb;
    }
    if (fi != cur_font || f->px * pdf_tscale != cur_size) {
        bs(&pg, "/F");
        bl(&pg, fi);
        bs(&pg, " ");
        bh(&pg, f->px * 25 * pdf_tscale / 256);     /* px bei 288 dpi -> pt */
        bs(&pg, "Tf\n");
        bs(&pg, f->fakebold ? "2 Tr " : "0 Tr ");
        if (f->fakebold) {
            bh(&pg, f->px * 25 / 30);
            bs(&pg, "w\n");
        }
        cur_font = fi;
        cur_size = f->px * pdf_tscale;
    }
    bs(&pg, "1 0 0 1 ");
    bh(&pg, x64 * 25 / 64);
    bh(&pg, page_hh - y * 25);
    sprintf(hx, "%04lX", (unsigned long)g);
    bs(&pg, "Tm <");
    bs(&pg, hx);
    bs(&pg, "> Tj\n");
}

static void end_bt(void)
{
    if (in_bt) {
        bs(&pg, "ET\n");
        in_bt = FALSE;
    }
}

void pdf_rect(LONG x, LONG y, LONG w, LONG h, ULONG rgb)
{
    if (w <= 0 || h <= 0)
        return;
    end_bt();
    if (rgb != cur_rgb) {
        set_rgb(rgb, FALSE);
        set_rgb(rgb, TRUE);
        cur_rgb = rgb;
    }
    bh(&pg, x * 25);
    bh(&pg, page_hh - (y + h) * 25);
    bh(&pg, w * 25);
    bh(&pg, h * 25);
    bs(&pg, "re f\n");
}

void pdf_image(int id, LONG x, LONG y, LONG w, LONG h)
{
    if (!doc_img(id) || w <= 0 || h <= 0)
        return;
    if (!imobj[id])
        imobj[id] = reserve();
    end_bt();
    bs(&pg, "q ");
    bh(&pg, w * 25);
    bs(&pg, "0 0 ");
    bh(&pg, h * 25);
    bh(&pg, x * 25);
    bh(&pg, page_hh - (y + h) * 25);
    bs(&pg, "cm /Im");
    bl(&pg, id);
    bs(&pg, " Do Q\n");
}

BOOL pdf_begin(void)
{
    memset(&out, 0, sizeof(out));
    memset(&pg, 0, sizeof(pg));
    memset(ooff, 0, sizeof(ooff));
    memset(imobj, 0, sizeof(imobj));
    nobj = npages = npf = 0;
    bs(&out, "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    reserve();                          /* 1: Katalog */
    pages_obj = reserve();              /* 2: Seitenbaum */
    res_obj = reserve();                /* 3: Ressourcen */
    pdf_on = TRUE;
    return !out.err;
}

void pdf_page_begin(LONG w_tw, LONG h_tw)
{
    pg.n = 0;
    pg.err = FALSE;
    nlnk = 0;
    page_hh = h_tw * 5;                 /* Twips -> 1/100 pt */
    cur_rgb = 0xFFFFFFFF;
    in_bt = FALSE;
    cur_font = -1;
    if (npages < 1024 && (pages[npages] = reserve())) {
        obj_begin(pages[npages]);
        bs(&out, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ");
        bh(&out, w_tw * 5);
        bh(&out, h_tw * 5);
        bs(&out, "] /Resources 3 0 R /Contents ");
        bl(&out, pages[npages] + 1);
        bs(&out, " 0 R /Annots ");
        bl(&out, pages[npages] + 2);
        bs(&out, " 0 R >>");
        obj_end();
        reserve();                      /* Inhalt folgt als naechstes Objekt */
        reserve();                      /* dann die Link-Liste */
        npages++;
    }
}

void pdf_page_end(void)
{
    end_bt();
    LONG i;
    if (npages && !pg.err)
        stream(pages[npages - 1] + 1, pg.b ? pg.b : "", pg.n, NULL, TRUE);
    if (!npages)
        return;
    obj_begin(pages[npages - 1] + 2);
    bs(&out, "[");
    for (i = 0; i < nlnk; i++) {
        const char *u = doc_link_url(lnk[i].id);
        bs(&out, "<< /Type /Annot /Subtype /Link /Border [0 0 0] /Rect [");
        bh(&out, lnk[i].x * 25);
        bh(&out, page_hh - (lnk[i].y + lnk[i].h) * 25);
        bh(&out, (lnk[i].x + lnk[i].w) * 25);
        bh(&out, page_hh - lnk[i].y * 25);
        bs(&out, "] /A << /S /URI /URI (");
        for (; u && *u; u++) {
            if (*u == '(' || *u == ')' || *u == '\\')
                bs(&out, "\\");
            if ((UBYTE)*u >= 32 && (UBYTE)*u < 127)
                bput(&out, u, 1);
        }
        bs(&out, ") >> >>\n");
    }
    bs(&out, "]");
    obj_end();
}

/* ---- TrueType-Teilmenge ----
 * Glyphen-IDs bleiben, unbenutzte Glyphen werden leer (glyf/loca neu);
 * nur die Tabellen, die ein PDF-Betrachter braucht. NULL: ganze Datei nehmen. */
#define RD16(p) ((ULONG)((p)[0] << 8 | (p)[1]))
#define RD32(p) ((ULONG)(p)[0] << 24 | (ULONG)(p)[1] << 16 | (ULONG)(p)[2] << 8 | (p)[3])
static void wr16(UBYTE *p, ULONG v) { p[0] = v >> 8; p[1] = v; }
static void wr32(UBYTE *p, ULONG v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

static UBYTE *ttf_subset(const UBYTE *d, LONG len, const UWORD *gids, LONG ng, LONG *olen)
{
    static const char keep[][5] = { "head", "hhea", "maxp", "hmtx", "cvt ", "fpgm", "prep", "OS/2", "name", "post" };
    const UBYTE *tab[16], *glyf = NULL, *loca = NULL, *head = NULL;
    ULONG tlen[16], tag[16], glyfl = 0;
    LONG nt = 0, ntab, i, k, n, lf, sz, pos;
    UBYTE *use, *o, *ng_loca, *ng_glyf;
    ULONG gl;
    if (len < 12 || RD32(d) != 0x00010000)
        return NULL;
    ntab = RD16(d + 4);
    if (12 + ntab * 16 > len)
        return NULL;
    for (i = 0; i < ntab; i++) {
        const UBYTE *e = d + 12 + i * 16;
        ULONG off = RD32(e + 8), l = RD32(e + 12);
        if (off > (ULONG)len || l > (ULONG)len - off)
            return NULL;
        if (!memcmp(e, "glyf", 4)) { glyf = d + off; glyfl = l; }
        else if (!memcmp(e, "loca", 4)) loca = d + off;
        else {
            if (!memcmp(e, "head", 4)) head = d + off;
            for (k = 0; k < (LONG)(sizeof(keep) / 5); k++)
                if (!memcmp(e, keep[k], 4) && nt < 14) {
                    tab[nt] = d + off;
                    tlen[nt] = l;
                    tag[nt++] = RD32(e);
                }
        }
    }
    if (!glyf || !loca || !head)
        return NULL;
    lf = RD16(head + 50);               /* indexToLocFormat */
    {
        const UBYTE *mx = NULL;
        for (i = 0; i < nt; i++)
            if (tag[i] == 0x6D617870)   /* maxp */
                mx = tab[i];
        if (!mx)
            return NULL;
        n = RD16(mx + 4);
    }
#define LOC(g) (lf ? RD32(loca + (g) * 4) : RD16(loca + (g) * 2) * 2)
    if (!(use = calloc(n, 1)))
        return NULL;
    use[0] = 1;
    for (i = 0; i < ng; i++)
        if (gids[i] < n)
            use[gids[i]] = 1;
    for (i = 0; i < n; i++) {           /* zusammengesetzte Glyphen: Teile mitnehmen (zweimal reicht fuer Schachtelung) */
        ULONG a = LOC(i), b = LOC(i + 1);
        const UBYTE *g = glyf + a;
        if (!use[i] || b <= a + 10 || b > glyfl || (WORD)RD16(g) >= 0)
            continue;
        g += 10;
        for (;;) {
            ULONG fl = RD16(g), ci = RD16(g + 2);
            if (ci < (ULONG)n && !use[ci]) {
                use[ci] = 1;
                if (ci < (ULONG)i) i = ci - 1;   /* rueckwaerts: nochmal ab dort */
            }
            g += 4 + (fl & 1 ? 4 : 2) + (fl & 8 ? 2 : fl & 0x40 ? 4 : fl & 0x80 ? 8 : 0);
            if (!(fl & 0x20) || g + 4 > glyf + b)
                break;
        }
    }
    gl = 0;
    for (i = 0; i < n; i++)
        if (use[i]) {
            ULONG a = LOC(i), b = LOC(i + 1);
            if (b > a && b <= glyfl)
                gl += (b - a + 3) & ~3;
        }
    nt += 2;                            /* + glyf, loca */
    sz = 12 + nt * 16;
    for (i = 0; i < nt - 2; i++)
        sz += (tlen[i] + 3) & ~3;
    sz += gl + ((n + 1) * 4);           /* loca immer lang */
    if (!(o = calloc(sz + 8, 1))) {
        free(use);
        return NULL;
    }
    wr32(o, 0x00010000);
    wr16(o + 4, nt);
    for (k = 0, i = 1; i * 2 <= nt; i *= 2, k++)
        ;
    wr16(o + 6, i * 16);
    wr16(o + 8, k);
    wr16(o + 10, nt * 16 - i * 16);
    pos = 12 + nt * 16;
    ng_loca = ng_glyf = NULL;
    {   /* Verzeichnis nach Tag sortiert, glyf/loca neu */
        ULONG tg[16], tl[16];
        const UBYTE *src[16];
        LONG m = nt - 2, a, b;
        for (a = 0; a < m; a++) { tg[a] = tag[a]; tl[a] = tlen[a]; src[a] = tab[a]; }
        tg[m] = 0x676C7966; tl[m] = gl; src[m] = NULL;             /* glyf */
        tg[m + 1] = 0x6C6F6361; tl[m + 1] = (n + 1) * 4; src[m + 1] = NULL;   /* loca */
        for (a = 1; a < nt; a++)
            for (b = a; b > 0 && tg[b - 1] > tg[b]; b--) {
                ULONG t = tg[b]; tg[b] = tg[b - 1]; tg[b - 1] = t;
                t = tl[b]; tl[b] = tl[b - 1]; tl[b - 1] = t;
                { const UBYTE *s = src[b]; src[b] = src[b - 1]; src[b - 1] = s; }
            }
        for (a = 0; a < nt; a++) {
            UBYTE *e = o + 12 + a * 16;
            wr32(e, tg[a]);
            wr32(e + 8, pos);
            wr32(e + 12, tl[a]);
            if (src[a])
                memcpy(o + pos, src[a], tl[a]);
            else if (tg[a] == 0x676C7966)
                ng_glyf = o + pos;
            else
                ng_loca = o + pos;
            if (tg[a] == 0x68656164)    /* head: lange loca, Pruefsumme egal */
                wr16(o + pos + 50, 1);
            pos += (tl[a] + 3) & ~3;
        }
    }
    {
        ULONG at = 0;
        for (i = 0; i < n; i++) {
            ULONG a = LOC(i), b = LOC(i + 1);
            wr32(ng_loca + i * 4, at);
            if (use[i] && b > a && b <= glyfl) {
                memcpy(ng_glyf + at, glyf + a, b - a);
                at += (b - a + 3) & ~3;
            }
        }
        wr32(ng_loca + n * 4, at);
    }
#undef LOC
    free(use);
    *olen = pos;
    return o;
}

static void write_font(PF *p)
{
    LONG fd = reserve(), ff = reserve(), cid = reserve(), tu = reserve(), i;
    int x0, y0, x1, y1, asc, desc, gap;
    BOOL cff = p->len > 4 && !memcmp(p->data, "OTTO", 4);
    Buf m;
    char ex[64];
    memset(&m, 0, sizeof(m));
    stbtt_GetFontBoundingBox(p->fi, &x0, &y0, &x1, &y1);
    stbtt_GetFontVMetrics(p->fi, &asc, &desc, &gap);
#define U(v) ((long)(v) * 1000 / p->upem)
    obj_begin(p->obj);
    bs(&out, "<< /Type /Font /Subtype /Type0 /BaseFont /");
    bs(&out, p->name);
    bs(&out, " /Encoding /Identity-H /DescendantFonts [");
    bl(&out, cid);
    bs(&out, " 0 R] /ToUnicode ");
    bl(&out, tu);
    bs(&out, " 0 R >>");
    obj_end();
    obj_begin(cid);
    bs(&out, cff ? "<< /Type /Font /Subtype /CIDFontType0 /BaseFont /" : "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /");
    bs(&out, p->name);
    bs(&out, " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> /FontDescriptor ");
    bl(&out, fd);
    bs(&out, " 0 R");
    if (!cff) bs(&out, " /CIDToGIDMap /Identity");
    bs(&out, " /W [");
    for (i = 0; i < p->ng; i++) {
        int aw, lsb;
        stbtt_GetGlyphHMetrics(p->fi, p->gid[i], &aw, &lsb);
        bl(&out, p->gid[i]);
        bs(&out, " [");
        bl(&out, U(aw));
        bs(&out, "] ");
    }
    bs(&out, "] >>");
    obj_end();
    obj_begin(fd);
    bs(&out, "<< /Type /FontDescriptor /FontName /");
    bs(&out, p->name);
    bs(&out, " /Flags 32 /FontBBox [");
    bl(&out, U(x0)); bs(&out, " "); bl(&out, U(y0)); bs(&out, " ");
    bl(&out, U(x1)); bs(&out, " "); bl(&out, U(y1));
    bs(&out, "] /ItalicAngle 0 /Ascent ");
    bl(&out, U(asc));
    bs(&out, " /Descent ");
    bl(&out, U(desc));
    bs(&out, " /CapHeight ");
    bl(&out, U(asc));
    bs(&out, " /StemV 80 ");
    bs(&out, cff ? "/FontFile3 " : "/FontFile2 ");
    bl(&out, ff);
    bs(&out, " 0 R >>");
    obj_end();
#undef U
    if (cff) {
        strcpy(ex, " /Subtype /OpenType");
        stream(ff, p->data, p->len, ex, TRUE);
    } else {
        LONG sl = 0;
        UBYTE *sub = ttf_subset(p->data, p->len, p->gid, p->ng, &sl);
        sprintf(ex, " /Length1 %ld", (long)(sub ? sl : p->len));
        stream(ff, sub ? sub : p->data, sub ? sl : p->len, ex, TRUE);
        free(sub);
    }
    /* ToUnicode: Glyph-ID -> Zeichen */
    bs(&m, "/CIDInit /ProcSet findresource begin 12 dict begin begincmap\n"
           "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
           "/CMapName /Adobe-Identity-UCS def /CMapType 2 def\n"
           "1 begincodespacerange <0000> <FFFF> endcodespacerange\n");
    for (i = 0; i < p->ng; i += 100) {
        LONG k, n = p->ng - i < 100 ? p->ng - i : 100;
        char t[24];
        bl(&m, n);
        bs(&m, " beginbfchar\n");
        for (k = i; k < i + n; k++) {
            sprintf(t, "<%04lX> <%04lX>\n", (unsigned long)p->gid[k], (unsigned long)p->uni[k]);
            bs(&m, t);
        }
        bs(&m, "endbfchar\n");
    }
    bs(&m, "endcmap CMapName currentdict /CMap defineresource pop end end\n");
    stream(tu, m.b ? m.b : "", m.n, NULL, TRUE);
    free(m.b);
}

static void write_image(LONG id)
{
    Img *im = doc_img(id);
    int w, h, n;
    char ex[120];
    if (!im || !stbi_info_from_memory(im->data, im->len, &w, &h, &n))
        return;
    if (!strcmp(im->ext, "jpeg") && (n == 1 || n == 3)) {
        sprintf(ex, " /Type /XObject /Subtype /Image /Width %ld /Height %ld /ColorSpace /%s"
                    " /BitsPerComponent 8 /Filter /DCTDecode", (long)w, (long)h, n == 1 ? "DeviceGray" : "DeviceRGB");
        stream(imobj[id], im->data, im->len, ex, FALSE);
    } else {
        UBYTE *px = stbi_load_from_memory(im->data, im->len, &w, &h, &n, 4), *rgb;
        LONG i;
        if (!px)
            return;
        if ((rgb = malloc((LONG)w * h * 3))) {
            for (i = 0; i < (LONG)w * h; i++) {     /* Transparenz auf Weiss */
                ULONG a = px[i * 4 + 3];
                rgb[i * 3]     = (px[i * 4]     * a + 255 * (255 - a)) / 255;
                rgb[i * 3 + 1] = (px[i * 4 + 1] * a + 255 * (255 - a)) / 255;
                rgb[i * 3 + 2] = (px[i * 4 + 2] * a + 255 * (255 - a)) / 255;
            }
            sprintf(ex, " /Type /XObject /Subtype /Image /Width %ld /Height %ld /ColorSpace /DeviceRGB"
                        " /BitsPerComponent 8", (long)w, (long)h);
            stream(imobj[id], rgb, (LONG)w * h * 3, ex, TRUE);
            free(rgb);
        }
        stbi_image_free(px);
    }
}

UBYTE *pdf_finish(LONG *len)
{
    LONG i, xref, info_obj = 0;
    char t[24];
    pdf_on = FALSE;
    free(pg.b);
    memset(&pg, 0, sizeof(pg));
    for (i = 0; i < npf; i++)
        write_font(&pf[i]);
    for (i = 0; i < IMG_MAX; i++)
        if (imobj[i])
            write_image(i);
    obj_begin(res_obj);
    bs(&out, "<< /Font <<");
    for (i = 0; i < npf; i++) {
        bs(&out, " /F");
        bl(&out, i);
        bs(&out, " ");
        bl(&out, pf[i].obj);
        bs(&out, " 0 R");
    }
    bs(&out, " >> /XObject <<");
    for (i = 0; i < IMG_MAX; i++)
        if (imobj[i] && ooff[imobj[i]]) {
            bs(&out, " /Im");
            bl(&out, i);
            bs(&out, " ");
            bl(&out, imobj[i]);
            bs(&out, " 0 R");
        }
    bs(&out, " >> >>");
    obj_end();
    obj_begin(pages_obj);
    bs(&out, "<< /Type /Pages /Count ");
    bl(&out, npages);
    bs(&out, " /Kids [");
    for (i = 0; i < npages; i++) {
        bl(&out, pages[i]);
        bs(&out, " 0 R ");
    }
    bs(&out, "] >>");
    obj_end();
    obj_begin(1);
    bs(&out, "<< /Type /Catalog /Pages 2 0 R >>");
    obj_end();
    if ((D->prop[PR_TITLE] || D->prop[PR_AUTHOR]) && (info_obj = reserve())) {
        obj_begin(info_obj);                /* Dokumenteigenschaften: UTF-16BE mit BOM */
        bs(&out, "<< /Producer (AmiWordCraft)");
        for (i = 0; i < 2; i++)
            if (D->prop[i]) {
                const char *q = D->prop[i];
                bs(&out, i == PR_TITLE ? " /Title <FEFF" : " /Author <FEFF");
                while (*q) {
                    UWORD c = utf8_next(&q);
                    sprintf(t, "%04lX", (unsigned long)c);
                    bs(&out, t);
                }
                bs(&out, ">");
            }
        bs(&out, " >>");
        obj_end();
    }
    xref = out.n;
    bs(&out, "xref\n0 ");
    bl(&out, nobj + 1);
    bs(&out, "\n0000000000 65535 f \n");
    for (i = 1; i <= nobj; i++) {        /* nicht geschriebene (Bild nicht lesbar): frei */
        if (ooff[i])
            sprintf(t, "%010ld 00000 n \n", (long)ooff[i]);
        else
            strcpy(t, "0000000000 65535 f \n");
        bs(&out, t);
    }
    bs(&out, "trailer\n<< /Size ");
    bl(&out, nobj + 1);
    bs(&out, " /Root 1 0 R");
    if (info_obj) {
        bs(&out, " /Info ");
        bl(&out, info_obj);
        bs(&out, " 0 R");
    }
    bs(&out, " >>\nstartxref\n");
    bl(&out, xref);
    bs(&out, "\n%%EOF\n");
    for (i = 0; i < npf; i++) {
        free(pf[i].gid);
        free(pf[i].uni);
    }
    npf = 0;
    if (out.err) {
        free(out.b);
        return NULL;
    }
    *len = out.n;
    return (UBYTE *)out.b;
}

void pdf_abort(void)
{
    LONG i;
    pdf_on = FALSE;
    free(pg.b);
    free(out.b);
    memset(&pg, 0, sizeof(pg));
    memset(&out, 0, sizeof(out));
    for (i = 0; i < npf; i++) {
        free(pf[i].gid);
        free(pf[i].uni);
    }
    npf = 0;
}
