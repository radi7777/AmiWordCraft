/* test_hyph.c - Liang-Trennung mit den mitgelieferten Mustern */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hyph.h"

static int checks, fails;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static Hyph *load(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    uint8_t *b;
    Hyph *h;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(n);
    if (fread(b, 1, n, f) != (size_t)n) n = 0;
    fclose(f);
    h = hyph_load(b, n);
    free(b);
    return h;
}

/* Wort (UTF-8) trennen, Ergebnis mit '-' */
static const char *split(Hyph *h, const char *s, int l, int r)
{
    static char out[200];
    uint32_t w[64];
    uint8_t pts[65];
    int n = 0, i, o = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && n < 64) {
        uint32_t c = *p++;
        if (c >= 0xC0) { c = ((c & 0x1F) << 6) | (*p++ & 0x3F); }
        w[n++] = c;
    }
    hyph_word(h, w, n, l, r, pts);
    for (i = 0; i < n; i++) {
        if (pts[i]) out[o++] = '-';
        if (w[i] < 0x80) out[o++] = (char)w[i];
        else { out[o++] = (char)(0xC0 | (w[i] >> 6)); out[o++] = (char)(0x80 | (w[i] & 63)); }
    }
    out[o] = 0;
    return out;
}

int main(void)
{
    Hyph *de = load("assets/dict/de/hyphenation.pat"), *en = load("assets/dict/en-us/hyphenation.pat");
    CHECK(de && en);
    if (de) {
        printf("de: %s\n", split(de, "Textverarbeitung", 2, 2));
        CHECK(!strcmp(split(de, "Silbentrennung", 2, 2), "Sil-ben-tren-nung"));
        CHECK(!strcmp(split(de, "Zwischenablage", 2, 2), "Zwi-schen-ab-la-ge"));
        CHECK(!strcmp(split(de, "Rückgängig", 2, 2), "Rück-gän-gig"));
        CHECK(!strcmp(split(de, "und", 2, 2), "und"));
    }
    if (en) {
        printf("en: %s", split(en, "hyphenation", 2, 3));
        printf(" %s", split(en, "processor", 2, 3));
        printf(" %s\n", split(en, "document", 2, 3));
        CHECK(!strcmp(split(en, "processor", 2, 3), "pro-ces-sor"));
        CHECK(!strcmp(split(en, "document", 2, 3), "doc-u-ment"));
    }
    hyph_free(de);
    hyph_free(en);
    printf("hyph: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
