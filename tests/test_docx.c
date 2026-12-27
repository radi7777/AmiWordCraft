/* Host-Tests fuer docx.c/zip.c/xml.c: Rundreise schreiben -> lesen.
 * Aufruf: test_docx [ausgabe.docx [weitere.docx ...]]
 * Schreibt das Testdokument nach argv[1] (zum Pruefen mit anderen
 * Programmen) und liest alle weiteren Dateien probeweise ein. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "doc.h"
#include "docx.h"
#include "zip.h"
#include "export.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void type(Doc *d, const char *s)
{
    while (*s) {
        if (*s == '|') doc_enter(d);
        else doc_type(d, (unsigned char)*s);
        s++;
    }
}

static Pos P(int32_t p, int32_t o) { Pos x; x.p = p; x.o = o; return x; }

static void sel(Doc *d, int32_t p, int32_t a, int32_t b)
{
    doc_set_caret(d, P(p, a), 0);
    doc_set_caret(d, P(p, b), 1);
}

static int same_text(const Para *a, const Para *b)
{
    return a->len == b->len && !memcmp(a->t, b->t, a->len * sizeof(wch));
}

static int same_fmt(const Para *a, const Para *b)
{
    int32_t i;
    for (i = 0; i < a->len && i < b->len; i++) {
        const Fmt *x = fmt_get(a->a[i]), *y = fmt_get(b->a[i]);
        if (x->flags != y->flags || x->size != y->size || x->color != y->color || x->face != y->face ||
            x->hilite != y->hilite || x->link != y->link)
            return 0;
    }
    return 1;
}

static uint8_t *load(const char *path, int32_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(n + 1);
    if (b && fread(b, 1, n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    *len = n;
    return b;
}

int main(int argc, char **argv)
{
    Doc *d = doc_new();
    uint8_t *bytes;
    int32_t len, i;
    Frag *f;
    DocxPage pg;
    wch umlaut[] = { 0xE4, 0x20AC, '<', '&', '>' };

    /* Dokument mit allem, was das Modell kann */
    type(d, "Titel|Einleitung mit fett und kursiv|Punkt eins|Punkt zwei|Unterpunkt|Nummer eins|Nummer zwei|"
            "Spalte\tA\tB|Rechts|Neue Seite|Text danach");
    doc_set_caret(d, P(0, 0), 0); doc_set_style(d, ST_TITLE);
    sel(d, 1, 15, 19); doc_toggle_attr(d, A_BOLD);
    sel(d, 1, 24, 30); doc_toggle_attr(d, A_ITALIC); doc_toggle_attr(d, A_UNDER);
    sel(d, 1, 0, 10); doc_set_size(d, 16); doc_set_color(d, 0x01C00000);
    sel(d, 1, 3, 12); doc_set_face(d, doc_face_id("Times & \"Co\" <New>"));
    sel(d, 1, 31, 33); doc_toggle_attr(d, A_SUP); doc_set_hilite(d, HL_DKGREEN);
    sel(d, 1, 34, 36); doc_toggle_attr(d, A_SUB);
    {   /* Bild am Ende von Absatz 1 */
        static const uint8_t png[] = { 137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,2,8,2,0,0,0,253,212,154,115,0,0,0,16,73,68,65,84,120,156,99,56,33,39,7,68,12,16,10,0,31,38,4,17,162,143,34,175,0,0,0,0,73,69,78,68,174,66,96,130 };
        uint8_t *pd = malloc(sizeof(png));
        int id;
        memcpy(pd, png, sizeof(png));
        id = doc_img_add(pd, sizeof(png), 1440, 720);
        CHECK(id >= 0 && !strcmp(doc_img(id)->ext, "png"));
        doc_set_caret(d, P(1, d->p[1]->len), 0);
        CHECK(doc_insert_image(d, id));
        CHECK(d->p[1]->t[d->p[1]->len - 1] == IMG_CH(id));
    }
    doc_set_caret(d, P(2, 0), 0); doc_set_caret(d, P(4, 0), 1); doc_set_list(d, LI_BULLET);
    doc_set_caret(d, P(4, 0), 0); doc_list_level(d, 1);
    doc_set_caret(d, P(5, 0), 0); doc_set_caret(d, P(6, 0), 1); doc_set_list(d, LI_NUMBER);
    doc_set_caret(d, P(8, 0), 0); doc_set_align(d, AL_RIGHT);
    doc_set_indents(d, 720, -360, 360);
    doc_set_pf(d, PF_SB, 240); doc_set_pf(d, PF_SA, 0); doc_set_pf(d, PF_LSP, 150);
    doc_set_caret(d, P(9, 0), 0); doc_set_style(d, ST_HEAD1); doc_set_pf(d, PF_PBB, 1);
    doc_set_caret(d, P(10, 0), 0); doc_set_style(d, ST_HEAD2);
    doc_set_caret(d, P(7, 0), 0); doc_set_style(d, ST_HEAD3);
    doc_set_caret(d, P(10, 11), 0);
    for (i = 0; i < 5; i++) doc_type(d, umlaut[i]);
    d->pagenum = 1;
    doc_set_caret(d, P(0, 0), 0);
    doc_set_caret(d, P(0, 2), 1);
    doc_set_link(d, "https://example.com/?a=1&b=<2>");
    doc_set_caret(d, P(0, 3), 0);
    doc_set_caret(d, P(0, 4), 1);
    doc_set_link(d, "#Ziel");
    doc_set_hf(d, 0, "Firma & Co <AG>\t\tEntwurf");
    doc_set_hf(d, 1, "Seite {PAGE}\t\tvertraulich");
    d->titlepg = 1;
    doc_set_prop(d, PR_TITLE, "Bericht & <Test> \xC3\xA4");
    doc_set_prop(d, PR_AUTHOR, "Anna Muster");
    d->lnnum = LN_PAGE;
    d->pgfmt = PF_UROMAN;
    d->pgstart = 4;
    doc_set_wmark(d, "ENTWURF & <x>");
    d->pg_w = 16838; d->pg_h = 11906; d->m_l = 1134;
    /* Tabelle 2x3 am Ende, eine Zelle mit zwei Absaetzen, eine Spalte schmaler */
    doc_set_caret(d, P(d->n - 1, d->p[d->n - 1]->len), 0);
    doc_enter(d);
    doc_insert_table(d, 2, 3);
    type(d, "Zelle A");
    doc_enter(d);
    type(d, "zweiter");
    doc_next_cell(d, 1);
    type(d, "B");
    doc_next_cell(d, 1);
    doc_set_align(d, AL_RIGHT);
    type(d, "C");
    doc_next_cell(d, 1);
    type(d, "D");
    doc_set_shading(d, 0x01FFF2CC);     /* Zellschattierung */
    {   /* Spaltenbreiten: erste schmal */
        int32_t t0, t1, k;
        doc_table_bounds(d, d->caret.p, &t0, &t1);
        for (k = t0; k <= t1; k++) {
            if (d->p[k]->col == 0) d->p[k]->cw = 1500;
            else d->p[k]->cx = d->p[k]->cx - (d->p[k]->col == 1 ? 0 : 0);
        }
        for (k = t0; k <= t1; k++)
            if (d->p[k]->col == 1) { d->p[k]->cw += d->p[k]->cx - 1500; d->p[k]->cx = 1500; }
    }

    bytes = docx_write(d, &len);
    CHECK(bytes && len > 500);
    CHECK(docx_sniff(bytes, len));
    if (argc > 1 && bytes) {
        FILE *o = fopen(argv[1], "wb");
        if (o) { fwrite(bytes, 1, len, o); fclose(o); }
    }
    f = bytes ? docx_read(bytes, len, &pg) : NULL;
    {   /* Zellschattierung: nur Zelle D */
        int32_t k, nshd = 0, okd = 0;
        for (k = 0; f && k < f->n; k++)
            if (f->p[k]->shd) {
                nshd++;
                okd = f->p[k]->tbl && f->p[k]->len == 1 && f->p[k]->t[0] == 'D' && f->p[k]->shd == 0x01FFF2CC;
            }
        CHECK(nshd == 1 && okd);
    }
    CHECK(f && f->n == d->n);
    if (f && f->n == d->n) {
        for (i = 0; i < d->n; i++) {
            const Para *a = d->p[i], *b = f->p[i];
            if (!same_text(a, b) || !same_fmt(a, b) || a->style != b->style || a->align != b->align ||
                a->list != b->list || a->level != b->level || a->lsp != b->lsp || a->pbb != b->pbb ||
                a->sb != b->sb || a->sa != b->sa || (!a->list && (a->lind != b->lind || a->rind != b->rind || a->find != b->find)) ||
                a->tbl != b->tbl || a->row != b->row || a->col != b->col || a->cx != b->cx || a->cw != b->cw) {
                printf("  tbl %d/%d row %d/%d col %d/%d cx %d/%d cw %d/%d\n", a->tbl, b->tbl, a->row, b->row,
                       a->col, b->col, a->cx, b->cx, a->cw, b->cw);
                printf("  Absatz %ld weicht ab: style %d/%d align %d/%d list %d/%d lvl %d/%d lsp %d/%d pbb %d/%d sb %d/%d sa %d/%d ind %d,%d,%d/%d,%d,%d len %ld/%ld\n",
                       (long)i, a->style, b->style, a->align, b->align, a->list, b->list, a->level, b->level,
                       a->lsp, b->lsp, a->pbb, b->pbb, a->sb, b->sb, a->sa, b->sa,
                       a->lind, a->rind, a->find, b->lind, b->rind, b->find, (long)a->len, (long)b->len);
                CHECK(0);
            }
        }
        CHECK(pg.pg_w == 16838 && pg.pg_h == 11906 && pg.m_l == 1134 && pg.m_t == 1440 && pg.pagenum);
        CHECK(!pg.lossy);           /* eigene Dateien verlieren nichts */
        CHECK(pg.hf[0] && !strcmp(pg.hf[0], "Firma & Co <AG>\t\tEntwurf"));
        CHECK(pg.hf[1] && !strcmp(pg.hf[1], "Seite {PAGE}\t\tvertraulich"));
        CHECK(pg.titlepg == 1 && !pg.lossy);
        CHECK(pg.prop[PR_TITLE] && !strcmp(pg.prop[PR_TITLE], "Bericht & <Test> \xC3\xA4"));
        CHECK(pg.prop[PR_AUTHOR] && !strcmp(pg.prop[PR_AUTHOR], "Anna Muster"));
        CHECK(pg.lnnum == LN_PAGE);
        CHECK(pg.pgfmt == PF_UROMAN && pg.pgstart == 4);
        CHECK(pg.wmark && !strcmp(pg.wmark, "ENTWURF & <x>") && !pg.wmdiag && !pg.lossy);
        docx_page_free(&pg);
        CHECK(fmt_get(f->p[1]->a[5])->face == doc_face_id("times & \"co\" <new>"));
        CHECK(fmt_get(f->p[1]->a[0])->face == 0);
        {
            wch c = f->p[1]->t[f->p[1]->len - 1];
            CHECK(IS_IMG(c) && doc_img(IMG_ID(c)) && doc_img(IMG_ID(c))->w == 1440 && doc_img(IMG_ID(c))->h == 720);
        }
    }
    if (f) frag_free(f);
    free(bytes);

    /* Markdown und RTF aus demselben Dokument */
    {
        uint8_t *m = export_md(d, &len), *r;
        int32_t k, depth = 0, neg = 0;
        CHECK(m && strstr((char *)m, "# Neue Seite") && strstr((char *)m, "**fett**") &&
              strstr((char *)m, "*kursiv*") && strstr((char *)m, "- Punkt eins") &&
              strstr((char *)m, "   - Unterpunkt") && strstr((char *)m, "2. Nummer zwei"));
        if (argc > 1 && m) {
            char path[300];
            FILE *o;
            sprintf(path, "%.280s.md", argv[1]);
            if ((o = fopen(path, "wb"))) { fwrite(m, 1, len, o); fclose(o); }
        }
        free(m);
        r = export_rtf(d, &len);
        CHECK(r && !memcmp(r, "{\\rtf1", 6));
        for (k = 0; r && k < len; k++) {      /* Klammern ausgeglichen */
            if (r[k] == '\\') { k++; continue; }
            if (r[k] == '{') depth++;
            if (r[k] == '}' && --depth < 0) neg = 1;
        }
        CHECK(r && depth == 0 && !neg);
        if (argc > 1 && r) {
            char path[300];
            FILE *o;
            sprintf(path, "%.280s.rtf", argv[1]);
            if ((o = fopen(path, "wb"))) { fwrite(r, 1, len, o); fclose(o); }
        }
        free(r);
        r = export_html(d, &len);
        CHECK(r && strstr((char *)r, ">Neue Seite</h1>") && strstr((char *)r, "<b>fett</b>") &&
              strstr((char *)r, "<i><u>kursiv</u></i>") && strstr((char *)r, "<li>Punkt zwei\n<ul>") &&
              strstr((char *)r, "<ol>") && strstr((char *)r, "</body></html>"));
        {                                   /* Listen und Tabellen geschlossen */
            const char *q;
            int ul = 0, ol = 0, tb = 0;
            for (q = (char *)r; r && (q = strchr(q, '<')); q++) {
                if (!strncmp(q, "<ul>", 4)) ul++;
                if (!strncmp(q, "</ul>", 5)) ul--;
                if (!strncmp(q, "<ol>", 4)) ol++;
                if (!strncmp(q, "</ol>", 5)) ol--;
                if (!strncmp(q, "<table>", 7)) tb++;
                if (!strncmp(q, "</table>", 8)) tb--;
            }
            CHECK(r && !ul && !ol && !tb);
        }
        if (argc > 1 && r) {
            char path[300];
            FILE *o;
            sprintf(path, "%.280s.html", argv[1]);
            if ((o = fopen(path, "wb"))) { fwrite(r, 1, len, o); fclose(o); }
        }
        free(r);
    }

    /* Fusszeile ohne Platzhalter: Seitenzahl rechts, weil die Mitte belegt ist;
       ohne Kopfzeile auch kein Kopfteil */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        doc_set_hf(e, 1, "\tMitte\t");
        doc_set_hf(e, 0, " \t ");          /* nur Leerraum: keine Kopfzeile */
        CHECK(e->hf[0] == NULL);
        b = docx_write(e, &len);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && pg.pagenum && !pg.hf[0] && pg.hf[1] && !strcmp(pg.hf[1], "\tMitte\t{PAGE}"));
        free(pg.hf[1]);
        frag_free(g);
        free(b);
        doc_free(e);
    }

    /* Kommentare: Anker im Text, Text und Autor in comments.xml; nicht im Markdown */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        int c1 = doc_cm_new("Bitte pr\xC3\xBC" "fen & <x>", "Anna Muster");
        type(e, "Satz");
        doc_type(e, CM_CH(c1));
        type(e, " Ende");
        b = docx_write(e, &len);
        CHECK(b != NULL);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && g->n == 1 && g->p[0]->len == 10 && IS_CM(g->p[0]->t[4]) && !pg.lossy);
        if (g && IS_CM(g->p[0]->t[4])) {
            int id = CM_ID(g->p[0]->t[4]);
            CHECK(id != c1 && !strcmp(doc_cm_text(id), "Bitte pr\xC3\xBC" "fen & <x>") && !strcmp(doc_cm_author(id), "Anna Muster"));
        }
        if (argc > 1 && b) {
            char path[300];
            FILE *o;
            sprintf(path, "%.280s.cm.docx", argv[1]);
            if ((o = fopen(path, "wb"))) { fwrite(b, 1, len, o); fclose(o); }
        }
        frag_free(g);
        free(b);
        b = export_md(e, &len);
        CHECK(b && strstr((char *)b, "Satz Ende"));
        free(b);
        doc_free(e);
    }

    /* Absatz zusammenhalten: keepNext/keepLines */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        type(e, "eins");
        doc_set_pf(e, PF_KEEP, KP_NEXT | KP_LINES);
        doc_enter(e);
        type(e, "zwei");
        doc_set_pf(e, PF_KEEP, 0);
        b = docx_write(e, &len);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && g->n == 2 && g->p[0]->keep == (KP_NEXT | KP_LINES) && g->p[1]->keep == 0 && !pg.lossy);
        frag_free(g);
        free(b);
        doc_free(e);
    }

    /* Aenderungsverfolgung: w:ins / w:del mit Autor, trackRevisions */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        type(e, "alt neu");
        e->track = 1;
        doc_rev_user = "Anna Muster";
        doc_set_caret(e, P(0, 0), 0);
        doc_set_caret(e, P(0, 3), 1);
        doc_delete_sel(e);
        type(e, "X");
        b = docx_write(e, &len);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && pg.track == 1 && g->n == 1 && g->p[0]->len == 8 && !pg.lossy);
        CHECK(g && fmt_get(g->p[0]->a[0])->rev == REV_DEL && fmt_get(g->p[0]->a[2])->rev == REV_DEL &&
              fmt_get(g->p[0]->a[3])->rev == REV_INS && g->p[0]->t[3] == 'X' && !fmt_get(g->p[0]->a[4])->rev);
        CHECK(g && !strcmp(doc_rev_author(fmt_get(g->p[0]->a[3])->rau), "Anna Muster"));
        if (argc > 1 && b) {
            char path[300];
            FILE *o;
            sprintf(path, "%.280s.rev.docx", argv[1]);
            if ((o = fopen(path, "wb"))) { fwrite(b, 1, len, o); fclose(o); }
        }
        doc_rev_user = "AmiWordCraft";
        frag_free(g);
        free(b);
        doc_free(e);
    }

    /* Formatvorlagen: geaenderte Werte kommen ueber styles.xml zurueck */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        StyDef h1, nm;
        type(e, "Titel");
        e->p[0]->style = ST_HEAD1;
        h1 = doc_sty[ST_HEAD1];
        h1.pt = 20;
        h1.fl = SF_BOLD | SF_ITALIC;
        h1.color = 0x01AA1100;
        h1.face = doc_face_id("Verdana");
        h1.sb = 240;
        h1.sa = 0;
        CHECK(doc_style_set(e, ST_HEAD1, &h1));
        nm = doc_sty[ST_NORMAL];
        nm.fl = SF_BOLD;
        CHECK(doc_style_set(e, ST_NORMAL, &nm));
        b = docx_write(e, &len);
        doc_sty_reset();
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && !memcmp(&pg.sty[ST_HEAD1], &h1, sizeof(StyDef)));
        CHECK(g && pg.sty[ST_NORMAL].fl == SF_BOLD);
        CHECK(g && pg.sty[ST_HEAD2].fl == 0 && pg.sty[ST_HEAD2].color == 0 && pg.sty[ST_HEAD2].pt == 13);  /* b w:val=0 */
        CHECK(g && pg.sty[ST_NOSPACING].fl == 0);
        CHECK(g && fmt_get(g->p[0]->a[0])->size == 0);     /* Groesse bleibt in der Vorlage */
        frag_free(g);
        free(b);
        doc_free(e);
        doc_sty_reset();
    }

    /* automatische Silbentrennung in settings.xml */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        type(e, "x");
        e->autohyph = 1;
        b = docx_write(e, &len);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && pg.autohyph == 1);
        frag_free(g);
        free(b);
        e->autohyph = 0;
        b = docx_write(e, &len);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && pg.autohyph == 0);
        frag_free(g);
        free(b);
        doc_free(e);
    }

    /* Textmarken: bookmarkStart/End, Name bleibt, Text unveraendert */
    {
        Doc *e = doc_new();
        uint8_t *b, *h;
        Frag *g;
        int32_t hl;
        type(e, "ab");
        doc_type(e, BM_CH(doc_bm_new("Ziel_<1>")));
        type(e, "cd");
        b = docx_write(e, &len);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && g->n == 1 && g->p[0]->len == 5 && IS_BM(g->p[0]->t[2]) &&
              !strcmp(doc_bm_name(BM_ID(g->p[0]->t[2])), "Ziel_<1>") && !pg.lossy);
        CHECK(doc_words(e) == 1);
        h = export_html(e, &hl);
        CHECK(h && strstr((char *)h, "ab<a id=\"Ziel_&lt;1&gt;\"></a>cd"));
        free(h);
        h = export_md(e, &hl);
        CHECK(h && strstr((char *)h, "abcd"));
        free(h);
        frag_free(g);
        free(b);
        doc_free(e);
    }

    /* Endnoten neben Fussnoten: endnotes.xml, eigene Verweise */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        int f1 = doc_fn_new("Fuss"), e1 = doc_fn_new("End & <eins>");
        type(e, "A");
        doc_type(e, FN_CH(f1));
        type(e, "B");
        doc_type(e, EN_CH(e1));
        b = docx_write(e, &len);
        CHECK(b != NULL);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && g->n == 1 && g->p[0]->len == 4 && IS_FN(g->p[0]->t[1]) && IS_EN(g->p[0]->t[3]) && !pg.lossy);
        if (g && IS_EN(g->p[0]->t[3]) && IS_FN(g->p[0]->t[1])) {
            CHECK(!strcmp(doc_fn_text(EN_ID(g->p[0]->t[3])), "End & <eins>"));
            CHECK(!strcmp(doc_fn_text(FN_ID(g->p[0]->t[1])), "Fuss"));
        }
        if (argc > 1 && b) {
            char path[300];
            FILE *o;
            sprintf(path, "%.280s.en.docx", argv[1]);
            if ((o = fopen(path, "wb"))) { fwrite(b, 1, len, o); fclose(o); }
        }
        frag_free(g);
        free(b);
        b = export_rtf(e, &len);
        CHECK(b && strstr((char *)b, "{\\footnote\\ftnalt\\pard\\plain\\fs20 {\\super\\chftn} End"));
        free(b);
        doc_free(e);
    }

    /* Fussnoten: Verweis im Text, Text in footnotes.xml */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        int f1 = doc_fn_new("Erste Note & <mehr>"), f2 = doc_fn_new("Zweite");
        type(e, "Text");
        doc_type(e, FN_CH(f1));
        type(e, " mehr");
        doc_type(e, FN_CH(f2));
        b = docx_write(e, &len);
        CHECK(b != NULL);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && g->n == 1 && g->p[0]->len == 11 && IS_FN(g->p[0]->t[4]) && IS_FN(g->p[0]->t[10]) && !pg.lossy);
        if (g && IS_FN(g->p[0]->t[4]) && IS_FN(g->p[0]->t[10])) {
            CHECK(!strcmp(doc_fn_text(FN_ID(g->p[0]->t[4])), "Erste Note & <mehr>"));
            CHECK(!strcmp(doc_fn_text(FN_ID(g->p[0]->t[10])), "Zweite"));
        }
        if (argc > 1 && b) {
            char path[300];
            FILE *o;
            sprintf(path, "%.280s.fn.docx", argv[1]);
            if ((o = fopen(path, "wb"))) { fwrite(b, 1, len, o); fclose(o); }
        }
        frag_free(g);
        free(b);
        b = export_md(e, &len);
        CHECK(b && strstr((char *)b, "Text[^1] mehr[^2]") && strstr((char *)b, "[^1]: Erste Note & <mehr>\n[^2]: Zweite"));
        free(b);
        b = export_rtf(e, &len);
        CHECK(b && strstr((char *)b, "{\\footnote\\pard\\plain\\fs20 {\\super\\chftn} Zweite}"));
        free(b);
        doc_free(e);
    }

    /* Absatzrahmen und Schattierung */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        type(e, "Kasten|Linie unten|ohne");
        e->p[0]->bdr = BD_BOX;
        e->p[0]->shd = 0x01D9D9D9;
        e->p[1]->bdr = BD_BOTTOM;
        e->pagecolor = 0x01FFF2CC;
        e->pgborder = 1;
        b = docx_write(e, &len);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(pg.pagecolor == 0x01FFF2CC && pg.pgborder == 1);
        if (argc > 1 && b) {
            char path[300];
            FILE *o;
            sprintf(path, "%.280s.bd.docx", argv[1]);
            if ((o = fopen(path, "wb"))) { fwrite(b, 1, len, o); fclose(o); }
        }
        CHECK(g && g->n == 3 && g->p[0]->bdr == BD_BOX && g->p[0]->shd == 0x01D9D9D9 &&
              g->p[1]->bdr == BD_BOTTOM && !g->p[1]->shd && !g->p[2]->bdr);
        frag_free(g);
        free(b);
        b = export_rtf(e, &len);
        CHECK(b && strstr((char *)b, "\\brdrb\\brdrs") && strstr((char *)b, "\\cbpat"));
        free(b);
        doc_free(e);
    }

    /* Links in Markdown und RTF */
    {
        Doc *e = doc_new();
        uint8_t *m;
        Pos a = { 0, 4 }, b = { 0, 9 };
        type(e, "Ein Forum (x) hier");
        e->anchor = a;
        e->caret = b;
        CHECK(doc_set_link(e, "http://a.org/x y(1)"));
        m = export_md(e, &len);
        CHECK(m && strstr((char *)m, "Ein [Forum](http://a.org/x%20y%281%29) (x) hier"));
        free(m);
        m = export_rtf(e, &len);
        CHECK(m && strstr((char *)m, "{\\field{\\*\\fldinst HYPERLINK \"http://a.org/x y(1)\"}{\\fldrslt "));
        free(m);
        doc_free(e);
    }

    /* Schrifteffekte: Grossbuchstaben, Kapitaelchen, doppelt unter-/durchgestrichen */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        Fmt f;
        memset(&f, 0, sizeof(f));
        type(e, "abcd");
        f.fx = FX_CAPS;          e->p[0]->a[0] = fmt_id(&f);
        f.fx = FX_SMALL;         e->p[0]->a[1] = fmt_id(&f);
        f.fx = FX_DUNDER;        e->p[0]->a[2] = fmt_id(&f);
        f.fx = FX_DSTRIKE;       e->p[0]->a[3] = fmt_id(&f);
        b = docx_write(e, &len);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && g->n == 1 && fmt_get(g->p[0]->a[0])->fx == FX_CAPS && fmt_get(g->p[0]->a[1])->fx == FX_SMALL &&
              fmt_get(g->p[0]->a[2])->fx == FX_DUNDER && !(fmt_get(g->p[0]->a[2])->flags & A_UNDER) &&
              fmt_get(g->p[0]->a[3])->fx == FX_DSTRIKE);
        frag_free(g);
        free(b);
        doc_free(e);
    }

    /* Inhaltsverzeichnis: Ueberschrift + Eintraege mit Ebene; Feld drumherum */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        type(e, "Inhalt|Kapitel\t1|Abschnitt\t2|Text");
        e->p[0]->toc = TOC_HEAD;
        e->p[1]->toc = 1;
        e->p[2]->toc = 2;
        e->p[2]->lind = 220;
        b = docx_write(e, &len);
        CHECK(b != NULL);
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && g->n == 4 && g->p[0]->toc == TOC_HEAD && g->p[1]->toc == 1 && g->p[2]->toc == 2 &&
              !g->p[3]->toc && g->p[2]->lind == 220 && g->p[1]->len == 9 && g->p[1]->t[7] == '\t');
        frag_free(g);
        free(b);
        doc_free(e);
    }

    /* Tabstopps, Listenformate, eigene Vorlage, verbundene Zellen, Zeilenabstand, Felder: hin und zurueck */
    {
        Doc *e = doc_new();
        uint8_t *b;
        Frag *g;
        TabSet ts = { 0 };
        StyDef nd;
        int32_t cnt[LI_LEVELS] = { 0 }, t0 = 0, t1 = 0, i;
        char mk[64];
        int st;
        doc_sty_reset();
        doc_tabs_put(&ts, 1500, TA_CENTER, TL_NONE);
        doc_tabs_put(&ts, 6000, TA_RIGHT, TL_DOT);
        doc_tabs_put(&ts, 7000, TA_DEC, TL_LINE);
        type(e, "Tab\tstopp|a|b|c|neu|weiter|Stil|genau|mind|Gliederung|Unter|Zitat|Ende");
        e->p[0]->tabs = doc_tabs_id(&ts);
        for (i = 1; i <= 3; i++) e->p[i]->list = LI_NUMBER, e->p[i]->nfmt = NF_LALPHA | NF_PAREN;
        e->p[4]->list = LI_NUMBER, e->p[4]->nfmt = NF_UROMAN, e->p[4]->nstart = 5;    /* IV. */
        e->p[5]->list = LI_NUMBER, e->p[5]->nfmt = NF_UROMAN;
        nd = doc_sty[ST_NORMAL];
        nd.pt = 17;
        nd.color = 0x01336699;
        nd.fl = SF_ITALIC;
        nd.align = AL_CENTER;
        nd.lind = 300;
        nd.name = doc_sname_id("Stil & \"Co\"");
        e->caret = e->anchor;
        e->caret.p = 6; e->caret.o = 0; e->anchor = e->caret;
        CHECK(doc_style_new(e, &nd));
        st = e->p[6]->style;
        e->p[7]->lex = 280;
        e->p[8]->lex = -500;
        e->p[8]->keep |= KP_CTX;
        e->p[9]->list = LI_NUMBER, e->p[9]->nfmt = NF_LEGAL;
        e->p[10]->list = LI_NUMBER, e->p[10]->nfmt = NF_LEGAL, e->p[10]->level = 1;
        e->caret.p = 11; e->anchor = e->caret;
        doc_set_style(e, ST_QUOTE);
        e->caret.p = 12; e->caret.o = 4; e->anchor = e->caret;
        doc_type(e, LBR);
        type(e, "Zeile");
        doc_enter(e);
        CHECK(doc_insert_table(e, 3, 3) && doc_table_bounds(e, e->caret.p, &t0, &t1));
        e->anchor.p = t0; e->anchor.o = 0; e->caret.p = t0 + 1; e->caret.o = 0;
        CHECK(doc_table_merge(e) && doc_table_bounds(e, t0, &t0, &t1));
        for (i = t0; i <= t1 && !(e->p[i]->row == 1 && e->p[i]->col == 2); i++) ;
        e->anchor.p = i; e->caret.p = i;
        for (; i <= t1 && !(e->p[i]->row == 2 && e->p[i]->col == 2); i++) ;
        e->caret.p = i;
        CHECK(doc_table_merge(e));
        doc_table_bounds(e, t0, &t0, &t1);
        e->caret.p = e->anchor.p = t0; e->caret.o = e->anchor.o = 0;
        doc_table_prop(e, TP_HEAD, 1);
        doc_table_prop(e, TP_HEIGHT, 800);
        doc_table_prop(e, TP_VALIGN, TF_BOTTOM);
        doc_set_border(e, BD_TOP, 1);
        doc_set_hf(e, 0, "\tSeite {PAGE} von {PAGES}\t");
        e->pagenum = 1;
        b = docx_write(e, &len);
        CHECK(b != NULL);
        if (b && getenv("DOCX_OUT2")) {
            FILE *o = fopen(getenv("DOCX_OUT2"), "wb");
            if (o) { fwrite(b, 1, len, o); fclose(o); }
        }
        g = b ? docx_read(b, len, &pg) : NULL;
        CHECK(g && g->n == e->n && !pg.lossy);
        if (g && g->n == e->n) {
            for (i = 0; i < e->n; i++) {
                const Para *x = e->p[i], *y = g->p[i];
                if (x->len != y->len || x->list != y->list || x->level != y->level || x->lex != y->lex || x->tabs != y->tabs ||
                    x->align != y->align || x->keep != y->keep || x->lind != y->lind || x->find != y->find ||
                    x->tbl != y->tbl || x->row != y->row || x->bdr != y->bdr || x->rht != y->rht || x->tfl != y->tfl ||
                    (x->tbl && x->cw != y->cw)) {
                    printf("Absatz %d: len %d/%d list %d/%d lex %d/%d tabs %d/%d al %d/%d keep %d/%d lind %d/%d find %d/%d "
                           "bdr %d/%d rht %d/%d tfl %d/%d cw %d/%d\n", (int)i, (int)x->len, (int)y->len, x->list, y->list,
                           x->lex, y->lex, x->tabs, y->tabs, x->align, y->align, x->keep, y->keep, x->lind, y->lind,
                           x->find, y->find, x->bdr, y->bdr, x->rht, y->rht, x->tfl, y->tfl, x->cw, y->cw);
                    CHECK(!"Absatz gleich");
                }
            }
            for (i = 0; i <= 10; i++) {
                static const char *const want[11] = { "", "a)", "b)", "c)", "IV.", "V.", "", "", "", "1.", "1.1." };
                para_count(g->p, i, cnt);
                doc_marker(g->p, i, mk);
                if (strcmp(mk, want[i])) printf("Zeichen %d: %s statt %s\n", (int)i, mk, want[i]);
                CHECK(!strcmp(mk, want[i]));
            }
            CHECK(g->p[6]->style >= ST_USER && !strcmp(doc_sname(pg.sty[g->p[6]->style].name), "Stil & \"Co\""));
            CHECK(pg.sty[g->p[6]->style].pt == 17 && pg.sty[g->p[6]->style].color == 0x01336699 &&
                  pg.sty[g->p[6]->style].fl == SF_ITALIC && pg.sty[g->p[6]->style].align == AL_CENTER);
            CHECK(g->p[11]->style == ST_QUOTE && g->p[12]->t[4] == LBR);
            CHECK(pg.pagenum && pg.hf[0] && !strcmp(pg.hf[0], "\tSeite {PAGE} von {PAGES}\t") && !pg.hf[1]);
        }
        (void)st;
        frag_free(g);
        free(b);
        doc_free(e);
        doc_sty_reset();
    }

    /* kaputte Eingaben duerfen nicht abstuerzen */
    {
        static const uint8_t junk[] = "PK\3\4 nichts weiter";
        CHECK(!docx_read(junk, sizeof(junk), &pg));
        CHECK(!docx_sniff((const uint8_t *)"Hallo", 5));
    }

    /* weitere Dateien einlesen */
    for (i = 2; i < argc; i++) {
        uint8_t *b = load(argv[i], &len);
        Frag *g = b ? docx_read(b, len, &pg) : NULL;
        int32_t chars = 0, k;
        for (k = 0; g && k < g->n; k++) chars += g->p[k]->len;
        printf("  %s: %s, %ld Absaetze, %ld Zeichen%s\n", argv[i], g ? "ok" : "nicht lesbar",
               g ? (long)g->n : 0L, (long)chars, g && pg.lossy ? ", Inhalte weggelassen" : "");
        if (g && getenv("DOCX_DUMP"))
            for (k = 0; k < g->n; k++) {
                int32_t j;
                printf("    [st%d al%d li%d/%d pbb%d] ", g->p[k]->style, g->p[k]->align, g->p[k]->list, g->p[k]->level, g->p[k]->pbb);
                for (j = 0; j < g->p[k]->len; j++) {
                    wch c = g->p[k]->t[j];
                    if (c == '\t') printf("\\t");
                    else if (c < 0x80) putchar(c);
                    else if (c < 0x800) { putchar(0xC0 | (c >> 6)); putchar(0x80 | (c & 63)); }
                    else { putchar(0xE0 | (c >> 12)); putchar(0x80 | ((c >> 6) & 63)); putchar(0x80 | (c & 63)); }
                }
                putchar('\n');
            }
        if (g) frag_free(g);
        free(b);
    }
    doc_free(d);
    printf("docx: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
