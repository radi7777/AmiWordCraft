/*
 * zip.c - ZIP-Archive im Speicher: Zentralverzeichnis lesen, Eintraege
 * entpacken (Stored/Deflate) und neue Archive schreiben (Deflate).
 * Kein ZIP64, keine Verschluesselung - fuer DOCX reicht das.
 */
#include <stdlib.h>
#include <string.h>
#include "zlib.h"
#include "zip.h"

#define MAXENT 2048

typedef struct Ent { const uint8_t *name; uint16_t nlen, meth; uint32_t csize, usize, off; } Ent;
struct Zip { const uint8_t *d; int32_t len; Ent *e; int32_t n; };

static uint32_t r16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t r32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

Zip *zip_open(const uint8_t *d, int32_t len)
{
    int32_t i, eocd = -1, n, p;
    Zip *z;
    if (len < 22 || d[0] != 'P' || d[1] != 'K')
        return NULL;
    for (i = len - 22; i >= 0 && i >= len - 22 - 65535; i--)
        if (d[i] == 'P' && d[i + 1] == 'K' && d[i + 2] == 5 && d[i + 3] == 6) {
            eocd = i;
            break;
        }
    if (eocd < 0)
        return NULL;
    n = r16(d + eocd + 10);
    p = r32(d + eocd + 16);
    if (n > MAXENT || p < 0 || p >= len)
        return NULL;
    if (!(z = calloc(1, sizeof(Zip))) || !(z->e = calloc(n ? n : 1, sizeof(Ent)))) {
        free(z);
        return NULL;
    }
    z->d = d;
    z->len = len;
    for (i = 0; i < n; i++) {
        Ent *e = &z->e[z->n];
        if (p + 46 > len || r32(d + p) != 0x02014b50)
            break;
        e->meth = r16(d + p + 10);
        e->csize = r32(d + p + 20);
        e->usize = r32(d + p + 24);
        e->nlen = r16(d + p + 28);
        e->off = r32(d + p + 42);
        e->name = d + p + 46;
        if (p + 46 + e->nlen > len)
            break;
        p += 46 + e->nlen + r16(d + p + 30) + r16(d + p + 32);
        z->n++;
    }
    return z;
}

static int name_eq(const Ent *e, const char *name)
{
    int32_t i, n = strlen(name);
    if (*name == '/')
        name++, n--;
    if (n != e->nlen)
        return 0;
    for (i = 0; i < n; i++) {
        int a = e->name[i], b = (uint8_t)name[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a == '\\') a = '/';
        if (a != b)
            return 0;
    }
    return 1;
}

uint8_t *zip_get(Zip *z, const char *name, int32_t *len)
{
    int32_t i, data;
    Ent *e = NULL;
    uint8_t *out;
    if (!z)
        return NULL;
    for (i = 0; i < z->n; i++)
        if (name_eq(&z->e[i], name)) {
            e = &z->e[i];
            break;
        }
    /* ohne Addition pruefen: grosse Werte aus der Datei duerfen nicht ueberlaufen */
    if (!e || z->len < 30 || e->off > (uint32_t)z->len - 30 || r32(z->d + e->off) != 0x04034b50)
        return NULL;
    data = e->off + 30 + r16(z->d + e->off + 26) + r16(z->d + e->off + 28);
    if (data < 0 || data > z->len || e->csize > (uint32_t)(z->len - data) || e->usize > 64u * 1024 * 1024)
        return NULL;
    if (!(out = malloc(e->usize + 1)))
        return NULL;
    if (e->meth == 0) {
        if (e->csize != e->usize) { free(out); return NULL; }
        memcpy(out, z->d + data, e->usize);
    } else if (e->meth == 8) {
        z_stream s;
        int r;
        memset(&s, 0, sizeof(s));
        if (inflateInit2(&s, -15) != Z_OK) { free(out); return NULL; }
        s.next_in = (Bytef *)(z->d + data);
        s.avail_in = e->csize;
        s.next_out = out;
        s.avail_out = e->usize;
        r = inflate(&s, Z_FINISH);
        inflateEnd(&s);
        if (r != Z_STREAM_END || s.total_out != e->usize) { free(out); return NULL; }
    } else {
        free(out);
        return NULL;
    }
    out[e->usize] = 0;
    if (len)
        *len = e->usize;
    return out;
}

void zip_close(Zip *z)
{
    if (z) {
        free(z->e);
        free(z);
    }
}

/* ---------- Schreiben ---------- */
typedef struct WEnt { char name[96]; uint32_t crc, csize, usize, off; } WEnt;
struct ZipW { uint8_t *b; int32_t n, cap; WEnt e[32]; int ne; int err; };

static void put(ZipW *w, const void *p, int32_t n)
{
    if (w->err)
        return;
    if (w->n + n > w->cap) {
        int32_t c = w->cap * 2 + n + 4096;
        uint8_t *nb = realloc(w->b, c);
        if (!nb) { w->err = 1; return; }
        w->b = nb;
        w->cap = c;
    }
    memcpy(w->b + w->n, p, n);
    w->n += n;
}
static void p16(ZipW *w, uint32_t v) { uint8_t b[2] = { v, v >> 8 }; put(w, b, 2); }
static void p32(ZipW *w, uint32_t v) { uint8_t b[4] = { v, v >> 8, v >> 16, v >> 24 }; put(w, b, 4); }

ZipW *zipw_new(void) { return calloc(1, sizeof(ZipW)); }

#define DOSTIME 0x0000          /* 00:00 */
#define DOSDATE 0x5B87          /* 07.12.2025 - fest, Inhalt zaehlt */

int zipw_add(ZipW *w, const char *name, const uint8_t *d, int32_t len)
{
    WEnt *e;
    z_stream s;
    uLong bound;
    uint8_t *c;
    int32_t nl = strlen(name);
    if (!w || w->err || w->ne >= 32 || nl >= 96)
        return 0;
    e = &w->e[w->ne];
    strcpy(e->name, name);
    e->crc = crc32(0, d, len);
    e->usize = len;
    memset(&s, 0, sizeof(s));
    if (deflateInit2(&s, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return 0;
    bound = deflateBound(&s, len);
    if (!(c = malloc(bound))) {
        deflateEnd(&s);
        return 0;
    }
    s.next_in = (Bytef *)d;
    s.avail_in = len;
    s.next_out = c;
    s.avail_out = bound;
    if (deflate(&s, Z_FINISH) != Z_STREAM_END) {
        deflateEnd(&s);
        free(c);
        return 0;
    }
    e->csize = s.total_out;
    deflateEnd(&s);
    e->off = w->n;
    p32(w, 0x04034b50); p16(w, 20); p16(w, 0x0800); p16(w, 8);
    p16(w, DOSTIME); p16(w, DOSDATE);
    p32(w, e->crc); p32(w, e->csize); p32(w, e->usize);
    p16(w, nl); p16(w, 0);
    put(w, name, nl);
    put(w, c, e->csize);
    free(c);
    if (w->err)
        return 0;
    w->ne++;
    return 1;
}

uint8_t *zipw_finish(ZipW *w, int32_t *len)
{
    int i;
    uint32_t cd;
    uint8_t *b;
    if (!w)
        return NULL;
    cd = w->n;
    for (i = 0; i < w->ne; i++) {
        WEnt *e = &w->e[i];
        int32_t nl = strlen(e->name);
        p32(w, 0x02014b50); p16(w, 20); p16(w, 20); p16(w, 0x0800); p16(w, 8);
        p16(w, DOSTIME); p16(w, DOSDATE);
        p32(w, e->crc); p32(w, e->csize); p32(w, e->usize);
        p16(w, nl); p16(w, 0); p16(w, 0); p16(w, 0); p16(w, 0); p32(w, 0); p32(w, e->off);
        put(w, e->name, nl);
    }
    {
        uint32_t cdsize = w->n - cd;    /* vor dem Endsatz messen */
        p32(w, 0x06054b50); p16(w, 0); p16(w, 0); p16(w, w->ne); p16(w, w->ne);
        p32(w, cdsize); p32(w, cd); p16(w, 0);
    }
    b = w->err ? NULL : w->b;
    if (!b)
        free(w->b);
    else if (len)
        *len = w->n;
    free(w);
    return b;
}
