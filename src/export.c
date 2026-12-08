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

/* Listennummern wie in der Ansicht: Neubeginn nach Nicht-Listen-Absatz */
static void count(const Para *p, int32_t *cnt, int32_t *num)
{
    int k;
    if (!p->list) {
        memset(cnt, 0, LI_LEVELS * sizeof(int32_t));
        *num = 0;
        return;
    }
    for (k = p->level + 1; k < LI_LEVELS; k++)
        cnt[k] = 0;
    if (p->list == LI_NUMBER)
        cnt[p->level]++;
    *num = cnt[p->level];
}

/* Adresse ohne Leerzeichen/Klammern (Markdown) bzw. ohne RTF-Steuerzeichen */
static void sb_url(SB *s, const char *u, int rtf)
{
    char e[4];
    for (; u && *u; u++) {
        if (!rtf && (*u == ' ' || *u == '(' || *u == ')' || *u == '<' || *u == '>')) {
            sprintf(e, "%%%02X", (unsigned)(unsigned char)*u);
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
    int32_t i, j, cnt[LI_LEVELS], num;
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
        count(p, cnt, &num);
        if (p->tbl) {                   /* Tabelle: | a | b |, nach Zeile 0 die Trennzeile */
            if (tstart && i > 0)
                sb_s(&s, "\n");
            sb_s(&s, cstart ? (rstart ? "| " : " ") : " ");
        } else {
        if (i > 0 && !(p->list && prev_list))
            sb_s(&s, "\n");
        prev_list = p->list != LI_NONE;
        if (p->style == ST_TITLE || p->style == ST_HEAD1) sb_s(&s, "# ");
        else if (p->style == ST_HEAD2) sb_s(&s, "## ");
        else if (p->style == ST_HEAD3) sb_s(&s, "### ");
        if (p->list) {
            for (j = 0; j < p->level; j++) sb_s(&s, "   ");
            if (p->list == LI_BULLET) sb_s(&s, "- ");
            else sb_i(&s, "%ld. ", (long)num);
        }
        }
        for (j = 0; j < p->len; j++) {
            wch c = p->t[j];
            int f = md_flags(p->a[j]);
            if (IS_IMG(c) || IS_CM(c))      /* Markdown kennt weder Bilder noch Kommentare */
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
    else if (c < 0x80)
        sb_n(s, (const char *)&(char){ (char)c }, 1);
    else
        sb_i(s, "\\u%ld?", (long)(int16_t)c);
}

uint8_t *export_rtf(Doc *d, int32_t *len)
{
    SB s;
    int32_t i, j, cnt[LI_LEVELS], num;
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
        count(p, cnt, &num);
        if (p->list) {
            li = 720 * p->level + 360;
            fi = -360;
        }
        if (p->tbl && (i == 0 || !d->p[i - 1]->tbl || d->p[i - 1]->row != p->row)) {
            int32_t k;                  /* Zeilendefinition: rechte Kanten der Zellen */
            sb_s(&s, "\\trowd\\trgaph108");
            for (k = i; k < d->n && d->p[k]->tbl && d->p[k]->row == p->row; k++)
                if (k == i || !same_cell(d->p[k - 1], d->p[k])) {
                    static const char *const brd[4] = { "t", "l", "b", "r" };
                    int b;
                    for (b = 0; b < 4; b++) {
                        sb_s(&s, "\\clbrdr");
                        sb_s(&s, brd[b]);
                        sb_s(&s, "\\brdrs\\brdrw10");
                    }
                    sb_i(&s, "\\cellx%ld", (long)(d->p[k]->cx + d->p[k]->cw));
                }
            sb_s(&s, "\r\n");
        }
        sb_s(&s, "\\pard\\plain");
        if (p->tbl) sb_s(&s, "\\intbl");
        if (p->pbb && i > 0) sb_s(&s, "\\pagebb");
        if (head) sb_s(&s, "\\keepn");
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
        if (p->lsp) sb_i(&s, "\\sl%ld\\slmult1", p->lsp * 240L / 100);
        sb_s(&s, st >= ST_TITLE ? "\\f1" : "\\f0");
        if (head) sb_s(&s, "\\cf1");
        sb_i(&s, "\\fs%ld ", pt * 2L);
        if (p->list == LI_BULLET)
            sb_s(&s, p->level % 3 == 0 ? "\\u8226?\\tab " : p->level % 3 == 1 ? "o\\tab " : "\\u9642?\\tab ");
        else if (p->list == LI_NUMBER) {
            int k = p->level % 3;
            if (k == 0) sb_i(&s, "%ld.\\tab ", (long)num);
            else if (k == 1) {
                char b[8];
                sprintf(b, "%s.\\tab ", (char[]){ (char)('a' + (num - 1) % 26), 0 });
                sb_s(&s, b);
            } else {
                static const char *const rom[10] = { "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix", "x" };
                sb_s(&s, num >= 1 && num <= 10 ? rom[num - 1] : "x");
                sb_s(&s, ".\\tab ");
            }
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
