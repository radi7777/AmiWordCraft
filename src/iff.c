/*
 * iff.c - IFF ILBM/PBM (das Amiga-Bildformat) beim Einfuegen nach PNG wandeln
 *
 * Der Lader stammt aus AmiPixelShop (src/fileio.c, gleiche Lizenz): 1-8 Ebenen,
 * EHB, HAM6/HAM8, 24 Bit, DPaint-PBM, Maskenebene und transparente Farbe bei
 * Brushes. Das Ergebnis wird als PNG gespeichert, damit DOCX, PDF, HTML und
 * die Bildanzeige (stb_image) nichts Neues lernen muessen.
 * Reines C mit malloc: laeuft auch in den Tests auf dem Mac.
 */
#include <stdlib.h>
#include <string.h>
#include "iff.h"
#include "zlib.h"

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

int iff_is_ilbm(const uint8_t *d, int32_t len)
{
    return len >= 12 && be32(d) == 0x464F524D &&            /* FORM */
           (be32(d + 8) == 0x494C424D || be32(d + 8) == 0x50424D20);   /* ILBM, "PBM " */
}

/* ByteRun1 */
static const uint8_t *unpack_row(const uint8_t *s, const uint8_t *end, uint8_t *d, int32_t n)
{
    while (n > 0) {
        int32_t c;
        if (s >= end)
            return NULL;
        c = (int8_t)*s++;
        if (c >= 0) {
            c++;
            if (c > n || s + c > end)
                return NULL;
            memcpy(d, s, c);
            s += c;
        } else if (c != -128) {
            c = 1 - c;
            if (c > n || s >= end)
                return NULL;
            memset(d, *s++, c);
        } else
            continue;
        d += c;
        n -= c;
    }
    return s;
}

/* ILBM -> ARGB (0xAARRGGBB), NULL bei Fehler */
static uint32_t *ilbm_decode(const uint8_t *buf, int32_t size, int32_t *pw, int32_t *ph)
{
    const uint8_t *bmhd = NULL, *cmap = NULL, *body = NULL;
    uint8_t *row = NULL;
    uint32_t *px = NULL, col[256], camg = 0;
    int32_t cmaplen = 0, bodylen = 0, w, h, planes, mask, comp, rb, nplanes, ncol, i, x, y, p;
    int32_t tcol, pagew, pageh;
    int ham, ehb, pbm, tmask;
    if (!iff_is_ilbm(buf, size))
        return NULL;
    pbm = be32(buf + 8) == 0x50424D20;
    if ((int32_t)be32(buf + 4) + 8 < size)
        size = (int32_t)be32(buf + 4) + 8;
    for (i = 12; i + 8 <= size; ) {
        uint32_t id = be32(buf + i), len = be32(buf + i + 4);
        const uint8_t *c = buf + i + 8;
        if (len > (uint32_t)(size - i - 8))
            len = size - i - 8;     /* abgeschnittene Datei: was da ist */
        if (id == 0x424D4844 && len >= 20) bmhd = c;
        else if (id == 0x434D4150) { cmap = c; cmaplen = len; }
        else if (id == 0x43414D47 && len >= 4) camg = be32(c);
        else if (id == 0x424F4459) { body = c; bodylen = len; }
        i += 8 + len + (len & 1);
    }
    if (!bmhd || !body)
        return NULL;
    w = (bmhd[0] << 8) | bmhd[1];
    h = (bmhd[2] << 8) | bmhd[3];
    planes = bmhd[8];
    mask = bmhd[9];
    comp = bmhd[10];
    tcol = (bmhd[12] << 8) | bmhd[13];
    pagew = (bmhd[16] << 8) | bmhd[17];
    pageh = (bmhd[18] << 8) | bmhd[19];
    if (w < 1 || h < 1 || w > 8192 || h > 8192 || comp > 1 || !((planes >= 1 && planes <= 8) || planes == 24) ||
        (pbm && planes != 8))
        return NULL;
    if (camg & 0xFFF00000)
        camg = 0;               /* RTG-Modus-ID: HAM/EHB-Bits sind dort keine Flags */
    ham = !pbm && (camg & 0x800) && (planes == 6 || planes == 8);
    ehb = !ham && (camg & 0x80) && planes == 6;
    /* transparente Farbe nur bei Brushes (kleiner als die Seite) */
    tmask = mask == 2 && !ham && planes <= 8 && tcol < (1 << planes) && (w < pagew || h < pageh);
    ncol = cmaplen / 3 > 256 ? 256 : cmaplen / 3;
    {
        int low0 = ncol > 0;    /* alte 4-Bit-Paletten (0xX0) auf 8 Bit strecken */
        for (i = 0; i < ncol * 3; i++)
            if (cmap[i] & 0x0F)
                low0 = 0;
        for (i = 0; i < 256; i++) {
            uint32_t r = 0, g = 0, b = 0;
            if (i < ncol) {
                r = cmap[i * 3]; g = cmap[i * 3 + 1]; b = cmap[i * 3 + 2];
                if (low0) {
                    r |= r >> 4; g |= g >> 4; b |= b >> 4;
                }
            } else if (i < 64 && ehb && i >= 32) {
                r = (col[i - 32] >> 17) & 0x7F; g = (col[i - 32] >> 9) & 0x7F; b = (col[i - 32] >> 1) & 0x7F;
            } else if (planes <= 8 && !ncol) {
                r = g = b = i * 255 / ((1 << planes) - 1);  /* ohne Palette: Graustufen */
            }
            col[i] = (r << 16) | (g << 8) | b;
        }
    }
    rb = ((w + 15) >> 4) << 1;
    nplanes = planes + (mask == 1 ? 1 : 0);
    if (pbm) {
        rb = (w + 1) & ~1;      /* eine Chunky-Zeile, auf gerade Laenge aufgefuellt */
        nplanes = 1;
    }
    row = malloc(rb * nplanes);
    px = malloc((size_t)w * h * 4);
    if (!row || !px) {
        free(row);
        free(px);
        return NULL;
    }
    {
        const uint8_t *s = body, *end = body + bodylen;
        for (y = 0; y < h; y++) {
            uint32_t *o = px + y * w;
            uint32_t pr, pg, pb;
            for (p = 0; p < nplanes; p++) {
                uint8_t *r = row + p * rb;
                if (comp) {
                    s = s ? unpack_row(s, end, r, rb) : NULL;
                    if (!s)
                        memset(r, 0, rb);
                } else if (s && s + rb <= end) {
                    memcpy(r, s, rb);
                    s += rb;
                } else {
                    s = NULL;
                    memset(r, 0, rb);
                }
            }
            if (pbm) {
                for (x = 0; x < w; x++)
                    o[x] = tmask && row[x] == tcol ? 0 : 0xFF000000 | col[row[x]];
                continue;
            }
            pr = (col[0] >> 16) & 0xFF; pg = (col[0] >> 8) & 0xFF; pb = col[0] & 0xFF;
            for (x = 0; x < w; x++) {
                int32_t byte = x >> 3, bit = 0x80 >> (x & 7);
                uint32_t v = 0, a = 0xFF000000;
                for (p = planes - 1; p >= 0; p--)
                    v = (v << 1) | ((row[p * rb + byte] & bit) ? 1 : 0);
                if (mask == 1 && !(row[planes * rb + byte] & bit))
                    a = 0;
                if (planes == 24) {
                    /* Ebenen 0-7 Rot, 8-15 Gruen, 16-23 Blau */
                    o[x] = a | ((v & 0xFF) << 16) | (v & 0xFF00) | ((v >> 16) & 0xFF);
                    continue;
                }
                if (ham) {
                    uint32_t sh = planes - 2, ctl = v >> sh, val = v & ((1u << sh) - 1);
                    if (ctl == 0) {     /* Palettenfarbe */
                        pr = (col[val] >> 16) & 0xFF;
                        pg = (col[val] >> 8) & 0xFF;
                        pb = col[val] & 0xFF;
                    } else if (planes == 6)
                        val *= 17;
                    if (ctl == 1)
                        pb = planes == 6 ? val : (val << 2) | (pb & 3);
                    else if (ctl == 2)
                        pr = planes == 6 ? val : (val << 2) | (pr & 3);
                    else if (ctl == 3)
                        pg = planes == 6 ? val : (val << 2) | (pg & 3);
                    o[x] = a | (pr << 16) | (pg << 8) | pb;
                } else
                    o[x] = tmask && v == (uint32_t)tcol ? 0 : a | col[v];
            }
        }
    }
    free(row);
    *pw = w;
    *ph = h;
    return px;
}

static uint8_t *chunk(uint8_t *o, const char *type, const uint8_t *data, uint32_t len)
{
    uint32_t crc;
    put32(o, len);
    memcpy(o + 4, type, 4);
    if (len)
        memcpy(o + 8, data, len);
    crc = crc32(0L, o + 4, len + 4);
    put32(o + 8 + len, crc);
    return o + 12 + len;
}

/* ARGB -> PNG (RGB, mit Transparenz RGBA), Filter 0 */
static uint8_t *png_encode(const uint32_t *px, int32_t w, int32_t h, int32_t *outlen)
{
    int alpha = 0, bpp;
    int32_t i, x, y, rawlen;
    uint8_t *raw, *z, *out, *o, ihdr[13];
    uLong zlen;
    z_stream s;
    for (i = 0; i < w * h && !alpha; i++)
        if ((px[i] >> 24) != 0xFF)
            alpha = 1;
    bpp = alpha ? 4 : 3;
    rawlen = (w * bpp + 1) * h;
    if (!(raw = malloc(rawlen)))
        return NULL;
    o = raw;
    for (y = 0; y < h; y++) {
        const uint32_t *r = px + y * w;
        *o++ = 0;
        for (x = 0; x < w; x++) {
            uint32_t v = r[x];
            *o++ = (uint8_t)(v >> 16); *o++ = (uint8_t)(v >> 8); *o++ = (uint8_t)v;
            if (alpha)
                *o++ = (uint8_t)(v >> 24);
        }
    }
    memset(&s, 0, sizeof(s));
    if (deflateInit(&s, 6) != Z_OK) {
        free(raw);
        return NULL;
    }
    zlen = deflateBound(&s, rawlen);
    if (!(z = malloc(zlen))) {
        deflateEnd(&s);
        free(raw);
        return NULL;
    }
    s.next_in = raw;
    s.avail_in = rawlen;
    s.next_out = z;
    s.avail_out = zlen;
    if (deflate(&s, Z_FINISH) != Z_STREAM_END) {
        deflateEnd(&s);
        free(raw);
        free(z);
        return NULL;
    }
    zlen = s.total_out;
    deflateEnd(&s);
    free(raw);
    if (!(out = malloc(8 + 25 + 12 + zlen + 12))) {
        free(z);
        return NULL;
    }
    memcpy(out, "\x89PNG\r\n\x1a\n", 8);
    put32(ihdr, w);
    put32(ihdr + 4, h);
    ihdr[8] = 8;                    /* Bit je Kanal */
    ihdr[9] = alpha ? 6 : 2;        /* RGBA : RGB */
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    o = chunk(out + 8, "IHDR", ihdr, 13);
    o = chunk(o, "IDAT", z, zlen);
    o = chunk(o, "IEND", NULL, 0);
    free(z);
    *outlen = (int32_t)(o - out);
    return out;
}

uint8_t *iff_to_png(const uint8_t *d, int32_t len, int32_t *outlen)
{
    int32_t w, h;
    uint8_t *png;
    uint32_t *px = ilbm_decode(d, len, &w, &h);
    if (!px)
        return NULL;
    png = png_encode(px, w, h, outlen);
    free(px);
    return png;
}
