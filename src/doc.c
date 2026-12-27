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

/* ================= Tabstopps, Vorlagennamen (globale Tabellen) ================= */
#define TABS_IDS 1024
static TabSet *ts_tab[TABS_IDS];
static int ts_n = 1;

uint16_t doc_tabs_id(const TabSet *t)
{
    int i, k;
    if (!t || t->n <= 0)
        return 0;
    for (i = 1; i < ts_n; i++) {
        if (ts_tab[i]->n != t->n)
            continue;
        for (k = 0; k < t->n; k++)
            if (ts_tab[i]->t[k].pos != t->t[k].pos || ts_tab[i]->t[k].al != t->t[k].al || ts_tab[i]->t[k].ld != t->t[k].ld)
                break;
        if (k == t->n)
            return (uint16_t)i;
    }
    if (ts_n == TABS_IDS || !(ts_tab[ts_n] = malloc(sizeof(TabSet))))
        return 0;
    *ts_tab[ts_n] = *t;
    return (uint16_t)ts_n++;
}

const TabSet *doc_tabs(int id)
{
    static const TabSet none;
    return id > 0 && id < ts_n ? ts_tab[id] : &none;
}

void doc_tabs_del(TabSet *t, int pos)
{
    int i;
    for (i = 0; i < t->n; i++)
        if (t->t[i].pos == pos) {
            memmove(t->t + i, t->t + i + 1, (t->n - i - 1) * sizeof(TabStop));
            t->n--;
            return;
        }
}

int doc_tabs_put(TabSet *t, int pos, int al, int ld)
{
    int i;
    doc_tabs_del(t, pos);
    if (t->n >= TABS_MAX)
        return 0;
    for (i = t->n; i > 0 && t->t[i - 1].pos > pos; i--)
        t->t[i] = t->t[i - 1];
    t->t[i].pos = (int16_t)pos;
    t->t[i].al = (uint8_t)al;
    t->t[i].ld = (uint8_t)ld;
    t->n++;
    return 1;
}

#define SNAMES 512
static char *sn_tab[SNAMES];
static int sn_n = 1;

int same_name(const char *a, const char *b)     /* ohne Gross/Klein (ASCII) */
{
    for (; *a && *b; a++, b++) {
        int x = (uint8_t)*a, y = (uint8_t)*b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y)
            return 0;
    }
    return *a == *b;
}

uint16_t doc_sname_id(const char *s)
{
    int i;
    if (!s || !*s)
        return 0;
    for (i = 1; i < sn_n; i++)
        if (!strcmp(sn_tab[i], s))
            return (uint16_t)i;
    if (sn_n == SNAMES || !(sn_tab[sn_n] = malloc(strlen(s) + 1)))
        return 0;
    strcpy(sn_tab[sn_n], s);
    return (uint16_t)sn_n++;
}

const char *doc_sname(int id) { return id > 0 && id < sn_n ? sn_tab[id] : ""; }

const char *doc_sty_name(int st)
{
    static const char *const n[ST_USER] = { "Normal", "No Spacing", "Title", "Heading 1", "Heading 2", "Heading 3",
                                            "Heading 4", "Heading 5", "Heading 6", "Subtitle", "Quote", "List Paragraph" };
    return st < 0 || st >= ST_NUM ? "" : st < ST_USER ? n[st] : doc_sname(doc_sty[st].name);
}

int doc_style_find(const char *s)
{
    int i;
    for (i = 0; s && *s && i < ST_NUM; i++)
        if (doc_sty_name(i)[0] && same_name(doc_sty_name(i), s))
            return i;
    return -1;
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
    dst->lex = src->lex;
    dst->tabs = src->tabs;
    dst->nfmt = src->nfmt;
    dst->nstart = src->nstart;
    dst->rht = src->rht;
    dst->tfl = src->tfl;
}

/* Absatzformat der Vorlage als Anfangswert */
static void para_sty_init(Para *p)
{
    const StyDef *s = &doc_sty[p->style < ST_NUM ? p->style : 0];
    p->align = s->align;
    p->lsp = s->lsp;
    p->lex = s->lex;
    p->keep = s->keep;
    p->lind = s->lind;
    p->rind = s->rind;
    p->find = s->find;
    p->tabs = s->tabs;
}

/* andere Vorlage: was dem alten Vorlagenwert entspricht, wechselt mit; direktes Format bleibt */
static void para_restyle(Para *p, int st)
{
    const StyDef *a = &doc_sty[p->style < ST_NUM ? p->style : 0], *b = &doc_sty[st <= ST_NUM ? st : 0];
    if (p->align == a->align) p->align = b->align;
    if (p->lsp == a->lsp && p->lex == a->lex) p->lsp = b->lsp, p->lex = b->lex;
    p->keep = (p->keep & ~a->keep) | b->keep;
    if (!p->list) {
        if (p->lind == a->lind) p->lind = b->lind;
        if (p->find == a->find) p->find = b->find;
    }
    if (p->rind == a->rind) p->rind = b->rind;
    if (p->tabs == a->tabs) p->tabs = b->tabs;
    p->style = (uint8_t)st;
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
    para_sty_init(p);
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
    free(u->sty);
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

/* ---------- Zeichensatz und Gross-/Kleinschreibung ---------- */
int doc_enc8 = ENC_LATIN1;

wch doc_from_8859_7(uint8_t b)
{
    switch (b) {
    case 0xA1: return 0x2018;
    case 0xA2: return 0x2019;
    case 0xA4: return 0x20AC;
    case 0xA5: return 0x20AF;
    case 0xAA: return 0x37A;
    case 0xAF: return 0x2015;
    case 0xAE: case 0xD2: case 0xFF: return 0;
    }
    if (b < 0xB4 || b == 0xB7 || b == 0xBB || b == 0xBD)
        return b;
    return b + 0x2D0;
}

uint8_t doc_to_8859_7(wch c)
{
    int b;
    if (c < 0xA0)
        return (uint8_t)c;
    if (c >= 0x384 && c <= 0x3CE)
        b = c - 0x2D0;
    else if (c < 0x100)
        b = c;
    else
        b = c == 0x2018 ? 0xA1 : c == 0x2019 ? 0xA2 : c == 0x20AC ? 0xA4 : c == 0x20AF ? 0xA5 :
            c == 0x37A ? 0xAA : c == 0x2015 ? 0xAF : 0;
    return b && doc_from_8859_7((uint8_t)b) == c ? (uint8_t)b : 0;
}

/* ß bleibt */
wch doc_upc(wch c)
{
    if (c < 0x80)
        return c >= 'a' && c <= 'z' ? c - 32 : c;
    if (c < 0x100)
        return c == 0xFF ? 0x178 : c >= 0xE0 && c != 0xF7 ? c - 32 : c;
    if (c >= 0x3AC && c <= 0x3CE) {
        if (c == 0x3AC) return 0x386;
        if (c <= 0x3AF) return c - 37;              /* Epsilon, Eta, Iota mit Tonos */
        if (c == 0x3B0) return c;
        if (c == 0x3C2) return 0x3A3;               /* Schluss-Sigma */
        if (c == 0x3CC) return 0x38C;
        if (c >= 0x3CD) return c - 63;
        return c - 32;
    }
    if (c >= 0x430 && c <= 0x44F) return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    return c;
}

wch doc_lowc(wch c)
{
    if (c < 0x80)
        return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if (c < 0x100)
        return c >= 0xC0 && c <= 0xDE && c != 0xD7 ? c + 32 : c;
    if (c == 0x178) return 0xFF;
    if (c >= 0x386 && c <= 0x3AB) {
        if (c == 0x386) return 0x3AC;
        if (c >= 0x388 && c <= 0x38A) return c + 37;
        if (c == 0x38C) return 0x3CC;
        if (c == 0x38E || c == 0x38F) return c + 63;
        return c >= 0x391 && c != 0x3A2 ? c + 32 : c;
    }
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c;
}

/* ---------- Absaetze sortieren (Start > Sortieren) ---------- */
static wch fold(wch c)
{
    if (c >= 0x370) {                               /* griechisch: ohne Akzente */
        c = doc_lowc(c);
        switch (c) {
        case 0x3AC: return 0x3B1;
        case 0x3AD: return 0x3B5;
        case 0x3AE: return 0x3B7;
        case 0x3AF: case 0x3CA: case 0x390: return 0x3B9;
        case 0x3CC: return 0x3BF;
        case 0x3CD: case 0x3CB: case 0x3B0: return 0x3C5;
        case 0x3CE: return 0x3C9;
        case 0x3C2: return 0x3C3;
        }
        return c;
    }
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
    if (u->sty) {                           /* Vorlagen gehoeren zum Schritt */
        StyDef tmp[ST_NUM];
        memcpy(tmp, doc_sty, sizeof(tmp));
        memcpy(doc_sty, u->sty, sizeof(tmp));
        memcpy(u->sty, tmp, sizeof(tmp));
        doc_sty_gen++;
    }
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
    n[1]->nstart = 0;                   /* "Beginnen bei" gilt nur fuer den ersten */
    /* nach Ueberschrift/Titel geht es mit Standard weiter (wie Word) */
    if ((ST_IS_DISPLAY(p->style) || p->style == ST_SUBTITLE || p->style == ST_QUOTE) && c.o == p->len) {
        para_restyle(n[1], ST_NORMAL);
        n[1]->align = doc_sty[ST_NORMAL].align;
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
        if (cur->tbl || neu[i]->tbl)
            neu[i]->bdr = cur->tbl ? cur->bdr : 0;
        neu[i]->rht = cur->rht;
        neu[i]->tfl = cur->tfl;
        if (neu[i]->style >= ST_USER && !doc_sty[neu[i]->style].name)
            neu[i]->style = ST_NORMAL;  /* Vorlage eines anderen Dokuments */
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

/* ---- Formatvorlagen ---- */
StyDef doc_sty[ST_NUM + 1];             /* letzter Platz: Hilfsplatz fuer doc_style_set */
int    doc_sty_gen;

/* Standard wie Word 2016: Groesse, Abstand vor/nach (Normal 0/8 pt) */
void doc_sty_defaults(StyDef *t)
{
    static const uint8_t pt[ST_USER] = { 11, 11, 28, 16, 13, 12, 11, 11, 11, 14, 11, 11 };
    static const int16_t sb[ST_USER] = { 0, 0, 0, 360, 160, 160, 80, 80, 40, 0, 160, 0 };
    static const int16_t sa[ST_USER] = { 160, 0, 160, 80, 40, 40, 40, 40, 0, 160, 160, 160 };
    int i;
    memset(t, 0, sizeof(StyDef) * ST_NUM);
    for (i = 0; i < ST_USER; i++) {
        t[i].pt = pt[i];
        t[i].sb = sb[i];
        t[i].sa = sa[i];
    }
    t[ST_HEAD4].fl = t[ST_HEAD6].fl = t[ST_QUOTE].fl = SF_ITALIC;
    t[ST_HEAD6].color = t[ST_SUBTITLE].color = 0x01595959;
    t[ST_QUOTE].color = 0x01404040;
    t[ST_QUOTE].align = AL_CENTER;
    t[ST_LISTPARA].lind = 720;
    t[ST_LISTPARA].keep = KP_CTX;
}

void doc_sty_reset(void)
{
    doc_sty_defaults(doc_sty);
    doc_sty_gen++;
}

void doc_sty_load(const StyDef *t)
{
    memcpy(doc_sty, t, sizeof(StyDef) * ST_NUM);
    doc_sty_gen++;
}

static void sty_init(void)
{
    if (!doc_sty[0].pt)                     /* vor dem ersten Dokument */
        doc_sty_reset();
}

int doc_style_sb(int style)
{
    sty_init();
    return doc_sty[style < ST_NUM ? style : 0].sb;
}

int doc_style_sa(int style)
{
    sty_init();
    return doc_sty[style < ST_NUM ? style : 0].sa;
}

int doc_style_pt(int style)
{
    sty_init();
    return doc_sty[style < ST_NUM ? style : 0].pt;
}

/* direktes Format, das die Vorlage jetzt selbst liefert, entfernen */
static uint16_t sty_strip(uint16_t id, const StyDef *s)
{
    Fmt f = *fmt_get(id);
    if (f.size && f.size == s->pt) f.size = 0;
    if (f.face && f.face == s->face) f.face = 0;
    if (f.color && f.color == s->color) f.color = 0;
    if (s->fl & SF_BOLD) f.flags &= ~A_BOLD;
    if (s->fl & SF_ITALIC) f.flags &= ~A_ITALIC;
    return fmt_id(&f);
}

/* Vorlage st aendern: ein Undo-Schritt ueber das ganze Dokument (die Tabelle wird mit
   getauscht); in Absaetzen dieser Vorlage faellt Gleichlautendes weg */
int doc_style_set(Doc *d, int st, const StyDef *nd)
{
    StyDef *old;
    int32_t i, j;
    if (st < 0 || st >= ST_NUM || !nd)
        return 0;
    sty_init();
    if (!memcmp(&doc_sty[st], nd, sizeof(StyDef)))
        return 0;
    if (!(old = malloc(sizeof(StyDef) * ST_NUM)))
        return 0;
    memcpy(old, doc_sty, sizeof(StyDef) * ST_NUM);
    if (!undo_push(d, 0, d->n, K_EDIT) || !cur_undo) {
        free(old);
        return 0;
    }
    cur_undo->sty = old;
    doc_sty[st] = *nd;
    doc_sty_gen++;
    for (i = 0; i < d->n; i++) {
        Para *p = d->p[i];
        if (p->style != st)
            continue;
        for (j = 0; j < p->len; j++)
            p->a[j] = sty_strip(p->a[j], nd);
        if (p->sb == nd->sb) p->sb = -1;
        if (p->sa == nd->sa) p->sa = -1;
        doc_sty[st] = old[st];                  /* Absatzformat: alter Vorlagenwert -> neuer */
        doc_sty[ST_NUM] = *nd;
        para_restyle(p, ST_NUM);
        p->style = (uint8_t)st;
        doc_sty[st] = *nd;
    }
    for (i = 0; i < d->n; i++)
        d->p[i]->nl = 0;
    d->pend_valid = 0;
    set_chg(d, 0, d->n, d->n);
    undo_commit(d, d->n, K_EDIT);
    return 1;
}

/* neue Vorlage mit nd->name anlegen und den markierten Absaetzen zuweisen (ein Undo-Schritt);
   direktes Format, das die Vorlage liefert, faellt weg */
int doc_style_delete(Doc *d, int st)
{
    StyDef *old;
    int32_t i;
    if (st < ST_USER || st >= ST_NUM || !doc_sty[st].name || !(old = malloc(sizeof(StyDef) * ST_NUM)))
        return 0;
    memcpy(old, doc_sty, sizeof(StyDef) * ST_NUM);
    if (!undo_push(d, 0, d->n, K_EDIT) || !cur_undo) {
        free(old);
        return 0;
    }
    cur_undo->sty = old;
    for (i = 0; i < d->n; i++) {
        if (d->p[i]->style == st)
            para_restyle(d->p[i], ST_NORMAL);
        d->p[i]->nl = 0;
    }
    memset(&doc_sty[st], 0, sizeof(StyDef));
    doc_sty_gen++;
    d->pend_valid = 0;
    set_chg(d, 0, d->n, d->n);
    undo_commit(d, d->n, K_EDIT);
    return 1;
}
int doc_style_new(Doc *d, const StyDef *nd)
{
    StyDef *old;
    Pos a, b;
    int32_t i, j;
    int st;
    if (!nd || !nd->name || doc_style_find(doc_sname(nd->name)) >= 0)
        return 0;
    sty_init();
    for (st = ST_USER; st < ST_NUM && doc_sty[st].name; st++)
        ;
    if (st == ST_NUM || !(old = malloc(sizeof(StyDef) * ST_NUM)))
        return 0;
    memcpy(old, doc_sty, sizeof(StyDef) * ST_NUM);
    if (!para_range_begin(d, &a, &b) || !cur_undo) {
        free(old);
        return 0;
    }
    cur_undo->sty = old;
    doc_sty[st] = *nd;
    doc_sty_gen++;
    for (i = a.p; i <= b.p; i++) {
        Para *p = d->p[i];
        for (j = 0; j < p->len; j++)
            p->a[j] = sty_strip(p->a[j], nd);
        para_restyle(p, st);
        if (p->sb == nd->sb) p->sb = -1;
        if (p->sa == nd->sa) p->sa = -1;
    }
    d->pend_valid = 0;
    para_range_end(d, a, b);
    return 1;
}

/* f stammt aus einem Dokument mit den Vorlagen t: eigene Vorlagen ueber den Namen zuordnen,
   fehlende hier anlegen */
void doc_sty_import(Frag *f, const StyDef *t)
{
    int map[ST_NUM], s;
    int32_t i;
    sty_init();
    for (s = 0; s < ST_NUM; s++)
        map[s] = s < ST_USER ? s : -1;
    for (i = 0; i < f->n; i++) {
        s = f->p[i]->style;
        if (s < ST_USER || s >= ST_NUM)
            continue;
        if (map[s] < 0) {
            int k = t[s].name ? doc_style_find(doc_sname(t[s].name)) : ST_NORMAL;
            if (k < 0) {
                for (k = ST_USER; k < ST_NUM && doc_sty[k].name; k++)
                    ;
                if (k == ST_NUM)
                    k = ST_NORMAL;
                else {
                    doc_sty[k] = t[s];
                    doc_sty_gen++;
                }
            }
            map[s] = k;
        }
        f->p[i]->style = (uint8_t)map[s];
    }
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
    doc_sel(d, &a, &b);
    while (a.p > 0 && d->p[a.p]->tbl && same_cell(d->p[a.p - 1], d->p[a.p]))    /* ganze Zellen */
        a.p--;
    while (b.p < d->n - 1 && d->p[b.p]->tbl && same_cell(d->p[b.p + 1], d->p[b.p]))
        b.p++;
    if (!undo_push(d, a.p, b.p - a.p + 1, K_EDIT))
        return 0;
    if (mode)                           /* umschalten: aus, wenn alle sie schon haben */
        for (i = a.p; i <= b.p; i++)
            if (((d->p[i]->bdr ^ (d->p[i]->tbl ? BD_BOX : 0)) & bits) != bits) { on = 0; break; }
    for (i = a.p; i <= b.p; i++) {
        int inv = d->p[i]->tbl ? BD_BOX : 0, v = d->p[i]->bdr ^ inv;    /* Zellen: Bits der fehlenden Linien */
        v = !mode ? bits : on ? v & ~bits : v | bits;
        d->p[i]->bdr = v ^ inv;
    }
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
        para_sty_init(p);
        p->list = LI_NONE;
        p->level = 0;
        p->nfmt = 0;
        p->nstart = 0;
        p->sb = p->sa = -1;
        if (!p->tbl) p->bdr = 0;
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
            p->lex = src->lex;
            p->tabs = src->tabs;
            p->nfmt = src->nfmt;
            p->keep = src->keep;
        }
    }
    para_range_end(d, a, b);
    return 1;
}

static int is_letter(wch c) { return doc_upc(c) != c || doc_lowc(c) != c || c == 0xDF || c == 0x390 || c == 0x3B0; }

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
            case CASE_LOWER:  c = doc_lowc(c); break;
            case CASE_UPPER:  c = doc_upc(c); break;
            case CASE_TOGGLE: c = doc_upc(c) != c ? doc_upc(c) : doc_lowc(c); break;
            case CASE_WORDS:  c = word ? doc_upc(c) : doc_lowc(c); break;
            case CASE_SENTENCE:
                c = start && is_letter(c) ? doc_upc(c) : doc_lowc(c);
                break;
            }
            if (c == 0x3C3 && p->t[j] == 0x3A3 && j > 0 && is_letter(p->t[j - 1]) &&
                (j + 1 >= p->len || !is_letter(p->t[j + 1])))
                c = 0x3C2;                  /* Sigma am Wortende */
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
        Para *p = d->p[i], *v = i > 0 ? d->p[i - 1] : NULL;
        p->list = all ? LI_NONE : type;
        p->nstart = 0;
        p->nfmt = 0;
        p->find = p->find < 0 || !all ? 0 : p->find;    /* haengend ist in Listen der Abstand des Zeichens */
        if (all)
            p->level = 0;
        else if (v && v->list == type && v->level == p->level) {    /* Liste geht weiter: gleiches Format */
            p->nfmt = v->nfmt;
            p->find = v->find;
            p->lind = v->lind;
        }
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
    int type, k, nf = 0;
    if (p->list || doc_has_sel(d))
        return 0;
    if (c.o == 2 && (p->t[0] == '*' || p->t[0] == '-') && p->t[1] == ' ')
        type = LI_BULLET, k = 2;
    else if (c.o == 3 && (p->t[1] == '.' || p->t[1] == ')') && p->t[2] == ' ' &&
             (p->t[0] == '1' || p->t[0] == 'a' || p->t[0] == 'A' || p->t[0] == 'i' || p->t[0] == 'I')) {
        type = LI_NUMBER, k = 3;
        nf = p->t[0] == '1' ? NF_DEC : p->t[0] == 'a' ? NF_LALPHA : p->t[0] == 'A' ? NF_UALPHA :
             p->t[0] == 'i' ? NF_LROMAN : NF_UROMAN;
        if (p->t[1] == ')') nf |= NF_PAREN;
        else if (nf == NF_DEC) nf = 0;
    } else
        return 0;
    doc_break_undo(d);
    if (!undo_push(d, c.p, 1, K_EDIT))
        return 0;
    memmove(p->t, p->t + k, (p->len - k) * sizeof(*p->t));
    memmove(p->a, p->a + k, (p->len - k) * sizeof(*p->a));
    p->len -= k;
    p->list = type;
    p->level = 0;
    p->nfmt = nf;
    p->nstart = 0;
    if (p->find) p->find = 0;
    p->nl = 0;
    d->caret.o = 0;
    d->anchor = d->caret;
    set_chg(d, c.p, 1, 1);
    undo_commit(d, 1, K_EDIT);
    d->modified = 1;
    return 1;
}

/* zusammenhaengende Listenabsaetze um den Bereich a..b */
static void list_block(Doc *d, int32_t *a, int32_t *b)
{
    while (*a > 0 && d->p[*a - 1]->list && same_cell(d->p[*a - 1], d->p[*a]))
        (*a)--;
    while (*b < d->n - 1 && d->p[*b + 1]->list && same_cell(d->p[*b + 1], d->p[*b]))
        (*b)++;
}

/* Listenformat waehlen: in einer Liste gilt es fuer die ganze Liste auf dieser Ebene
   (Gliederung 1.1 und Automatik: alle Ebenen), sonst wird die Auswahl zur Liste */
int doc_set_listfmt(Doc *d, int type, int nfmt)
{
    Pos a, b;
    int32_t i;
    int lv, in, all = type == LI_NUMBER && (!nfmt || (nfmt & NF_LEGAL));
    doc_sel(d, &a, &b);
    lv = d->p[a.p]->level;
    in = d->p[a.p]->list == type;
    if (in)
        list_block(d, &a.p, &b.p);
    if (!undo_push(d, a.p, b.p - a.p + 1, K_EDIT))
        return 0;
    for (i = a.p; i <= b.p; i++) {
        Para *p = d->p[i];
        if (!in) {
            if (!p->list && p->find) p->find = 0;
            p->list = type;
            p->nstart = 0;
            p->nfmt = nfmt;
        } else if (p->list == type) {
            if (all || p->level == lv)
                p->nfmt = nfmt;
            else if (type == LI_NUMBER && (p->nfmt & NF_LEGAL))
                p->nfmt = 0;                /* Gliederung aufgegeben */
        }
    }
    para_range_end(d, a, b);
    return 1;
}

int doc_set_nstart(Doc *d, int nstart)
{
    Pos a, b;
    doc_sel(d, &a, &b);
    if (d->p[a.p]->list != LI_NUMBER || !undo_push(d, a.p, 1, K_EDIT))
        return 0;
    d->p[a.p]->nstart = (uint16_t)nstart;
    para_range_end(d, a, a);
    return 1;
}

/* Nummer von p[i]: Zaehler je Ebene, ein Absatz ohne Liste beendet sie. Die Nummern davor
   (->num) muessen stimmen, wenn der Absatz eine fruehere Liste fortsetzt */
void para_count(Para *const *ps, int32_t i, int32_t *cnt)
{
    Para *p = ps[i];
    int32_t j;
    int k;
    if (!p->list) {
        memset(cnt, 0, LI_LEVELS * sizeof(*cnt));
        p->num = 0;
        return;
    }
    if (p->list == LI_NUMBER && p->nstart == NS_CONT) {
        k = p->level;
        for (j = i - 1; j >= 0 && k >= 0; j--)
            if (ps[j]->list == LI_NUMBER && ps[j]->level <= k) {
                cnt[ps[j]->level] = ps[j]->num;
                k = ps[j]->level - 1;
            }
    }
    for (k = p->level + 1; k < LI_LEVELS; k++)
        cnt[k] = 0;
    if (p->list == LI_NUMBER) {
        if (p->nstart && p->nstart != NS_CONT)
            cnt[p->level] = p->nstart - 1;
        else
            cnt[p->level]++;
    }
    p->num = cnt[p->level];
}

void doc_marker(Para *const *ps, int32_t i, char *o)
{
    static const char *const bul[5] = { "\xE2\x80\xA2", "o", "\xE2\x96\xAA", "\xE2\x80\x93", "\xC2\xBB" };
    static const uint8_t kinds[3] = { NF_DEC, NF_LALPHA, NF_LROMAN };
    static const uint8_t pf[6] = { PF_DEC, PF_DEC, PF_LALPHA, PF_UALPHA, PF_LROMAN, PF_UROMAN };   /* NF_* -> PF_* */
    const Para *p = ps[i];
    int f = p->nfmt, k = NF_KIND(f);
    o[0] = 0;
    if (p->list == LI_BULLET) {
        strcpy(o, bul[k >= 1 && k <= 5 ? k - 1 : p->level % 3]);
        return;
    }
    if (p->list != LI_NUMBER)
        return;
    if (!k)
        k = f & NF_LEGAL ? NF_DEC : kinds[p->level % 3];
    if (NF_SUF(f) == NF_PAREN2)
        strcpy(o, "(");
    if ((f & NF_LEGAL) && p->level > 0) {   /* Nummern der oberen Ebenen davor */
        int32_t up[LI_LEVELS], j;
        int l = p->level - 1, m;
        for (m = 0; m <= l; m++)
            up[m] = 1;
        for (j = i - 1; j >= 0 && l >= 0; j--)
            if (ps[j]->list == LI_NUMBER && ps[j]->level <= l) {
                up[ps[j]->level] = ps[j]->num;
                l = ps[j]->level - 1;
            }
        for (m = 0; m < p->level; m++) {
            doc_num_str(PF_DEC, up[m], o + strlen(o));
            strcat(o, ".");
            if (strlen(o) > 40)
                break;
        }
    }
    doc_num_str(pf[k <= NF_UROMAN ? k : NF_DEC], p->num, o + strlen(o));
    if (NF_SUF(f) == NF_DOT)
        strcat(o, ".");
    else if (NF_SUF(f) != NF_PLAIN)
        strcat(o, ")");
}

/* markierte Absaetze mit dem Nachbarn darueber (dir < 0) oder darunter tauschen; in Tabellen
   die Zeile, eine Nachbartabelle zaehlt als Ganzes */
int doc_move_paras(Doc *d, int dir)
{
    Pos a, b;
    int32_t s, e, ns, ne, t0, t1, i, k, n, dl;
    int r0 = 0, rn = 0, intbl;
    Frag f;
    doc_sel(d, &a, &b);
    if (b.p > a.p && b.o == 0)
        b.p--;
    s = a.p;
    e = b.p;
    intbl = d->p[s]->tbl != 0;
    if (intbl) {
        if (!doc_table_bounds(d, s, &t0, &t1) || e > t1)
            return 0;
        while (s > t0 && d->p[s - 1]->row == d->p[s]->row) s--;
        while (e < t1 && d->p[e + 1]->row == d->p[e]->row) e++;
        if (dir < 0) {
            if (s == t0) return 0;
            for (ne = ns = s - 1; ns > t0 && d->p[ns - 1]->row == d->p[ne]->row; ns--)
                ;
        } else {
            if (e == t1) return 0;
            for (ns = ne = e + 1; ne < t1 && d->p[ne + 1]->row == d->p[ns]->row; ne++)
                ;
        }
        r0 = d->p[dir < 0 ? ns : s]->row;
    } else {
        for (i = s; i <= e; i++)
            if (d->p[i]->tbl && (!doc_table_bounds(d, i, &t0, &t1) || t1 > e))
                return 0;
        ns = ne = dir < 0 ? s - 1 : e + 1;
        if (ns < 0 || ns >= d->n)
            return 0;
        if (d->p[ns]->tbl)
            doc_table_bounds(d, ns, &ns, &ne);
    }
    k = dir < 0 ? ns : s;               /* Anfang des Bereichs, dann Laenge */
    n = (e - s + 1) + (ne - ns + 1);
    if (!(f.p = malloc(n * sizeof(Para *))))
        return 0;
    f.n = 0;
    if (dir > 0)
        for (i = ns; i <= ne; i++) f.p[f.n++] = d->p[i];
    for (i = s; i <= e; i++) f.p[f.n++] = d->p[i];
    if (dir < 0)
        for (i = ns; i <= ne; i++) f.p[f.n++] = d->p[i];
    dl = dir < 0 ? -(ne - ns + 1) : ne - ns + 1;
    a = d->anchor;
    b = d->caret;
    if (!doc_replace_paras(d, k, n, &f)) {
        free(f.p);
        return 0;
    }
    free(f.p);
    if (intbl) {                        /* Zeilen neu numerieren */
        int prev = d->p[k]->row;
        for (i = k; i < k + n; i++) {
            if (d->p[i]->row != prev) {
                prev = d->p[i]->row;
                rn++;
            }
            d->p[i]->row = r0 + rn;
        }
    }
    a.p += dl;
    b.p += dl;
    if (a.p >= d->n) a.p = d->n - 1, a.o = d->p[a.p]->len;
    if (b.p >= d->n) b.p = d->n - 1, b.o = d->p[b.p]->len;
    d->anchor = a;
    d->caret = b;
    if (d->nundo)
        d->undo[d->nundo - 1]->c_after = b;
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
        para_restyle(d->p[i], style);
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
        case PF_LSP:  p->lsp = v; p->lex = 0; break;
        case PF_LEX:  p->lex = v; break;
        case PF_TABS: p->tabs = v; break;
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

/* leere Zelle; Rahmen, Hoehe und Ausrichtung wie in like */
static Para *cell_para(int row, int col, int cx, int cw, const Para *like)
{
    Para *q = para_new(NULL, NULL, 0, ST_NORMAL);
    if (q) {
        q->lsp = 0;
        if (like) {
            q->bdr = like->bdr;
            q->rht = like->rht;
            q->tfl = like->tfl & (TF_CENTER | TF_BOTTOM);
        }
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
            neu[k] = cell_para(r, cc, cur->lind + x0, x1 - x0, NULL);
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
                        out[nout++] = cell_para(rr, row[j].col, row[j].cx, row[j].cw, d->p[row[j].s]);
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
                    out[nout++] = cell_para(row[0].row + 1, row[j].col, row[j].cx, row[j].cw, d->p[row[j].s]);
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

/* Bereich neu [t0..t1] ersetzen: out gehoert danach dem Dokument */
static int tbl_replace(Doc *d, int32_t t0, int32_t t1, Para **out, int32_t nout, int32_t caret)
{
    int32_t i;
    for (i = 0; i < nout && out[i]; i++)
        ;
    if (i < nout || !undo_push(d, t0, t1 - t0 + 1, K_EDIT) || !splice(d, t0, t1 - t0 + 1, out, nout, NULL)) {
        for (i = 0; i < nout; i++)
            para_free(out[i]);
        return 0;
    }
    set_chg(d, t0, t1 - t0 + 1, nout);
    d->caret.p = caret < d->n ? caret : d->n - 1;
    d->caret.o = 0;
    d->anchor = d->caret;
    d->pend_valid = 0;
    undo_commit(d, nout, K_EDIT);
    return 1;
}

/* markierte Zellen (Rechteck zwischen Anfang und Ende der Auswahl) verbinden. In jeder Zeile
   waechst die erste Zelle ueber die anderen; untereinander bleiben die unteren Zellen als
   leere, verbundene Zellen (TF_VM) stehen. Der Inhalt kommt in die Zelle oben links */
int doc_table_merge(Doc *d)
{
    Pos a, b;
    int32_t t0, t1, i, j, nout = 0, at = 0;
    int r0, r1, x0, x1, r, gone = 0, first, ok, cells = 0;
    Para **out;
    doc_sel(d, &a, &b);
    if (!doc_table_bounds(d, a.p, &t0, &t1) || b.p > t1)
        return 0;
    r0 = d->p[a.p]->row;
    r1 = d->p[b.p]->row;
    x0 = d->p[a.p]->cx < d->p[b.p]->cx ? d->p[a.p]->cx : d->p[b.p]->cx;
    x1 = d->p[a.p]->cx + d->p[a.p]->cw;
    if (d->p[b.p]->cx + d->p[b.p]->cw > x1)
        x1 = d->p[b.p]->cx + d->p[b.p]->cw;
#define IN_SEL(q) ((q)->row >= r0 && (q)->row <= r1 && (q)->cx >= x0 && (q)->cx + (q)->cw <= x1 + 8)
    for (r = r0; r <= r1; r++) {        /* jede Zeile muss den Bereich genau fuellen */
        int w = 0;
        for (i = t0; i <= t1; i++)
            if (d->p[i]->row == r && IN_SEL(d->p[i]) && (i == t0 || !same_cell(d->p[i - 1], d->p[i]))) {
                w += d->p[i]->cw;
                cells++;
            }
        if (w < x1 - x0 - 8 * cells)
            return 0;
    }
    if (cells < 2 || !(out = calloc(t1 - t0 + 2, sizeof(Para *))))
        return 0;
    r = -1;
    first = 0;
    for (i = t0; i <= t1; i++) {
        Para *p = d->p[i], *q;
        if (p->row != r) {
            r = p->row;
            gone = 0;
            first = 0;
        }
        if (!IN_SEL(p)) {
            if ((q = out[nout++] = para_dup(p)))
                q->col -= gone;
            continue;
        }
        if (i > t0 && same_cell(d->p[i - 1], p))
            continue;                   /* Zelle ist schon verarbeitet */
        if (first++) {
            gone++;
            continue;
        }
        if (r == r0) {                  /* oben links: aller Text der Auswahl */
            int32_t n0 = nout;
            at = t0 + nout;
            for (j = i; j <= t1; j++)
                if (IN_SEL(d->p[j]) && d->p[j]->len)
                    out[nout++] = para_dup(d->p[j]);
            if (nout == n0)
                out[nout++] = para_dup(p);
            for (j = n0; j < nout; j++)
                if ((q = out[j])) {
                    q->row = r0;
                    q->col = p->col;
                    q->cx = x0;
                    q->cw = x1 - x0;
                    q->shd = p->shd;
                    q->bdr = p->bdr;
                    q->rht = p->rht;
                    q->tfl = p->tfl;
                }
        } else {
            q = out[nout++] = cell_para(r, p->col, x0, x1 - x0, p);
            if (q) {
                q->shd = d->p[a.p]->shd;
                q->tfl |= TF_VM;
            }
        }
    }
#undef IN_SEL
    ok = tbl_replace(d, t0, t1, out, nout, at);
    free(out);
    return ok;
}

/* Zelle an der Schreibmarke in cols Spalten teilen; ist sie nach unten verbunden, wird
   zuerst dieser Verbund geloest */
int doc_table_split(Doc *d, int cols)
{
    int32_t t0, t1, i, nout = 0, vm = 0;
    Para *cur = d->p[d->caret.p], **out;
    int row = cur->row, col = cur->col, cx = cur->cx, cw = cur->cw, k, ok, r;
    if (!doc_table_bounds(d, d->caret.p, &t0, &t1))
        return 0;
    for (r = row, i = t0; i <= t1; i++)
        if (d->p[i]->row == r + 1 && d->p[i]->cx == cx && (d->p[i]->tfl & TF_VM))
            r++, vm++;
    if (vm) {
        if (!undo_push(d, t0, t1 - t0 + 1, K_EDIT))
            return 0;
        for (i = t0; i <= t1; i++) {
            Para *p = d->p[i];
            if (p->row > row && p->row <= r && p->cx == cx)
                p->tfl &= ~TF_VM;
            p->nl = 0;
        }
        set_chg(d, t0, t1 - t0 + 1, t1 - t0 + 1);
        undo_commit(d, t1 - t0 + 1, K_EDIT);
        return 1;
    }
    if (cols < 2 || cols > 20 || cw / cols < 200 || !(out = calloc(t1 - t0 + 1 + cols, sizeof(Para *))))
        return 0;
    for (i = t0; i <= t1; i++) {
        Para *p = d->p[i], *q = para_dup(p);
        out[nout++] = q;
        if (!q || p->row != row || p->col < col)
            continue;
        if (p->col > col) {
            q->col += cols - 1;
            continue;
        }
        q->cw = cw / cols;
        if (i == t1 || !same_cell(p, d->p[i + 1]))
            for (k = 1; k < cols; k++)
                out[nout++] = cell_para(row, col + k, cx + cw * k / cols, cw * (k + 1) / cols - cw * k / cols, p);
    }
    ok = tbl_replace(d, t0, t1, out, nout, d->caret.p);
    free(out);
    return ok;
}

int doc_table_prop(Doc *d, int what, int v)
{
    Pos a, b;
    int32_t t0, t1, i;
    int r0, r1;
    doc_sel(d, &a, &b);
    if (!doc_table_bounds(d, a.p, &t0, &t1))
        return 0;
    if (b.p > t1) b.p = t1;
    r0 = d->p[a.p]->row;
    r1 = d->p[b.p]->row;
    if (!undo_push(d, t0, t1 - t0 + 1, K_EDIT))
        return 0;
    for (i = t0; i <= t1; i++) {
        Para *p = d->p[i];
        int in = (i >= a.p && i <= b.p) || same_cell(p, d->p[a.p]) || same_cell(p, d->p[b.p]);
        p->nl = 0;
        if (what == TP_BORDER)
            p->bdr = v ? 0 : BD_BOX;
        else if (what == TP_VALIGN && in)
            p->tfl = (p->tfl & ~(TF_CENTER | TF_BOTTOM)) | v;
        else if (what == TP_HEIGHT && p->row >= r0 && p->row <= r1)
            p->rht = v;
        else if (what == TP_HEAD) {     /* Kopfzeilen: von oben bis zur markierten Zeile */
            if (p->row <= (v ? r1 : 0x7FFF))
                p->tfl = v ? p->tfl | TF_HEAD : p->tfl & ~TF_HEAD;
        }
    }
    set_chg(d, t0, t1 - t0 + 1, t1 - t0 + 1);
    undo_commit(d, t1 - t0 + 1, K_EDIT);
    return 1;
}

int doc_table_select(Doc *d, int what)
{
    int32_t t0, t1, s = d->caret.p, e = s;
    if (!doc_table_bounds(d, s, &t0, &t1))
        return 0;
    if (what == TS_TABLE)
        s = t0, e = t1;
    else {
        while (s > t0 && (what == TS_ROW ? d->p[s - 1]->row == d->p[e]->row : same_cell(d->p[s - 1], d->p[e]))) s--;
        while (e < t1 && (what == TS_ROW ? d->p[e + 1]->row == d->p[s]->row : same_cell(d->p[e + 1], d->p[s]))) e++;
    }
    d->anchor.p = s;
    d->anchor.o = 0;
    d->caret.p = e;
    d->caret.o = d->p[e]->len;
    d->undo_break = 1;
    return 1;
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
    int utf8, greek = enc == ENC_GREEK || (enc == ENC_AUTO && doc_enc8 == ENC_GREEK);
    if (!f)
        return NULL;
    if (len >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) {
        i = 3;                      /* BOM */
        enc = ENC_UTF8;
    }
    utf8 = enc == ENC_UTF8 || (enc == ENC_AUTO && is_utf8(s + i, len - i));
    if (enc_out)
        *enc_out = utf8 ? ENC_UTF8 : greek ? ENC_GREEK : ENC_LATIN1;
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
            if (!utf8 && greek && c >= 0xA0 && !(c = doc_from_8859_7((uint8_t)c)))
                c = 0xFFFD;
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

int frag_fits(const Frag *f, int enc)
{
    int32_t i, j;
    if (enc == ENC_UTF8)
        return 1;
    for (i = 0; i < f->n; i++)
        for (j = 0; j < f->p[i]->len; j++) {
            wch c = f->p[i]->t[j];
            if (c == LBR || IS_IMG(c) || IS_MARK(c))
                continue;
            if (enc == ENC_GREEK ? !doc_to_8859_7(c) : c > 255)
                return 0;
        }
    return 1;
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
            if (c == LBR) c = '\n';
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
            } else if (enc == ENC_GREEK)
                *q++ = doc_to_8859_7(c) ? doc_to_8859_7(c) : '?';
            else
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
            q->bdr = q->tfl = 0;
            q->rht = 0;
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
            Para *q = cell_para(i - a.p, c, p->lind + x0, x1 - x0, NULL);
            if (!q)
                goto fail;
            f.p[f.n++] = q;
            while (e < p->len && p->t[e] != '\t')
                e++;
            if (s < p->len) {
                para_restyle(q, p->style);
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
    doc_num_str(d->pgfmt, n - 1 + (d->pgstart > 0 ? d->pgstart : 1), out);
}

void doc_num_str(int pf, long v, char *out)
{
    static const char *const rs[13] = { "m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i" };
    static const int rv[13] = { 1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1 };
    int k, up = pf == PF_UROMAN || pf == PF_UALPHA;
    char *o = out;
    if (v < 1 || v > 3999 || pf == PF_DEC) {
        sprintf(out, "%ld", v);
        return;
    }
    if (pf == PF_LROMAN || pf == PF_UROMAN) {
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
