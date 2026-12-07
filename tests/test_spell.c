/* test_spell.c - Rechtschreibung (spell.c) mit dem englischen Woerterbuch aus assets/dict;
 * optional als 3./4. Argument ein deutsches (.aff/.dic) fuer Komposita */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spell.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static unsigned char *load(const char *f, int32_t *n)
{
    FILE *h = fopen(f, "rb");
    unsigned char *b;
    if (!h) return NULL;
    fseek(h, 0, SEEK_END);
    *n = ftell(h);
    rewind(h);
    b = malloc(*n + 1);
    if (b && fread(b, 1, *n, h) != (size_t)*n) { free(b); b = NULL; }
    if (b) b[*n] = 0;
    fclose(h);
    return b;
}

static Spell *open_dict(const char *aff, const char *dic)
{
    int32_t an, dn;
    unsigned char *a = load(aff, &an), *d = a ? load(dic, &dn) : NULL;
    if (!a || !d) { free(a); free(d); return NULL; }
    return spell_load(a, an, d, dn);
}

static int ok(Spell *s, const char *w) { return spell_check(s, (const unsigned char *)w, strlen(w)); }

/* Vorschlag v unter den ersten n? */
static int suggests(Spell *s, const char *w, const char *v, int n)
{
    char o[8][SPELL_WMAX];
    int k, m = spell_suggest(s, (const unsigned char *)w, strlen(w), o, n);
    for (k = 0; k < m; k++)
        if (!strcmp(o[k], v)) return 1;
    return 0;
}

int main(int argc, char **argv)
{
    Spell *s;
    if (argc < 3) return 1;
    s = open_dict(argv[1], argv[2]);
    CHECK(s != NULL);
    if (s) {
        /* Stamm, Affixe, Gross/klein */
        CHECK(ok(s, "house") && ok(s, "houses") && ok(s, "unhappiness") && ok(s, "running"));
        CHECK(ok(s, "Hello") && ok(s, "HELLO"));
        CHECK(!ok(s, "hELLo"));
        CHECK(!ok(s, "recieve") && !ok(s, "teh"));
        CHECK(ok(s, "don't"));
        CHECK(ok(s, "123") && ok(s, "4th"));                             /* Zahlen bleiben ungeprueft */
        CHECK(ok(s, "house-cat") && !ok(s, "house-kat"));                /* BREAK an "-" */
        /* Vorschlaege: die richtige Schreibung ganz vorn */
        CHECK(suggests(s, "teh", "the", 1));
        CHECK(suggests(s, "recieve", "receive", 1));
        CHECK(suggests(s, "becuase", "because", 1));
        CHECK(suggests(s, "computr", "computer", 2));
        CHECK(suggests(s, "untill", "until", 1) && !suggests(s, "untill", "until l", 6));
        spell_set_budget(s, 100000);                                 /* 68030-Budget */
        CHECK(suggests(s, "accomodate", "accommodate", 1));
        spell_set_budget(s, 0);
        /* eigene Woerter */
        CHECK(!ok(s, "Amigaish"));
        spell_add_word(s, (const unsigned char *)"Amigaish", 8);
        CHECK(ok(s, "Amigaish"));
        /* lange und kaputte Eingaben stuerzen nicht */
        {
            char big[200];
            memset(big, 'x', sizeof(big) - 1);
            big[sizeof(big) - 1] = 0;
            spell_check(s, (const unsigned char *)big, strlen(big));
            spell_check(s, (const unsigned char *)"\xff\xfe", 2);
        }
        spell_free(s);
    }
    /* kaputtes Woerterbuch */
    {
        unsigned char *a = (unsigned char *)strdup("SET ISO8859-1\nFLAG long\n"), *d = (unsigned char *)strdup("1\nab/xy\n");
        CHECK(spell_load(a, strlen((char *)a), d, strlen((char *)d)) == NULL);   /* lange Flags: abgelehnt */
    }
    if (argc >= 5 && (s = open_dict(argv[3], argv[4]))) {   /* Deutsch, Latin-1 */
        CHECK(ok(s, "Haus") && ok(s, "H\xe4user") && ok(s, "Haust\xfcr"));
        CHECK(ok(s, "Arbeitszimmer") && ok(s, "Donaudampfschifffahrt"));
        CHECK(ok(s, "Stra\xdf" "e") && ok(s, "STRASSE"));
        CHECK(!ok(s, "t\xfcr") && !ok(s, "Rechtschriebung"));
        CHECK(suggests(s, "Rechtschriebung", "Rechtschreibung", 1));
        CHECK(suggests(s, "Fehlr", "Fehler", 1));
        spell_set_budget(s, 100000);
        CHECK(suggests(s, "Rechtschriebung", "Rechtschreibung", 1));
        CHECK(suggests(s, "Donaudampfschiffahrt", "Donaudampfschifffahrt", 1));
        spell_free(s);
    }
    printf("spell: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
