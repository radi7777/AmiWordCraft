/*
 * iras.c - TrueType-Glyphen ganzzahlig rastern (fuer den 030 ohne FPU)
 *
 * stb_truetype rechnet beim Rastern in float; auf dem 030 ist das Soft-Float
 * und kostet ~40 ms pro Zeichen. Hier: Umriss aus stb (ganzzahlig), Kurven in
 * Festkomma-Strecken zerlegen, 4x4 Abtastpunkte je Pixel mit Nonzero-Regel.
 * Ergebnis wie stbtt_GetCodepointBitmap: Deckung 0..255, gleiche Box.
 * Koordinaten in 1/256 Abtastpunkt (4 Abtastpunkte je Pixel).
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "stb_truetype.h"
#include "iras.h"

#define SS 4                        /* Abtastpunkte je Pixel und Richtung */

typedef struct {
    int w4, h4;                     /* Abtastraster */
    short *delta;                   /* h4 Zeilen zu w4+1: Windungs-Aenderung */
} Ras;

/* a/b abgerundet (b > 0) */
static int32_t fdiv(int32_t a, int32_t b)
{
    int32_t q = a / b;
    return (a % b && a < 0) ? q - 1 : q;
}

static void edge(Ras *r, int32_t xa, int32_t ya, int32_t xb, int32_t yb)
{
    int dir = 1;
    int32_t y0, dx, dy, x, err, q, rm, num;
    int row, row1;
    if (ya == yb)
        return;
    if (ya > yb) {
        int32_t t = xa; xa = xb; xb = t;
        t = ya; ya = yb; yb = t;
        dir = -1;
    }
    /* Zeilen, deren Mitte (row*256+128) in [ya, yb) liegt */
    row = (int)fdiv(ya - 128 + 255, 256);
    row1 = (int)fdiv(yb - 128 + 255, 256);
    if (row < 0) row = 0;
    if (row1 > r->h4) row1 = r->h4;
    if (row >= row1)
        return;
    dx = xb - xa;
    dy = yb - ya;
    y0 = (int32_t)row * 256 + 128;
    /* x = xa + (y0-ya)*dx/dy, dann je Zeile + 256*dx/dy (Bresenham mit Rest) */
    num = (y0 - ya) * dx;
    x = xa + fdiv(num, dy);
    err = num - fdiv(num, dy) * dy;
    q = fdiv(256 * dx, dy);
    rm = 256 * dx - q * dy;
    for (; row < row1; row++) {
        /* erster Abtastpunkt mit Mitte >= x */
        int32_t sx = fdiv(x - 128 + 255, 256);
        if (sx < 0) sx = 0;
        if (sx > r->w4) sx = r->w4;
        r->delta[row * (r->w4 + 1) + sx] += dir;
        x += q;
        err += rm;
        if (err >= dy) {
            x++;
            err -= dy;
        }
    }
}

unsigned char *iras_glyph(const stbtt_fontinfo *fi, int cp, int32_t scale16,
                          int *pw, int *ph, int *pxo, int *pyo)
{
    stbtt_vertex *v = NULL;
    int n, i, k, bx0, by0, bx1, by1, ix0, iy0, ix1, iy1, w, h;
    int32_t ox, oy, px = 0, py = 0, sx0 = 0, sy0 = 0;
    unsigned char *cov = NULL;
    Ras r;
    if (!stbtt_GetCodepointBox(fi, cp, &bx0, &by0, &bx1, &by1))
        return NULL;
    /* Box wie stb: floor/ceil der skalierten Grenzen, y nach unten */
    ix0 = (int)(((int32_t)bx0 * scale16) >> 16);
    iy0 = (int)(((int32_t)-by1 * scale16) >> 16);
    ix1 = (int)(((int32_t)bx1 * scale16 + 65535) >> 16);
    iy1 = (int)(((int32_t)-by0 * scale16 + 65535) >> 16);
    w = ix1 - ix0;
    h = iy1 - iy0;
    if (w <= 0 || h <= 0 || w > 500 || h > 500)       /* groesser: Werte passen nicht sicher in 32 Bit */
        return NULL;
    if ((n = stbtt_GetCodepointShape(fi, cp, &v)) <= 0)
        return NULL;
    r.w4 = w * SS;
    r.h4 = h * SS;
    r.delta = calloc((size_t)r.h4 * (r.w4 + 1), sizeof(short));
    cov = calloc((size_t)w * h, 1);
    if (!r.delta || !cov)
        goto fail;
    ox = (int32_t)ix0 * 1024;          /* Pixel -> 1/256 Abtastpunkt: * 4 * 256 */
    oy = (int32_t)iy0 * 1024;
#define TX(xx) ((((int32_t)(xx) * scale16) >> 6) - ox)
#define TY(yy) ((((int32_t)-(yy) * scale16) >> 6) - oy)
    for (i = 0; i < n; i++) {
        int32_t x = TX(v[i].x), y = TY(v[i].y);
        switch (v[i].type) {
        case STBTT_vmove:
            if (i)
                edge(&r, px, py, sx0, sy0);     /* Kontur schliessen */
            sx0 = x; sy0 = y;
            break;
        case STBTT_vline:
            edge(&r, px, py, x, y);
            break;
        case STBTT_vcurve: {
            int32_t cx = TX(v[i].cx), cy = TY(v[i].cy), d, lx = px, ly = py;
            int ns;
            /* Laenge des Kontrollpolygons in Pixeln -> Anzahl Strecken */
            d = abs(cx - px) + abs(cy - py) + abs(x - cx) + abs(y - cy);
            ns = 1 + (int)(d >> 11);    /* etwa alle 2 Pixel ein Punkt */
            if (ns > 16) ns = 16;
            for (k = 1; k <= ns; k++) {
                int32_t a = ns - k, b = k, nn = (int32_t)ns * ns;
                int32_t qx = (a * a * px + 2 * a * b * cx + b * b * x) / nn;
                int32_t qy = (a * a * py + 2 * a * b * cy + b * b * y) / nn;
                edge(&r, lx, ly, qx, qy);
                lx = qx; ly = qy;
            }
            break;
        }
        case STBTT_vcubic: {
            int32_t c0x = TX(v[i].cx), c0y = TY(v[i].cy), c1x = TX(v[i].cx1), c1y = TY(v[i].cy1);
            int32_t d, lx = px, ly = py;
            int ns;
            d = abs(c0x - px) + abs(c0y - py) + abs(c1x - c0x) + abs(c1y - c0y) + abs(x - c1x) + abs(y - c1y);
            ns = 1 + (int)(d >> 11);
            if (ns > 10) ns = 10;
            for (k = 1; k <= ns; k++) {
                int32_t a = ns - k, b = k, nn = (int32_t)ns * ns * ns;
                int32_t qx = (a * a * a * px + 3 * a * a * b * c0x + 3 * a * b * b * c1x + b * b * b * x) / nn;
                int32_t qy = (a * a * a * py + 3 * a * a * b * c0y + 3 * a * b * b * c1y + b * b * b * y) / nn;
                edge(&r, lx, ly, qx, qy);
                lx = qx; ly = qy;
            }
            break;
        }
        }
        px = x; py = y;
    }
    if (n)
        edge(&r, px, py, sx0, sy0);
#undef TX
#undef TY
    /* Zeilen aufsummieren: Windung != 0 = innen */
    for (i = 0; i < r.h4; i++) {
        const short *d = r.delta + (int32_t)i * (r.w4 + 1);
        unsigned char *o = cov + (int32_t)(i / SS) * w;
        int wind = 0, x;
        for (x = 0; x < r.w4; x++) {
            wind += d[x];
            if (wind)
                o[x / SS]++;        /* Treffer 0..16 */
        }
    }
    for (i = 0; i < w * h; i++)
        cov[i] = (unsigned char)(cov[i] * 255 / (SS * SS));
    free(r.delta);
    stbtt_FreeShape(fi, v);
    *pw = w; *ph = h; *pxo = ix0; *pyo = iy0;
    return cov;
fail:
    free(r.delta);
    free(cov);
    stbtt_FreeShape(fi, v);
    return NULL;
}
