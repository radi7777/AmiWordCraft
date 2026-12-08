/*
 * font.c - TrueType ueber stb_truetype, Glyph-Cache je Font/Groesse
 *
 * Float nur beim Rastern eines Glyphs (einmal pro Zeichen und Groesse);
 * Vorschuebe werden als Ganzzahl in 1/64 Pixel gespeichert.
 *
 * ECS (4 Farben): pro Glyph drei Bitmasken je Zeile
 *   m_full  Deckung >= 150          -> Textfarbe
 *   m_mid   Deckung 60..149         -> Halbton (Hellgrau auf Weiss)
 *   m_mono  Deckung >= 110          -> wenn kein Halbton passt
 * Deflicker: eine waagerechte Linie, die nur 1 Pixel hoch ist, flimmert im
 * Interlace. Sie bekommt darunter eine zweite Zeile (Halbton bzw. bei mono
 * dieselbe Farbe).
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "awc.h"
#include "pdf.h"
#include "stb_truetype.h"
#include "iras.h"

LONG font_deflicker = 1;

/* Fontdateien nur einmal laden */
#define NFILES 32
static struct { char path[128]; UBYTE *data; LONG refs, len; } files[NFILES];

static UBYTE *load_file(const char *path, LONG *flen)
{
    LONG i, len;
    BPTR fh;
    UBYTE *d;
    for (i = 0; i < NFILES; i++)
        if (files[i].data && !strcmp(files[i].path, path)) {
            files[i].refs++;
            *flen = files[i].len;
            return files[i].data;
        }
    for (i = 0; i < NFILES && files[i].data; i++)
        ;
    if (i == NFILES || !(fh = Open((STRPTR)path, MODE_OLDFILE)))
        return NULL;
    Seek(fh, 0, OFFSET_END);
    len = Seek(fh, 0, OFFSET_BEGINNING);
    d = len > 0 ? AllocVec(len, MEMF_ANY) : NULL;
    if (d && Read(fh, d, len) != len) {
        FreeVec(d);
        d = NULL;
    }
    Close(fh);
    if (d) {
        strncpy(files[i].path, path, 127);
        files[i].data = d;
        files[i].refs = 1;
        files[i].len = len;
        *flen = len;
    }
    return d;
}

static void drop_file(UBYTE *d)
{
    LONG i;
    for (i = 0; i < NFILES; i++)
        if (files[i].data == d && --files[i].refs == 0) {
            FreeVec(d);
            files[i].data = NULL;
        }
}

/* ---- Glyph-Cache auf Disk ----
 * Der 030 ohne FPU braucht ~40 ms pro Glyph (Soft-Float). Gerasterte Glyphen
 * werden deshalb je Font/Groesse/Modus neben der TTF gespeichert:
 *   fonts/SourceSans3-Regular-14.ecs1   (ECS, Deflicker an)
 *   fonts/SourceSans3-Regular-16.rgb    (RTG)
 * Format (big endian): "AWG3", LONG Anzahl, je Glyph:
 *   UWORD c, UBYTE hat_daten, UBYTE 0, WORD w,h,xoff,yoff, LONG adv, Daten
 *   Daten: RTG w*h Bytes, ECS 3*(h+1) LONGs */
static void glyph_free(Glyph *g);

static Glyph *gget(Font *f, UWORD c)
{
    Glyph **pg = f->pg[c >> 8];
    return pg ? pg[c & 255] : NULL;
}

static void gset(Font *f, UWORD c, Glyph *g)
{
    Glyph **pg = f->pg[c >> 8];
    if (!pg && !(pg = f->pg[c >> 8] = AllocVec(256 * sizeof(Glyph *), MEMF_ANY | MEMF_CLEAR)))
        return;
    pg[c & 255] = g;
}

/* Schriften aus FONTS: bekommen ihren Cache in PROGDIR:fonts/cache/ */
#define CACHEDIR "PROGDIR:fonts/cache"
static void cache_name(Font *f, char *buf)
{
    const char *src = f->path;
    LONG n;
    if (strnicmp(src, "PROGDIR:fonts/", 14)) {
        strcpy(buf, CACHEDIR "/");
        buf += strlen(buf);
        src = (const char *)FilePart((STRPTR)f->path);
    }
    n = strlen(src);
    if (n > 4 && (!stricmp(src + n - 4, ".ttf") || !stricmp(src + n - 4, ".otf")))
        n -= 4;
    if (n > 90)
        n = 90;
    memcpy(buf, src, n);
    sprintf(buf + n, "-%ld.%s", (long)f->px,
            f->mode == GFX_RTG ? "rgb" : font_deflicker ? "ecs1" : "ecs0");
}

/* Format folgt dem Modus beim Laden des Fonts (Druckfonts sind immer RTG) */
static LONG gdata(Font *f, Glyph *g)
{
    if (!g->w)
        return 0;
    return f->mode == GFX_RTG ? g->w * g->h : 3 * (g->h + 1) * GLYPH_NS(g) * 4;
}

static void cache_load(Font *f)
{
    char name[128];
    BPTR fh;
    LONG len, n, i;
    UBYTE *d, *p, *e;
    BOOL old;
    cache_name(f, name);
    if (!(fh = Open((STRPTR)name, MODE_OLDFILE)))
        return;
    Seek(fh, 0, OFFSET_END);
    len = Seek(fh, 0, OFFSET_BEGINNING);
    d = len > 8 ? AllocVec(len, MEMF_ANY) : NULL;
    if (d && Read(fh, d, len) != len) {
        FreeVec(d);
        d = NULL;
    }
    Close(fh);
    if (!d)
        return;
    e = d + len;
    /* AWG2: ECS-Masken nur 32 Pixel breit; breitere Glyphen waren abgeschnitten
       und werden verworfen (neu gerastert), der Rest passt unveraendert */
    old = !memcmp(d, "AWG2", 4);
    if (!old && memcmp(d, "AWG3", 4))
        goto out;
    n = *(LONG *)(d + 4);
    p = d + 8;
    for (i = 0; i < n && p + 16 <= e; i++) {
        UWORD c = *(UWORD *)p;
        UBYTE has = p[2];
        Glyph *g = AllocVec(sizeof(Glyph), MEMF_ANY | MEMF_CLEAR);
        LONG sz;
        if (!g)
            break;
        g->w = *(WORD *)(p + 4); g->h = *(WORD *)(p + 6);
        g->xoff = *(WORD *)(p + 8); g->yoff = *(WORD *)(p + 10);
        g->adv = *(LONG *)(p + 12);
        g->ras = 1;
        p += 16;
        if (!has)
            g->w = g->h = 0;
        sz = gdata(f, g);
        if (old && f->mode != GFX_RTG && g->w > 32) {
            p += 3 * (g->h + 1) * 4;
            FreeVec(g);
            continue;
        }
        if (p + sz > e) {
            FreeVec(g);
            break;
        }
        if (sz) {
            UBYTE *m = AllocVec(sz, MEMF_ANY);
            if (!m) {
                FreeVec(g);
                break;
            }
            memcpy(m, p, sz);
            if (f->mode == GFX_RTG)
                g->cov = m;
            else {
                g->m_full = (ULONG *)m;
                g->m_mid = g->m_full + (g->h + 1) * GLYPH_NS(g);
                g->m_mono = g->m_full + 2 * (g->h + 1) * GLYPH_NS(g);
            }
            p += sz;
        }
        if (gget(f, c))
            glyph_free(g);      /* doppelt: ignorieren */
        else
            gset(f, c, g);
    }
out:
    FreeVec(d);
}

static void cache_save(Font *f)
{
    char name[128];
    LONG i, n = 0, len = 8;
    UBYTE *d, *p;
    BPTR fh;
    if (!f->dirty)
        return;
    f->dirty = FALSE;
    for (i = 0; i < 65536; i++)
        if (gget(f, i) && gget(f, i)->ras) {
            n++;
            len += 16 + gdata(f, gget(f, i));
        }
    if (!(d = AllocVec(len, MEMF_ANY)))
        return;
    memcpy(d, "AWG3", 4);
    *(LONG *)(d + 4) = n;
    p = d + 8;
    for (i = 0; i < 65536; i++) {
        Glyph *g = gget(f, i);
        LONG sz;
        if (!g || !g->ras)
            continue;
        sz = gdata(f, g);
        *(UWORD *)p = i;
        p[2] = g->w ? 1 : 0;
        p[3] = 0;
        *(WORD *)(p + 4) = g->w; *(WORD *)(p + 6) = g->h;
        *(WORD *)(p + 8) = g->xoff; *(WORD *)(p + 10) = g->yoff;
        *(LONG *)(p + 12) = g->adv;
        p += 16;
        if (sz) {
            memcpy(p, f->mode == GFX_RTG ? (void *)g->cov : (void *)g->m_full, sz);
            p += sz;
        }
    }
    cache_name(f, name);
    if (!(fh = Open((STRPTR)name, MODE_NEWFILE)) && !strncmp(name, CACHEDIR, sizeof(CACHEDIR) - 1)) {
        BPTR l = CreateDir((STRPTR)CACHEDIR);
        if (l)
            UnLock(l);
        fh = Open((STRPTR)name, MODE_NEWFILE);
    }
    if (fh) {
        Write(fh, d, len);
        Close(fh);
    }
    FreeVec(d);
}

Font *font_load(const char *path, LONG px)
{
    Font *f = AllocVec(sizeof(Font), MEMF_ANY | MEMF_CLEAR);
    stbtt_fontinfo *fi;
    int asc, desc, gap;
    float sc;
    if (!f)
        return NULL;
    fi = AllocVec(sizeof(stbtt_fontinfo), MEMF_ANY | MEMF_CLEAR);
    f->info = fi;
    if (!fi || !(f->data = load_file(path, &f->len)) ||
        !stbtt_InitFont(fi, f->data, stbtt_GetFontOffsetForIndex(f->data, 0))) {
        font_free(f);
        return NULL;
    }
    f->px = px;
    f->mode = gfx_mode;
    sc = stbtt_ScaleForMappingEmToPixels(fi, (float)px);
    f->scale16 = (LONG)(sc * 65536.0f);
    stbtt_GetFontVMetrics(fi, &asc, &desc, &gap);
    f->ascent = (asc * f->scale16 + 32768) >> 16;
    f->descent = (-desc * f->scale16 + 32768) >> 16;
    f->lineh = ((asc - desc + gap) * f->scale16 + 32768) >> 16;
    strncpy(f->path, path, sizeof(f->path) - 1);
    cache_load(f);
    return f;
}

static void glyph_free(Glyph *g)
{
    if (!g)
        return;
    if (g->cov) FreeVec(g->cov);
    if (g->m_full) FreeVec(g->m_full);
    FreeVec(g);
}

static void drop_glyphs(Font *f)
{
    LONG i, j;
    for (i = 0; i < 256; i++)
        if (f->pg[i]) {
            for (j = 0; j < 256; j++)
                glyph_free(f->pg[i][j]);
            FreeVec(f->pg[i]);
            f->pg[i] = NULL;
        }
}

/* Cache speichern und leeren; neu laden (z.B. nach Deflicker-Wechsel) */
void font_flush(Font *f)
{
    cache_save(f);
    drop_glyphs(f);
    cache_load(f);
}

/* nur fuer Messungen: Cache leeren ohne Disk */
void font_drop(Font *f)
{
    drop_glyphs(f);
}

void font_free(Font *f)
{
    if (!f)
        return;
    cache_save(f);
    drop_glyphs(f);
    if (f->data) drop_file(f->data);
    if (f->info) FreeVec(f->info);
    FreeVec(f);
}

/* ECS-Masken: je 32 Pixel ein Streifen aus h+1 Zeilen (Streifen nacheinander) */
static void make_masks(Glyph *g, const UBYTE *cov, LONG w, LONG h)
{
    LONG n = h + 1, ns = (w + 31) >> 5, x, y, k;
    ULONG *m = AllocVec(n * ns * 3 * sizeof(ULONG), MEMF_ANY | MEMF_CLEAR);
    if (!m)
        return;
    g->m_full = m;
    g->m_mid = m + n * ns;
    g->m_mono = m + 2 * n * ns;
    for (y = 0; y < h; y++) {
        const UBYTE *s = cov + y * w;
        for (x = 0; x < w; x++) {
            LONG o = (x >> 5) * n + y;
            ULONG bit = 0x80000000UL >> (x & 31);
            UBYTE a = s[x];
            if (a >= 150)
                g->m_full[o] |= bit;
            else if (a >= 60)
                g->m_mid[o] |= bit;
            if (a >= 110)
                g->m_mono[o] |= bit;
        }
    }
    if (!font_deflicker)
        return;
    for (k = 0; k < ns; k++) {
        ULONG *mf = g->m_full + k * n, *mm = g->m_mid + k * n, *mo = g->m_mono + k * n;
        for (y = 0; y < h; y++) {
            ULONG up = y ? (mf[y - 1] | mm[y - 1]) : 0;
            ULONG dn = mf[y + 1] | mm[y + 1];
            ULONG thin = mf[y] & ~up & ~dn;
            mm[y + 1] |= thin;
            up = y ? mo[y - 1] : 0;
            thin = mo[y] & ~up & ~mo[y + 1];
            mo[y + 1] |= thin;
        }
    }
}

/* Nur Vorschub (ganzzahlig, schnell): Messen und Umbrechen rastern nichts.
   Das Bild entsteht erst beim Zeichnen (font_raster); auf dem 030 ohne FPU
   kostet ein Zeichen dort ~40 ms. */
Glyph *font_glyph(Font *f, UWORD c)
{
    Glyph *g = gget(f, c);
    stbtt_fontinfo *fi = f->info;
    UWORD orig = c;
    int adv, lsb;
    if (g)
        return g;
    if (!(g = AllocVec(sizeof(Glyph), MEMF_ANY | MEMF_CLEAR)))
        return NULL;
    if (c == 0x2011 && !stbtt_FindGlyphIndex(fi, c))
        c = '-';                    /* geschuetzter Bindestrich */
    if (c != ' ' && c != 0xA0 && !stbtt_FindGlyphIndex(fi, c))
        c = '?';                    /* fehlt im Font */
    stbtt_GetCodepointHMetrics(fi, c, &adv, &lsb);
    g->adv = (adv * f->scale16 + 512) >> 10;      /* *64 / 65536 */
    g->src = c;
    gset(f, orig, g);
    return g;
}

static void font_raster(Font *f, Glyph *g)
{
    stbtt_fontinfo *fi = f->info;
    UWORD c = g->src;
    int w = 0, h = 0, xo = 0, yo = 0;
    unsigned char *bm;
    BOOL own = FALSE;
    g->ras = 1;
    bm = NULL;
#ifndef __HAVE_68881__
    /* 030 ohne FPU: ganzzahlig (iras.c), stb nur fuer sehr grosse Zeichen */
    if (c > ' ' && c != 0xA0 && (bm = iras_glyph(fi, c, f->scale16, &w, &h, &xo, &yo)))
        own = TRUE;
#endif
    if (!bm && c > ' ' && c != 0xA0)
        bm = stbtt_GetCodepointBitmap(fi, 0, (float)f->scale16 / 65536.0f, c, &w, &h, &xo, &yo);
    if (bm && w > 0 && h > 0) {
        g->w = w; g->h = h; g->xoff = xo; g->yoff = yo;
        if (f->mode == GFX_RTG) {
            if ((g->cov = AllocVec(w * h, MEMF_ANY)))
                memcpy(g->cov, bm, w * h);
        } else
            make_masks(g, bm, w, h);
        if (!g->cov && !g->m_full)
            g->w = g->h = 0;
    }
    if (bm && own)
        free(bm);
    else if (bm)
        stbtt_FreeBitmap(bm, NULL);
    f->dirty = TRUE;
}

LONG font_char(Font *f, LONG x64, LONG y, UWORD c, LONG col, LONG mid)
{
    Glyph *g = font_glyph(f, c);
    LONG x;
    if (!g)
        return 0;
    if (pdf_on) {
        pdf_text(f, x64, y, c, gfx_rgb(col));
        return g->adv;
    }
    if (!g->ras)
        font_raster(f, g);
    if (g->w) {
        x = ((x64 + 32) >> 6) + g->xoff;
        gfx_glyph(x, y + g->yoff, g, col, mid);
        if (f->fakebold)
            gfx_glyph(x + 1, y + g->yoff, g, col, mid);
    }
    return g->adv;
}

UWORD utf8_next(const char **s)
{
    const UBYTE *p = (const UBYTE *)*s;
    UWORD c = *p++;
    if (c >= 0xC0 && c < 0xE0 && (*p & 0xC0) == 0x80)
        c = ((c & 0x1F) << 6) | (*p++ & 0x3F);
    else if (c >= 0xE0 && c < 0xF0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80) {
        c = ((c & 0x0F) << 12) | ((p[0] & 0x3F) << 6) | (p[1] & 0x3F);
        p += 2;
    }
    *s = (const char *)p;
    return c;
}

LONG font_textw(Font *f, const char *s)
{
    LONG x = 0;
    while (*s) {
        Glyph *g = font_glyph(f, utf8_next(&s));
        if (g)
            x += g->adv;
    }
    return (x + 63) >> 6;
}

LONG font_text(Font *f, LONG x, LONG y, const char *s, LONG col, LONG mid)
{
    LONG x64 = x << 6;
    y += f->ascent;
    while (*s)
        x64 += font_char(f, x64, y, utf8_next(&s), col, mid);
    return (x64 + 63) >> 6;
}
