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
#include "stb_truetype.h"

LONG font_deflicker = 1;

/* Fontdateien nur einmal laden */
static struct { char path[128]; UBYTE *data; LONG refs; } files[8];

static UBYTE *load_file(const char *path)
{
    LONG i, len;
    BPTR fh;
    UBYTE *d;
    for (i = 0; i < 8; i++)
        if (files[i].data && !strcmp(files[i].path, path)) {
            files[i].refs++;
            return files[i].data;
        }
    for (i = 0; i < 8 && files[i].data; i++)
        ;
    if (i == 8 || !(fh = Open((STRPTR)path, MODE_OLDFILE)))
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
    }
    return d;
}

static void drop_file(UBYTE *d)
{
    LONG i;
    for (i = 0; i < 8; i++)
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
 * Format (big endian): "AWG1", LONG Anzahl, je Glyph:
 *   UBYTE c, UBYTE hat_daten, WORD w,h,xoff,yoff, LONG adv, Daten
 *   Daten: RTG w*h Bytes, ECS 3*(h+1) LONGs */
static void glyph_free(Glyph *g);

static void cache_name(Font *f, char *buf)
{
    LONG n = strlen(f->path);
    if (n > 4 && !stricmp(f->path + n - 4, ".ttf"))
        n -= 4;
    memcpy(buf, f->path, n);
    sprintf(buf + n, "-%ld.%s", (long)f->px,
            gfx_mode == GFX_RTG ? "rgb" : font_deflicker ? "ecs1" : "ecs0");
}

static LONG gdata(Glyph *g)
{
    if (!g->w)
        return 0;
    return gfx_mode == GFX_RTG ? g->w * g->h : 3 * (g->h + 1) * 4;
}

static void cache_load(Font *f)
{
    char name[128];
    BPTR fh;
    LONG len, n, i;
    UBYTE *d, *p, *e;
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
    if (memcmp(d, "AWG1", 4))
        goto out;
    n = *(LONG *)(d + 4);
    p = d + 8;
    for (i = 0; i < n && p + 14 <= e; i++) {
        UBYTE c = p[0], has = p[1];
        Glyph *g = AllocVec(sizeof(Glyph), MEMF_ANY | MEMF_CLEAR);
        LONG sz;
        if (!g)
            break;
        g->w = *(WORD *)(p + 2); g->h = *(WORD *)(p + 4);
        g->xoff = *(WORD *)(p + 6); g->yoff = *(WORD *)(p + 8);
        g->adv = *(LONG *)(p + 10);
        p += 14;
        if (!has)
            g->w = g->h = 0;
        sz = gdata(g);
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
            if (gfx_mode == GFX_RTG)
                g->cov = m;
            else {
                g->m_full = (ULONG *)m;
                g->m_mid = g->m_full + g->h + 1;
                g->m_mono = g->m_full + 2 * (g->h + 1);
            }
            p += sz;
        }
        if (f->g[c])
            glyph_free(g);      /* doppelt: ignorieren */
        else
            f->g[c] = g;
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
    for (i = 0; i < 256; i++)
        if (f->g[i]) {
            n++;
            len += 14 + gdata(f->g[i]);
        }
    if (!(d = AllocVec(len, MEMF_ANY)))
        return;
    memcpy(d, "AWG1", 4);
    *(LONG *)(d + 4) = n;
    p = d + 8;
    for (i = 0; i < 256; i++) {
        Glyph *g = f->g[i];
        LONG sz;
        if (!g)
            continue;
        sz = gdata(g);
        p[0] = i;
        p[1] = g->w ? 1 : 0;
        *(WORD *)(p + 2) = g->w; *(WORD *)(p + 4) = g->h;
        *(WORD *)(p + 6) = g->xoff; *(WORD *)(p + 8) = g->yoff;
        *(LONG *)(p + 10) = g->adv;
        p += 14;
        if (sz) {
            memcpy(p, gfx_mode == GFX_RTG ? (void *)g->cov : (void *)g->m_full, sz);
            p += sz;
        }
    }
    cache_name(f, name);
    if ((fh = Open((STRPTR)name, MODE_NEWFILE))) {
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
    if (!fi || !(f->data = load_file(path)) ||
        !stbtt_InitFont(fi, f->data, stbtt_GetFontOffsetForIndex(f->data, 0))) {
        font_free(f);
        return NULL;
    }
    f->px = px;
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
    LONG i;
    for (i = 0; i < 256; i++) {
        glyph_free(f->g[i]);
        f->g[i] = NULL;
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

static void make_masks(Glyph *g, const UBYTE *cov, LONG w, LONG h)
{
    LONG n = h + 1, x, y, ww = w > 32 ? 32 : w;
    ULONG *m = AllocVec(n * 3 * sizeof(ULONG), MEMF_ANY | MEMF_CLEAR);
    if (!m)
        return;
    g->m_full = m;
    g->m_mid = m + n;
    g->m_mono = m + 2 * n;
    for (y = 0; y < h; y++) {
        const UBYTE *s = cov + y * w;
        for (x = 0; x < ww; x++) {
            ULONG bit = 0x80000000UL >> x;
            UBYTE a = s[x];
            if (a >= 150)
                g->m_full[y] |= bit;
            else if (a >= 60)
                g->m_mid[y] |= bit;
            if (a >= 110)
                g->m_mono[y] |= bit;
        }
    }
    if (!font_deflicker)
        return;
    for (y = 0; y < h; y++) {
        ULONG up = y ? (g->m_full[y - 1] | g->m_mid[y - 1]) : 0;
        ULONG dn = g->m_full[y + 1] | g->m_mid[y + 1];
        ULONG thin = g->m_full[y] & ~up & ~dn;
        g->m_mid[y + 1] |= thin;
        up = y ? g->m_mono[y - 1] : 0;
        thin = g->m_mono[y] & ~up & ~g->m_mono[y + 1];
        g->m_mono[y + 1] |= thin;
    }
}

Glyph *font_glyph(Font *f, UBYTE c)
{
    Glyph *g = f->g[c];
    stbtt_fontinfo *fi = f->info;
    int adv, lsb, w = 0, h = 0, xo = 0, yo = 0;
    unsigned char *bm;
    float sc;
    if (g)
        return g;
    if (!(g = AllocVec(sizeof(Glyph), MEMF_ANY | MEMF_CLEAR)))
        return NULL;
    stbtt_GetCodepointHMetrics(fi, c, &adv, &lsb);
    g->adv = (adv * f->scale16 + 512) >> 10;      /* *64 / 65536 */
    sc = (float)f->scale16 / 65536.0f;
    bm = c > ' ' ? stbtt_GetCodepointBitmap(fi, 0, sc, c, &w, &h, &xo, &yo) : NULL;
    if (bm && w > 0 && h > 0) {
        g->w = w; g->h = h; g->xoff = xo; g->yoff = yo;
        if (gfx_mode == GFX_RTG) {
            if ((g->cov = AllocVec(w * h, MEMF_ANY)))
                memcpy(g->cov, bm, w * h);
        } else
            make_masks(g, bm, w, h);
    }
    if (bm)
        stbtt_FreeBitmap(bm, NULL);
    f->g[c] = g;
    f->dirty = TRUE;
    return g;
}

LONG font_width(Font *f, const UBYTE *s, LONG n)
{
    LONG x = 0;
    while (n-- > 0) {
        Glyph *g = font_glyph(f, *s++);
        if (g)
            x += g->adv;
    }
    return x;
}

LONG font_draw(Font *f, LONG x64, LONG y, const UBYTE *s, LONG n, LONG col, LONG mid)
{
    while (n-- > 0) {
        Glyph *g = font_glyph(f, *s++);
        if (!g)
            continue;
        if (g->w)
            gfx_glyph(((x64 + 32) >> 6) + g->xoff, y + g->yoff, g, col, mid);
        x64 += g->adv;
    }
    return x64;
}

/* y = Oberkante der Zeile; gibt rechte Kante in Pixeln zurueck */
LONG font_text(Font *f, LONG x, LONG y, const char *s, LONG col, LONG mid)
{
    return (font_draw(f, x << 6, y + f->ascent, (const UBYTE *)s, strlen(s), col, mid) + 63) >> 6;
}
