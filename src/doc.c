/*
 * doc.c - Dokumentmodell, Bearbeiten, Rueckgaengig, Text-Import/-Export
 * Portabel (nur libc), damit es auf dem Mac getestet werden kann.
 */
#include <stdlib.h>
#include <string.h>
#include "doc.h"

/* ================= Absatz ================= */
static int para_room(Para *p, int32_t need)
{
    int32_t nc;
    wch *t;
    uint16_t *a;
    if (p->len + need <= p->cap)
        return 1;
    nc = (p->len + need) * 3 / 2 + 16;
    t = realloc(p->t, nc * sizeof(wch));
    if (!t)
        return 0;
    p->t = t;
    a = realloc(p->a, nc * sizeof(uint16_t));
    if (!a)
        return 0;
    p->a = a;
    p->cap = nc;
    return 1;
}

Para *para_new(const wch *t, const uint16_t *a, int32_t n, int style)
{
    Para *p = calloc(1, sizeof(Para));
    if (!p)
        return NULL;
    p->style = style;
    if (!para_room(p, n > 0 ? n : 1)) {
        para_free(p);
        return NULL;
    }
    if (n > 0) {
        memcpy(p->t, t, n * sizeof(wch));
        if (a)
            memcpy(p->a, a, n * sizeof(uint16_t));
        else
            memset(p->a, 0, n * sizeof(uint16_t));
    }
    p->len = n;
    return p;
}

Para *para_dup(const Para *s)
{
    Para *p = para_new(s->t, s->a, s->len, s->style);
    if (p)
        p->align = s->align;
    return p;
}

void para_free(Para *p)
{
    if (!p)
        return;
    free(p->t);
    free(p->a);
    free(p->ls);
    free(p);
}

static int para_ins(Para *p, int32_t o, const wch *t, const uint16_t *a, int32_t n)
{
    if (n <= 0)
        return 1;
    if (!para_room(p, n))
        return 0;
    memmove(p->t + o + n, p->t + o, (p->len - o) * sizeof(wch));
    memmove(p->a + o + n, p->a + o, (p->len - o) * sizeof(uint16_t));
    memcpy(p->t + o, t, n * sizeof(wch));
    memcpy(p->a + o, a, n * sizeof(uint16_t));
    p->len += n;
    p->nl = 0;
    return 1;
}

static void para_del(Para *p, int32_t o, int32_t n)
{
    if (n <= 0)
        return;
    memmove(p->t + o, p->t + o + n, (p->len - o - n) * sizeof(wch));
    memmove(p->a + o, p->a + o + n, (p->len - o - n) * sizeof(uint16_t));
    p->len -= n;
    p->nl = 0;
}

/* ================= Dokument ================= */
static int doc_room(Doc *d, int32_t need)
{
    Para **n;
    int32_t nc;
    if (d->n + need <= d->cap)
        return 1;
    nc = (d->n + need) * 3 / 2 + 16;
    n = realloc(d->p, nc * sizeof(Para *));
    if (!n)
        return 0;
    d->p = n;
    d->cap = nc;
    return 1;
}

Doc *doc_new(void)
{
    Doc *d = calloc(1, sizeof(Doc));
    if (!d)
        return NULL;
    if (!doc_room(d, 1) || !(d->p[0] = para_new(NULL, NULL, 0, ST_NORMAL))) {
        free(d->p);
        free(d);
        return NULL;
    }
    d->n = 1;
    d->undo_break = 1;
    return d;
}

static void undo_free(Undo *u)
{
    int32_t i;
    if (!u)
        return;
    for (i = 0; i < u->n_old; i++)
        para_free(u->old[i]);
    free(u->old);
    free(u);
}

static void clear_redo(Doc *d)
{
    while (d->nredo > 0)
        undo_free(d->redo[--d->nredo]);
}

void doc_free(Doc *d)
{
    int32_t i;
    if (!d)
        return;
    for (i = 0; i < d->n; i++)
        para_free(d->p[i]);
    free(d->p);
    while (d->nundo > 0)
        undo_free(d->undo[--d->nundo]);
    clear_redo(d);
    free(d);
}

int pos_cmp(Pos a, Pos b)
{
    if (a.p != b.p)
        return a.p < b.p ? -1 : 1;
    return a.o < b.o ? -1 : a.o > b.o;
}

int doc_has_sel(Doc *d)
{
    return pos_cmp(d->caret, d->anchor) != 0;
}

void doc_sel(Doc *d, Pos *a, Pos *b)
{
    if (pos_cmp(d->anchor, d->caret) <= 0) {
        *a = d->anchor;
        *b = d->caret;
    } else {
        *a = d->caret;
        *b = d->anchor;
    }
}

void doc_set_caret(Doc *d, Pos c, int extend)
{
    if (c.p < 0) c.p = 0;
    if (c.p >= d->n) c.p = d->n - 1;
    if (c.o < 0) c.o = 0;
    if (c.o > d->p[c.p]->len) c.o = d->p[c.p]->len;
    d->caret = c;
    if (!extend)
        d->anchor = c;
    d->pend_valid = 0;
    d->undo_break = 1;
}

void doc_break_undo(Doc *d)
{
    d->undo_break = 1;
}

int32_t doc_words(Doc *d)
{
    int32_t i, j, n = 0;
    for (i = 0; i < d->n; i++) {
        int in = 0;
        for (j = 0; j < d->p[i]->len; j++) {
            int w = d->p[i]->t[j] > ' ';
            if (w && !in)
                n++;
            in = w;
        }
    }
    return n;
}

/* Absaetze [p0, p0+n_old) durch neu[0..n_new) ersetzen (Objekte uebernehmen) */
static int splice(Doc *d, int32_t p0, int32_t n_old, Para **neu, int32_t n_new, Para **out_old)
{
    int32_t i;
    if (n_new > n_old && !doc_room(d, n_new - n_old))
        return 0;
    for (i = 0; i < n_old; i++) {
        if (out_old)
            out_old[i] = d->p[p0 + i];
        else
            para_free(d->p[p0 + i]);
    }
    memmove(d->p + p0 + n_new, d->p + p0 + n_old, (d->n - p0 - n_old) * sizeof(Para *));
    for (i = 0; i < n_new; i++)
        d->p[p0 + i] = neu[i];
    d->n += n_new - n_old;
    return 1;
}

/* ---- Undo ---- */
static Undo *cur_undo;      /* gerade offener Schritt (zwischen push und commit) */

static int undo_push(Doc *d, int32_t p0, int32_t n_old, int kind)
{
    Undo *u;
    int32_t i;
    clear_redo(d);
    cur_undo = NULL;
    if (kind != K_EDIT && !d->undo_break && d->nundo > 0) {
        u = d->undo[d->nundo - 1];
        if (u->kind == kind && u->p0 == p0 && u->n_new == 1 && n_old == 1) {
            cur_undo = u;           /* an letzten Schritt anhaengen */
            return 1;
        }
    }
    if (!(u = calloc(1, sizeof(Undo))))
        return 0;
    if (!(u->old = calloc(n_old > 0 ? n_old : 1, sizeof(Para *)))) {
        free(u);
        return 0;
    }
    for (i = 0; i < n_old; i++)
        if (!(u->old[i] = para_dup(d->p[p0 + i]))) {
            u->n_old = i;
            undo_free(u);
            return 0;
        }
    u->p0 = p0;
    u->n_old = n_old;
    u->n_new = n_old;
    u->kind = kind;
    u->c_before = d->caret;
    if (d->nundo == UNDO_MAX) {
        undo_free(d->undo[0]);
        memmove(d->undo, d->undo + 1, (UNDO_MAX - 1) * sizeof(Undo *));
        d->nundo--;
    }
    d->undo[d->nundo++] = u;
    cur_undo = u;
    return 1;
}

static void undo_commit(Doc *d, int32_t n_new, int kind)
{
    if (cur_undo) {
        cur_undo->n_new = n_new;
        cur_undo->c_after = d->caret;
        cur_undo = NULL;
    }
    d->undo_break = kind == K_EDIT;
    d->modified = 1;
}

static void set_chg(Doc *d, int32_t p0, int32_t n_old, int32_t n_new)
{
    d->chg.p0 = p0;
    d->chg.n_old = n_old;
    d->chg.n_new = n_new;
    d->chg.inplace = 0;
}

/* Tausch: Bereich im Dokument <-> Bereich im Schritt */
static int undo_swap(Doc *d, Undo *u, Pos caret)
{
    Para **cur = calloc(u->n_new > 0 ? u->n_new : 1, sizeof(Para *));
    int32_t i, t;
    if (!cur)
        return 0;
    if (!splice(d, u->p0, u->n_new, u->old, u->n_old, cur)) {
        free(cur);
        return 0;
    }
    for (i = 0; i < u->n_old; i++)
        u->old[i]->nl = 0;
    set_chg(d, u->p0, u->n_new, u->n_old);
    free(u->old);
    u->old = cur;
    t = u->n_old;
    u->n_old = u->n_new;
    u->n_new = t;
    d->caret = d->anchor = caret;
    d->pend_valid = 0;
    d->undo_break = 1;
    d->modified = 1;
    return 1;
}

int doc_undo(Doc *d)
{
    Undo *u;
    if (!d->nundo)
        return 0;
    u = d->undo[d->nundo - 1];
    if (!undo_swap(d, u, u->c_before))
        return 0;
    d->nundo--;
    d->redo[d->nredo++] = u;
    return 1;
}

int doc_redo(Doc *d)
{
    Undo *u;
    if (!d->nredo)
        return 0;
    u = d->redo[d->nredo - 1];
    if (!undo_swap(d, u, u->c_after))
        return 0;
    d->nredo--;
    d->undo[d->nundo++] = u;
    return 1;
}

/* ---- Bearbeiten ---- */
uint16_t doc_attr_at_caret(Doc *d)
{
    Para *p = d->p[d->caret.p];
    if (d->pend_valid)
        return d->pend;
    if (d->caret.o > 0)
        return p->a[d->caret.o - 1];
    return p->len ? p->a[0] : 0;
}

int doc_type(Doc *d, wch c)
{
    Para *p;
    uint16_t a;
    if (doc_has_sel(d))
        doc_delete_sel(d);
    a = doc_attr_at_caret(d);
    p = d->p[d->caret.p];
    if (!undo_push(d, d->caret.p, 1, K_TYPE))
        return 0;
    if (!para_ins(p, d->caret.o, &c, &a, 1))
        return 0;
    set_chg(d, d->caret.p, 1, 1);
    d->chg.inplace = 1;
    d->chg.pos = d->caret.o;
    d->chg.delta = 1;
    d->caret.o++;
    d->anchor = d->caret;
    undo_commit(d, 1, K_TYPE);
    if (d->pend_valid) {            /* Tipp-Attribut bleibt fuer weitere Zeichen */
        d->pend_valid = 1;
        d->pend = a;
    }
    return 1;
}

/* zwei Absaetze p, p+1 zusammenfuegen */
static int merge_next(Doc *d, int32_t p)
{
    Para *a = d->p[p], *b = d->p[p + 1], *m;
    if (!(m = para_dup(a)) || !para_ins(m, m->len, b->t, b->a, b->len)) {
        para_free(m);
        return 0;
    }
    if (a->len == 0) {              /* leerer Absatz uebernimmt Format des naechsten */
        m->style = b->style;
        m->align = b->align;
    }
    if (!undo_push(d, p, 2, K_EDIT)) {
        para_free(m);
        return 0;
    }
    splice(d, p, 2, &m, 1, NULL);
    set_chg(d, p, 2, 1);
    return 1;
}

static int del_char(Doc *d, int32_t o)
{
    Para *p = d->p[d->caret.p];
    if (!undo_push(d, d->caret.p, 1, K_DEL))
        return 0;
    para_del(p, o, 1);
    set_chg(d, d->caret.p, 1, 1);
    d->chg.inplace = 1;
    d->chg.pos = o;
    d->chg.delta = -1;
    d->caret.o = o;
    d->anchor = d->caret;
    undo_commit(d, 1, K_DEL);
    return 1;
}

int doc_backspace(Doc *d)
{
    Pos c = d->caret;
    if (doc_has_sel(d))
        return doc_delete_sel(d);
    if (c.o > 0)
        return del_char(d, c.o - 1);
    if (c.p == 0)
        return 0;
    c.p--;
    c.o = d->p[c.p]->len;
    if (!merge_next(d, c.p))
        return 0;
    d->caret = d->anchor = c;
    undo_commit(d, 1, K_EDIT);
    return 1;
}

int doc_delete(Doc *d)
{
    Pos c = d->caret;
    if (doc_has_sel(d))
        return doc_delete_sel(d);
    if (c.o < d->p[c.p]->len)
        return del_char(d, c.o);
    if (c.p >= d->n - 1)
        return 0;
    if (!merge_next(d, c.p))
        return 0;
    d->caret = d->anchor = c;
    undo_commit(d, 1, K_EDIT);
    return 1;
}

int doc_enter(Doc *d)
{
    Para *p, *n[2];
    Pos c;
    if (doc_has_sel(d))
        doc_delete_sel(d);
    c = d->caret;
    p = d->p[c.p];
    n[0] = para_new(p->t, p->a, c.o, p->style);
    n[1] = para_new(p->t + c.o, p->a + c.o, p->len - c.o, p->style);
    if (!n[0] || !n[1] || !undo_push(d, c.p, 1, K_EDIT)) {
        para_free(n[0]);
        para_free(n[1]);
        return 0;
    }
    n[0]->align = n[1]->align = p->align;
    /* nach Ueberschrift/Titel geht es mit Standard weiter (wie Word) */
    if (p->style != ST_NORMAL && p->style != ST_NOSPACING && c.o == p->len) {
        n[1]->style = ST_NORMAL;
        n[1]->align = AL_LEFT;
    }
    if (c.o == 0 && p->len)         /* Enter am Anfang: leerer Absatz davor */
        n[0]->style = p->style;
    splice(d, c.p, 1, n, 2, NULL);
    set_chg(d, c.p, 1, 2);
    d->caret.p = c.p + 1;
    d->caret.o = 0;
    d->anchor = d->caret;
    d->pend_valid = 0;
    undo_commit(d, 2, K_EDIT);
    return 1;
}

int doc_delete_sel(Doc *d)
{
    Pos a, b;
    Para *m;
    if (!doc_has_sel(d))
        return 0;
    doc_sel(d, &a, &b);
    if (!(m = para_new(d->p[a.p]->t, d->p[a.p]->a, a.o, d->p[a.p]->style)))
        return 0;
    m->align = d->p[a.p]->align;
    if (!para_ins(m, a.o, d->p[b.p]->t + b.o, d->p[b.p]->a + b.o, d->p[b.p]->len - b.o) ||
        !undo_push(d, a.p, b.p - a.p + 1, K_EDIT)) {
        para_free(m);
        return 0;
    }
    splice(d, a.p, b.p - a.p + 1, &m, 1, NULL);
    set_chg(d, a.p, b.p - a.p + 1, 1);
    d->caret = d->anchor = a;
    undo_commit(d, 1, K_EDIT);
    return 1;
}

int doc_insert_frag(Doc *d, const Frag *f)
{
    Para *cur, **neu;
    Pos c;
    int32_t i, n;
    if (!f || f->n <= 0)
        return 0;
    if (doc_has_sel(d))
        doc_delete_sel(d);
    c = d->caret;
    cur = d->p[c.p];
    n = f->n;
    if (!(neu = calloc(n, sizeof(Para *))))
        return 0;
    /* erster: Kopf des aktuellen + erster Teil */
    neu[0] = para_new(cur->t, cur->a, c.o, cur->style);
    if (neu[0]) {
        neu[0]->align = cur->align;
        para_ins(neu[0], c.o, f->p[0]->t, f->p[0]->a, f->p[0]->len);
    }
    for (i = 1; i < n; i++)
        neu[i] = para_dup(f->p[i]);
    /* Rest des aktuellen an den letzten anhaengen */
    for (i = 0; i < n; i++)
        if (!neu[i])
            goto fail;
    c.p += n - 1;
    c.o = neu[n - 1]->len;
    if (!para_ins(neu[n - 1], neu[n - 1]->len, cur->t + d->caret.o, cur->a + d->caret.o,
                  cur->len - d->caret.o))
        goto fail;
    if (!undo_push(d, d->caret.p, 1, K_EDIT))
        goto fail;
    splice(d, d->caret.p, 1, neu, n, NULL);
    set_chg(d, d->caret.p, 1, n);
    free(neu);
    d->caret = d->anchor = c;
    d->pend_valid = 0;
    undo_commit(d, n, K_EDIT);
    return 1;
fail:
    for (i = 0; i < n; i++)
        para_free(neu[i]);
    free(neu);
    return 0;
}

/* Schritt fuer Absaetze a.p..b.p, die an Ort und Stelle geaendert werden */
static int para_range_begin(Doc *d, Pos *a, Pos *b)
{
    doc_sel(d, a, b);
    return undo_push(d, a->p, b->p - a->p + 1, K_EDIT);
}

static void para_range_end(Doc *d, Pos a, Pos b)
{
    int32_t i;
    for (i = a.p; i <= b.p; i++)
        d->p[i]->nl = 0;
    set_chg(d, a.p, b.p - a.p + 1, b.p - a.p + 1);
    undo_commit(d, b.p - a.p + 1, K_EDIT);
}

int doc_toggle_attr(Doc *d, uint16_t flag)
{
    Pos a, b;
    int32_t i, j, all = 1;
    if (!doc_has_sel(d)) {
        d->pend = doc_attr_at_caret(d) ^ flag;
        d->pend_valid = 1;
        return 0;                   /* nichts neu zu zeichnen */
    }
    doc_sel(d, &a, &b);
    for (i = a.p; i <= b.p && all; i++)
        for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : d->p[i]->len); j++)
            if (!(d->p[i]->a[j] & flag)) {
                all = 0;
                break;
            }
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++)
        for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : d->p[i]->len); j++)
            d->p[i]->a[j] = all ? d->p[i]->a[j] & ~flag : d->p[i]->a[j] | flag;
    para_range_end(d, a, b);
    return 1;
}

int doc_set_style(Doc *d, int style)
{
    Pos a, b;
    int32_t i;
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++)
        d->p[i]->style = style;
    para_range_end(d, a, b);
    return 1;
}

int doc_set_align(Doc *d, int align)
{
    Pos a, b;
    int32_t i;
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++)
        d->p[i]->align = align;
    para_range_end(d, a, b);
    return 1;
}

/* ================= Ausschnitte / Text ================= */
void frag_free(Frag *f)
{
    int32_t i;
    if (!f)
        return;
    for (i = 0; i < f->n; i++)
        para_free(f->p[i]);
    free(f->p);
    free(f);
}

Frag *frag_copy(Doc *d, Pos a, Pos b)
{
    Frag *f = calloc(1, sizeof(Frag));
    int32_t i;
    if (!f)
        return NULL;
    if (pos_cmp(a, b) > 0) {
        Pos t = a;
        a = b;
        b = t;
    }
    f->n = b.p - a.p + 1;
    if (!(f->p = calloc(f->n, sizeof(Para *)))) {
        free(f);
        return NULL;
    }
    for (i = 0; i < f->n; i++) {
        Para *s = d->p[a.p + i];
        int32_t o0 = i == 0 ? a.o : 0, o1 = i == f->n - 1 ? b.o : s->len;
        if (!(f->p[i] = para_new(s->t + o0, s->a + o0, o1 - o0, s->style))) {
            frag_free(f);
            return NULL;
        }
        f->p[i]->align = s->align;
    }
    return f;
}

Frag *doc_all(Doc *d)
{
    Pos a = { 0, 0 }, b;
    b.p = d->n - 1;
    b.o = d->p[b.p]->len;
    return frag_copy(d, a, b);
}

static int is_utf8(const uint8_t *s, int32_t n)
{
    int32_t i = 0;
    int multi = 0;
    while (i < n) {
        uint8_t c = s[i];
        int k;
        if (c < 0x80) { i++; continue; }
        if ((c & 0xE0) == 0xC0 && c >= 0xC2) k = 1;
        else if ((c & 0xF0) == 0xE0) k = 2;
        else if ((c & 0xF8) == 0xF0 && c <= 0xF4) k = 3;
        else return 0;
        if (i + k >= n)
            return 0;               /* unvollstaendige Folge am Ende */
        for (i++; k > 0; k--, i++)
            if (i >= n || (s[i] & 0xC0) != 0x80)
                return 0;
        multi = 1;
    }
    return multi;
}

/* naechstes Zeichen dekodieren */
static wch dec(const uint8_t *s, int32_t n, int32_t *i, int utf8)
{
    uint32_t c = s[(*i)++];
    if (!utf8 || c < 0x80)
        return c;
    if ((c & 0xE0) == 0xC0 && *i < n) {
        c = ((c & 0x1F) << 6) | (s[(*i)++] & 0x3F);
    } else if ((c & 0xF0) == 0xE0 && *i + 1 < n) {
        c = ((c & 0x0F) << 12) | ((s[*i] & 0x3F) << 6) | (s[*i + 1] & 0x3F);
        *i += 2;
    } else if ((c & 0xF8) == 0xF0 && *i + 2 < n) {
        *i += 3;
        c = 0xFFFD;                 /* ausserhalb BMP: Ersatzzeichen */
    }
    return (wch)c;
}

Frag *frag_from_bytes(const uint8_t *s, int32_t len, int enc, int *enc_out)
{
    Frag *f = calloc(1, sizeof(Frag));
    int32_t i = 0, cap = 16, lines = 0;
    wch *buf;
    int utf8;
    if (!f)
        return NULL;
    if (len >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) {
        i = 3;                      /* BOM */
        enc = ENC_UTF8;
    }
    utf8 = enc == ENC_UTF8 || (enc == ENC_AUTO && is_utf8(s + i, len - i));
    if (enc_out)
        *enc_out = utf8 ? ENC_UTF8 : ENC_LATIN1;
    f->p = malloc(cap * sizeof(Para *));
    buf = malloc((len + 1) * sizeof(wch));
    if (!f->p || !buf) {
        free(buf);
        frag_free(f);
        return NULL;
    }
    for (;;) {
        int32_t n = 0;
        Para *p;
        while (i < len && s[i] != '\n') {
            wch c = dec(s, len, &i, utf8);
            if (c == '\r')
                continue;
            if (c == '\t')
                c = ' ';            /* Tabs: M2 */
            if (c >= 32 || c == 0)
                buf[n++] = c ? c : ' ';
        }
        if (lines == cap) {
            Para **np = realloc(f->p, (cap *= 2) * sizeof(Para *));
            if (!np)
                break;
            f->p = np;
        }
        if (!(p = para_new(buf, NULL, n, ST_NORMAL)))
            break;
        f->p[lines++] = p;
        f->n = lines;
        if (i >= len)
            break;
        i++;                        /* '\n' */
    }
    free(buf);
    if (!f->n) {
        frag_free(f);
        return NULL;
    }
    return f;
}

uint8_t *frag_to_bytes(const Frag *f, int enc, int32_t *len)
{
    int32_t i, j, n = 0;
    uint8_t *o, *q;
    for (i = 0; i < f->n; i++)
        n += f->p[i]->len * 3 + 1;
    if (!(o = malloc(n + 1)))
        return NULL;
    q = o;
    for (i = 0; i < f->n; i++) {
        Para *p = f->p[i];
        for (j = 0; j < p->len; j++) {
            wch c = p->t[j];
            if (enc == ENC_UTF8 && c >= 0x80) {
                if (c < 0x800) {
                    *q++ = 0xC0 | (c >> 6);
                } else {
                    *q++ = 0xE0 | (c >> 12);
                    *q++ = 0x80 | ((c >> 6) & 0x3F);
                }
                *q++ = 0x80 | (c & 0x3F);
            } else
                *q++ = c < 256 ? (uint8_t)c : '?';
        }
        if (i < f->n - 1)
            *q++ = '\n';
    }
    *q = 0;
    *len = q - o;
    return o;
}

void doc_replace_all(Doc *d, Frag *f)
{
    int32_t i;
    for (i = 0; i < d->n; i++)
        para_free(d->p[i]);
    free(d->p);
    d->p = f->p;
    d->n = d->cap = f->n;
    f->p = NULL;
    f->n = 0;
    while (d->nundo > 0)
        undo_free(d->undo[--d->nundo]);
    clear_redo(d);
    d->caret.p = d->caret.o = 0;
    d->anchor = d->caret;
    d->pend_valid = 0;
    d->undo_break = 1;
    d->modified = 0;
    set_chg(d, 0, 0, d->n);
}
