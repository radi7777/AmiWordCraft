/*
 * export.c - Dokument als Markdown oder RTF ausgeben (portabel, Host-Tests).
 * Markdown: Ueberschriften (#), Listen (- / 1.), **fett**, *kursiv*, ~~durch~~.
 * RTF: Absatzformat, Listen mit Aufzaehlungszeichen bzw. Nummer, Zeichen-
 * format, Farben, Seiteneinrichtung; Unicode ueber \uN.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "export.h"

typedef struct SB { char *b; int32_t n, cap; int err; } SB;

static void sb_n(SB *s, const char *p, int32_t n)
{
    if (s->err) return;
    if (s->n + n + 1 > s->cap) {
        int32_t c = s->cap * 2 + n + 1024;
        char *nb = realloc(s->b, c);
        if (!nb) { s->err = 1; return; }
        s->b = nb;
        s->cap = c;
    }
    memcpy(s->b + s->n, p, n);
    s->n += n;
    s->b[s->n] = 0;
}
static void sb_s(SB *s, const char *p) { sb_n(s, p, strlen(p)); }
static void sb_i(SB *s, const char *fmt, long v)
{
    char b[64];
    sprintf(b, fmt, v);
    sb_s(s, b);
}
static void sb_utf8(SB *s, wch c)
{
    char b[3];
    int n = 0;
    if (c < 0x80) b[n++] = c;
    else if (c < 0x800) { b[n++] = 0xC0 | (c >> 6); b[n++] = 0x80 | (c & 63); }
    else { b[n++] = 0xE0 | (c >> 12); b[n++] = 0x80 | ((c >> 6) & 63); b[n++] = 0x80 | (c & 63); }
    sb_n(s, b, n);
}

static uint8_t *done(SB *s, int32_t *len)
{
    if (s->err) {
        free(s->b);
        return NULL;
    }
    if (!s->b) sb_s(s, "");
    *len = s->n;
    return (uint8_t *)s->b;
}

/* Tabelle: Zelle i ist nach unten mit so vielen Zeilen verbunden (1 = allein) */
static int row_span(Doc *d, int32_t i)
{
    int n = 1, r = d->p[i]->row, cx = d->p[i]->cx;
    for (i++; i < d->n && d->p[i]->tbl && d->p[i]->row >= r; i++)
        if (d->p[i]->row == r + n && d->p[i]->cx == cx && (d->p[i]->tfl & TF_VM))
            n++;
        else if (d->p[i]->row > r + n)
            break;
    return n;
}
/* und ueber so viele Spalten breit: Zellgrenzen anderer Zeilen darin */
static int col_span(Doc *d, int32_t i)
{
    int n = 1, k, m = 0, x0 = d->p[i]->cx, x1 = x0 + d->p[i]->cw, e[64];
    int32_t j = i;
    while (j > 0 && d->p[j - 1]->tbl && d->p[j - 1]->row <= d->p[j]->row)
        j--;
    for (; j < d->n && d->p[j]->tbl && (j <= i || d->p[j]->row >= d->p[j - 1]->row); j++) {
        int x = d->p[j]->cx;
        if (x <= x0 + 8 || x >= x1 - 8)
            continue;
        for (k = 0; k < m && (e[k] < x - 8 || e[k] > x + 8); k++)
            ;
        if (k == m && m < 64) {
            e[m++] = x;
            n++;
        }
    }
    return n;
}

/* Adresse ohne Leerzeichen/Klammern (Markdown) bzw. ohne RTF-Steuerzeichen */
static void sb_url(SB *s, const char *u, int rtf)
{
    char e[4];
    for (; u && *u; u++) {
        if (!rtf && (*u == ' ' || *u == '(' || *u == ')' || *u == '<' || *u == '>')) {
            sprintf(e, "%%%02lX", (unsigned long)(unsigned char)*u);    /* ohne l nur 16 Bit */
            sb_s(s, e);
        } else if (rtf && (*u == '\\' || *u == '{' || *u == '}' || *u == '"')) {
            if (*u != '"') {
                e[0] = '\\'; e[1] = *u; e[2] = 0;
                sb_s(s, e);
            }
        } else {
            e[0] = *u; e[1] = 0;
            sb_s(s, e);
        }
    }
}

/* UTF-8 -> Zeichen (fuer Fussnotentexte) */
static wch u8next(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    wch c = *s++;
    if (c >= 0xE0 && s[0] && s[1]) { c = ((c & 15) << 12) | ((s[0] & 63) << 6) | (s[1] & 63); s += 2; }
    else if (c >= 0xC0 && s[0]) { c = ((c & 31) << 6) | (s[0] & 63); s++; }
    *p = (const char *)s;
    return c;
}

/* ---------- Markdown ---------- */
static int md_flags(uint16_t a) { return fmt_get(a)->flags & (A_BOLD | A_ITALIC | A_STRIKE); }

static void md_marks(SB *s, int f, int open)
{
    /* oeffnen: ** * ~~, schliessen umgekehrt */
    if (open) {
        if (f & A_BOLD) sb_s(s, "**");
        if (f & A_ITALIC) sb_s(s, "*");
        if (f & A_STRIKE) sb_s(s, "~~");
    } else {
        if (f & A_STRIKE) sb_s(s, "~~");
        if (f & A_ITALIC) sb_s(s, "*");
        if (f & A_BOLD) sb_s(s, "**");
    }
}

uint8_t *export_md(Doc *d, int32_t *len)
{
    SB s;
    int32_t i, j, cnt[LI_LEVELS];
    int prev_list = 0, nfn = 0, fnl[FN_MAX];
    memset(&s, 0, sizeof(s));
    memset(cnt, 0, sizeof(cnt));
    for (i = 0; i < d->n; i++) {
        const Para *p = d->p[i];
        int cur = 0, lk = 0;
        int cstart = p->tbl && (i == 0 || !same_cell(d->p[i - 1], p));
        int rstart = p->tbl && (i == 0 || !d->p[i - 1]->tbl || d->p[i - 1]->row != p->row);
        int tstart = rstart && (i == 0 || !d->p[i - 1]->tbl || d->p[i - 1]->row > p->row);
        int cend = p->tbl && (i == d->n - 1 || !same_cell(p, d->p[i + 1]));
        int rend = p->tbl && (i == d->n - 1 || !d->p[i + 1]->tbl || d->p[i + 1]->row != p->row);
        para_count(d->p, i, cnt);
        if (p->tbl) {                   /* Tabelle: | a | b |, nach Zeile 0 die Trennzeile */
            if (tstart && i > 0)
                sb_s(&s, "\n");
            sb_s(&s, cstart ? (rstart ? "| " : " ") : " ");
        } else {
        if (i > 0 && !(p->list && prev_list))
            sb_s(&s, "\n");
        prev_list = p->list != LI_NONE;
        if (p->style == ST_TITLE || p->style == ST_HEAD1) sb_s(&s, "# ");
        else if (ST_IS_HEAD(p->style)) sb_s(&s, &"###### "[ST_HEAD6 - p->style]);
        else if (p->style == ST_QUOTE) sb_s(&s, "> ");
        if (p->list) {
            for (j = 0; j < p->level; j++) sb_s(&s, "   ");
            if (p->list == LI_BULLET) sb_s(&s, "- ");
            else sb_i(&s, "%ld. ", (long)p->num);
        }
        }
        for (j = 0; j < p->len; j++) {
            wch c = p->t[j];
            int f = md_flags(p->a[j]);
            if (IS_IMG(c) || IS_CM(c) || IS_BM(c) || fmt_get(p->a[j])->rev == REV_DEL)  /* keine Bilder, Kommentare, geloeschter Text */
                continue;
            if (IS_NOTE(c)) {               /* [^n], Text am Ende (Endnoten ebenso) */
                if (nfn < FN_MAX)
                    fnl[nfn++] = NOTE_ID(c);
                sb_i(&s, "[^%ld]", (long)nfn);
                continue;
            }
            if (fmt_get(p->a[j])->link != lk) {     /* [Text](Adresse) */
                md_marks(&s, cur, 0);
                cur = 0;
                if (lk) {
                    sb_s(&s, "](");
                    sb_url(&s, doc_link_url(lk), 0);
                    sb_s(&s, ")");
                }
                if ((lk = fmt_get(p->a[j])->link))
                    sb_s(&s, "[");
            }
            if (c == LBR) {                 /* Zeilenumbruch: zwei Leerzeichen am Zeilenende, in Tabellen <br> */
                md_marks(&s, cur, 0);
                cur = 0;
                sb_s(&s, p->tbl ? "<br>" : "  \n");
                continue;
            }
            if (c == ' ' || c == '\t') {
                /* Leerzeichen: nur behalten, was das naechste Wort fortsetzt -
                 * Markdown erlaubt kein "** " vor dem Schliessen */
                int32_t k = j;
                while (k < p->len && (p->t[k] == ' ' || p->t[k] == '\t')) k++;
                f = cur & (k < p->len ? md_flags(p->a[k]) : 0);
            }
            if (f != cur) {
                md_marks(&s, cur & ~f, 0);
                md_marks(&s, f & ~cur, 1);
                cur = f;
            }
            if (c == '*' || c == '_' || c == '`' || c == '\\' || c == '[' || c == ']' || c == '~' ||
                (c == '#' && j == 0) || (c == '|' && p->tbl))
                sb_s(&s, "\\");
            sb_utf8(&s, p->tbl && c == '\t' ? ' ' : c);
        }
        md_marks(&s, cur, 0);
        if (lk) {
            sb_s(&s, "](");
            sb_url(&s, doc_link_url(lk), 0);
            sb_s(&s, ")");
        }
        if (p->tbl) {
            if (cend)
                sb_s(&s, " |");
            if (rend) {
                sb_s(&s, "\n");
                if (p->row == 0) {      /* Kopfzeile abschliessen */
                    int32_t k;
                    sb_s(&s, "|");
                    for (k = i; k >= 0 && d->p[k]->tbl && d->p[k]->row == 0; k--)
                        if (k == 0 || !same_cell(d->p[k - 1], d->p[k]))
                            sb_s(&s, "---|");
                    sb_s(&s, "\n");
                }
            }
            continue;
        }
        sb_s(&s, "\n");
    }
    for (i = 0; i < nfn; i++) {         /* Fussnoten: [^n]: Text */
        const char *t = doc_fn_text(fnl[i]);
        sb_i(&s, i ? "[^%ld]: " : "\n[^%ld]: ", (long)i + 1);
        while (*t) {
            wch c = u8next(&t);
            sb_utf8(&s, c);
        }
        sb_s(&s, "\n");
    }
    return done(&s, len);
}

/* ---------- RTF ---------- */
#define NCOL 64
static uint32_t cols[NCOL];
static int ncol;

static int col_idx(uint32_t c)
{
    int i;
    for (i = 0; i < ncol; i++)
        if (cols[i] == c)
            return i + 1;
    if (ncol < NCOL) {
        cols[ncol++] = c;
        return ncol;
    }
    return 0;
}

static void rtf_ch(SB *s, wch c);
static void rtf_fn(SB *s, int id, int en)   /* Fuss-/Endnote mit automatischer Nummer */
{
    const char *t = doc_fn_text(id);
    sb_s(s, en ? "{\\super\\chftn}{\\footnote\\ftnalt\\pard\\plain\\fs20 {\\super\\chftn} "
               : "{\\super\\chftn}{\\footnote\\pard\\plain\\fs20 {\\super\\chftn} ");
    while (*t)
        rtf_ch(s, u8next(&t));
    sb_s(s, "}");
}

static void rtf_ch(SB *s, wch c)
{
    if (IS_BM(c)) {                     /* Textmarke */
        const char *n = doc_bm_name(BM_ID(c));
        sb_s(s, "{\\*\\bkmkstart ");
        while (*n)
            rtf_ch(s, u8next(&n));
        sb_s(s, "}{\\*\\bkmkend ");
        n = doc_bm_name(BM_ID(c));
        while (*n)
            rtf_ch(s, u8next(&n));
        sb_s(s, "}");
        return;
    }
    if (IS_CM(c)) {                     /* Kommentar als RTF-Anmerkung */
        const char *t = doc_cm_text(CM_ID(c)), *a = doc_cm_author(CM_ID(c));
        sb_s(s, "{\\*\\atnauthor ");
        while (*a)
            rtf_ch(s, u8next(&a));
        sb_s(s, "}\\chatn{\\*\\annotation\\pard\\plain ");
        while (*t)
            rtf_ch(s, u8next(&t));
        sb_s(s, "}");
        return;
    }
    if (IS_NOTE(c)) {
        rtf_fn(s, NOTE_ID(c), IS_EN(c));
        return;
    }
    if (IS_IMG(c)) {                    /* RTF kennt PNG und JPEG */
        Img *im = doc_img(IMG_ID(c));
        int32_t k;
        if (!im || (strcmp(im->ext, "png") && strcmp(im->ext, "jpeg")))
            return;
        sb_s(s, im->ext[0] == 'p' ? "{\\pict\\pngblip" : "{\\pict\\jpegblip");
        sb_i(s, "\\picw%ld", (long)im->w / 15);
        sb_i(s, "\\pich%ld", (long)im->h / 15);
        sb_i(s, "\\picwgoal%ld", (long)im->w);
        sb_i(s, "\\pichgoal%ld\r\n", (long)im->h);
        for (k = 0; k < im->len; k++) {
            static const char hx[] = "0123456789abcdef";
            char b[2] = { hx[im->data[k] >> 4], hx[im->data[k] & 15] };
            sb_n(s, b, 2);
            if ((k & 63) == 63)
                sb_s(s, "\r\n");
        }
        sb_s(s, "}");
        return;
    }
    if (c == '\\' || c == '{' || c == '}') {
        char b[3] = { '\\', (char)c, 0 };
        sb_s(s, b);
    } else if (c == '\t')
        sb_s(s, "\\tab ");
    else if (c == LBR)
        sb_s(s, "\\line ");
    else if (c < 0x80)
        sb_n(s, (const char *)&(char){ (char)c }, 1);
    else
        sb_i(s, "\\u%ld?", (long)(int16_t)c);
}

uint8_t *export_rtf(Doc *d, int32_t *len)
{
    SB s;
    int32_t i, j, cnt[LI_LEVELS];
    static const int hcol = 0x0F4761;
    static uint8_t used[FACE_MAX];
    memset(&s, 0, sizeof(s));
    memset(cnt, 0, sizeof(cnt));
    /* Farbtabelle: Ueberschriftenblau und alle Textfarben */
    ncol = 0;
    col_idx(hcol);
    memset(used, 0, sizeof(used));
    for (i = 0; i < d->n; i++) {
        if (d->p[i]->shd)
            col_idx(d->p[i]->shd & 0xFFFFFF);
        if (d->p[i]->style < ST_NUM) {
            const StyDef *sd = &doc_sty[d->p[i]->style];
            if (sd->color) col_idx(sd->color & 0xFFFFFF);
            used[sd->face] = 1;
        }
        for (j = 0; j < d->p[i]->len; j++) {
            const Fmt *f = fmt_get(d->p[i]->a[j]);
            if (f->color) col_idx(f->color & 0xFFFFFF);
            if (f->hilite) col_idx(hl_rgb[f->hilite]);
            used[f->face] = 1;
        }
    }
    /* Schrifttabelle: f0/f1 wie die Vorlagen, f2.. die Schriften der Zeichen (nur ASCII-Namen) */
    sb_s(&s, "{\\rtf1\\ansi\\ansicpg1252\\deff0\\uc1{\\fonttbl{\\f0\\fswiss Aptos;}{\\f1\\fswiss Aptos Display;}");
    for (i = 1; i < FACE_MAX; i++)
        if (used[i] && doc_face_name(i)) {
            const char *n = doc_face_name(i);
            sb_i(&s, "{\\f%ld\\fnil ", (long)i + 1);
            for (; *n; n++)
                if (*n >= 32 && *n < 127 && *n != ';' && *n != '{' && *n != '}' && *n != '\\')
                    sb_n(&s, n, 1);
            sb_s(&s, ";}");
        }
    sb_s(&s, "}\r\n{\\colortbl;");
    for (i = 0; i < ncol; i++) {
        sb_i(&s, "\\red%ld", (long)(cols[i] >> 16 & 255));
        sb_i(&s, "\\green%ld", (long)(cols[i] >> 8 & 255));
        sb_i(&s, "\\blue%ld;", (long)(cols[i] & 255));
    }
    sb_s(&s, "}\r\n");
    sb_i(&s, "\\paperw%ld", (long)d->pg_w);
    sb_i(&s, "\\paperh%ld", (long)d->pg_h);
    sb_i(&s, "\\margl%ld", (long)d->m_l);
    sb_i(&s, "\\margr%ld", (long)d->m_r);
    sb_i(&s, "\\margt%ld", (long)d->m_t);
    sb_i(&s, "\\margb%ld", (long)d->m_b);
    if (d->pg_w > d->pg_h) sb_s(&s, "\\landscape");
    sb_s(&s, "\\deftab709\r\n");
    for (i = 0; i < d->n; i++) {
        const Para *p = d->p[i];
        int st = p->style, pt = doc_style_pt(st), head = ST_IS_HEAD(st);
        int sb = p->sb >= 0 ? p->sb : doc_style_sb(st), sa = p->sa >= 0 ? p->sa : doc_style_sa(st);
        int li = p->lind > 0 ? p->lind : 0, fi = p->find != -1 ? p->find : 0;
        para_count(d->p, i, cnt);
        if (p->list) {
            li = p->lind + 720 * p->level + 360;
            fi = p->find < 0 ? p->find : -360;
            if (li < 0) li = 0;
        }
        if (p->tbl && (i == 0 || !d->p[i - 1]->tbl || d->p[i - 1]->row != p->row)) {
            int32_t k;                  /* Zeilendefinition: rechte Kanten der Zellen */
            sb_s(&s, "\\trowd\\trgaph108");
            if (p->rht > 0) sb_i(&s, "\\trrh%ld", (long)p->rht);
            if (p->tfl & TF_HEAD) sb_s(&s, "\\trhdr");
            for (k = i; k < d->n && d->p[k]->tbl && d->p[k]->row == p->row; k++)
                if (k == i || !same_cell(d->p[k - 1], d->p[k])) {
                    static const char *const brd[4] = { "t", "l", "b", "r" };
                    static const uint8_t bit[4] = { BD_TOP, BD_LEFT, BD_BOTTOM, BD_RIGHT };
                    int b;
                    if (d->p[k]->tfl & TF_VM) sb_s(&s, "\\clvmrg");
                    else if (row_span(d, k) > 1) sb_s(&s, "\\clvmgf");
                    if (d->p[k]->tfl & TF_CENTER) sb_s(&s, "\\clvertalc");
                    else if (d->p[k]->tfl & TF_BOTTOM) sb_s(&s, "\\clvertalb");
                    for (b = 0; b < 4; b++) {
                        if (d->p[k]->bdr & bit[b])
                            continue;
                        sb_s(&s, "\\clbrdr");
                        sb_s(&s, brd[b]);
                        sb_s(&s, "\\brdrs\\brdrw10");
                    }
                    if (d->p[k]->shd) sb_i(&s, "\\clcbpat%ld", (long)col_idx(d->p[k]->shd & 0xFFFFFF));
                    sb_i(&s, "\\cellx%ld", (long)(d->p[k]->cx + d->p[k]->cw));
                }
            sb_s(&s, "\r\n");
        }
        sb_s(&s, "\\pard\\plain");
        if (p->tbl) sb_s(&s, "\\intbl");
        if (p->pbb && i > 0) sb_s(&s, "\\pagebb");
        if (head || (p->keep & KP_NEXT)) sb_s(&s, "\\keepn");
        if (p->keep & KP_LINES) sb_s(&s, "\\keep");
        if (p->keep & KP_CTX) sb_s(&s, "\\contextualspace");
        sb_s(&s, p->align == AL_CENTER ? "\\qc" : p->align == AL_RIGHT ? "\\qr" : p->align == AL_JUSTIFY ? "\\qj" : "\\ql");
        if (li) sb_i(&s, "\\li%ld", (long)li);
        if (p->rind > 0) sb_i(&s, "\\ri%ld", (long)p->rind);
        if (fi) sb_i(&s, "\\fi%ld", (long)fi);
        if (!p->tbl) {
            if (p->bdr & BD_TOP) sb_s(&s, "\\brdrt\\brdrs\\brdrw10\\brsp20");
            if (p->bdr & BD_LEFT) sb_s(&s, "\\brdrl\\brdrs\\brdrw10\\brsp80");
            if (p->bdr & BD_BOTTOM) sb_s(&s, "\\brdrb\\brdrs\\brdrw10\\brsp20");
            if (p->bdr & BD_RIGHT) sb_s(&s, "\\brdrr\\brdrs\\brdrw10\\brsp80");
            if (p->shd) sb_i(&s, "\\cbpat%ld", (long)col_idx(p->shd & 0xFFFFFF));
        }
        sb_i(&s, "\\sb%ld", (long)sb);
        sb_i(&s, "\\sa%ld", (long)sa);
        if (p->lex) sb_i(&s, "\\sl%ld\\slmult0", -(long)p->lex);   /* RTF: negativ = genau */
        else if (p->lsp) sb_i(&s, "\\sl%ld\\slmult1", p->lsp * 240L / 100);
        for (j = 0; j < doc_tabs(p->tabs)->n; j++) {
            static const char *const al[4] = { "", "\\tqc", "\\tqr", "\\tqdec" };
            static const char *const ld[4] = { "", "\\tldot", "\\tlhyph", "\\tlul" };
            const TabStop *t = &doc_tabs(p->tabs)->t[j];
            sb_s(&s, al[t->al & 3]);
            sb_s(&s, ld[t->ld & 3]);
            sb_i(&s, "\\tx%ld", (long)t->pos);
        }
        {
            const StyDef *sd = &doc_sty[st < ST_NUM ? st : 0];
            if (sd->face && doc_face_name(sd->face)) sb_i(&s, "\\f%ld", (long)sd->face + 1);
            else sb_s(&s, ST_IS_DISPLAY(st) ? "\\f1" : "\\f0");
            if (sd->color) sb_i(&s, "\\cf%ld", (long)col_idx(sd->color & 0xFFFFFF));
            else if (head) sb_s(&s, "\\cf1");
            if (sd->fl & SF_BOLD) sb_s(&s, "\\b");
            if (sd->fl & SF_ITALIC) sb_s(&s, "\\i");
        }
        sb_i(&s, "\\fs%ld ", pt * 2L);
        if (p->list) {
            char mk[64];
            const char *m = mk;
            doc_marker(d->p, i, mk);
            while (*m)
                rtf_ch(&s, u8next(&m));
            sb_s(&s, "\\tab ");
        }
        j = 0;
        while (j < p->len) {
            uint16_t a = p->a[j];
            const Fmt *f = fmt_get(a);
            int grp = f->flags || f->size || f->color || f->face || f->hilite || f->fx;
            if (f->link) {                  /* Hyperlink als Feld */
                sb_s(&s, "{\\field{\\*\\fldinst HYPERLINK \"");
                sb_url(&s, doc_link_url(f->link), 1);
                sb_s(&s, "\"}{\\fldrslt ");
            }
            if (grp) {
                sb_s(&s, "{");
                if (f->flags & A_BOLD) sb_s(&s, "\\b");
                if (f->flags & A_ITALIC) sb_s(&s, "\\i");
                if (f->fx & FX_DUNDER) sb_s(&s, "\\uldb");
                else if (f->flags & A_UNDER) sb_s(&s, "\\ul");
                if (f->fx & FX_DSTRIKE) sb_s(&s, "\\striked1");
                else if (f->flags & A_STRIKE) sb_s(&s, "\\strike");
                if (f->fx & FX_CAPS) sb_s(&s, "\\caps");
                if (f->fx & FX_SMALL) sb_s(&s, "\\scaps");
                if (f->flags & A_SUP) sb_s(&s, "\\super");
                if (f->flags & A_SUB) sb_s(&s, "\\sub");
                if (f->face && doc_face_name(f->face)) sb_i(&s, "\\f%ld", (long)f->face + 1);
                if (f->hilite) sb_i(&s, "\\highlight%ld", (long)col_idx(hl_rgb[f->hilite]));
                if (f->size) sb_i(&s, "\\fs%ld", f->size * 2L);
                if (f->color) sb_i(&s, "\\cf%ld", (long)col_idx(f->color & 0xFFFFFF));
                sb_s(&s, " ");
            }
            for (; j < p->len && p->a[j] == a; j++)
                if (f->rev != REV_DEL)      /* Endfassung: geloeschter Text entfaellt */
                    rtf_ch(&s, p->t[j]);
            if (grp) sb_s(&s, "}");
            if (f->link) sb_s(&s, "}}");
        }
        if (p->tbl && (i == d->n - 1 || !same_cell(p, d->p[i + 1]))) {
            sb_s(&s, "\\cell");
            if (i == d->n - 1 || !d->p[i + 1]->tbl || d->p[i + 1]->row != p->row)
                sb_s(&s, "\\row");
            sb_s(&s, "\r\n");
        } else
            sb_s(&s, "\\par\r\n");
    }
    sb_s(&s, "}\r\n");
    return done(&s, len);
}

/* ---------- HTML ---------- */
static void html_esc(SB *s, wch c)
{
    if (c == '<') sb_s(s, "&lt;");
    else if (c == '>') sb_s(s, "&gt;");
    else if (c == '&') sb_s(s, "&amp;");
    else if (c == '"') sb_s(s, "&quot;");
    else if (c == 0xA0) sb_s(s, "&nbsp;");
    else if (c == '\t') sb_s(s, "&emsp;");
    else if (c == LBR) sb_s(s, "<br>");
    else sb_utf8(s, c);
}
static void html_str(SB *s, const char *t)
{
    while (t && *t)
        html_esc(s, u8next(&t));
}
static void b64(SB *s, const uint8_t *d, int32_t n)
{
    static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int32_t i;
    char o[4];
    for (i = 0; i < n; i += 3) {
        uint32_t v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        o[0] = a[v >> 18 & 63];
        o[1] = a[v >> 12 & 63];
        o[2] = i + 1 < n ? a[v >> 6 & 63] : '=';
        o[3] = i + 2 < n ? a[v & 63] : '=';
        sb_n(s, o, 4);
    }
}
static int same_run(uint16_t x, uint16_t y)
{
    const Fmt *a = fmt_get(x), *b = fmt_get(y);
    return a->flags == b->flags && a->color == b->color && a->hilite == b->hilite && a->fx == b->fx &&
           a->size == b->size && a->link == b->link && a->face == b->face && a->rev == b->rev;
}
static void html_open(SB *s, const Fmt *f)
{
    if (f->link) {
        sb_s(s, "<a href=\"");
        html_str(s, doc_link_url(f->link));
        sb_s(s, "\">");
    }
    if (f->flags & A_BOLD) sb_s(s, "<b>");
    if (f->flags & A_ITALIC) sb_s(s, "<i>");
    if (f->flags & A_UNDER || f->fx & FX_DUNDER) sb_s(s, "<u>");
    if (f->flags & A_STRIKE || f->fx & FX_DSTRIKE) sb_s(s, "<s>");
    if (f->flags & A_SUB) sb_s(s, "<sub>");
    if (f->flags & A_SUP) sb_s(s, "<sup>");
    if ((f->color && !f->link) || f->hilite || f->size || f->face || f->fx & (FX_CAPS | FX_SMALL)) {
        sb_s(s, "<span style=\"");
        if (f->color && !f->link) { sb_i(s, "color:#%06lx;", (long)(f->color & 0xFFFFFF)); }
        if (f->hilite) sb_i(s, "background:#%06lx;", (long)hl_rgb[f->hilite]);
        if (f->size) sb_i(s, "font-size:%ldpt;", (long)f->size);
        if (f->face) { sb_s(s, "font-family:'"); html_str(s, doc_face_name(f->face)); sb_s(s, "';"); }
        if (f->fx & FX_CAPS) sb_s(s, "text-transform:uppercase;");
        if (f->fx & FX_SMALL) sb_s(s, "font-variant:small-caps;");
        sb_s(s, "\">");
    }
}
static void html_close(SB *s, const Fmt *f)
{
    if ((f->color && !f->link) || f->hilite || f->size || f->face || f->fx & (FX_CAPS | FX_SMALL)) sb_s(s, "</span>");
    if (f->flags & A_SUP) sb_s(s, "</sup>");
    if (f->flags & A_SUB) sb_s(s, "</sub>");
    if (f->flags & A_STRIKE || f->fx & FX_DSTRIKE) sb_s(s, "</s>");
    if (f->flags & A_UNDER || f->fx & FX_DUNDER) sb_s(s, "</u>");
    if (f->flags & A_ITALIC) sb_s(s, "</i>");
    if (f->flags & A_BOLD) sb_s(s, "</b>");
    if (f->link) sb_s(s, "</a>");
}

/* HTML5 mit eingebetteten Bildern (data:), Fuss-/Endnoten am Ende, Kommentare entfallen */
uint8_t *export_html(Doc *d, int32_t *len)
{
    SB s;
    int32_t i, j, cnt[LI_LEVELS];
    int lt[LI_LEVELS + 1], lio[LI_LEVELS + 1], depth = 0, nfn = 0, fnl[FN_MAX];
    static const char *const al[4] = { "", "center", "right", "justify" };
    memset(&s, 0, sizeof(s));
    memset(lio, 0, sizeof(lio));
    sb_s(&s, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\">\n<title>");
    html_str(&s, d->prop[PR_TITLE] ? d->prop[PR_TITLE] : "AmiWordCraft");
    sb_s(&s, "</title>\n");
    if (d->prop[PR_AUTHOR]) {
        sb_s(&s, "<meta name=\"author\" content=\"");
        html_str(&s, d->prop[PR_AUTHOR]);
        sb_s(&s, "\">\n");
    }
    sb_s(&s, "<style>body{font-family:'Source Sans 3',Calibri,sans-serif;font-size:11pt;max-width:42em;"
             "margin:2em auto;line-height:1.3}p{margin:0 0 8pt}h1.title{font-size:28pt;font-weight:normal}"
             "table{border-collapse:collapse}td{border:1px solid #888;padding:2pt 6pt;vertical-align:top}"
             "td p{margin:0}\n");
    memset(cnt, 0, sizeof(cnt));
    for (i = ST_HEAD1; i < ST_NUM; i++) {   /* Vorlagen: h1..h6, die anderen als Klasse */
        const StyDef *sd = &doc_sty[i];
        if (i >= ST_USER && !sd->name)
            continue;
        if (ST_IS_HEAD(i)) sb_i(&s, "h%ld{", (long)(i - ST_HEAD1 + 1));
        else sb_i(&s, "p.s%ld{", (long)i);
        sb_i(&s, "font-size:%ldpt;", (long)doc_style_pt(i));
        sb_i(&s, "margin:%ldpt 0 ", (long)doc_style_sb(i) / 20);
        sb_i(&s, "%ldpt;", (long)doc_style_sa(i) / 20);
        sb_s(&s, sd->fl & SF_BOLD ? "font-weight:bold;" : "font-weight:normal;");
        if (sd->fl & SF_ITALIC) sb_s(&s, "font-style:italic;");
        if (sd->color || ST_IS_HEAD(i)) sb_i(&s, "color:#%06lx;", (long)(sd->color ? sd->color & 0xFFFFFF : 0x0F4761));
        sb_s(&s, "}\n");
    }
    sb_s(&s, "</style>\n</head><body>\n");
    for (i = 0; i < d->n; i++) {
        const Para *p = d->p[i];
        static const char *const hn[6] = { "h1", "h2", "h3", "h4", "h5", "h6" };
        const char *tag = "p", *cls = "";
        char cbuf[24];
        int want = p->list && !p->tbl ? p->level + 1 : 0;
        int cstart = p->tbl && (i == 0 || !same_cell(d->p[i - 1], p));
        int rstart = p->tbl && (i == 0 || !d->p[i - 1]->tbl || d->p[i - 1]->row != p->row);
        int tstart = rstart && (i == 0 || !d->p[i - 1]->tbl || d->p[i - 1]->row > p->row);
        int cend = p->tbl && (i == d->n - 1 || !same_cell(p, d->p[i + 1]));
        int rend = p->tbl && (i == d->n - 1 || !d->p[i + 1]->tbl || d->p[i + 1]->row != p->row);
        int tend = rend && (i == d->n - 1 || !d->p[i + 1]->tbl || d->p[i + 1]->row < p->row);
        para_count(d->p, i, cnt);
        if (p->tbl && (p->tfl & TF_VM)) {   /* gehoert zur Zelle darueber (rowspan) */
            if (rstart) sb_s(&s, "<tr>");
            if (rend) sb_s(&s, "</tr>\n");
            if (tend) sb_s(&s, "</table>\n");
            continue;
        }
        if (want > LI_LEVELS) want = LI_LEVELS;
        /* Listen: Ebenen oeffnen/schliessen, Art wechselt -> neue Liste */
        while (depth > want || (depth && depth == want && lt[depth] != p->list)) {
            sb_s(&s, lt[depth] == LI_NUMBER ? "</ol>\n" : "</ul>\n");
            depth--;
            if (lio[depth]) {               /* Unterliste steht im <li> darueber */
                sb_s(&s, "</li>\n");
                lio[depth] = 0;
            }
        }
        while (depth < want) {
            depth++;
            lt[depth] = depth == want ? p->list : LI_BULLET;
            if (lt[depth] == LI_NUMBER) {
                static const char *const ty[6] = { "", "", " type=\"a\"", " type=\"A\"", " type=\"i\"", " type=\"I\"" };
                int k = NF_KIND(p->nfmt);
                if (!k) k = (p->nfmt & NF_LEGAL) || p->level % 3 == 0 ? NF_DEC : p->level % 3 == 1 ? NF_LALPHA : NF_LROMAN;
                sb_s(&s, "<ol");
                if (k < 6) sb_s(&s, ty[k]);
                if (p->num != 1) sb_i(&s, " start=\"%ld\"", (long)p->num);
                sb_s(&s, ">\n");
            } else
                sb_s(&s, "<ul>\n");
        }
        if (tstart) sb_s(&s, "<table>\n");
        if (rstart) sb_s(&s, "<tr>");
        if (cstart) {
            static const char *const side[4] = { "top", "left", "bottom", "right" };
            static const uint8_t bit[4] = { BD_TOP, BD_LEFT, BD_BOTTOM, BD_RIGHT };
            int rs = row_span(d, i), cs = col_span(d, i), k;
            sb_s(&s, "<td");
            if (rs > 1) sb_i(&s, " rowspan=\"%ld\"", (long)rs);
            if (cs > 1) sb_i(&s, " colspan=\"%ld\"", (long)cs);
            if ((p->bdr & BD_BOX) || (p->tfl & (TF_CENTER | TF_BOTTOM)) || p->rht > 0) {
                sb_s(&s, " style=\"");
                for (k = 0; k < 4; k++)
                    if (p->bdr & bit[k]) {
                        sb_s(&s, "border-");
                        sb_s(&s, side[k]);
                        sb_s(&s, ":none;");
                    }
                if (p->tfl & (TF_CENTER | TF_BOTTOM))
                    sb_s(&s, p->tfl & TF_CENTER ? "vertical-align:middle;" : "vertical-align:bottom;");
                if (p->rht > 0) sb_i(&s, "height:%ldpt;", (long)p->rht / 20);
                sb_s(&s, "\"");
            }
            sb_s(&s, ">");
        }
        if (want) tag = "li";
        else if (p->style == ST_TITLE) tag = "h1", cls = " class=\"title\"";
        else if (ST_IS_HEAD(p->style)) tag = hn[p->style - ST_HEAD1];
        else if (p->style >= ST_SUBTITLE && p->style < ST_NUM) {
            sprintf(cbuf, " class=\"s%ld\"", (long)p->style);
            cls = cbuf;
        }
        sb_s(&s, "<");
        sb_s(&s, tag);
        sb_s(&s, cls);
        if (p->align || p->lind > 0 || p->find || p->shd || p->pbb) {
            sb_s(&s, " style=\"");
            if (p->align) { sb_s(&s, "text-align:"); sb_s(&s, al[p->align & 3]); sb_s(&s, ";"); }
            if (p->lind > 0 && !want) sb_i(&s, "margin-left:%ldpt;", (long)p->lind / 20);
            if (p->find && !want) sb_i(&s, "text-indent:%ldpt;", (long)p->find / 20);
            if (p->shd) sb_i(&s, "background:#%06lx;", (long)(p->shd & 0xFFFFFF));
            if (p->pbb) sb_s(&s, "break-before:page;");
            sb_s(&s, "\"");
        }
        sb_s(&s, ">");
        for (j = 0; j < p->len;) {
            int32_t k;
            wch c = p->t[j];
            if (IS_CM(c) || fmt_get(p->a[j])->rev == REV_DEL) { j++; continue; }
            if (IS_BM(c)) {
                sb_s(&s, "<a id=\"");
                html_str(&s, doc_bm_name(BM_ID(c)));
                sb_s(&s, "\"></a>");
                j++;
                continue;
            }
            if (IS_IMG(c)) {
                Img *im = doc_img(IMG_ID(c));
                if (im && im->data) {
                    sb_i(&s, "<img style=\"width:%ldpt\" src=\"data:image/", (long)im->w / 20);
                    sb_s(&s, im->ext);
                    sb_s(&s, ";base64,");
                    b64(&s, im->data, im->len);
                    sb_s(&s, "\" alt=\"\">");
                }
                j++;
                continue;
            }
            if (IS_NOTE(c)) {
                if (nfn < FN_MAX) {
                    fnl[nfn++] = NOTE_ID(c);
                }
                sb_i(&s, "<sup><a id=\"fnr%ld\"", (long)nfn);
                sb_i(&s, " href=\"#fn%ld\">", (long)nfn);
                sb_i(&s, "%ld</a></sup>", (long)nfn);
                j++;
                continue;
            }
            for (k = j + 1; k < p->len && same_run(p->a[j], p->a[k]) && !IS_MARK(p->t[k]) && !IS_IMG(p->t[k]); k++)
                ;
            html_open(&s, fmt_get(p->a[j]));
            for (; j < k; j++)
                html_esc(&s, p->t[j]);
            html_close(&s, fmt_get(p->a[k - 1]));
        }
        if (!p->len && !want && !p->tbl) sb_s(&s, "<br>");
        if (want && i + 1 < d->n && d->p[i + 1]->list && !d->p[i + 1]->tbl && d->p[i + 1]->level + 1 > want &&
            want < LI_LEVELS) {
            sb_s(&s, "\n");                /* <li> bleibt fuer die Unterliste offen */
            lio[depth] = 1;
        } else {
            sb_s(&s, "</");
            sb_s(&s, tag);
            sb_s(&s, ">\n");
        }
        if (cend) sb_s(&s, "</td>");
        if (rend) sb_s(&s, "</tr>\n");
        if (tend) sb_s(&s, "</table>\n");
    }
    while (depth) {
        sb_s(&s, lt[depth] == LI_NUMBER ? "</ol>\n" : "</ul>\n");
        depth--;
        if (lio[depth]) {
            sb_s(&s, "</li>\n");
            lio[depth] = 0;
        }
    }
    if (nfn) {
        sb_s(&s, "<hr>\n<ol class=\"notes\">\n");
        for (i = 0; i < nfn; i++) {
            sb_i(&s, "<li id=\"fn%ld\">", (long)i + 1);
            html_str(&s, doc_fn_text(fnl[i]));
            sb_i(&s, " <a href=\"#fnr%ld\">&#8617;</a></li>\n", (long)i + 1);
        }
        sb_s(&s, "</ol>\n");
    }
    sb_s(&s, "</body></html>\n");
    return done(&s, len);
}
