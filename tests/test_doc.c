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
static int FL(Doc *d, int p, int o) { return fmt_get(d->p[p]->a[o])->flags; }

/* ---------- Funktionen aus dem Vergleich mit WordCraft ---------- */
static const char *mark(Doc *d, int32_t i)
{
    static char o[80];
    int32_t cnt[LI_LEVELS] = { 0 }, k;
    for (k = 0; k <= i; k++)
        para_count(d->p, k, cnt);
    doc_marker(d->p, i, o);
    return o;
}

static void new_features(void)
{
    Doc *d = doc_new();
    TabSet ts = { 0 };
    StyDef nd;
    int st;
    doc_sty_reset();

    /* Tabstopps: sortiert, ersetzt, geloescht; Undo */
    CHECK(doc_tabs_put(&ts, 2000, TA_RIGHT, TL_DOT));
    CHECK(doc_tabs_put(&ts, 1000, TA_LEFT, TL_NONE));
    CHECK(doc_tabs_put(&ts, 2000, TA_DEC, TL_NONE));
    CHECK(ts.n == 2 && ts.t[0].pos == 1000 && ts.t[1].al == TA_DEC);
    type(d, "eins|zwei|drei|vier");
    doc_set_caret(d, P(1, 0), 0);
    CHECK(doc_set_pf(d, PF_TABS, doc_tabs_id(&ts)));
    CHECK(doc_tabs(d->p[1]->tabs)->n == 2 && d->p[0]->tabs == 0);
    CHECK(doc_tabs_id(&ts) == d->p[1]->tabs);       /* gleicher Satz, gleiche Nummer */
    doc_undo(d);
    CHECK(d->p[1]->tabs == 0);
    doc_redo(d);
    CHECK(d->p[1]->tabs != 0);
    doc_tabs_del(&ts, 1000);
    CHECK(ts.n == 1 && doc_tabs(0)->n == 0);

    /* Absaetze verschieben */
    doc_set_caret(d, P(1, 2), 0);
    CHECK(doc_move_paras(d, -1));
    CHECK(!strcmp(str(d), "zwei|eins|drei|vier") && d->caret.p == 0 && d->caret.o == 2);
    CHECK(!doc_move_paras(d, -1));
    CHECK(doc_move_paras(d, 1) && doc_move_paras(d, 1));
    CHECK(!strcmp(str(d), "eins|drei|zwei|vier"));
    doc_undo(d);
    CHECK(!strcmp(str(d), "eins|zwei|drei|vier"));

    /* Listenformate, neu beginnen, fortsetzen */
    doc_set_caret(d, P(0, 0), 0);
    doc_set_caret(d, P(3, 4), 1);
    CHECK(doc_set_listfmt(d, LI_NUMBER, NF_LALPHA | NF_PAREN));
    CHECK(!strcmp(mark(d, 0), "a)") && !strcmp(mark(d, 3), "d)"));
    doc_set_caret(d, P(2, 0), 0);
    CHECK(doc_set_nstart(d, 2));
    CHECK(!strcmp(mark(d, 2), "a)") && !strcmp(mark(d, 3), "b)") && !strcmp(mark(d, 1), "b)"));
    doc_undo(d);
    CHECK(!strcmp(mark(d, 2), "c)"));
    CHECK(doc_set_listfmt(d, LI_NUMBER, NF_LEGAL));
    CHECK(!strcmp(mark(d, 2), "3."));
    doc_list_level(d, 1);
    CHECK(!strcmp(mark(d, 2), "2.1.") && !strcmp(mark(d, 3), "3."));
    doc_undo(d);
    doc_undo(d);
    doc_undo(d);
    CHECK(d->p[0]->list == LI_NONE);

    /* eigene Vorlage anlegen, aendern, loeschen, Undo */
    nd = doc_sty[ST_NORMAL];
    nd.pt = 20;
    nd.align = AL_CENTER;
    nd.name = doc_sname_id("Mein Stil");
    doc_set_caret(d, P(1, 0), 0);
    CHECK(doc_style_new(d, &nd));
    CHECK(!doc_style_new(d, &nd));                  /* Name vergeben */
    st = doc_style_find("MEIN stil");
    CHECK(st >= ST_USER && d->p[1]->style == st && d->p[1]->align == AL_CENTER && doc_style_pt(st) == 20);
    nd = doc_sty[st];
    nd.align = AL_RIGHT;
    nd.pt = 9;
    CHECK(doc_style_set(d, st, &nd) && d->p[1]->align == AL_RIGHT);
    doc_undo(d);
    CHECK(d->p[1]->align == AL_CENTER && doc_style_pt(st) == 20);
    CHECK(doc_style_delete(d, st));
    CHECK(doc_style_find("Mein Stil") < 0 && d->p[1]->style == ST_NORMAL && d->p[1]->align == AL_LEFT);
    doc_undo(d);
    CHECK(doc_style_find("Mein Stil") == st && d->p[1]->style == st && d->p[1]->align == AL_CENTER);
    CHECK(!doc_style_delete(d, ST_HEAD1));
    /* Ausschnitt mit fremden Vorlagen: gleicher Name -> vorhandene, sonst neuer Platz */
    {
        StyDef *o = malloc(sizeof(StyDef) * ST_NUM);
        Frag *f = frag_copy(d, P(1, 0), P(1, 4));
        int i;
        memcpy(o, doc_sty, sizeof(StyDef) * ST_NUM);
        doc_sty_reset();
        CHECK(doc_style_find("Mein Stil") < 0);
        doc_sty_import(f, o);
        CHECK(doc_style_find("Mein Stil") >= ST_USER && f->p[0]->style == doc_style_find("Mein Stil"));
        i = doc_sty_gen;
        doc_sty_import(f, doc_sty);
        CHECK(doc_sty_gen == i);
        frag_free(f);
        free(o);
    }
    doc_free(d);
    doc_sty_reset();

    /* Zeilenumbruch im Absatz */
    d = doc_new();
    type(d, "ab");
    doc_type(d, LBR);
    type(d, "cd");
    CHECK(d->n == 1 && d->p[0]->len == 5);
    {
        Frag *f = doc_all(d);
        int32_t n;
        uint8_t *b = frag_to_bytes(f, ENC_UTF8, &n);
        CHECK(b && n >= 5 && !memcmp(b, "ab\ncd", 5));
        free(b);
        frag_free(f);
    }
    doc_free(d);

    /* Tabellen: verbinden, teilen, Eigenschaften, Auswahl */
    d = doc_new();
    CHECK(doc_insert_table(d, 3, 3));
    {
        int32_t t0, t1, i, c0 = 0;
        int nc = 0, w = 0;
        CHECK(doc_table_bounds(d, d->caret.p, &t0, &t1) && t1 - t0 + 1 == 9);
        w = d->p[t0]->cw + d->p[t0 + 1]->cw;
        d->caret = d->anchor = P(t0, 0);
        type(d, "x");
        d->caret = d->anchor = P(t0 + 1, 0);
        type(d, "y");
        doc_set_caret(d, P(t0, 0), 0);
        doc_set_caret(d, P(t0 + 1, 1), 1);
        CHECK(doc_table_merge(d));                  /* nebeneinander */
        CHECK(doc_table_bounds(d, t0, &t0, &t1));
        for (i = t0; i <= t1; i++)
            if (d->p[i]->row == 0 && (i == t0 || !same_cell(d->p[i], d->p[i - 1])))
                nc++;
        CHECK(nc == 2 && d->p[t0]->cw == w);
        CHECK(!strncmp(str(d) + 0, "x|y", 3) || strstr(str(d), "x|y"));
        doc_undo(d);
        CHECK(doc_table_bounds(d, t0, &t0, &t1) && t1 - t0 + 1 == 9);
        doc_set_caret(d, P(t0, 0), 0);
        doc_set_caret(d, P(t0 + 3, 0), 1);
        CHECK(doc_table_merge(d));                  /* untereinander */
        doc_table_bounds(d, t0, &t0, &t1);
        for (i = t0; i <= t1; i++)
            if (d->p[i]->row == 1 && d->p[i]->col == 0)
                c0 = i;
        CHECK(d->p[c0]->tfl & TF_VM);
        doc_set_caret(d, P(t0, 0), 0);
        CHECK(doc_table_split(d, 2));               /* loest den Verbund */
        doc_table_bounds(d, t0, &t0, &t1);
        for (i = t0; i <= t1; i++)
            CHECK(!(d->p[i]->tfl & TF_VM));
        CHECK(doc_table_split(d, 2));
        doc_table_bounds(d, t0, &t0, &t1);
        for (nc = 0, i = t0; i <= t1; i++)
            if (d->p[i]->row == 0 && (i == t0 || !same_cell(d->p[i], d->p[i - 1])))
                nc++;
        CHECK(nc == 4);
        doc_undo(d);
        CHECK(doc_table_prop(d, TP_BORDER, 0));
        doc_table_bounds(d, t0, &t0, &t1);
        CHECK(d->p[t0]->bdr == BD_BOX && d->p[t1]->bdr == BD_BOX);
        doc_undo(d);
        CHECK(d->p[t0]->bdr == 0);
        CHECK(doc_table_prop(d, TP_VALIGN, TF_CENTER) && (d->p[t0]->tfl & TF_CENTER) && !(d->p[t1]->tfl & TF_CENTER));
        CHECK(doc_table_prop(d, TP_HEIGHT, 900) && d->p[t0]->rht == 900 && d->p[t1]->rht == 0);
        CHECK(doc_table_prop(d, TP_HEAD, 1) && (d->p[t0]->tfl & TF_HEAD) && !(d->p[t1]->tfl & TF_HEAD));
        CHECK(doc_table_select(d, TS_ROW) && d->anchor.p == t0 && d->p[d->caret.p]->row == 0);
        CHECK(doc_table_select(d, TS_TABLE) && d->anchor.p == t0 && d->caret.p == t1);
    }
    doc_free(d);

    /* Eingabe "a) " beginnt eine Liste mit Buchstaben */
    d = doc_new();
    type(d, "a) ");
    CHECK(doc_autolist(d) && d->p[0]->list == LI_NUMBER && d->p[0]->nfmt == (NF_LALPHA | NF_PAREN) && d->p[0]->len == 0);
    doc_free(d);
    /* nach Untertitel und Zitat weiter mit Standard */
    d = doc_new();
    type(d, "Zitat");
    doc_set_style(d, ST_QUOTE);
    doc_enter(d);
    CHECK(d->p[0]->style == ST_QUOTE && d->p[1]->style == ST_NORMAL && d->p[1]->lind == 0 && d->p[1]->align == AL_LEFT);
    doc_free(d);
    doc_sty_reset();
}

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
    CHECK(FL(d, 0, 0) & A_BOLD && FL(d, 0, 4) & A_BOLD && !(FL(d, 0, 5) & A_BOLD));
    doc_toggle_attr(d, A_BOLD);             /* alles fett -> aus */
    CHECK(!(FL(d, 0, 0) & A_BOLD));
    doc_undo(d);
    CHECK(FL(d, 0, 0) & A_BOLD);
    /* Tippen uebernimmt Attribut davor */
    doc_set_caret(d, P(0, 5), 0);
    doc_type(d, 'X');
    CHECK(FL(d, 0, 5) & A_BOLD);
    /* Tipp-Attribut ohne Auswahl */
    doc_set_caret(d, P(1, 0), 0);
    doc_toggle_attr(d, A_ITALIC);
    doc_type(d, 'i');
    doc_type(d, 'j');
    CHECK(FL(d, 1, 0) & A_ITALIC && FL(d, 1, 1) & A_ITALIC);

    /* Groesse und Farbe */
    doc_set_caret(d, P(0, 0), 0);
    doc_set_caret(d, P(0, 3), 1);
    doc_set_size(d, 20);
    CHECK(fmt_get(d->p[0]->a[0])->size == 20 && fmt_get(d->p[0]->a[0])->flags & A_BOLD);
    doc_grow(d, 1);
    CHECK(fmt_get(d->p[0]->a[2])->size == 22);
    doc_grow(d, -1);
    doc_grow(d, -1);
    CHECK(fmt_get(d->p[0]->a[2])->size == 18);
    doc_set_color(d, 0x01C00000);
    CHECK(fmt_get(d->p[0]->a[1])->color == 0x01C00000 && fmt_get(d->p[0]->a[3])->color == 0);
    doc_undo(d);
    CHECK(fmt_get(d->p[0]->a[1])->color == 0);
    doc_set_caret(d, P(1, 0), 0);
    doc_grow(d, 1);                         /* ohne Auswahl: Vorlage 11 -> 12 */
    doc_type(d, 'g');
    CHECK(fmt_get(d->p[1]->a[0])->size == 12);

    /* Formatvorlage, Enter nach Ueberschrift */
    doc_set_caret(d, P(0, 2), 0);
    doc_set_style(d, ST_HEAD1);
    CHECK(d->p[0]->style == ST_HEAD1);
    doc_set_caret(d, P(0, d->p[0]->len), 0);
    doc_enter(d);
    CHECK(d->p[1]->style == ST_NORMAL && d->p[0]->style == ST_HEAD1);

    /* Listen */
    {
    int32_t n0 = d->n;
    doc_set_caret(d, P(1, 0), 0);
    doc_set_list(d, LI_BULLET);
    CHECK(d->p[1]->list == LI_BULLET);
    doc_type(d, 'a');
    doc_set_caret(d, P(1, d->p[1]->len), 0);
    doc_enter(d);
    CHECK(d->p[2]->list == LI_BULLET && d->n == n0 + 1);
    doc_list_level(d, 1);
    CHECK(d->p[2]->level == 1);
    doc_enter(d);                           /* leerer Punkt: Liste endet, kein neuer Absatz */
    CHECK(d->n == n0 + 1 && d->p[2]->list == LI_NONE && d->p[2]->level == 0);
    doc_type(d, 'x');
    doc_set_caret(d, P(1, 0), 0);
    doc_backspace(d);                       /* am Anfang: erst Liste weg */
    CHECK(d->p[1]->list == LI_NONE && d->n == n0 + 1);
    doc_undo(d);
    CHECK(d->p[1]->list == LI_BULLET);
    }

    /* Absatzformat, Einzug, Seitenumbruch */
    {
        int32_t n0 = d->n;
        doc_set_caret(d, P(0, 0), 0);
        CHECK(d->p[0]->sb == -1 && d->p[0]->lind == 0);
        doc_indent(d, 720);
        doc_indent(d, 720);
        CHECK(d->p[0]->lind == 1440);
        doc_indent(d, -720);
        CHECK(d->p[0]->lind == 720);
        doc_set_pf(d, PF_FIND, -360);
        doc_set_pf(d, PF_SA, 240);
        CHECK(d->p[0]->find == -360 && d->p[0]->sa == 240);
        doc_undo(d);
        CHECK(d->p[0]->sa == -1 && d->p[0]->find == -360);
        doc_set_caret(d, P(0, 2), 0);
        doc_enter(d);
        CHECK(d->p[1]->lind == 720 && d->p[1]->find == -360);   /* Einzug wandert mit */
        doc_undo(d);
        doc_set_caret(d, P(0, 2), 0);
        CHECK(doc_page_break(d) && d->n == n0 + 1 && d->p[1]->pbb && !d->p[0]->pbb);
        doc_enter(d);
        CHECK(!d->p[2]->pbb && d->p[1]->pbb);
        doc_undo(d);
        doc_undo(d);
        CHECK(d->n == n0 && !d->p[0]->pbb && !d->p[1]->pbb);
        doc_set_caret(d, P(0, 0), 0);
        doc_set_pf(d, PF_LIND, 0);
        doc_set_pf(d, PF_FIND, 0);
    }

    /* Autoformat */
    {
        int32_t n0 = d->n;
        doc_set_caret(d, P(n0 - 1, d->p[n0 - 1]->len), 0);
        doc_enter(d);
        doc_type(d, '1'); doc_type(d, '.'); doc_type(d, ' ');
        CHECK(doc_autolist(d) && d->p[n0]->list == LI_NUMBER && d->p[n0]->len == 0 && d->caret.o == 0);
        doc_type(d, 'z');
        doc_undo(d);
        doc_undo(d);
        CHECK(d->p[n0]->list == LI_NONE && d->p[n0]->len == 3);
        doc_undo(d);
        doc_undo(d);
        CHECK(d->n == n0);
    }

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
        f = frag_from_bytes((const uint8_t *)"a\tb", 3, ENC_AUTO, &enc);
        CHECK(f && f->p[0]->len == 3 && f->p[0]->t[1] == '\t');
        frag_free(f);
        f = frag_from_bytes((const uint8_t *)"\xe4" "b\xfc", 3, ENC_AUTO, &enc);
        CHECK(f && enc == ENC_LATIN1 && f->p[0]->t[0] == 0xE4);
        doc_replace_all(d, f);
        free(f);
        CHECK(d->n == 1 && !d->modified && d->nundo == 0);
    }

    /* Griechisch: ISO-8859-7, Gross/Klein */
    {
        const char *u = "\xca\xe1\xe9 \xb6\xf3\xec\xe1 \xf4\xdd\xeb\xef\xf2 \xa4";   /* Kai Asma telos Euro */
        int i, bad = 0;
        for (i = 1; i < 256; i++)
            if (doc_from_8859_7((uint8_t)i) && doc_to_8859_7(doc_from_8859_7((uint8_t)i)) != i)
                bad++;
        CHECK(!bad);
        CHECK(doc_from_8859_7(0xE1) == 0x3B1 && doc_from_8859_7(0xDC) == 0x3AC && doc_from_8859_7(0xFE) == 0x3CE);
        CHECK(doc_to_8859_7(0xE4) == 0 && doc_to_8859_7(0x3A2) == 0 && doc_to_8859_7(0x410) == 0);
        for (i = 0x370; i < 0x460; i++)
            if (doc_upc((wch)i) != i && doc_lowc(doc_upc((wch)i)) != i && i != 0x3C2)
                bad++;
        CHECK(!bad && doc_upc(0x3AD) == 0x388 && doc_upc(0x3CD) == 0x38E && doc_lowc(0x38F) == 0x3CE && doc_upc(0x3C2) == 0x3A3);
        doc_enc8 = ENC_GREEK;
        f = frag_from_bytes((const uint8_t *)u, strlen(u), ENC_AUTO, &enc);
        CHECK(f && enc == ENC_GREEK && f->p[0]->t[0] == 0x39A && f->p[0]->t[4] == 0x386);
        CHECK(frag_fits(f, ENC_GREEK) && !frag_fits(f, ENC_LATIN1));
        bytes = frag_to_bytes(f, ENC_GREEK, &len);
        CHECK(len == (int32_t)strlen(u) && !memcmp(bytes, u, len));
        free(bytes);
        doc_enc8 = ENC_LATIN1;
        doc_replace_all(d, f);
        free(f);
        {
            Pos p0 = { 0, 0 }, p1 = { 0, 14 };
            doc_set_caret(d, p0, 0);
            doc_set_caret(d, p1, 1);
            doc_change_case(d, CASE_UPPER);
            CHECK(d->p[0]->t[10] == 0x388 && d->p[0]->t[13] == 0x3A3);
            doc_change_case(d, CASE_LOWER);
            CHECK(d->p[0]->t[13] == 0x3C2 && d->p[0]->t[5] == 0x3C3 && d->p[0]->t[4] == 0x3AC);
        }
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

    /* Alle ersetzen: ein Undo-Schritt, Format bleibt, Laengen aendern sich */
    {
        Doc *e = doc_new();
        Pos m[3];
        static const wch rw[] = { 'H', 'u', 'n', 'd' };
        type(e, "Katze und Katze|noch eine Katze");
        doc_set_caret(e, P(0, 10), 0);
        doc_set_caret(e, P(0, 15), 1);
        doc_toggle_attr(e, A_BOLD);
        m[0] = P(0, 0); m[1] = P(0, 10); m[2] = P(1, 10);
        CHECK(doc_replace_matches(e, m, 3, 5, rw, 4) == 3);
        CHECK(!strcmp(str(e), "Hund und Hund|noch eine Hund"));
        CHECK(FL(e, 0, 9) & A_BOLD);            /* ersetztes Wort bleibt fett */
        CHECK(!(FL(e, 0, 0) & A_BOLD));
        CHECK(e->caret.p == 1 && e->caret.o == 14);
        doc_undo(e);
        CHECK(!strcmp(str(e), "Katze und Katze|noch eine Katze"));
        doc_free(e);
    }
    /* Cursor hinter der letzten Ersetzung, auch wenn davor im Absatz laenger ersetzt wurde */
    {
        Doc *e = doc_new();
        Pos m[2];
        static const wch rw[] = { 'x', 'x', 'x', 'x', 'x' };
        type(e, "ab ab");
        m[0] = P(0, 0); m[1] = P(0, 3);
        CHECK(doc_replace_matches(e, m, 2, 2, rw, 5) == 2);
        CHECK(!strcmp(str(e), "xxxxx xxxxx") && e->caret.o == 11);
        doc_free(e);
    }
    /* Gross/Klein: Satzanfang, Woerter, Umlaute; ein Undo-Schritt */
    {
        Doc *e = doc_new();
        type(e, "hallo welt. \xFC" "ber ALLES|zweiter satz");
        doc_set_caret(e, P(0, 0), 0);
        doc_set_caret(e, P(1, 13), 1);
        CHECK(doc_change_case(e, CASE_UPPER));
        CHECK(!strcmp(str(e), "HALLO WELT. \xDC" "BER ALLES|ZWEITER SATZ"));
        CHECK(doc_change_case(e, CASE_SENTENCE));
        CHECK(!strcmp(str(e), "Hallo welt. \xDC" "ber alles|Zweiter satz"));
        CHECK(doc_change_case(e, CASE_WORDS));
        CHECK(!strcmp(str(e), "Hallo Welt. \xDC" "ber Alles|Zweiter Satz"));
        CHECK(doc_change_case(e, CASE_TOGGLE));
        CHECK(!strcmp(str(e), "hALLO wELT. \xFC" "BER aLLES|zWEITER sATZ"));
        doc_undo(e);
        CHECK(!strcmp(str(e), "Hallo Welt. \xDC" "ber Alles|Zweiter Satz"));
        doc_set_caret(e, P(0, 0), 0);
        CHECK(!doc_change_case(e, CASE_UPPER));    /* ohne Auswahl nichts */
        doc_free(e);
    }
    /* hoch/tief schliessen sich aus; Formatierung loeschen */
    {
        Doc *e = doc_new();
        type(e, "H2O|x");
        doc_set_caret(e, P(0, 1), 0);
        doc_set_caret(e, P(0, 2), 1);
        doc_toggle_attr(e, A_SUB);
        doc_toggle_attr(e, A_BOLD);
        doc_set_hilite(e, HL_YELLOW);
        CHECK(FL(e, 0, 1) == (A_SUB | A_BOLD) && fmt_get(e->p[0]->a[1])->hilite == HL_YELLOW);
        doc_toggle_attr(e, A_SUP);
        CHECK(FL(e, 0, 1) == (A_SUP | A_BOLD));
        doc_set_style(e, ST_HEAD3);
        doc_set_align(e, AL_CENTER);
        doc_set_caret(e, P(0, 0), 0);
        doc_set_caret(e, P(0, 3), 1);
        CHECK(doc_clear_format(e));
        CHECK(e->p[0]->a[1] == 0 && e->p[0]->style == ST_NORMAL && e->p[0]->align == AL_LEFT);
        doc_undo(e);
        CHECK(FL(e, 0, 1) == (A_SUP | A_BOLD) && e->p[0]->style == ST_HEAD3);
        doc_free(e);
    }
    /* Format uebertragen: Zeichenformat auf Teilauswahl, Absatzformat nur bei ganzem Absatz */
    {
        Doc *e = doc_new();
        Para src;
        type(e, "Quelle|Ziel eins|Ziel zwei");
        doc_set_caret(e, P(0, 0), 0);
        doc_set_caret(e, P(0, 6), 1);
        doc_toggle_attr(e, A_BOLD);
        doc_set_align(e, AL_CENTER);
        doc_set_style(e, ST_HEAD2);
        src = *e->p[0];
        doc_set_caret(e, P(1, 0), 0);
        doc_set_caret(e, P(1, 4), 1);       /* "Ziel": Teil des Absatzes */
        CHECK(doc_paint_format(e, e->p[0]->a[0], &src));
        CHECK(FL(e, 1, 0) == A_BOLD && FL(e, 1, 5) == 0 && e->p[1]->align == AL_LEFT);
        doc_set_caret(e, P(2, 0), 0);
        doc_set_caret(e, P(2, 9), 1);       /* ganzer Absatz */
        CHECK(doc_paint_format(e, e->p[0]->a[0], &src));
        CHECK(FL(e, 2, 8) == A_BOLD && e->p[2]->align == AL_CENTER && e->p[2]->style == ST_HEAD2);
        doc_undo(e);
        CHECK(FL(e, 2, 8) == 0 && e->p[2]->align == AL_LEFT);
        doc_set_caret(e, P(2, 2), 0);
        CHECK(!doc_paint_format(e, 0, NULL));   /* ohne Auswahl nichts */
        doc_free(e);
    }
    /* Hyperlinks: setzen, Grenzen, Weitertippen verlaengert nicht, entfernen */
    {
        Doc *e = doc_new();
        Pos a, b;
        int id;
        type(e, "Siehe Aminet hier");
        doc_set_caret(e, P(0, 6), 0);
        doc_set_caret(e, P(0, 12), 1);
        CHECK(doc_set_link(e, "https://aminet.net/"));
        id = fmt_get(e->p[0]->a[6])->link;
        CHECK(id && !strcmp(doc_link_url(id), "https://aminet.net/") && doc_link_id("https://aminet.net/") == id);
        CHECK(fmt_get(e->p[0]->a[6])->color == LINK_COLOR && (FL(e, 0, 11) & A_UNDER) && !fmt_get(e->p[0]->a[12])->link);
        CHECK(doc_link_range(e, P(0, 9), &a, &b) == id && a.o == 6 && b.o == 12);
        CHECK(doc_link_range(e, P(0, 12), &a, &b) == id);     /* direkt dahinter */
        CHECK(!doc_link_range(e, P(0, 3), &a, &b));
        doc_set_caret(e, P(0, 12), 0);
        doc_type(e, 'X');                   /* hinter dem Link: normaler Text */
        CHECK(!fmt_get(e->p[0]->a[12])->link && !(FL(e, 0, 12) & A_UNDER) && !fmt_get(e->p[0]->a[12])->color);
        doc_set_caret(e, P(0, 8), 0);
        doc_type(e, 'Y');                   /* mitten im Link: bleibt Link */
        CHECK(fmt_get(e->p[0]->a[8])->link == id);
        doc_set_caret(e, P(0, 6), 0);
        doc_set_caret(e, P(0, 13), 1);
        CHECK(doc_set_link(e, NULL));
        CHECK(!fmt_get(e->p[0]->a[7])->link && !(FL(e, 0, 7) & A_UNDER) && !fmt_get(e->p[0]->a[7])->color);
        doc_free(e);
    }
    /* Sortieren: Umlaute wie Grundbuchstaben, Gross/klein egal, ein Undo-Schritt */
    {
        Doc *e = doc_new();
        type(e, "Zebra|äpfel|Birne|apfel");
        CHECK(doc_sort_paras(e, 0) && !strcmp(str(e), "apfel|äpfel|Birne|Zebra"));
        CHECK(doc_sort_paras(e, 1) && !strcmp(str(e), "Zebra|Birne|äpfel|apfel"));
        doc_undo(e);
        CHECK(!strcmp(str(e), "apfel|äpfel|Birne|Zebra"));
        doc_undo(e);
        CHECK(!strcmp(str(e), "Zebra|äpfel|Birne|apfel"));
        doc_free(e);
    }
    /* Absaetze ersetzen (Inhaltsverzeichnis): ein Undo-Schritt, auch nach squash */
    {
        Doc *e = doc_new();
        Frag f;
        Para *ps[2];
        int32_t t0, t1;
        type(e, "eins|zwei|drei");
        ps[0] = para_new(NULL, NULL, 0, ST_NORMAL);
        ps[1] = para_new(NULL, NULL, 0, ST_NORMAL);
        ps[0]->toc = TOC_HEAD;
        ps[1]->toc = 1;
        f.p = ps;
        f.n = 2;
        CHECK(!doc_toc_block(e, -1, &t0, &t1));
        CHECK(doc_replace_paras(e, 1, 0, &f));          /* vor "zwei" einfuegen */
        CHECK(e->n == 5 && e->p[1]->toc == TOC_HEAD && e->p[2]->toc == 1 && !strcmp(str(e), "eins|||zwei|drei"));
        CHECK(doc_toc_block(e, 0, &t0, &t1) && t0 == 1 && t1 == 2);
        CHECK(doc_toc_block(e, 2, &t0, &t1) && t0 == 1 && t1 == 2);
        ps[1]->toc = 2;
        CHECK(doc_replace_paras(e, 1, 2, &f));          /* zweiter Durchgang */
        doc_undo_squash(e);
        CHECK(e->n == 5 && e->p[2]->toc == 2);
        doc_undo(e);                                    /* ein Schritt zurueck: wie vorher */
        CHECK(e->n == 3 && !strcmp(str(e), "eins|zwei|drei") && !e->p[1]->toc);
        doc_redo(e);
        CHECK(e->n == 5 && e->p[2]->toc == 2);
        para_free(ps[0]);
        para_free(ps[1]);
        doc_free(e);
    }
    /* Tabellen: einfuegen, Zellgrenzen, Zeilen/Spalten, Tab, Undo */
    {
        Doc *e = doc_new();
        int32_t t0, t1;
        type(e, "vorher");
        CHECK(doc_insert_table(e, 2, 3));
        CHECK(e->n == 1 + 6 + 1 && e->caret.p == 1 && e->p[1]->tbl && e->p[7]->tbl == 0);
        CHECK(e->p[6]->row == 1 && e->p[6]->col == 2 && e->p[3]->cx + e->p[3]->cw == 9026);
        CHECK(doc_table_bounds(e, 4, &t0, &t1) && t0 == 1 && t1 == 6);
        type(e, "A");
        doc_enter(e);
        type(e, "B");                   /* zweiter Absatz in Zelle (0,0) */
        CHECK(e->n == 9 && e->p[2]->tbl && e->p[2]->row == 0 && e->p[2]->col == 0);
        doc_set_caret(e, P(2, 0), 0);
        CHECK(!doc_backspace(e) || e->n == 8);     /* innerhalb der Zelle zusammenfuegen ok */
        doc_undo(e);
        doc_set_caret(e, P(3, 0), 0);   /* Anfang von Zelle (0,1): nicht mit (0,0) verbinden */
        CHECK(!doc_backspace(e) && e->n == 9);
        doc_set_caret(e, P(2, 1), 0);
        CHECK(!doc_delete(e) && e->n == 9);
        /* Tab: naechste Zelle markiert; letzte Zelle haengt Zeile an */
        doc_set_caret(e, P(1, 0), 0);
        CHECK(doc_next_cell(e, 1) && e->caret.p == 3);
        doc_set_caret(e, P(7, 0), 0);
        CHECK(doc_next_cell(e, 1) && e->n == 12 && e->p[e->caret.p]->row == 2 && e->p[e->caret.p]->col == 0);
        doc_undo(e);
        CHECK(e->n == 9);
        /* Spalte rechts: jede Zeile eine Zelle mehr, Breite bleibt */
        doc_set_caret(e, P(3, 0), 0);
        CHECK(doc_table_op(e, TB_COL_RIGHT));
        CHECK(e->n == 11 && doc_table_bounds(e, 1, &t0, &t1) && t1 == 9);
        CHECK(e->p[t1]->col == 3 && e->p[t1]->cx + e->p[t1]->cw <= 9030 && e->p[t1]->cx + e->p[t1]->cw > 8990);
        CHECK(e->p[e->caret.p]->row == 0 && e->p[e->caret.p]->col == 1);
        /* Zeile darueber, dann loeschen */
        CHECK(doc_table_op(e, TB_ROW_ABOVE) && e->n == 15 && e->p[e->caret.p]->row == 1);
        doc_set_caret(e, P(1, 0), 0);   /* in die neue, leere Zeile */
        CHECK(doc_table_op(e, TB_DEL_ROW) && e->n == 11);
        CHECK(e->p[1]->len == 1 && e->p[1]->row == 0);
        CHECK(e->p[4]->row == 0 && e->p[4]->col == 2 && e->p[4]->len == 0);
        doc_set_caret(e, P(4, 0), 0);   /* die neue Spalte wieder loeschen */
        CHECK(doc_table_op(e, TB_DEL_COL) && e->n == 9);
        CHECK(e->p[e->caret.p]->tbl && e->p[4]->col == 2 && e->p[4]->cx + e->p[4]->cw < 8000);
        /* Auswahl ueber Zellen loeschen: Text weg, Struktur bleibt */
        doc_set_caret(e, P(1, 0), 0);
        doc_set_caret(e, P(4, 0), 1);
        CHECK(doc_delete_sel(e) && e->n == 9 && e->p[1]->len == 0 && e->p[2]->len == 0);
        doc_undo(e);
        CHECK(e->p[1]->len == 1);
        /* Text: Zellen einer Zeile mit Tab */
        {
            Frag *f = doc_all(e);
            int32_t len;
            uint8_t *b = frag_to_bytes(f, ENC_LATIN1, &len);
            CHECK(b && !strncmp((char *)b, "vorher\nA B\t\t\n", 13));
            free(b);
            frag_free(f);
        }
        CHECK(doc_table_op(e, TB_DEL_TABLE) && e->n == 2 && !e->p[0]->tbl && !e->p[1]->tbl);
        doc_undo(e);
        CHECK(e->n == 9);
        doc_free(e);
    }
    /* Text -> Tabelle -> Text, Spalten verteilen */
    {
        Doc *e = doc_new();
        type(e, "a\tb\tc");
        doc_enter(e);
        type(e, "d\te");
        doc_enter(e);
        type(e, "danach");
        doc_set_caret(e, P(0, 0), 0);
        doc_set_caret(e, P(1, 3), 1);
        CHECK(doc_text_to_table(e) && e->n == 7 && e->p[0]->tbl && e->p[5]->tbl && !e->p[6]->tbl);
        CHECK(e->p[2]->len == 1 && e->p[2]->t[0] == 'c' && e->p[5]->len == 0 && e->p[4]->row == 1 && e->p[4]->col == 1);
        e->p[0]->cw = 1000; e->p[3]->cw = 1000;
        e->p[1]->cx = e->p[4]->cx = 1000;
        doc_set_caret(e, P(1, 0), 0);
        CHECK(doc_table_distribute(e) && abs(e->p[0]->cw - e->p[1]->cw) <= 1 && e->p[1]->cx == e->p[4]->cx && e->p[0]->cw > 1000);
        CHECK(doc_table_to_text(e) && e->n == 3 && !e->p[0]->tbl && e->p[0]->len == 5 && e->p[1]->len == 4 && e->p[1]->t[3] == '\t');
        doc_undo(e);
        CHECK(e->n == 7 && e->p[0]->tbl);
        doc_undo(e);
        doc_undo(e);
        CHECK(e->n == 3 && !e->p[0]->tbl && e->p[0]->len == 5);
        doc_free(e);
    }
    /* Seitenzahlen formatieren */
    {
        Doc *e = doc_new();
        char b[20];
        doc_page_str(e, 3, b); CHECK(!strcmp(b, "3"));
        e->pgfmt = PF_LROMAN; e->pgstart = 1;
        doc_page_str(e, 14, b); CHECK(!strcmp(b, "xiv"));
        e->pgfmt = PF_UROMAN; e->pgstart = 1990;
        doc_page_str(e, 1, b); CHECK(!strcmp(b, "MCMXC"));
        e->pgfmt = PF_LALPHA; e->pgstart = 0;
        doc_page_str(e, 28, b); CHECK(!strcmp(b, "bb"));
        e->pgfmt = PF_UALPHA;
        doc_page_str(e, 1, b); CHECK(!strcmp(b, "A"));
        doc_free(e);
    }
    /* Tabelle sortieren: fette Kopfzeile bleibt, Zeilen als Ganzes */
    {
        Doc *e = doc_new();
        doc_toggle_attr(e, A_BOLD);
        type(e, "Name\tNr");
        doc_toggle_attr(e, A_BOLD);
        doc_enter(e);
        type(e, "Cora\t3");
        doc_enter(e);
        type(e, "anna\t1");
        doc_enter(e);
        type(e, "Bert\t2");
        doc_set_caret(e, P(0, 0), 0);
        doc_set_caret(e, P(3, 6), 1);
        CHECK(doc_text_to_table(e) && e->n == 8);
        doc_set_caret(e, P(2, 0), 0);
        CHECK(doc_table_sort(e, 0));
        CHECK(e->n == 8 && e->p[0]->t[0] == 'N' && e->p[2]->t[0] == 'a' && e->p[3]->t[0] == '1' && e->p[4]->t[0] == 'B' && e->p[6]->t[0] == 'C');
        CHECK(e->p[2]->row == 1 && e->p[6]->row == 3 && e->p[7]->t[0] == '3');
        CHECK(doc_table_sort(e, 1) && e->p[2]->t[0] == 'C' && e->p[6]->t[0] == 'a');
        doc_undo(e);
        CHECK(e->p[2]->t[0] == 'a');
        CHECK(!doc_table_sort(e, 0));       /* schon sortiert */
        doc_free(e);
    }
    /* Aenderungsverfolgung */
    {
        Doc *e = doc_new();
        int k;
        type(e, "hello world");
        e->track = 1;
        doc_set_caret(e, P(0, 0), 0);
        doc_set_caret(e, P(0, 5), 1);
        CHECK(doc_delete_sel(e) && e->p[0]->len == 11 && fmt_get(e->p[0]->a[0])->rev == REV_DEL &&
              fmt_get(e->p[0]->a[4])->rev == REV_DEL && !fmt_get(e->p[0]->a[5])->rev && e->caret.o == 5);
        type(e, "XY");
        CHECK(e->p[0]->len == 13 && fmt_get(e->p[0]->a[5])->rev == REV_INS && fmt_get(e->p[0]->a[6])->rev == REV_INS);
        CHECK(doc_backspace(e) && e->p[0]->len == 12);  /* eigene Einfuegung: wirklich weg */
        doc_set_caret(e, P(0, 12), 0);
        CHECK(doc_backspace(e) && e->p[0]->len == 12 && fmt_get(e->p[0]->a[11])->rev == REV_DEL && e->caret.o == 11);
        CHECK(doc_rev_count(e) == 3);
        CHECK(!strcmp(doc_rev_author(fmt_get(e->p[0]->a[0])->rau), "AmiWordCraft"));
        doc_set_caret(e, P(0, 0), 0);
        CHECK(doc_rev_next(e, 1) && e->anchor.o == 0 && e->caret.o == 5);
        CHECK(doc_rev_next(e, 1) && e->anchor.o == 5 && e->caret.o == 6);
        CHECK(doc_rev_resolve(e, 1, 1) && e->p[0]->len == 6 && e->p[0]->t[0] == 'X' && e->p[0]->t[5] == 'l' &&
              !doc_rev_count(e));
        doc_undo(e);
        CHECK(e->p[0]->len == 12 && doc_rev_count(e) == 3);
        doc_set_caret(e, P(0, 12), 0);
        CHECK(doc_rev_resolve(e, 1, 0) && e->caret.o == 11 && e->p[0]->len == 11 && e->p[0]->t[0] == 'h' && e->p[0]->t[10] == 'd');
        for (k = 0; k < 11; k++)
            if (fmt_get(e->p[0]->a[k])->rev) break;
        CHECK(k == 11);
        doc_enter(e);                       /* Absatzmarke: Ruecktaste geht nur zurueck */
        CHECK(e->n == 2 && doc_backspace(e) && e->n == 2 && e->caret.p == 0);
        e->track = 0;
        doc_set_caret(e, P(0, 0), 0);
        type(e, "q");
        CHECK(!fmt_get(e->p[0]->a[0])->rev);
        doc_free(e);
    }
    /* AutoKorrektur */
    {
        Doc *e = doc_new();
        const char *s = "Er sagt \"Hallo\" (c) geht's 'x' a -> b... (TM) c - d";
        static const wch want[] = { 'E','r',' ','s','a','g','t',' ',0x201E,'H','a','l','l','o',0x201C,' ',0xA9,' ',
            'g','e','h','t',0x2019,'s',' ',0x201A,'x',0x2018,' ','a',' ',0x2192,' ','b',0x2026,' ',0x2122,' ',
            'c',' ',0x2013,' ','d' };
        int32_t k, ok = 1;
        for (; *s; s++) {
            doc_type(e, (wch)*s);
            doc_autocorrect(e, (wch)*s, 1);
        }
        ok = e->p[0]->len == (int32_t)(sizeof(want) / sizeof(want[0]));
        for (k = 0; ok && k < e->p[0]->len; k++)
            if (e->p[0]->t[k] != want[k]) {
                printf("autocorr %ld: %lx\n", (long)k, (long)e->p[0]->t[k]);
                ok = 0;
            }
        CHECK(ok);
        doc_undo(e);                        /* "d" */
        CHECK(e->p[0]->t[e->p[0]->len - 2] == 0x2013);
        doc_undo(e);                        /* nur die Ersetzung zurueck */
        CHECK(e->p[0]->t[e->p[0]->len - 1] == ' ' && e->p[0]->t[e->p[0]->len - 2] == '-' &&
              e->p[0]->t[e->p[0]->len - 4] == 'c');
        doc_free(e);
        e = doc_new();
        s = "\"Hi\" it's";
        for (; *s; s++) {
            doc_type(e, (wch)*s);
            doc_autocorrect(e, (wch)*s, 0);
        }
        CHECK(e->p[0]->t[0] == 0x201C && e->p[0]->t[3] == 0x201D && e->p[0]->t[7] == 0x2019);
        doc_autocorr = 0;
        doc_type(e, '"');
        CHECK(!doc_autocorrect(e, '"', 0) && e->p[0]->t[e->p[0]->len - 1] == '"');
        doc_autocorr = 1;
        doc_free(e);
    }
    /* Serienbrief: Liste mit Anfuehrungszeichen, Semikolon, Latin-1, Leerzeile */
    {
        static const char csv[] = "Name;Ort;Notiz\r\n\"M\xFCller, Anna\";K\xF6ln;\"sagt \"\"hallo\"\"\"\r\n\r\nBob;Bonn\n";
        MergeData m;
        Doc *e = doc_new(), *r;
        CHECK(merge_parse(&m, csv, sizeof(csv) - 1) && m.nf == 3 && m.nr == 2);
        if (m.nr == 2) {
            CHECK(!strcmp(merge_val(&m, 0, "name"), "M\xC3\xBCller, Anna") && !strcmp(merge_val(&m, 0, "Ort"), "K\xC3\xB6ln"));
            CHECK(!strcmp(merge_val(&m, 0, "Notiz"), "sagt \"hallo\"") && !strcmp(merge_val(&m, 1, "Notiz"), ""));
            CHECK(merge_val(&m, 1, "PLZ") == NULL);
        }
        /* "Hallo «Name» aus «Ort», «PLZ»" */
        {
            static const wch t[] = { 'H','i',' ',0xAB,'N','a','m','e',0xBB,' ',0xAB,'O','r','t',0xBB,' ',0xAB,'P','L','Z',0xBB };
            int k;
            for (k = 0; k < (int)(sizeof(t) / sizeof(t[0])); k++)
                doc_type(e, t[k]);
        }
        doc_enter(e);
        type(e, "Ende");
        r = doc_merge(e, &m);
        CHECK(r && r->n == 4 && r->p[2]->pbb && !r->p[0]->pbb && !r->p[1]->pbb);
        if (r && r->n == 4) {
            char b[200];
            int k, n = 0;
            for (k = 0; k < r->p[2]->len; k++)
                n += r->p[2]->t[k] < 0x80 ? (b[n] = (char)r->p[2]->t[k], 1) : (b[n] = '#', 1);
            b[n] = 0;
            CHECK(!strcmp(b, "Hi Bob Bonn #PLZ#"));
            CHECK(r->p[0]->len == 26 && r->p[0]->t[4] == 0xFC);    /* "Hi Müller, Anna Köln «PLZ»" */
        }
        doc_free(r);
        doc_free(e);
        merge_free(&m);
        CHECK(!merge_parse(&m, "", 0));
    }
    /* Formatvorlage aendern: gleichlautendes Direktformat faellt weg, Undo stellt beides her */
    {
        Doc *e = doc_new();
        StyDef nd;
        Fmt f;
        uint16_t big;
        type(e, "abc");
        memset(&f, 0, sizeof(f));
        f.size = 20;
        big = fmt_id(&f);
        e->p[0]->a[0] = e->p[0]->a[1] = big;
        nd = doc_sty[ST_NORMAL];
        nd.pt = 20;
        CHECK(doc_style_set(e, ST_NORMAL, &nd));
        CHECK(doc_style_pt(ST_NORMAL) == 20 && fmt_get(e->p[0]->a[0])->size == 0);
        CHECK(!doc_style_set(e, ST_NORMAL, &nd));             /* nichts geaendert */
        CHECK(doc_undo(e));
        CHECK(doc_style_pt(ST_NORMAL) == 11 && e->p[0]->a[0] == big && e->p[0]->len == 3);
        CHECK(doc_redo(e));
        CHECK(doc_style_pt(ST_NORMAL) == 20 && fmt_get(e->p[0]->a[1])->size == 0);
        doc_free(e);
        doc_sty_reset();
    }
    new_features();
    printf("doc: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
