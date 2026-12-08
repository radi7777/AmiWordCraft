/*
 * doc.c - Dokumentmodell, Bearbeiten, Rueckgaengig, Text-Import/-Export
 * Portabel (nur libc), damit es auf dem Mac getestet werden kann.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "doc.h"

/* ================= Formattabelle ================= */
enum { FO_SETFLAG, FO_CLRFLAG, FO_SIZE, FO_GROW, FO_COLOR, FO_FACE, FO_HILITE, FO_LINK, FO_SETFX, FO_CLRFX, FO_REV };
static uint16_t fmt_apply(uint16_t id, int op, uint32_t arg, int style_pt);
static uint16_t rev_attr(uint16_t a, int kind);
#define FMT_MAX 4096
static Fmt fmt_tab[FMT_MAX];
static int fmt_n = 1;               /* 0 = Standard */

const Fmt *fmt_get(uint16_t id)
{
    return &fmt_tab[id < fmt_n ? id : 0];
}

uint16_t fmt_id(const Fmt *f)
{
    int i;
    for (i = 0; i < fmt_n; i++)
        if (fmt_tab[i].flags == f->flags && fmt_tab[i].size == f->size && fmt_tab[i].color == f->color &&
            fmt_tab[i].face == f->face && fmt_tab[i].hilite == f->hilite && fmt_tab[i].link == f->link &&
            fmt_tab[i].fx == f->fx && fmt_tab[i].rev == f->rev && fmt_tab[i].rau == f->rau)
            return i;
    if (fmt_n == FMT_MAX)
        return 0;
    fmt_tab[fmt_n] = *f;
    return fmt_n++;
}

const char *const hl_name[HL_NUM] = { "none", "yellow", "green", "cyan", "magenta", "blue", "red",
    "darkBlue", "darkCyan", "darkGreen", "darkMagenta", "darkRed", "darkYellow", "darkGray", "lightGray", "black" };
const uint32_t hl_rgb[HL_NUM] = { 0, 0xFFFF00, 0x00FF00, 0x00FFFF, 0xFF00FF, 0x0000FF, 0xFF0000,
    0x000080, 0x008080, 0x008000, 0x800080, 0x800000, 0x808000, 0x808080, 0xC0C0C0, 0x000000 };

/* ---------- Bilder ---------- */
static Img img_tab[IMG_MAX];

const char *img_kind(const uint8_t *d, int32_t len)
{
    if (len >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') return "png";
    if (len >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) return "jpeg";
    if (len >= 6 && d[0] == 'G' && d[1] == 'I' && d[2] == 'F' && d[3] == '8') return "gif";
    if (len >= 26 && d[0] == 'B' && d[1] == 'M') return "bmp";
    return NULL;
}

int doc_img_add(uint8_t *data, int32_t len, int32_t w, int32_t h)
{
    const char *k = data ? img_kind(data, len) : NULL;
    int i;
    if (!k || w <= 0 || h <= 0) {
        free(data);
        return -1;
    }
    for (i = 0; i < IMG_MAX; i++)       /* gleiche Daten: wiederverwenden (Kopieren, Rueckgaengig) */
        if (img_tab[i].data && img_tab[i].len == len && img_tab[i].w == w && img_tab[i].h == h &&
            !memcmp(img_tab[i].data, data, len)) {
            free(data);
            return i;
        }
    for (i = 0; i < IMG_MAX && img_tab[i].data; i++)
        ;
    if (i == IMG_MAX) {
        free(data);
        return -1;
    }
    img_tab[i].data = data;
    img_tab[i].len = len;
    strcpy(img_tab[i].ext, k);
    img_tab[i].w = w > 32000 ? 32000 : w;
    img_tab[i].h = h > 32000 ? 32000 : h;
    return i;
}

Img *doc_img(int id)
{
    return id >= 0 && id < IMG_MAX && img_tab[id].data ? &img_tab[id] : NULL;
}

void doc_img_free_all(void)
{
    int i;
    for (i = 0; i < IMG_MAX; i++) {
        free(img_tab[i].data);
        img_tab[i].data = NULL;
    }
}

static char face_tab[FACE_MAX][48];
static int face_n = 1;

static int ieq_ascii(const char *a, const char *b)
{
    while (*a && *b) {
        int x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

int doc_face_id(const char *name)
{
    int i;
    if (!name || !name[0])
        return 0;
    for (i = 1; i < face_n; i++)
        if (ieq_ascii(face_tab[i], name))
            return i;
    if (face_n == FACE_MAX)
        return 0;
    strncpy(face_tab[face_n], name, sizeof(face_tab[0]) - 1);
    return face_n++;
}

const char *doc_face_name(int id)
{
    return id > 0 && id < face_n ? face_tab[id] : NULL;
}

/* Hyperlink-Adressen: wie die Schriftnamen einmal vergeben */
static char *link_tab[LINK_MAX];
static int link_n = 1;

int doc_link_id(const char *url)
{
    int i;
    if (!url || !url[0])
        return 0;
    for (i = 1; i < link_n; i++)
        if (!strcmp(link_tab[i], url))
            return i;
    if (link_n == LINK_MAX || !(link_tab[link_n] = malloc(strlen(url) + 1)))
        return 0;
    strcpy(link_tab[link_n], url);
    return link_n++;
}

const char *doc_link_url(int id)
{
    return id > 0 && id < link_n ? link_tab[id] : NULL;
}

/* ---------- Fussnoten ---------- */
static char *fn_tab[FN_MAX];
static int fn_n = 1;

int doc_fn_new(const char *s)
{
    if (fn_n == FN_MAX || !(fn_tab[fn_n] = malloc(strlen(s ? s : "") + 1)))
        return 0;
    strcpy(fn_tab[fn_n], s ? s : "");
    return fn_n++;
}

const char *doc_fn_text(int id) { return id > 0 && id < fn_n && fn_tab[id] ? fn_tab[id] : ""; }
int doc_fn_count(void) { return fn_n - 1; }

static char *cm_tab[CM_MAX], *cm_au[CM_MAX];
static int cm_n = 1;

static char *dupz(const char *s)
{
    char *n = malloc(strlen(s ? s : "") + 1);
    if (n)
        strcpy(n, s ? s : "");
    return n;
}

int doc_cm_new(const char *s, const char *au)
{
    if (cm_n == CM_MAX || !(cm_tab[cm_n] = dupz(s)))
        return 0;
    cm_au[cm_n] = dupz(au);
    return cm_n++;
}

const char *doc_cm_text(int id) { return id > 0 && id < cm_n && cm_tab[id] ? cm_tab[id] : ""; }
const char *doc_cm_author(int id) { return id > 0 && id < cm_n && cm_au[id] ? cm_au[id] : ""; }
int doc_cm_count(void) { return cm_n - 1; }

static char *bm_tab[BM_MAX];
static int bm_n = 1;
int doc_bm_new(const char *s)
{
    if (!s || !*s || bm_n == BM_MAX || !(bm_tab[bm_n] = dupz(s)))
        return 0;
    return bm_n++;
}
const char *doc_bm_name(int id) { return id > 0 && id < bm_n && bm_tab[id] ? bm_tab[id] : ""; }

void doc_cm_set(int id, const char *s)
{
    char *n;
    if (id <= 0 || id >= cm_n || !(n = dupz(s)))
        return;
    free(cm_tab[id]);
    cm_tab[id] = n;
}

void doc_fn_set(int id, const char *s)
{
    char *n;
    if (id <= 0 || id >= fn_n || !(n = malloc(strlen(s ? s : "") + 1)))
        return;
    strcpy(n, s ? s : "");
    free(fn_tab[id]);
    fn_tab[id] = n;
}

/* ================= Absatz ================= */
void para_copy_fmt(Para *dst, const Para *src)
{
    dst->align = src->align;
    dst->list = src->list;
    dst->level = src->level;
    dst->lind = src->lind;
    dst->rind = src->rind;
    dst->find = src->find;
    dst->sb = src->sb;
    dst->sa = src->sa;
    dst->lsp = src->lsp;
    dst->tbl = src->tbl;
    dst->row = src->row;
    dst->col = src->col;
    dst->cx = src->cx;
    dst->cw = src->cw;
    dst->toc = src->toc;
    dst->bdr = src->bdr;
    dst->shd = src->shd;
    dst->keep = src->keep;
}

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
    p->sb = p->sa = -1;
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
    if (p) {
        para_copy_fmt(p, s);
        p->pbb = s->pbb;
    }
    return p;
}

void para_free(Para *p)
{
    if (!p)
        return;
    free(p->t);
    free(p->a);
    free(p->ls);
    free(p->ly);
    free(p->lh);
    free(p->la);
    free(p->lhy);
    free(p->sp);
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
    d->pagenum = 1;
    d->pg_w = 11906;
    d->pg_h = 16838;
    d->m_t = d->m_b = d->m_l = d->m_r = 1440;     /* "Normal" wie Upstream: 2,54 cm */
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
    free(d->hf[0]);
    free(d->hf[1]);
    free(d->prop[0]);
    free(d->prop[1]);
    free(d->wmark);
    free(d);
}

void doc_set_wmark(Doc *d, const char *s)
{
    char *n = NULL;
    if (s && *s && (n = malloc(strlen(s) + 1)))
        strcpy(n, s);
    free(d->wmark);
    d->wmark = n;
}

void doc_set_prop(Doc *d, int which, const char *s)
{
    char *n = NULL;
    if (s && *s && (n = malloc(strlen(s) + 1)))
        strcpy(n, s);
    free(d->prop[which]);
    d->prop[which] = n;
}

void doc_set_hf(Doc *d, int which, const char *s)
{
    char *n = NULL;
    const char *q = s;
    while (q && (*q == '\t' || *q == ' '))   /* nur Tabs/Leerzeichen: leer */
        q++;
    if (q && *q && (n = malloc(strlen(s) + 1)))
        strcpy(n, s);
    free(d->hf[which]);
    d->hf[which] = n;
}

/* Spalte col (0 links, 1 Mitte, 2 rechts) einer Kopf-/Fusszeile; Laenge */
int hf_col(const char *s, int col, char *out, int max)
{
    int n = 0;
    out[0] = 0;
    if (!s)
        return 0;
    while (col > 0 && *s)
        if (*s++ == '\t')
            col--;
    if (col > 0)
        return 0;
    while (*s && *s != '\t' && n < max - 1)
        out[n++] = *s++;
    out[n] = 0;
    return n;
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
            int w = d->p[i]->t[j] > ' ' && !IS_IMG(d->p[i]->t[j]);
            if (IS_MARK(d->p[i]->t[j]) || fmt_get(d->p[i]->a[j])->rev == REV_DEL)  /* Verweis trennt kein Wort */
                continue;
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

/* Absaetze at..at+ndel-1 durch Kopien von f ersetzen (ein Undo-Schritt);
   Schreibmarke an den Anfang des ersten neuen Absatzes */
int doc_replace_paras(Doc *d, int32_t at, int32_t ndel, const Frag *f)
{
    Para **neu;
    int32_t i;
    if (!f || f->n <= 0 || at < 0 || at + ndel > d->n)
        return 0;
    if (!(neu = calloc(f->n, sizeof(Para *))))
        return 0;
    for (i = 0; i < f->n; i++)
        if (!(neu[i] = para_dup(f->p[i]))) {
            while (i--) para_free(neu[i]);
            free(neu);
            return 0;
        }
    if (!undo_push(d, at, ndel, K_EDIT) || !splice(d, at, ndel, neu, f->n, NULL)) {
        for (i = 0; i < f->n; i++) para_free(neu[i]);
        free(neu);
        return 0;
    }
    free(neu);
    set_chg(d, at, ndel, f->n);
    d->caret.p = at;
    d->caret.o = 0;
    d->anchor = d->caret;
    d->pend_valid = 0;
    undo_commit(d, f->n, K_EDIT);
    return 1;
}

/* ---------- Absaetze sortieren (Start > Sortieren) ---------- */
static wch fold(wch c)
{
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) c += 32;
    if (c >= 0xE0 && c <= 0xE5) return 'a';
    if (c == 0xE7) return 'c';
    if (c >= 0xE8 && c <= 0xEB) return 'e';
    if (c >= 0xEC && c <= 0xEF) return 'i';
    if (c == 0xF1) return 'n';
    if ((c >= 0xF2 && c <= 0xF6) || c == 0xF8) return 'o';
    if (c >= 0xF9 && c <= 0xFC) return 'u';
    if (c == 0xFD || c == 0xFF) return 'y';
    if (c == 0xDF) return 's';
    return c;
}

int doc_para_cmp(const Para *x, const Para *y)
{
    int32_t i, n = x->len < y->len ? x->len : y->len;
    for (i = 0; i < n; i++) {
        wch a = fold(x->t[i]), b = fold(y->t[i]);
        if (a != b)
            return a < b ? -1 : 1;
    }
    if (x->len != y->len)
        return x->len < y->len ? -1 : 1;
    for (i = 0; i < n; i++)
        if (x->t[i] != y->t[i])
            return x->t[i] < y->t[i] ? -1 : 1;
    return 0;
}

static int sort_desc;
static int sort_cmp(const void *a, const void *b)
{
    int r = doc_para_cmp(*(Para *const *)a, *(Para *const *)b);
    return sort_desc ? -r : r;
}

/* markierte Absaetze (ohne Markierung: alle) alphabetisch; Tabellen bleiben, wie sie sind */
int doc_sort_paras(Doc *d, int desc)
{
    Pos a, b;
    int32_t i, n;
    Frag f;
    int ok;
    if (doc_has_sel(d)) {
        doc_sel(d, &a, &b);
        if (b.o == 0 && b.p > a.p)      /* Markierung endet am Absatzanfang */
            b.p--;
    } else {
        a.p = 0;
        b.p = d->n - 1;
    }
    n = b.p - a.p + 1;
    if (n < 2)
        return 0;
    for (i = a.p; i <= b.p; i++)
        if (d->p[i]->tbl)
            return 0;
    if (!(f.p = malloc(n * sizeof(Para *))))
        return 0;
    memcpy(f.p, d->p + a.p, n * sizeof(Para *));
    f.n = n;
    sort_desc = desc;
    qsort(f.p, n, sizeof(Para *), sort_cmp);
    ok = doc_replace_paras(d, a.p, n, &f);
    free(f.p);
    if (ok) {
        d->anchor.p = a.p;
        d->anchor.o = 0;
        d->caret.p = a.p + n - 1;
        d->caret.o = d->p[d->caret.p]->len;
    }
    return ok;
}

void doc_undo_squash(Doc *d)
{
    if (d->nundo >= 2) {
        Undo *a = d->undo[d->nundo - 2], *b = d->undo[d->nundo - 1];
        if (a->p0 == b->p0 && a->n_new == b->n_old && b->n_new == b->n_old) {
            a->c_after = b->c_after;
            undo_free(b);
            d->nundo--;
        }
    }
}

/* zusammenhaengende Verzeichnisabsaetze: um near, sonst das erste im Dokument */
int doc_toc_block(Doc *d, int32_t near, int32_t *t0, int32_t *t1)
{
    int32_t i = near >= 0 && near < d->n && d->p[near]->toc ? near : -1;
    if (i < 0)
        for (i = 0; i < d->n && !d->p[i]->toc; i++)
            ;
    if (i >= d->n)
        return 0;
    *t0 = *t1 = i;
    while (*t0 > 0 && d->p[*t0 - 1]->toc) (*t0)--;
    while (*t1 + 1 < d->n && d->p[*t1 + 1]->toc) (*t1)++;
    return 1;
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
    if (!d->pend_valid && fmt_get(a)->link &&
        (d->caret.o >= p->len || fmt_get(p->a[d->caret.o])->link != fmt_get(a)->link))
        a = fmt_apply(a, FO_LINK, 0, 0);     /* wie Word: hinter einem Link endet er */
    if (!undo_push(d, d->caret.p, 1, K_TYPE))
        return 0;
    {
        uint16_t ra = rev_attr(a, d->track ? REV_INS : REV_NONE);
        if (!para_ins(p, d->caret.o, &c, &ra, 1))
            return 0;
    }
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
/* ---------- Aenderungsverfolgung ---------- */
static char *rv_auth[REV_AUTH_MAX];
static int rv_n = 1;
const char *doc_rev_user = "AmiWordCraft";

int doc_rev_author_id(const char *s)
{
    int i;
    if (!s || !*s)
        s = "AmiWordCraft";
    for (i = 1; i < rv_n; i++)
        if (!strcmp(rv_auth[i], s))
            return i;
    if (rv_n == REV_AUTH_MAX || !(rv_auth[rv_n] = malloc(strlen(s) + 1)))
        return 0;
    strcpy(rv_auth[rv_n], s);
    return rv_n++;
}
const char *doc_rev_author(int id) { return id > 0 && id < rv_n ? rv_auth[id] : "AmiWordCraft"; }

static uint16_t rev_attr(uint16_t a, int kind)
{
    if (kind == REV_NONE)
        return fmt_get(a)->rev ? fmt_apply(a, FO_REV, 0, 0) : a;
    return fmt_apply(a, FO_REV, kind | (doc_rev_author_id(doc_rev_user) << 8), 0);
}
static void rev_mark(Para *p, int32_t s, int32_t e, int kind)
{
    for (; s < e && s < p->len; s++)
        p->a[s] = rev_attr(p->a[s], kind);
}

/* nachverfolgt loeschen: eigene Einfuegung wirklich, sonst als geloescht markieren.
   back: Schreibmarke davor (Ruecktaste), sonst dahinter */
static int del_char(Doc *d, int32_t o);
static int track_del(Doc *d, int32_t o, int back)
{
    Para *p = d->p[d->caret.p];
    int r = fmt_get(p->a[o])->rev;
    if (r == REV_INS)
        return del_char(d, o);
    if (r != REV_DEL) {
        if (!undo_push(d, d->caret.p, 1, K_DEL))
            return 0;
        p->a[o] = rev_attr(p->a[o], REV_DEL);
        set_chg(d, d->caret.p, 1, 1);
        d->caret.o = back ? o : o + 1;
        d->anchor = d->caret;
        undo_commit(d, 1, K_DEL);
        return 1;
    }
    d->caret.o = back ? o : o + 1;
    d->anchor = d->caret;
    return 1;
}

/* Markierung nachverfolgt loeschen; Absaetze bleiben, Schreibmarke ans Ende */
static int track_del_sel(Doc *d)
{
    Pos a, b;
    int32_t i, o;
    doc_sel(d, &a, &b);
    if (!undo_push(d, a.p, b.p - a.p + 1, K_EDIT))
        return 0;
    for (i = b.p; i >= a.p; i--) {
        Para *p = d->p[i];
        int32_t s = i == a.p ? a.o : 0, e = i == b.p ? b.o : p->len;
        for (o = e - 1; o >= s; o--) {
            int r = fmt_get(p->a[o])->rev;
            if (r == REV_INS) {
                para_del(p, o, 1);
                if (i == b.p)
                    b.o--;
            } else if (r != REV_DEL)
                p->a[o] = rev_attr(p->a[o], REV_DEL);
        }
        p->nl = 0;
    }
    set_chg(d, a.p, b.p - a.p + 1, b.p - a.p + 1);
    d->caret = d->anchor = b;
    undo_commit(d, b.p - a.p + 1, K_EDIT);
    return 1;
}

int doc_rev_count(const Doc *d)
{
    int32_t i, j, n = 0;
    for (i = 0; i < d->n; i++)
        for (j = 0; j < d->p[i]->len; j++)
            if (fmt_get(d->p[i]->a[j])->rev && (j == 0 || fmt_get(d->p[i]->a[j - 1])->rev != fmt_get(d->p[i]->a[j])->rev))
                n++;
    return n;
}

/* Bereich: Auswahl, sonst die Aenderung an der Schreibmarke, all: ganzes Dokument */
int doc_rev_resolve(Doc *d, int all, int accept)
{
    Pos a, b;
    int32_t i, o, n = 0;
    if (all) {
        a.p = 0; a.o = 0;
        b.p = d->n - 1; b.o = d->p[b.p]->len;
    } else if (doc_has_sel(d))
        doc_sel(d, &a, &b);
    else {                              /* zusammenhaengende Aenderung um die Schreibmarke */
        Para *p = d->p[d->caret.p];
        int32_t s = d->caret.o, e = d->caret.o;
        int r = 0;
        if (s < p->len && fmt_get(p->a[s])->rev)
            r = fmt_get(p->a[s])->rev;
        else if (s > 0 && fmt_get(p->a[s - 1])->rev)
            r = fmt_get(p->a[--s])->rev, e = s;
        if (!r)
            return 0;
        while (s > 0 && fmt_get(p->a[s - 1])->rev == r)
            s--;
        while (e < p->len && fmt_get(p->a[e])->rev == r)
            e++;
        a.p = b.p = d->caret.p;
        a.o = s;
        b.o = e;
    }
    for (i = a.p; i <= b.p && !n; i++)  /* gibt es ueberhaupt etwas? */
        for (o = i == a.p ? a.o : 0; o < (i == b.p ? b.o : d->p[i]->len); o++)
            if (fmt_get(d->p[i]->a[o])->rev) {
                n = 1;
                break;
            }
    if (!n || !undo_push(d, a.p, b.p - a.p + 1, K_EDIT))
        return 0;
    n = 0;
    for (i = b.p; i >= a.p; i--) {
        Para *p = d->p[i];
        int32_t s = i == a.p ? a.o : 0, e = i == b.p ? b.o : p->len;
        for (o = e - 1; o >= s; o--) {
            int r = fmt_get(p->a[o])->rev;
            if (!r)
                continue;
            n++;
            if ((r == REV_INS) == (accept != 0))
                p->a[o] = rev_attr(p->a[o], REV_NONE);
            else {
                para_del(p, o, 1);
                if (i == b.p)
                    b.o--;
                if (i == d->caret.p && o < d->caret.o)
                    d->caret.o--;
            }
        }
        p->nl = 0;
    }
    set_chg(d, a.p, b.p - a.p + 1, b.p - a.p + 1);
    d->caret = d->anchor = all ? d->caret : a;
    if (d->caret.p >= d->n) d->caret.p = d->anchor.p = d->n - 1;
    if (d->caret.o > d->p[d->caret.p]->len) d->caret.o = d->anchor.o = d->p[d->caret.p]->len;
    undo_commit(d, b.p - a.p + 1, K_EDIT);
    return n > 0;
}

/* naechste (dir > 0) bzw. vorige Aenderung markieren */
int doc_rev_next(Doc *d, int dir)
{
    int32_t i = d->caret.p, o = d->caret.o, k;
    Pos a, b;
    if (doc_has_sel(d)) {
        doc_sel(d, &a, &b);
        if (dir > 0) i = b.p, o = b.o; else i = a.p, o = a.o;
    }
    for (k = 0; k < 2 * (d->n + 1); k++) {
        Para *p = d->p[i];
        if (dir > 0) {
            for (; o < p->len; o++)
                if (fmt_get(p->a[o])->rev && (o == 0 || fmt_get(p->a[o - 1])->rev != fmt_get(p->a[o])->rev ||
                                              (i == d->caret.p && o == d->caret.o && !doc_has_sel(d))))
                    goto found;
            i = i + 1 < d->n ? i + 1 : 0;
            o = 0;
        } else {
            for (o--; o >= 0; o--)
                if (fmt_get(p->a[o])->rev && (o == 0 || fmt_get(p->a[o - 1])->rev != fmt_get(p->a[o])->rev))
                    goto found;
            i = i > 0 ? i - 1 : d->n - 1;
            o = d->p[i]->len;
        }
    }
    return 0;
found:
    {
        Para *p = d->p[i];
        int r = fmt_get(p->a[o])->rev;
        int32_t e = o;
        while (e < p->len && fmt_get(p->a[e])->rev == r)
            e++;
        d->anchor.p = d->caret.p = i;
        d->anchor.o = o;
        d->caret.o = e;
    }
    return 1;
}

static int merge_next(Doc *d, int32_t p)
{
    Para *a = d->p[p], *b = d->p[p + 1], *m;
    if (!same_cell(a, b))               /* nie ueber Zellgrenzen */
        return 0;
    if (!(m = para_dup(a)) || !para_ins(m, m->len, b->t, b->a, b->len)) {
        para_free(m);
        return 0;
    }
    if (a->len == 0) {              /* leerer Absatz uebernimmt Format des naechsten */
        m->style = b->style;
        para_copy_fmt(m, b);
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
    if (d->track) {                     /* Absatzmarken werden nicht nachverfolgt: nur weiter */
        if (c.o > 0)
            return track_del(d, c.o - 1, 1);
        if (c.p == 0)
            return 0;
        d->caret.p--;
        d->caret.o = d->p[d->caret.p]->len;
        d->anchor = d->caret;
        return 1;
    }
    if (c.o > 0)
        return del_char(d, c.o - 1);
    if (d->p[c.p]->list)                /* wie Word: erst die Aufzaehlung entfernen */
        return doc_set_list(d, d->p[c.p]->list);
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
    if (d->track) {
        if (c.o < d->p[c.p]->len)
            return track_del(d, c.o, 0);
        if (c.p >= d->n - 1)
            return 0;
        d->caret.p++;
        d->caret.o = 0;
        d->anchor = d->caret;
        return 1;
    }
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
    if (p->list && p->len == 0)         /* leerer Listenpunkt: Liste beenden */
        return doc_set_list(d, p->list);
    n[0] = para_new(p->t, p->a, c.o, p->style);
    n[1] = para_new(p->t + c.o, p->a + c.o, p->len - c.o, p->style);
    if (!n[0] || !n[1] || !undo_push(d, c.p, 1, K_EDIT)) {
        para_free(n[0]);
        para_free(n[1]);
        return 0;
    }
    para_copy_fmt(n[0], p);
    para_copy_fmt(n[1], p);
    n[0]->pbb = p->pbb;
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
    int32_t i;
    if (!doc_has_sel(d))
        return 0;
    if (d->track)
        return track_del_sel(d);
    doc_sel(d, &a, &b);
    for (i = a.p; i < b.p; i++)
        if (!same_cell(d->p[i], d->p[i + 1]))
            break;
    if (i < b.p) {                      /* ueber Zellgrenzen: nur Text loeschen, Absaetze bleiben */
        if (!undo_push(d, a.p, b.p - a.p + 1, K_EDIT))
            return 0;
        for (i = a.p; i <= b.p; i++) {
            Para *p = d->p[i];
            int32_t s = i == a.p ? a.o : 0, e = i == b.p ? b.o : p->len;
            para_del(p, s, e - s);
        }
        set_chg(d, a.p, b.p - a.p + 1, b.p - a.p + 1);
        d->caret = d->anchor = a;
        undo_commit(d, b.p - a.p + 1, K_EDIT);
        return 1;
    }
    if (!(m = para_new(d->p[a.p]->t, d->p[a.p]->a, a.o, d->p[a.p]->style)))
        return 0;
    para_copy_fmt(m, d->p[a.p]);
    m->pbb = d->p[a.p]->pbb;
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

/* Treffer m[0..n) (je qlen Zeichen, aufsteigend, ohne Ueberlappung) durch
 * r[0..rlen) ersetzen - ein Undo-Schritt. Der neue Text uebernimmt das
 * Format des ersten ersetzten Zeichens. Cursor hinter den letzten Treffer. */
int doc_replace_matches(Doc *d, const Pos *m, int32_t n, int32_t qlen, const wch *r, int32_t rlen)
{
    int32_t p0, p1, k, i, done = 0;
    uint16_t *at;
    if (n <= 0 || qlen <= 0)
        return 0;
    p0 = m[0].p;
    p1 = m[n - 1].p;
    if (p0 < 0 || p1 >= d->n || p1 < p0)
        return 0;
    if (!(at = malloc((rlen > 0 ? rlen : 1) * sizeof(uint16_t))))
        return 0;
    if (!undo_push(d, p0, p1 - p0 + 1, K_EDIT)) {
        free(at);
        return 0;
    }
    for (k = n - 1; k >= 0; k--) {
        Para *p = d->p[m[k].p];
        int32_t o = m[k].o;
        if (m[k].p < p0 || m[k].p > p1 || o < 0 || o + qlen > p->len)
            continue;
        for (i = 0; i < rlen; i++)
            at[i] = rev_attr(p->a[o], d->track ? REV_INS : REV_NONE);
        if (d->track) {                 /* alt als geloescht stehen lassen, neu dahinter */
            rev_mark(p, o, o + qlen, REV_DEL);
            if (rlen && !para_ins(p, o + qlen, r, at, rlen))
                break;
            done++;
            continue;
        }
        para_del(p, o, qlen);
        if (rlen && !para_ins(p, o, r, at, rlen))
            break;
        done++;
    }
    free(at);
    for (i = p0; i <= p1; i++)
        d->p[i]->nl = 0;
    /* hinter die letzte Ersetzung; fruehere im selben Absatz verschieben sie */
    for (k = n - 1, i = 0; k >= 0 && m[k].p == m[n - 1].p; k--)
        i++;
    d->caret.p = d->anchor.p = m[n - 1].p;
    d->caret.o = d->anchor.o = d->track ? m[n - 1].o + qlen + rlen + (i - 1) * rlen
                                        : m[n - 1].o + rlen + (i - 1) * (rlen - qlen);
    if (d->caret.o > d->p[d->caret.p]->len)
        d->caret.o = d->anchor.o = d->p[d->caret.p]->len;
    set_chg(d, p0, p1 - p0 + 1, p1 - p0 + 1);
    undo_commit(d, p1 - p0 + 1, K_EDIT);
    return done;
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
        para_copy_fmt(neu[0], cur);
        neu[0]->pbb = cur->pbb;
        para_ins(neu[0], c.o, f->p[0]->t, f->p[0]->a, f->p[0]->len);
    }
    for (i = 1; i < n; i++)
        neu[i] = para_dup(f->p[i]);
    /* Rest des aktuellen an den letzten anhaengen */
    for (i = 0; i < n; i++)
        if (!neu[i])
            goto fail;
    for (i = 1; i < n; i++) {           /* alles landet in der Zelle der Schreibmarke bzw. ausserhalb */
        neu[i]->tbl = cur->tbl;
        neu[i]->row = cur->row;
        neu[i]->col = cur->col;
        neu[i]->cx = cur->cx;
        neu[i]->cw = cur->cw;
    }
    /* eingefuegter Text: nachverfolgt als Einfuegung, sonst ohne Aenderungsmarken */
    rev_mark(neu[0], c.o, c.o + f->p[0]->len, d->track ? REV_INS : REV_NONE);
    for (i = 1; i < n; i++)
        rev_mark(neu[i], 0, neu[i]->len, d->track ? REV_INS : REV_NONE);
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

/* Format aendern: Auswahl oder (ohne Auswahl) Tipp-Attribut */
static const uint8_t sizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72 };

static uint16_t fmt_apply(uint16_t id, int op, uint32_t arg, int style_pt)
{
    Fmt f = *fmt_get(id);
    int i, cur;
    switch (op) {
    case FO_SETFLAG:
        f.flags |= arg;
        if (arg & A_SUB) f.flags &= ~A_SUP;     /* hoch und tief schliessen sich aus */
        if (arg & A_SUP) f.flags &= ~A_SUB;
        if (arg & A_UNDER) f.fx &= ~FX_DUNDER;
        if (arg & A_STRIKE) f.fx &= ~FX_DSTRIKE;
        break;
    case FO_SETFX:                  /* wie Words Schriftart-Dialog: schliessen sich paarweise aus */
        f.fx |= arg;
        if (arg & FX_CAPS) f.fx &= ~FX_SMALL;
        if (arg & FX_SMALL) f.fx &= ~FX_CAPS;
        if (arg & FX_DUNDER) f.flags &= ~A_UNDER;
        if (arg & FX_DSTRIKE) f.flags &= ~A_STRIKE;
        break;
    case FO_CLRFX:   f.fx &= ~arg; break;
    case FO_REV:     f.rev = arg & 3; f.rau = f.rev ? (arg >> 8) & 255 : 0; break;
    case FO_HILITE:  f.hilite = arg < HL_NUM ? arg : 0; break;
    case FO_CLRFLAG: f.flags &= ~arg; break;
    case FO_SIZE:    f.size = arg; break;
    case FO_COLOR:   f.color = arg; break;
    case FO_FACE:    f.face = arg; break;
    case FO_LINK:                   /* Link setzen (blau, unterstrichen) bzw. entfernen */
        if (arg) {
            f.link = arg;
            f.color = LINK_COLOR;
            f.flags |= A_UNDER;
        } else if (f.link) {
            f.link = 0;
            if (f.color == LINK_COLOR) f.color = 0;
            f.flags &= ~A_UNDER;
        }
        break;
    case FO_GROW:
        cur = f.size ? f.size : style_pt;
        if ((int)arg > 0) {
            for (i = 0; i < (int)sizeof(sizes) && sizes[i] <= cur; i++)
                ;
            f.size = i < (int)sizeof(sizes) ? sizes[i] : cur;
        } else {
            for (i = sizeof(sizes) - 1; i >= 0 && sizes[i] >= cur; i--)
                ;
            f.size = i >= 0 ? sizes[i] : cur;
        }
        break;
    }
    return fmt_id(&f);
}

/* Abstand vor/nach der Vorlage in Twips (wie Word 2016: Standard 0/8 pt) */
int doc_style_sb(int style)
{
    static const int16_t sb[ST_NUM] = { 0, 0, 0, 360, 160, 160 };
    return sb[style < ST_NUM ? style : 0];
}

int doc_style_sa(int style)
{
    static const int16_t sa[ST_NUM] = { 160, 0, 160, 80, 40, 40 };
    return sa[style < ST_NUM ? style : 0];
}

int doc_style_pt(int style)
{
    static const uint8_t pt[ST_NUM] = { 11, 11, 28, 16, 13, 12 };
    return pt[style < ST_NUM ? style : 0];
}

static int fmt_change(Doc *d, int op, uint32_t arg)
{
    Pos a, b;
    int32_t i, j;
    if (!doc_has_sel(d)) {
        d->pend = fmt_apply(doc_attr_at_caret(d), op, arg, doc_style_pt(d->p[d->caret.p]->style));
        d->pend_valid = 1;
        return 0;                   /* nichts neu zu setzen */
    }
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        int spt = doc_style_pt(d->p[i]->style);
        for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : d->p[i]->len); j++)
            d->p[i]->a[j] = fmt_apply(d->p[i]->a[j], op, arg, spt);
    }
    para_range_end(d, a, b);
    return 1;
}

int doc_toggle_attr(Doc *d, uint16_t flag)
{
    Pos a, b;
    int32_t i, j, all = 1;
    if (!doc_has_sel(d))
        all = (fmt_get(doc_attr_at_caret(d))->flags & flag) != 0;
    else {
        doc_sel(d, &a, &b);
        for (i = a.p; i <= b.p && all; i++)
            for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : d->p[i]->len); j++)
                if (!(fmt_get(d->p[i]->a[j])->flags & flag)) {
                    all = 0;
                    break;
                }
    }
    return fmt_change(d, all ? FO_CLRFLAG : FO_SETFLAG, flag);
}

int doc_toggle_fx(Doc *d, uint8_t fx)
{
    Pos a, b;
    int32_t i, j, all = 1;
    if (!doc_has_sel(d))
        all = (fmt_get(doc_attr_at_caret(d))->fx & fx) != 0;
    else {
        doc_sel(d, &a, &b);
        for (i = a.p; i <= b.p && all; i++)
            for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : d->p[i]->len); j++)
                if (!(fmt_get(d->p[i]->a[j])->fx & fx)) {
                    all = 0;
                    break;
                }
    }
    return fmt_change(d, all ? FO_CLRFX : FO_SETFX, fx);
}

/* Rahmen (mode 0: setzen, 1: Bits umschalten) bzw. Schattierung der markierten Absaetze */
int doc_set_border(Doc *d, int bits, int mode)
{
    Pos a, b;
    int32_t i;
    int on = 1;
    if (!para_range_begin(d, &a, &b))
        return 0;
    if (mode)                           /* umschalten: aus, wenn alle sie schon haben */
        for (i = a.p; i <= b.p; i++)
            if ((d->p[i]->bdr & bits) != bits) { on = 0; break; }
    for (i = a.p; i <= b.p; i++)
        if (!d->p[i]->tbl)
            d->p[i]->bdr = !mode ? bits : on ? d->p[i]->bdr & ~bits : d->p[i]->bdr | bits;
    para_range_end(d, a, b);
    return 1;
}

int doc_set_shading(Doc *d, uint32_t rgb)
{
    Pos a, b;
    int32_t i;
    doc_sel(d, &a, &b);
    /* Zelle: alle ihre Absaetze (Schattierung gehoert der Zelle) */
    while (a.p > 0 && d->p[a.p]->tbl && same_cell(d->p[a.p - 1], d->p[a.p]))
        a.p--;
    while (b.p < d->n - 1 && d->p[b.p]->tbl && same_cell(d->p[b.p + 1], d->p[b.p]))
        b.p++;
    if (!undo_push(d, a.p, b.p - a.p + 1, K_EDIT))
        return 0;
    for (i = a.p; i <= b.p; i++)
        d->p[i]->shd = rgb;
    para_range_end(d, a, b);
    return 1;
}

int doc_set_size(Doc *d, int pt)      { return fmt_change(d, FO_SIZE, pt); }
int doc_grow(Doc *d, int dir)         { return fmt_change(d, FO_GROW, (uint32_t)dir); }
int doc_set_color(Doc *d, uint32_t c) { return fmt_change(d, FO_COLOR, c); }
int doc_set_face(Doc *d, int face)    { return fmt_change(d, FO_FACE, face); }
int doc_set_hilite(Doc *d, int hl)    { return fmt_change(d, FO_HILITE, hl); }

int doc_set_link(Doc *d, const char *url)
{
    int id = url && url[0] ? doc_link_id(url) : 0;
    if (!doc_has_sel(d) || (url && url[0] && !id))
        return 0;
    return fmt_change(d, FO_LINK, id);
}

/* zusammenhaengender Text mit derselben Link-Adresse um at (innerhalb des Absatzes) */
int doc_link_range(Doc *d, Pos at, Pos *a, Pos *b)
{
    Para *p = d->p[at.p];
    int32_t s = at.o, e = at.o;
    int id = 0;
    if (at.o < p->len)
        id = fmt_get(p->a[at.o])->link;
    if (!id && at.o > 0)
        id = fmt_get(p->a[--s])->link, e = s;
    if (!id)
        return 0;
    while (s > 0 && fmt_get(p->a[s - 1])->link == id) s--;
    while (e < p->len && fmt_get(p->a[e])->link == id) e++;
    a->p = b->p = at.p;
    a->o = s;
    b->o = e;
    return id;
}

/* Formatierung loeschen wie Word: Zeichenformat und Absatz zurueck auf "Standard".
   Ohne Auswahl: der aktuelle Absatz und das Tipp-Attribut */
int doc_clear_format(Doc *d)
{
    Pos a, b;
    int32_t i, j;
    int sel = doc_has_sel(d);
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        Para *p = d->p[i];
        if (sel)
            for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : p->len); j++)
                p->a[j] = 0;
        p->style = ST_NORMAL;
        p->align = AL_LEFT;
        p->list = LI_NONE;
        p->level = 0;
        p->lind = p->rind = p->find = 0;
        p->sb = p->sa = -1;
        p->lsp = 0;
        p->bdr = 0;
        p->shd = 0;
    }
    if (!sel) {
        d->pend = 0;
        d->pend_valid = 1;
    }
    para_range_end(d, a, b);
    return 1;
}

/* Format uebertragen: Zeichenformat attr auf die Auswahl; ganz erfasste Absaetze
   uebernehmen ausserdem das Absatzformat von src (wie Word) */
int doc_paint_format(Doc *d, uint16_t attr, const Para *src)
{
    Pos a, b;
    int32_t i, j;
    if (!doc_has_sel(d) || !para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        Para *p = d->p[i];
        int32_t s = i == a.p ? a.o : 0, e = i == b.p ? b.o : p->len;
        for (j = s; j < e; j++)
            if (!IS_IMG(p->t[j]))
                p->a[j] = attr;
        if (src && s == 0 && (e == p->len || i < b.p) && (a.p < b.p || e > s)) {
            p->style = src->style;
            p->align = src->align;
            p->list = src->list;
            p->level = src->level;
            p->lind = src->lind;
            p->rind = src->rind;
            p->find = src->find;
            p->sb = src->sb;
            p->sa = src->sa;
            p->lsp = src->lsp;
        }
    }
    para_range_end(d, a, b);
    return 1;
}

/* Gross-/Kleinschreibung (ASCII und Latin-1; ß bleibt) */
static wch up1(wch c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7))
        return c - 32;
    if (c == 0xFF) return 0x178;
    return c;
}
static wch low1(wch c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7))
        return c + 32;
    if (c == 0x178) return 0xFF;
    return c;
}
static int is_letter(wch c) { return up1(c) != c || low1(c) != c || c == 0xDF; }

int doc_change_case(Doc *d, int mode)
{
    Pos a, b;
    int32_t i, j;
    int start = 1, word = 1;           /* Satzanfang / Wortanfang */
    if (!doc_has_sel(d) || !para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        Para *p = d->p[i];
        start = word = 1;               /* jeder Absatz beginnt einen Satz */
        for (j = i == a.p ? a.o : 0; j < (i == b.p ? b.o : p->len); j++) {
            wch c = p->t[j];
            switch (mode) {
            case CASE_LOWER:  c = low1(c); break;
            case CASE_UPPER:  c = up1(c); break;
            case CASE_TOGGLE: c = up1(c) != c ? up1(c) : low1(c); break;
            case CASE_WORDS:  c = word ? up1(c) : low1(c); break;
            case CASE_SENTENCE:
                c = start && is_letter(c) ? up1(c) : low1(c);
                break;
            }
            p->t[j] = c;
            word = !is_letter(c) && c != '\'' && c != 0x2019;
            if (is_letter(c) || (c >= '0' && c <= '9'))
                start = 0;
            else if (c == '.' || c == '!' || c == '?')
                start = 1;
        }
    }
    para_range_end(d, a, b);
    return 1;
}

/* Liste fuer alle Absaetze der Auswahl umschalten */
int doc_set_list(Doc *d, int type)
{
    Pos a, b;
    int32_t i, all = 1;
    doc_sel(d, &a, &b);
    for (i = a.p; i <= b.p; i++)
        if (d->p[i]->list != type)
            all = 0;
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        d->p[i]->list = all ? LI_NONE : type;
        if (all)
            d->p[i]->level = 0;
    }
    para_range_end(d, a, b);
    return 1;
}

/* Autoformat wie Word: "* ", "- " oder "1. " am Absatzanfang -> Liste.
 * Eigener Rueckgaengig-Schritt, danach steht wieder der getippte Text da. */
int doc_autolist(Doc *d)
{
    Pos c = d->caret;
    Para *p = d->p[c.p];
    int type, k;
    if (p->list || doc_has_sel(d))
        return 0;
    if (c.o == 2 && (p->t[0] == '*' || p->t[0] == '-') && p->t[1] == ' ')
        type = LI_BULLET, k = 2;
    else if (c.o == 3 && p->t[0] == '1' && (p->t[1] == '.' || p->t[1] == ')') && p->t[2] == ' ')
        type = LI_NUMBER, k = 3;
    else
        return 0;
    doc_break_undo(d);
    if (!undo_push(d, c.p, 1, K_EDIT))
        return 0;
    memmove(p->t, p->t + k, (p->len - k) * sizeof(*p->t));
    memmove(p->a, p->a + k, (p->len - k) * sizeof(*p->a));
    p->len -= k;
    p->list = type;
    p->level = 0;
    p->nl = 0;
    d->caret.o = 0;
    d->anchor = d->caret;
    set_chg(d, c.p, 1, 1);
    undo_commit(d, 1, K_EDIT);
    d->modified = 1;
    return 1;
}

int doc_list_level(Doc *d, int delta)
{
    Pos a, b;
    int32_t i;
    doc_sel(d, &a, &b);
    for (i = a.p; i <= b.p; i++)
        if (!d->p[i]->list)
            return 0;
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        int l = d->p[i]->level + delta;
        d->p[i]->level = l < 0 ? 0 : l >= LI_LEVELS ? LI_LEVELS - 1 : l;
    }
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

int doc_set_pf(Doc *d, int field, int v)
{
    Pos a, b;
    int32_t i;
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        Para *p = d->p[i];
        switch (field) {
        case PF_LIND: p->lind = v; break;
        case PF_RIND: p->rind = v; break;
        case PF_FIND: p->find = v; break;
        case PF_SB:   p->sb = v; break;
        case PF_SA:   p->sa = v; break;
        case PF_LSP:  p->lsp = v; break;
        case PF_PBB:  p->pbb = v; break;
        case PF_KEEP: p->keep = v; break;
        }
    }
    para_range_end(d, a, b);
    return 1;
}

int doc_set_indents(Doc *d, int l, int f, int r)
{
    Pos a, b;
    int32_t i;
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        d->p[i]->lind = l;
        d->p[i]->find = f;
        d->p[i]->rind = r;
    }
    para_range_end(d, a, b);
    return 1;
}

/* Einzug vergroessern/verkleinern wie Word: in Listen die Ebene,
   sonst der linke Einzug in Schritten von 1,27 cm (720 Twips) */
int doc_indent(Doc *d, int delta)
{
    Pos a, b;
    int32_t i;
    doc_sel(d, &a, &b);
    if (d->p[a.p]->list)
        return doc_list_level(d, delta > 0 ? 1 : -1);
    if (!para_range_begin(d, &a, &b))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        Para *p = d->p[i];
        int l = p->lind + delta;
        l = delta > 0 ? (l / 720) * 720 : ((p->lind - 1) / 720) * 720;
        if (l < 0) l = 0;
        if (l > 14400) l = 14400;
        p->lind = l;
    }
    para_range_end(d, a, b);
    return 1;
}

int doc_page_break(Doc *d)
{
    Para *p;
    if (d->p[d->caret.p]->tbl || !doc_enter(d))      /* nicht in Tabellen */
        return 0;
    /* Enter und Umbruch sind ein Schritt: direkt im neuen Absatz setzen */
    p = d->p[d->caret.p];
    p->pbb = 1;
    p->nl = 0;
    return 1;
}

/* ================= Tabellen ================= */

/* Bild an der Schreibmarke: ein Zeichen, Format wie beim Tippen */
int doc_insert_image(Doc *d, int id)
{
    int r;
    if (!doc_img(id))
        return 0;
    doc_break_undo(d);                  /* eigener Schritt, nicht Teil des Tippens */
    r = doc_type(d, IMG_CH(id));
    doc_break_undo(d);
    return r;
}

int same_cell(const Para *a, const Para *b)
{
    return a->tbl == b->tbl && (!a->tbl || (a->row == b->row && a->col == b->col));
}

/* b beginnt eine neue Tabelle nach a (Zellen sind zeilenweise aufsteigend) */
static int tbl_break(const Para *a, const Para *b)
{
    return !a->tbl || !b->tbl || b->row < a->row || (b->row == a->row && b->col < a->col);
}

int doc_table_bounds(Doc *d, int32_t p, int32_t *t0, int32_t *t1)
{
    int32_t a = p, b = p;
    if (p < 0 || p >= d->n || !d->p[p]->tbl)
        return 0;
    while (a > 0 && !tbl_break(d->p[a - 1], d->p[a]))
        a--;
    while (b < d->n - 1 && !tbl_break(d->p[b], d->p[b + 1]))
        b++;
    *t0 = a;
    *t1 = b;
    return 1;
}

static Para *cell_para(int row, int col, int cx, int cw)
{
    Para *q = para_new(NULL, NULL, 0, ST_NORMAL);
    if (q) {
        q->tbl = 1;
        q->row = row;
        q->col = col;
        q->cx = cx;
        q->cw = cw;
        q->sa = 0;                      /* wie Words "Tabellenraster": kein Abstand danach */
    }
    return q;
}

/* Tabelle an der Schreibmarke: teilt den Absatz; dahinter bleibt immer ein Absatz */
int doc_insert_table(Doc *d, int rows, int cols)
{
    Para *cur, **neu;
    Pos c;
    int32_t i, n, k, w;
    int head, r, cc;
    if (rows < 1 || cols < 1 || rows > 200 || cols > 30)
        return 0;
    if (doc_has_sel(d))
        doc_delete_sel(d);
    c = d->caret;
    cur = d->p[c.p];
    if (cur->tbl)                       /* keine verschachtelten Tabellen */
        return 0;
    w = d->pg_w - d->m_l - d->m_r - cur->lind;
    if (w < cols * 400) w = cols * 400;
    if (w > 30000) w = 30000;
    head = c.o > 0;
    n = head + rows * cols + 1;
    if (!(neu = calloc(n, sizeof(Para *))))
        return 0;
    k = 0;
    if (head && (neu[k] = para_new(cur->t, cur->a, c.o, cur->style))) {
        para_copy_fmt(neu[k], cur);
        neu[k]->pbb = cur->pbb;
    }
    k += head;
    for (r = 0; r < rows; r++)
        for (cc = 0; cc < cols; cc++, k++) {
            int x0 = w * cc / cols, x1 = w * (cc + 1) / cols;
            neu[k] = cell_para(r, cc, cur->lind + x0, x1 - x0);
            if (neu[k] && k == 0)
                neu[k]->pbb = cur->pbb;
        }
    if ((neu[k] = para_new(cur->t + c.o, cur->a + c.o, cur->len - c.o, cur->style)))
        para_copy_fmt(neu[k], cur);
    for (i = 0; i < n; i++)
        if (!neu[i])
            break;
    if (i < n || !undo_push(d, c.p, 1, K_EDIT)) {
        for (i = 0; i < n; i++)
            para_free(neu[i]);
        free(neu);
        return 0;
    }
    splice(d, c.p, 1, neu, n, NULL);
    free(neu);
    set_chg(d, c.p, 1, n);
    d->caret.p = c.p + head;
    d->caret.o = 0;
    d->anchor = d->caret;
    d->pend_valid = 0;
    undo_commit(d, n, K_EDIT);
    return 1;
}

typedef struct TC { int32_t s, n; int row, col, cx, cw; } TC;

/* Zellen einer Zeile neu von links anordnen, Breiten auf total skalieren (total 0: Breiten behalten) */
static void row_layout(TC *c, int n, int x0, int total)
{
    int i, sum = 0, x = x0;
    for (i = 0; i < n; i++)
        sum += c[i].cw;
    for (i = 0; i < n; i++) {
        int w = total && sum ? (int)((long)c[i].cw * total / sum) : c[i].cw;
        c[i].cx = x;
        c[i].cw = w < 200 ? 200 : w;
        c[i].col = i;
        x += c[i].cw;
    }
}

/* Zeilen/Spalten einfuegen oder loeschen, ganze Tabelle loeschen: die Tabelle wird neu gebaut */
int doc_table_op(Doc *d, int op)
{
    int32_t t0, t1, i, nc = 0, nout = 0, cap, newc = -1;
    TC *tc, *row;
    Para **out, *cur = d->p[d->caret.p];
    int crow, ccol, shift = 0, r0, nrow, k;
    int32_t cur_o = d->caret.o;
    int kept = 0;
    if (!doc_table_bounds(d, d->caret.p, &t0, &t1))
        return 0;
    crow = cur->row;
    ccol = cur->col;
    if (!(tc = malloc((t1 - t0 + 1) * sizeof(TC) * 2 + 4 * sizeof(TC))))
        return 0;
    for (i = t0; i <= t1; i++) {
        Para *p = d->p[i];
        if (i == t0 || !same_cell(d->p[i - 1], p)) {
            tc[nc].s = i;
            tc[nc].n = 0;
            tc[nc].row = p->row;
            tc[nc].col = p->col;
            tc[nc].cx = p->cx;
            tc[nc].cw = p->cw;
            nc++;
        }
        tc[nc - 1].n++;
    }
    row = tc + nc + 2;                  /* Arbeitsplatz fuer eine Zeile (+1 Zelle) */
    cap = (t1 - t0 + 1) + nc + 2;
    if (!(out = calloc(cap, sizeof(Para *)))) {
        free(tc);
        return 0;
    }
    if (op != TB_DEL_TABLE)
        for (i = 0; i < nc; i = r0 + nrow) {
            int tot = 0, x0, j, tk = 0, nr, ins = -1, emit_new_row = 0;
            r0 = i;
            for (nrow = 0; i + nrow < nc && tc[i + nrow].row == tc[i].row; nrow++)
                ;
            memcpy(row, tc + r0, nrow * sizeof(TC));
            nr = nrow;
            x0 = row[0].cx;
            for (j = 0; j < nr; j++) {
                tot += row[j].cw;
                if (row[j].col <= ccol)
                    tk = j;
            }
            if (op == TB_DEL_ROW && row[0].row == crow) {
                shift = -1;
                continue;
            }
            if (op == TB_ROW_ABOVE && row[0].row == crow) {
                emit_new_row = 1;
                shift = 1;
            }
            if (op == TB_COL_LEFT || op == TB_COL_RIGHT) {
                ins = op == TB_COL_LEFT ? tk : tk + 1;
                memmove(row + ins + 1, row + ins, (nr - ins) * sizeof(TC));
                row[ins] = row[tk + (op == TB_COL_LEFT)];
                row[ins].n = 0;             /* neue, leere Zelle */
                nr++;
                row_layout(row, nr, x0, tot);
            } else if (op == TB_DEL_COL) {
                memmove(row + tk, row + tk + 1, (nr - tk - 1) * sizeof(TC));
                if (--nr == 0) {
                    shift--;
                    continue;
                }
                row_layout(row, nr, x0, 0);
            }
            for (k = 0; k < (emit_new_row ? 2 : 1); k++) {
                int rr = row[0].row + (k == 0 && emit_new_row ? 0 : shift);
                for (j = 0; j < nr; j++) {
                    if ((k == 0 && emit_new_row) || row[j].n == 0) {   /* neue, leere Zelle */
                        out[nout++] = cell_para(rr, row[j].col, row[j].cx, row[j].cw);
                        continue;
                    }
                    for (i = row[j].s; i < row[j].s + row[j].n; i++) {
                        Para *q = para_dup(d->p[i]);
                        if (!q) goto fail;
                        q->tbl = 1;
                        q->row = rr;
                        q->col = row[j].col;
                        q->cx = row[j].cx;
                        q->cw = row[j].cw;
                        if (i == d->caret.p) {
                            newc = nout;        /* Schreibmarke bleibt in ihrem Absatz */
                            kept = 1;
                        }
                        out[nout++] = q;
                    }
                }
            }
            if (op == TB_ROW_BELOW && row[0].row == crow) {
                shift = 1;
                for (j = 0; j < nr; j++)
                    out[nout++] = cell_para(row[0].row + 1, row[j].col, row[j].cx, row[j].cw);
            }
            i = r0;
        }
    for (i = 0; i < nout; i++)
        if (!out[i])
            goto fail;
    if (nout == 0 && d->n == t1 - t0 + 1)     /* das Dokument war nur diese Tabelle */
        if (!(out[nout++] = para_new(NULL, NULL, 0, ST_NORMAL)))
            goto fail;
    if (!undo_push(d, t0, t1 - t0 + 1, K_EDIT))
        goto fail;
    splice(d, t0, t1 - t0 + 1, out, nout, NULL);
    set_chg(d, t0, t1 - t0 + 1, nout);
    if (newc < 0 && op != TB_DEL_TABLE && nout) {  /* Absatz geloescht: Zelle an derselben Stelle */
        static const signed char tr[4][2] = { { 0, 0 }, { 0, -1 }, { -1, 0 }, { -1, -1 } };
        for (k = 0; k < 4 && newc < 0; k++)
            for (i = 0; i < nout; i++)
                if (out[i]->tbl && out[i]->row == crow + tr[k][0] && out[i]->col == ccol + tr[k][1]) {
                    newc = i;
                    break;
                }
        if (newc < 0)
            newc = nout - 1;
    }
    d->caret.o = 0;
    if (newc >= 0) {
        d->caret.p = t0 + newc;
        if (kept)
            d->caret.o = cur_o;
    } else
        d->caret.p = t0 < d->n ? t0 : d->n - 1;     /* hinter der Tabelle */
    if (d->caret.p >= d->n) d->caret.p = d->n - 1;
    if (d->caret.o > d->p[d->caret.p]->len) d->caret.o = 0;
    d->anchor = d->caret;
    d->pend_valid = 0;
    undo_commit(d, nout, K_EDIT);
    free(out);
    free(tc);
    return 1;
fail:
    for (i = 0; i < nout; i++)
        para_free(out[i]);
    free(out);
    free(tc);
    return 0;
}

/* Tab: Inhalt der naechsten (vorigen) Zelle markieren, wie Word; in der letzten Zelle neue Zeile */
int doc_next_cell(Doc *d, int dir)
{
    int32_t p = d->caret.p, t0, t1, s, e;
    if (!doc_table_bounds(d, p, &t0, &t1))
        return 0;
    if (dir > 0) {
        while (p <= t1 && same_cell(d->p[p], d->p[d->caret.p]))
            p++;
        if (p > t1) {                   /* letzte Zelle: Zeile anhaengen */
            Para *c = d->p[d->caret.p];
            int row = c->row;
            while (d->caret.p < t1)
                d->caret.p++;
            d->caret.o = 0;
            d->anchor = d->caret;
            if (!doc_table_op(d, TB_ROW_BELOW))
                return 0;
            /* auf die erste Zelle der neuen Zeile */
            doc_table_bounds(d, d->caret.p, &t0, &t1);
            for (p = t0; p <= t1 && d->p[p]->row != row + 1; p++)
                ;
            d->caret.p = p <= t1 ? p : t1;
            d->caret.o = 0;
            d->anchor = d->caret;
            return 1;
        }
    } else {
        while (p >= t0 && same_cell(d->p[p], d->p[d->caret.p]))
            p--;
        if (p < t0)
            return 1;                   /* erste Zelle: bleibt */
        while (p > t0 && same_cell(d->p[p - 1], d->p[p]))
            p--;
    }
    for (s = e = p; e < t1 && same_cell(d->p[e + 1], d->p[p]); e++)
        ;
    d->anchor.p = s;
    d->anchor.o = 0;
    d->caret.p = e;
    d->caret.o = d->p[e]->len;
    d->undo_break = 1;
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
        para_copy_fmt(f->p[i], s);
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
            if (c >= 32 || c == 0 || c == '\t')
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
            if (IS_IMG(c) || IS_MARK(c) || fmt_get(p->a[j])->rev == REV_DEL)  /* nur Endfassung, keine Verweise */
                continue;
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
        if (i < f->n - 1)                   /* Zellen einer Tabellenzeile: Tab */
            *q++ = p->tbl && f->p[i + 1]->tbl && p->row == f->p[i + 1]->row ?
                   (same_cell(p, f->p[i + 1]) ? ' ' : '\t') : '\n';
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

/* ---------- Tabelle <-> Text ---------- */
static void frag_drop(Frag *f)
{
    int32_t i;
    for (i = 0; i < f->n; i++)
        para_free(f->p[i]);
    free(f->p);
    f->p = NULL;
    f->n = 0;
}

/* Tabelle an der Schreibmarke -> ein Absatz je Zeile, Zellen durch Tabulatoren getrennt */
int doc_table_to_text(Doc *d)
{
    int32_t t0, t1, i;
    Frag f;
    int ok;
    if (!doc_table_bounds(d, d->caret.p, &t0, &t1))
        return 0;
    if (!(f.p = calloc(t1 - t0 + 1, sizeof(Para *))))
        return 0;
    f.n = 0;
    for (i = t0; i <= t1; i++) {
        Para *p = d->p[i], *q;
        wch sep;
        uint16_t a = p->len ? p->a[0] : 0;
        if (i == t0 || p->row != d->p[i - 1]->row) {     /* neue Zeile */
            if (!(q = para_new(NULL, NULL, 0, p->style)))
                goto fail;
            para_copy_fmt(q, p);
            q->tbl = 0;
            q->row = q->col = 0;
            q->cx = q->cw = 0;
            q->shd = 0;
            q->sa = -1;
            f.p[f.n++] = q;
        } else {
            q = f.p[f.n - 1];
            sep = same_cell(d->p[i - 1], p) ? ' ' : '\t';
            if (!para_ins(q, q->len, &sep, &a, 1))
                goto fail;
        }
        if (!para_ins(q, q->len, p->t, p->a, p->len))
            goto fail;
    }
    ok = doc_replace_paras(d, t0, t1 - t0 + 1, &f);
    frag_drop(&f);
    return ok;
fail:
    frag_drop(&f);
    return 0;
}

/* markierte Absaetze -> Tabelle, Spalten an den Tabulatoren */
int doc_text_to_table(Doc *d)
{
    Pos a, b;
    int32_t i, j, cols = 1, rows, w;
    Frag f;
    int ok;
    doc_sel(d, &a, &b);
    if (b.p > a.p && b.o == 0)          /* Auswahl endet am Absatzanfang: der zaehlt nicht */
        b.p--;
    rows = b.p - a.p + 1;
    for (i = a.p; i <= b.p; i++) {
        int32_t c = 1;
        if (d->p[i]->tbl)
            return 0;
        for (j = 0; j < d->p[i]->len; j++)
            if (d->p[i]->t[j] == '\t')
                c++;
        if (c > cols) cols = c;
    }
    if (cols > 30 || rows > 200)
        return 0;
    w = d->pg_w - d->m_l - d->m_r - d->p[a.p]->lind;
    if (w < cols * 400) w = cols * 400;
    if (!(f.p = calloc(rows * cols, sizeof(Para *))))
        return 0;
    f.n = 0;
    for (i = a.p; i <= b.p; i++) {
        Para *p = d->p[i];
        int32_t s = 0, c;
        for (c = 0; c < cols; c++) {
            int32_t e = s;
            int x0 = w * c / cols, x1 = w * (c + 1) / cols;
            Para *q = cell_para(i - a.p, c, p->lind + x0, x1 - x0);
            if (!q)
                goto fail;
            f.p[f.n++] = q;
            while (e < p->len && p->t[e] != '\t')
                e++;
            if (s < p->len) {
                q->style = p->style;
                q->align = p->align;
                if (!para_ins(q, 0, p->t + s, p->a + s, e - s))
                    goto fail;
            }
            s = e < p->len ? e + 1 : p->len + 1;
        }
    }
    ok = doc_replace_paras(d, a.p, rows, &f);
    frag_drop(&f);
    return ok;
fail:
    frag_drop(&f);
    return 0;
}

/* Spalten gleichmaessig verteilen (nur wenn alle Zeilen gleich viele Zellen haben) */
int doc_table_distribute(Doc *d)
{
    int32_t t0, t1, i, x0 = 0x7FFF, x1 = -0x7FFF, cols = -1, c = 0, row = -1;
    if (!doc_table_bounds(d, d->caret.p, &t0, &t1))
        return 0;
    for (i = t0; i <= t1; i++) {
        Para *p = d->p[i];
        if (p->cx < x0) x0 = p->cx;
        if (p->cx + p->cw > x1) x1 = p->cx + p->cw;
        if (p->row != row) {
            if (row >= 0 && cols >= 0 && c != cols)
                return 0;
            if (row >= 0) cols = c;
            row = p->row;
            c = 0;
        }
        if (i == t0 || !same_cell(d->p[i - 1], p))
            c++;
    }
    if (cols >= 0 && c != cols)
        return 0;
    cols = c;
    if (!undo_push(d, t0, t1 - t0 + 1, K_EDIT))
        return 0;
    for (i = t0; i <= t1; i++) {
        Para *p = d->p[i];
        int k = p->col;
        int a = x0 + (x1 - x0) * k / cols, e = x0 + (x1 - x0) * (k + 1) / cols;
        p->cx = a;
        p->cw = e - a;
        p->nl = 0;
    }
    set_chg(d, t0, t1 - t0 + 1, t1 - t0 + 1);
    undo_commit(d, t1 - t0 + 1, K_EDIT);
    return 1;
}

/* ---------- Seitenzahlen ---------- */
void doc_page_str(const Doc *d, long n, char *out)
{
    static const char *const rs[13] = { "m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i" };
    static const int rv[13] = { 1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1 };
    long v = n - 1 + (d->pgstart > 0 ? d->pgstart : 1);
    int k, up = d->pgfmt == PF_UROMAN || d->pgfmt == PF_UALPHA;
    char *o = out;
    if (v < 1 || v > 3999 || d->pgfmt == PF_DEC) {
        sprintf(out, "%ld", v);
        return;
    }
    if (d->pgfmt == PF_LROMAN || d->pgfmt == PF_UROMAN) {
        for (k = 0; k < 13; k++)
            while (v >= rv[k] && o - out < 14) {
                const char *q = rs[k];
                while (*q)
                    *o++ = up ? *q++ - 32 : *q++;
                v -= rv[k];
            }
    } else {                            /* a..z, dann aa, bb ... wie Word */
        int rep = (int)((v - 1) / 26) + 1;
        if (rep > 14) rep = 14;
        for (k = 0; k < rep; k++)
            *o++ = (char)((up ? 'A' : 'a') + (v - 1) % 26);
    }
    *o = 0;
}

/* ---- Serienbrief ----
 * Empfaengerliste: CSV/TSV (Trenner Tab, Semikolon oder Komma, was in der ersten Zeile
 * am haeufigsten vorkommt), Anfuehrungszeichen wie in RFC 4180, erste Zeile = Feldnamen.
 * Latin-1 wird nach UTF-8 gewandelt. */
static int utf8_ok(const char *s, int32_t n)
{
    int32_t i = 0;
    while (i < n) {
        unsigned char c = s[i];
        int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (k < 0)
            return 0;
        for (i++; k > 0; k--, i++)
            if (i >= n || ((unsigned char)s[i] & 0xC0) != 0x80)
                return 0;
    }
    return 1;
}

static char *cell_dup(const char *s, int32_t n, int latin)
{
    char *o;
    int32_t i, k = 0;
    if (n > MERGE_CELL)
        n = MERGE_CELL;
    if (!(o = malloc(n * 2 + 1)))
        return NULL;
    for (i = 0; i < n; i++) {
        unsigned char c = s[i];
        if (latin && c >= 0x80) {
            o[k++] = 0xC0 | (c >> 6);
            o[k++] = 0x80 | (c & 0x3F);
        } else
            o[k++] = c;
    }
    while (k > 0 && (o[k - 1] == ' ' || o[k - 1] == '\r'))
        k--;
    o[k] = 0;
    return o;
}

void merge_free(MergeData *m)
{
    int i;
    for (i = 0; i < m->nf; i++)
        free(m->f[i]);
    for (i = 0; i < m->nf * m->nr; i++)
        free(m->v[i]);
    free(m->f);
    free(m->v);
    memset(m, 0, sizeof(*m));
}

int merge_parse(MergeData *m, const char *s, int32_t len)
{
    int32_t i, cnt[3] = { 0, 0, 0 }, cap = 0;
    char sep;
    int latin, q = 0, row = 0, col = 0, k;
    char *cur;
    int32_t cn = 0;
    memset(m, 0, sizeof(*m));
    if (len >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) {
        s += 3;
        len -= 3;
    }
    latin = !utf8_ok(s, len);
    for (i = 0; i < len && s[i] != '\n'; i++) {     /* Trenner aus der Kopfzeile */
        if (s[i] == '"')
            q = !q;
        else if (!q)
            cnt[0] += s[i] == '\t', cnt[1] += s[i] == ';', cnt[2] += s[i] == ',';
    }
    sep = cnt[0] && cnt[0] >= cnt[1] && cnt[0] >= cnt[2] ? '\t' : cnt[1] > cnt[2] ? ';' : ',';
    if (!(cur = malloc(MERGE_CELL + 1)))
        return 0;
    q = 0;
    for (i = 0; i <= len; i++) {
        char c = i < len ? s[i] : '\n';
        if (q) {
            if (c == '"' && i + 1 < len && s[i + 1] == '"') {
                if (cn < MERGE_CELL) cur[cn++] = '"';
                i++;
            } else if (c == '"')
                q = 0;
            else if (cn < MERGE_CELL)
                cur[cn++] = c == '\n' || c == '\r' ? ' ' : c;
            if (i < len)
                continue;
        }
        if (c == '"' && cn == 0) {
            q = 1;
            continue;
        }
        if (c != sep && c != '\n') {
            if (c != '\r' && cn < MERGE_CELL)
                cur[cn++] = c;
            continue;
        }
        /* Zelle fertig */
        {
            int32_t b = 0;
            while (b < cn && cur[b] == ' ')
                b++;
            if (row == 0) {
                if (col < MERGE_FIELDS) {
                    char **nf = realloc(m->f, (col + 1) * sizeof(char *));
                    if (!nf) goto fail;
                    m->f = nf;
                    if (!(m->f[col] = cell_dup(cur + b, cn - b, latin))) goto fail;
                    m->nf = col + 1;
                }
            } else if (col < m->nf) {
                if (col == 0) {                 /* neuer Datensatz */
                    if (m->nr == MERGE_ROWS)
                        break;
                    if ((m->nr + 1) * m->nf > cap) {
                        char **nv;
                        cap = (m->nr + 16) * m->nf;
                        if (!(nv = realloc(m->v, cap * sizeof(char *)))) goto fail;
                        m->v = nv;
                    }
                    for (k = 0; k < m->nf; k++)
                        m->v[m->nr * m->nf + k] = NULL;
                    m->nr++;
                }
                if (!(m->v[(m->nr - 1) * m->nf + col] = cell_dup(cur + b, cn - b, latin))) goto fail;
            }
        }
        cn = 0;
        if (c == '\n') {
            if (row > 0 && m->nr > 0) {         /* fehlende Spalten leer; Leerzeilen weg */
                int empty = 1;
                for (k = 0; k < m->nf; k++) {
                    char **v = &m->v[(m->nr - 1) * m->nf + k];
                    if (!*v && !(*v = cell_dup("", 0, 0))) goto fail;
                    if (**v) empty = 0;
                }
                if (empty) {
                    for (k = 0; k < m->nf; k++)
                        free(m->v[(m->nr - 1) * m->nf + k]);
                    m->nr--;
                }
            }
            if (row > 0 || m->nf > 0)
                row++;
            col = 0;
        } else
            col++;
    }
    free(cur);
    if (m->nf == 1 && !m->f[0][0]) {       /* leere Datei */
        merge_free(m);
        return 0;
    }
    return m->nf > 0;
fail:
    free(cur);
    merge_free(m);
    return 0;
}

const char *merge_val(const MergeData *m, int rec, const char *field)
{
    int k;
    for (k = 0; k < m->nf; k++)
        if (!strcasecmp(m->f[k], field))
            return m->v[rec * m->nf + k] ? m->v[rec * m->nf + k] : "";
    return NULL;
}

static int put_u8(Para *p, const char *s, uint16_t a)
{
    while (*s) {
        unsigned char c = *s;
        wch w;
        if (c < 0x80) w = c, s++;
        else if ((c & 0xE0) == 0xC0 && s[1]) w = ((c & 0x1F) << 6) | (s[1] & 0x3F), s += 2;
        else if ((c & 0xF0) == 0xE0 && s[1] && s[2]) w = ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F), s += 3;
        else { w = '?'; s++; while ((*s & 0xC0) == 0x80) s++; }
        if (!para_ins(p, p->len, &w, &a, 1))
            return 0;
    }
    return 1;
}

Doc *doc_merge(const Doc *src, const MergeData *m)
{
    Doc *d = doc_new();
    int32_t r, i, j, n = 0;
    if (!d || m->nr <= 0) {
        doc_free(d);
        return NULL;
    }
    para_free(d->p[0]);
    d->n = 0;
    for (r = 0; r < m->nr; r++)
        for (i = 0; i < src->n; i++) {
            const Para *s = src->p[i];
            Para *p = para_new(NULL, NULL, 0, s->style);
            if (!p || !doc_room(d, n + 1)) {
                para_free(p);
                goto fail;
            }
            para_copy_fmt(p, s);
            p->pbb = i == 0 ? r > 0 : s->pbb;  /* jeder Brief auf neuer Seite */
            d->p[n++] = p;
            d->n = n;
            for (j = 0; j < s->len; j++) {
                wch c = s->t[j];
                if (c == 0xAB) {                /* «Feld» */
                    char name[128];
                    int32_t e, k = 0;
                    const char *v;
                    for (e = j + 1; e < s->len && s->t[e] != 0xBB && s->t[e] != 0xAB && k < 120; e++) {
                        wch w = s->t[e];
                        if (w < 0x80) name[k++] = w;
                        else if (w < 0x800) name[k++] = 0xC0 | (w >> 6), name[k++] = 0x80 | (w & 0x3F);
                        else name[k++] = 0xE0 | (w >> 12), name[k++] = 0x80 | ((w >> 6) & 0x3F), name[k++] = 0x80 | (w & 0x3F);
                    }
                    name[k] = 0;
                    if (e < s->len && s->t[e] == 0xBB && (v = merge_val(m, r, name))) {
                        if (!put_u8(p, v, s->a[j]))
                            goto fail;
                        j = e;
                        continue;
                    }
                }
                if (r > 0 && IS_NOTE(c)) {      /* Noten/Kommentare je Brief eigen */
                    int id = doc_fn_new(doc_fn_text(NOTE_ID(c)));
                    if (id)
                        c = IS_EN(c) ? EN_CH(id) : FN_CH(id);
                } else if (r > 0 && IS_CM(c)) {
                    int id = doc_cm_new(doc_cm_text(CM_ID(c)), doc_cm_author(CM_ID(c)));
                    if (id)
                        c = CM_CH(id);
                } else if (r > 0 && IS_BM(c))   /* Textmarken nur im ersten Brief */
                    continue;
                if (!para_ins(p, p->len, &c, &s->a[j], 1))
                    goto fail;
            }
        }
    d->pagenum = src->pagenum;
    d->titlepg = src->titlepg;
    d->pagecolor = src->pagecolor;
    d->pgborder = src->pgborder;
    d->lnnum = src->lnnum;
    d->pgfmt = src->pgfmt;
    d->pgstart = src->pgstart;
    d->wmdiag = src->wmdiag;
    d->autohyph = src->autohyph;
    d->pg_w = src->pg_w;
    d->pg_h = src->pg_h;
    d->m_t = src->m_t;
    d->m_b = src->m_b;
    d->m_l = src->m_l;
    d->m_r = src->m_r;
    doc_set_hf(d, 0, src->hf[0]);
    doc_set_hf(d, 1, src->hf[1]);
    doc_set_wmark(d, src->wmark);
    d->modified = 1;
    return d;
fail:
    if (!d->n) {                            /* doc_free erwartet mindestens einen Absatz */
        free(d->p);
        free(d);
        return NULL;
    }
    doc_free(d);
    return NULL;
}

/* Tabelle um die Schreibmarke nach der ersten Spalte sortieren (Zeilen bleiben ganz).
   Eine fette erste Zeile gilt als Kopfzeile und bleibt oben. Ein Undo-Schritt */
int doc_table_sort(Doc *d, int desc)
{
    int32_t t0, t1, i, nr = 0, k, j, head = 0, n = 0, row0;
    int32_t rs[512], re[512], ord[512];
    Frag *f;
    int ok;
    if (!doc_table_bounds(d, d->caret.p, &t0, &t1))
        return 0;
    for (i = t0; i <= t1; i++) {
        if (i == t0 || d->p[i]->row != d->p[i - 1]->row) {
            if (nr == 512)
                return 0;
            rs[nr] = i;
            nr++;
        }
        re[nr - 1] = i;
    }
    if (nr < 2)
        return 0;
    {                                       /* Kopfzeile: alles fett */
        int any = 0, bold = 1;
        for (i = rs[0]; i <= re[0]; i++)
            for (k = 0; k < d->p[i]->len; k++) {
                any = 1;
                if (!(fmt_get(d->p[i]->a[k])->flags & A_BOLD))
                    bold = 0;
            }
        head = any && bold;
    }
    for (i = 0; i < nr; i++)
        ord[i] = i;
    for (i = head + 1; i < nr; i++) {      /* stabil: Einfuegen */
        int32_t v = ord[i];
        for (j = i; j > head; j--) {
            int c = doc_para_cmp(d->p[rs[ord[j - 1]]], d->p[rs[v]]);
            if (desc ? c >= 0 : c <= 0)
                break;
            ord[j] = ord[j - 1];
        }
        ord[j] = v;
    }
    for (i = 0; i < nr && ord[i] == i; i++)
        ;
    if (i == nr)
        return 0;                           /* schon sortiert */
    if (!(f = calloc(1, sizeof(Frag))) || !(f->p = calloc(t1 - t0 + 1, sizeof(Para *)))) {
        free(f);
        return 0;
    }
    row0 = d->p[t0]->row;
    for (i = 0; i < nr; i++)
        for (k = rs[ord[i]]; k <= re[ord[i]]; k++) {
            if (!(f->p[n] = para_dup(d->p[k]))) {
                frag_free(f);
                return 0;
            }
            f->p[n]->row = row0 + i;
            f->p[n]->pbb = 0;
            f->n = ++n;
        }
    ok = doc_replace_paras(d, t0, t1 - t0 + 1, f);
    frag_free(f);
    return ok;
}

/* ---------- AutoKorrektur ---------- */
int doc_autocorr = 1;

static int ac_open(const Para *p, int32_t o)   /* steht an o ein oeffnendes Zeichen an? */
{
    wch c;
    if (o <= 0)
        return 1;
    c = p->t[o - 1];
    return c == ' ' || c == '\t' || c == 0xA0 || c == '(' || c == '[' || c == '{' || c == '-' ||
           c == 0x2013 || c == 0x2014 || c == '/' || c == 0x201E || c == 0x201C || c == 0x201A || c == 0x2018 ||
           IS_MARK(c);
}

/* Nach dem Tippen von typed: die letzten n Zeichen vor der Schreibmarke durch rep ersetzen,
   als eigener Undo-Schritt (Strg+Z stellt das Getippte wieder her). de: deutsche Anfuehrungszeichen */
int doc_autocorrect(Doc *d, wch typed, int de)
{
    Para *p = d->p[d->caret.p];
    int32_t o = d->caret.o, n = 0;
    wch rep = 0;
    uint16_t a;
    if (!doc_autocorr || doc_has_sel(d) || o < 1 || p->t[o - 1] != typed)
        return 0;
    switch (typed) {
    case '"':
        rep = ac_open(p, o - 1) ? (de ? 0x201E : 0x201C) : (de ? 0x201C : 0x201D);
        n = 1;
        break;
    case '\'':
        if (ac_open(p, o - 1))
            rep = de ? 0x201A : 0x2018;
        else {                              /* Apostroph, ausser ein deutsches ‚ ist offen */
            int32_t k;
            rep = 0x2019;
            for (k = o - 2; de && k >= 0; k--)
                if (p->t[k] == 0x2018)
                    break;
                else if (p->t[k] == 0x201A) {
                    rep = 0x2018;
                    break;
                }
        }
        n = 1;
        break;
    case ')':
        if (o >= 3 && p->t[o - 3] == '(' && (p->t[o - 2] | 0x20) == 'c')
            rep = 0xA9, n = 3;
        else if (o >= 3 && p->t[o - 3] == '(' && (p->t[o - 2] | 0x20) == 'r')
            rep = 0xAE, n = 3;
        else if (o >= 4 && p->t[o - 4] == '(' && (p->t[o - 3] | 0x20) == 't' && (p->t[o - 2] | 0x20) == 'm')
            rep = 0x2122, n = 4;
        break;
    case '.':
        if (o >= 3 && p->t[o - 2] == '.' && p->t[o - 3] == '.')
            rep = 0x2026, n = 3;
        break;
    case '>':
        if (o >= 2 && p->t[o - 2] == '-' && (o < 3 || p->t[o - 3] != '-'))
            rep = 0x2192, n = 2;
        break;
    case ' ':                               /* "Wort - " -> "Wort – " */
        if (o >= 4 && p->t[o - 2] == '-' && p->t[o - 3] == ' ' && p->t[o - 4] > ' ') {
            int32_t k = o - 2;
            a = p->a[k];
            if (!undo_push(d, d->caret.p, 1, K_EDIT))
                return 0;
            p->t[k] = 0x2013;
            p->a[k] = a;
            set_chg(d, d->caret.p, 1, 1);
            undo_commit(d, 1, K_EDIT);
            return 1;
        }
        return 0;
    }
    if (!rep)
        return 0;
    a = p->a[o - 1];
    d->undo_break = 1;
    if (!undo_push(d, d->caret.p, 1, K_EDIT))
        return 0;
    para_del(p, o - n, n);
    if (!para_ins(p, o - n, &rep, &a, 1))
        return 0;
    d->caret.o = d->anchor.o = o - n + 1;
    set_chg(d, d->caret.p, 1, 1);
    undo_commit(d, 1, K_EDIT);
    return 1;
}
