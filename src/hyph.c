/*
 * hyph.c - Silbentrennung nach Liang (TeX-Trennmuster), portabel.
 *
 * Muster wie in craft-i18n (language-data/<lang>/hyphenation.pat): Woerter aus
 * Buchstaben, Ziffern und '.', durch Leerraum getrennt; '%'-Zeilen und TeX-Befehle
 * werden uebersprungen. Buchstaben ausserhalb von Latin-1 lassen ein Muster weg.
 * Ablage: offene Adressierung, Schluessel = Buchstabenfolge, Wert = Ziffern.
 */
#include <stdlib.h>
#include <string.h>
#include "hyph.h"

#define KMAX 24                     /* laengstes Muster */

struct Hyph {
    uint8_t  *pool;                 /* [n][Buchstaben n][Ziffern n+1] ... */
    int32_t   used, cap;
    uint32_t *slot;                 /* Pool-Offset + 1, 0 = frei */
    uint32_t  mask;
    int       maxlen;
};

static uint32_t hkey(const uint8_t *k, int n)
{
    uint32_t h = 2166136261u;
    while (n--)
        h = (h ^ *k++) * 16777619u;
    return h;
}

/* Latin-1-Kleinbuchstabe oder 0 (kein Buchstabe fuer die Trennung) */
static uint8_t lower1(uint32_t c)
{
    if (c >= 'a' && c <= 'z')
        return (uint8_t)c;
    if (c >= 'A' && c <= 'Z')
        return (uint8_t)(c + 32);
    if (c >= 0xDF && c <= 0xFF && c != 0xF7)
        return (uint8_t)c;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7)
        return (uint8_t)(c + 32);
    if (c == '\'' || c == 0x2019)
        return '\'';
    return 0;
}

static int put(Hyph *h, const uint8_t *k, int n, const uint8_t *v)
{
    uint32_t i;
    if (h->used + 2 * n + 2 > h->cap) {
        int32_t c = h->cap * 2 + 4096;
        uint8_t *np = realloc(h->pool, c);
        if (!np)
            return 0;
        h->pool = np;
        h->cap = c;
    }
    for (i = hkey(k, n) & h->mask; h->slot[i]; i = (i + 1) & h->mask) {
        const uint8_t *e = h->pool + h->slot[i] - 1;
        if (e[0] == n && !memcmp(e + 1, k, n))
            return 1;               /* doppelt: erstes gilt */
    }
    h->slot[i] = (uint32_t)h->used + 1;
    h->pool[h->used] = (uint8_t)n;
    memcpy(h->pool + h->used + 1, k, n);
    memcpy(h->pool + h->used + 1 + n, v, n + 1);
    h->used += 2 * n + 2;
    if (n > h->maxlen)
        h->maxlen = n;
    return 1;
}

static const uint8_t *get(const Hyph *h, const uint8_t *k, int n, uint32_t hk)
{
    uint32_t i;
    for (i = hk & h->mask; h->slot[i]; i = (i + 1) & h->mask) {
        const uint8_t *e = h->pool + h->slot[i] - 1;
        if (e[0] == n && !memcmp(e + 1, k, n))
            return e + 1 + n;
    }
    return NULL;
}

Hyph *hyph_load(const uint8_t *s, int32_t len)
{
    Hyph *h = calloc(1, sizeof(Hyph));
    int32_t i = 0, npat = 0, sz = 1024;
    if (!h)
        return NULL;
    for (i = 0; i < len; i++)       /* Groesse: Woerter grob zaehlen */
        if (s[i] <= ' ' && i + 1 < len && s[i + 1] > ' ')
            npat++;
    while (sz < npat * 2)
        sz <<= 1;
    h->mask = sz - 1;
    if (!(h->slot = calloc(sz, sizeof(uint32_t)))) {
        free(h);
        return NULL;
    }
    i = 0;
    while (i < len) {
        uint8_t k[KMAX], v[KMAX + 1];
        int n = 0, bad = 0, any = 0;
        if (s[i] == '%') {              /* Kommentarzeile */
            while (i < len && s[i] != '\n')
                i++;
            continue;
        }
        if (s[i] <= ' ' || s[i] == '{' || s[i] == '}') {
            i++;
            continue;
        }
        if (s[i] == '\\') {             /* TeX-Befehl: \patterns{ \message{...} \endinput */
            if (i + 8 < len && !memcmp(s + i, "\\message", 8)) {
                while (i < len && s[i] != '\n')
                    i++;
                continue;
            }
            while (i < len && s[i] > ' ' && s[i] != '{')
                i++;
            continue;
        }
        memset(v, 0, sizeof(v));
        while (i < len && s[i] > ' ' && s[i] != '%' && s[i] != '}') {
            uint32_t c = s[i++];
            if (c >= '0' && c <= '9') {
                if (n <= KMAX)
                    v[n] = (uint8_t)(c - '0');
                any = 1;
                continue;
            }
            if (c >= 0xC0) {            /* UTF-8 */
                int m = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
                c &= 0x3F >> m;
                while (m-- && i < len)
                    c = (c << 6) | (s[i++] & 0x3F);
            }
            if (c != '.' && !(c = lower1(c)))
                bad = 1;
            if (n < KMAX)
                k[n++] = (uint8_t)c;
            else
                bad = 1;
        }
        if (n && any && !bad && !put(h, k, n, v)) {
            hyph_free(h);
            return NULL;
        }
    }
    return h;
}

void hyph_free(Hyph *h)
{
    if (!h)
        return;
    free(h->pool);
    free(h->slot);
    free(h);
}

int hyph_word(const Hyph *h, const uint32_t *w, int n, int lmin, int rmin, uint8_t *pts)
{
    uint8_t k[68], val[68];
    int i, j, l, cnt = 0;
    memset(pts, 0, n + 1);
    if (!h || n < lmin + rmin || n > 64)
        return 0;
    k[0] = '.';
    for (i = 0; i < n; i++)
        if (!(k[i + 1] = lower1(w[i])))
            return 0;
    k[n + 1] = '.';
    memset(val, 0, n + 3);
    for (i = 0; i < n + 2; i++) {       /* alle Teilfolgen ab i, Hash fortlaufend */
        uint32_t hk = 2166136261u;
        for (l = 1; l <= h->maxlen && i + l <= n + 2; l++) {
            const uint8_t *v;
            hk = (hk ^ k[i + l - 1]) * 16777619u;
            v = get(h, k + i, l, hk);
            if (v)
                for (j = 0; j <= l; j++)
                    if (v[j] > val[i + j])
                        val[i + j] = v[j];
        }
    }
    /* val[i+1] gehoert vor Buchstabe i des Worts */
    for (i = lmin; i <= n - rmin; i++)
        if (val[i + 1] & 1) {
            pts[i] = 1;
            cnt++;
        }
    return cnt;
}
