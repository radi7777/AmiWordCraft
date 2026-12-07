/* Host-Tests fuer doc.c:  make test  (Mac)  bzw. build/test_doc auf dem Amiga */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "doc.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* Dokumentinhalt als Latin-1-Text, Absaetze mit '|' getrennt */
static const char *str(Doc *d)
{
    static char b[4096];
    int32_t i, j, n = 0;
    for (i = 0; i < d->n; i++) {
        if (i) b[n++] = '|';
        for (j = 0; j < d->p[i]->len && n < 4000; j++)
            b[n++] = (char)d->p[i]->t[j];
    }
    b[n] = 0;
    return b;
}

static void type(Doc *d, const char *s)
{
    while (*s) {
        if (*s == '|') doc_enter(d);
        else doc_type(d, (unsigned char)*s);
        s++;
    }
}

static Pos P(int32_t p, int32_t o) { Pos x; x.p = p; x.o = o; return x; }

int main(void)
{
    Doc *d = doc_new();
    Frag *f;
    uint8_t *bytes;
    int32_t len;
    int enc;

    /* Tippen, Enter, Backspace */
    type(d, "Hallo Welt|Zweite");
    CHECK(!strcmp(str(d), "Hallo Welt|Zweite"));
    CHECK(d->caret.p == 1 && d->caret.o == 6);
    doc_set_caret(d, P(1, 0), 0);
    doc_backspace(d);                       /* zusammenfuegen */
    CHECK(!strcmp(str(d), "Hallo WeltZweite"));
    CHECK(d->caret.p == 0 && d->caret.o == 10);
    doc_enter(d);
    CHECK(!strcmp(str(d), "Hallo Welt|Zweite"));

    /* Undo/Redo */
    doc_undo(d);
    CHECK(!strcmp(str(d), "Hallo WeltZweite"));
    doc_undo(d);
    CHECK(!strcmp(str(d), "Hallo Welt|Zweite"));
    doc_redo(d);
    CHECK(!strcmp(str(d), "Hallo WeltZweite"));
    doc_redo(d);
    CHECK(!strcmp(str(d), "Hallo Welt|Zweite"));
    /* Tippen wird zu einem Schritt zusammengefasst */
    doc_set_caret(d, P(1, 6), 0);
    type(d, " Zeile");
    CHECK(!strcmp(str(d), "Hallo Welt|Zweite Zeile"));
    doc_undo(d);
    CHECK(!strcmp(str(d), "Hallo Welt|Zweite"));
    doc_redo(d);

    /* Auswahl ueber Absaetze loeschen */
    doc_set_caret(d, P(0, 6), 0);
    doc_set_caret(d, P(1, 7), 1);
    CHECK(doc_has_sel(d));
    doc_delete_sel(d);
    CHECK(!strcmp(str(d), "Hallo Zeile"));
    doc_undo(d);
    CHECK(!strcmp(str(d), "Hallo Welt|Zweite Zeile"));

    /* Kopieren und Einfuegen ueber Absaetze */
    f = frag_copy(d, P(0, 6), P(1, 6));     /* "Welt|Zweite" */
    CHECK(f && f->n == 2);
    doc_set_caret(d, P(1, d->p[1]->len), 0);
    doc_type(d, ' ');
    doc_insert_frag(d, f);
    CHECK(!strcmp(str(d), "Hallo Welt|Zweite Zeile Welt|Zweite"));
    CHECK(d->caret.p == 2 && d->caret.o == 6);
    doc_undo(d);
    CHECK(!strcmp(str(d), "Hallo Welt|Zweite Zeile "));
    frag_free(f);

    /* Attribute */
    doc_set_caret(d, P(0, 0), 0);
    doc_set_caret(d, P(0, 5), 1);
    doc_toggle_attr(d, A_BOLD);
    CHECK(d->p[0]->a[0] & A_BOLD && d->p[0]->a[4] & A_BOLD && !(d->p[0]->a[5] & A_BOLD));
    doc_toggle_attr(d, A_BOLD);             /* alles fett -> aus */
    CHECK(!(d->p[0]->a[0] & A_BOLD));
    doc_undo(d);
    CHECK(d->p[0]->a[0] & A_BOLD);
    /* Tippen uebernimmt Attribut davor */
    doc_set_caret(d, P(0, 5), 0);
    doc_type(d, 'X');
    CHECK(d->p[0]->a[5] & A_BOLD);
    /* Tipp-Attribut ohne Auswahl */
    doc_set_caret(d, P(1, 0), 0);
    doc_toggle_attr(d, A_ITALIC);
    doc_type(d, 'i');
    doc_type(d, 'j');
    CHECK(d->p[1]->a[0] & A_ITALIC && d->p[1]->a[1] & A_ITALIC);

    /* Formatvorlage, Enter nach Ueberschrift */
    doc_set_caret(d, P(0, 2), 0);
    doc_set_style(d, ST_HEAD1);
    CHECK(d->p[0]->style == ST_HEAD1);
    doc_set_caret(d, P(0, d->p[0]->len), 0);
    doc_enter(d);
    CHECK(d->p[1]->style == ST_NORMAL && d->p[0]->style == ST_HEAD1);

    /* Text: UTF-8 und Latin-1 */
    {
        const char *u = "Gr\xc3\xbc\xc3\x9f" "e\r\nZeile 2\n";      /* Gruesse UTF-8, CRLF */
        f = frag_from_bytes((const uint8_t *)u, strlen(u), ENC_AUTO, &enc);
        CHECK(f && enc == ENC_UTF8 && f->n == 3);
        CHECK(f->p[0]->len == 5 && f->p[0]->t[3] == 0xDF && f->p[2]->len == 0);
        bytes = frag_to_bytes(f, ENC_LATIN1, &len);
        CHECK(len == 5 + 1 + 7 + 1 && (uint8_t)bytes[2] == 0xFC);
        free(bytes);
        bytes = frag_to_bytes(f, ENC_UTF8, &len);
        CHECK(len == (int32_t)strlen(u) - 1 && !memcmp(bytes, "Gr\xc3\xbc", 4));
        free(bytes);
        frag_free(f);
        f = frag_from_bytes((const uint8_t *)"\xe4" "b\xfc", 3, ENC_AUTO, &enc);
        CHECK(f && enc == ENC_LATIN1 && f->p[0]->t[0] == 0xE4);
        doc_replace_all(d, f);
        free(f);
        CHECK(d->n == 1 && !d->modified && d->nundo == 0);
    }

    /* viele Schritte: Undo-Stapel laeuft nicht ueber */
    {
        int i;
        for (i = 0; i < UNDO_MAX + 50; i++) {
            doc_enter(d);
            doc_type(d, 'a');
        }
        CHECK(d->nundo == UNDO_MAX);
        for (i = 0; i < UNDO_MAX; i++)
            doc_undo(d);
        CHECK(d->nundo == 0);
    }
    doc_free(d);
    printf("doc: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
