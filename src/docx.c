/*
 * docx.c - DOCX (Office Open XML WordprocessingML) lesen und schreiben.
 *
 * Lesen: Hauptdokument ueber _rels/.rels, Formatvorlagen (Name -> unsere
 * Vorlage, auch ueber basedOn), Nummerierung (Aufzaehlung/Nummer je Ebene),
 * Absaetze mit Ausrichtung, Einzug, Abstand, Zeilenabstand, Seitenumbruch,
 * Laeufe mit Fett/Kursiv/Unterstrichen/Durchgestrichen, Groesse, Farbe,
 * Tabulatoren. Tabellenzeilen werden zu Absaetzen mit Tabulatoren.
 * Zeichnungen, geloeschter Text, Feldcodes und Textfelder entfallen.
 *
 * Schreiben: minimales, gueltiges Paket (document, styles, numbering,
 * settings, Fusszeile mit Seitenzahl) mit Vorlagen wie in WordCraft.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zip.h"
#include "xml.h"
#include "docx.h"

#define W_NS "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
#define R_NS "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define REL_T "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"

/* ===================== Lesen ===================== */

typedef struct Rel { char id[32], type[24], target[320]; int ext; } Rel;
typedef struct StyleDef {
    char id[48], based[48];
    int  ours;              /* ST_* oder -1 (unbekannt: ueber basedOn) */
    int  outline;           /* -1 */
    int  num, ilvl;         /* Liste aus der Vorlage, num 0 = keine */
    int  sz;                /* halbe Punkt, 0 = keiner */
} StyleDef;

#define NSTY 160
#define NABS 64
#define NNUM 160

typedef struct R {
    Zip     *z;
    char     dir[96];                       /* Verzeichnis des Hauptteils, "word/" */
    Rel      rel[256];
    int      nrel;
    StyleDef sty[NSTY];
    int      nsty, defsty, defsz;
    char     deffont[48];       /* Schrift aus docDefaults (gilt als "keine eigene") */
    char     tsid[16][48];      /* Tabellenvorlagen: Abstand danach aus ihrem pPr (-1 = keiner) */
    int      tssa[16], ntsty;
    uint8_t  absfmt[NABS][LI_LEVELS];       /* LI_* je Ebene */
    int      absid[NABS], nabs;
    int      numid[NNUM], numabs[NNUM], nnum;
    int      fn_docx[FN_MAX], fn_our[FN_MAX], nfn;  /* Fussnoten: DOCX-id -> unsere id */
    int      cm_docx[CM_MAX], cm_our[CM_MAX], ncm;  /* Kommentare ebenso */
    int      en_docx[FN_MAX], en_our[FN_MAX], nen;  /* Endnoten ebenso */
    /* Ausgabe */
    Para   **p;
    int32_t  np, cap;
    wch     *t;
    uint16_t *a;
    int32_t  n, tcap;
    int      err;
    DocxPage *pg;
} R;

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int ieq(const char *a, const char *b)
{
    while (*a && lower((uint8_t)*a) == lower((uint8_t)*b)) a++, b++;
    return !*a && !*b;
}
static void cpy(char *d, const char *s, int n)
{
    if (!s) s = "";
    strncpy(d, s, n - 1);
    d[n - 1] = 0;
}

/* Praefix fuer den WordprocessingML-Namensraum aus dem Wurzelelement */
static void wprefix(const XTok *t, char *out, int n)
{
    const char *p = t->attrs;
    cpy(out, "w", n);
    while (p && (p = strstr(p, "xmlns:")) != NULL) {
        const char *e = strchr(p, '=');
        p += 6;
        if (!e) break;
        {
            char name[32];
            int l = e - p;
            if (l > 0 && l < 31) {
                char key[40];
                const char *val;
                memcpy(name, p, l);
                name[l] = 0;
                sprintf(key, "xmlns:%s", name);
                val = xml_attr(t, key);
                if (val && !strcmp(val, W_NS)) {
                    cpy(out, name, n);
                    return;
                }
            }
        }
    }
}

static uint8_t *part(R *r, const char *name, int32_t *len)
{
    return zip_get(r->z, name, len);
}

static void read_rels(R *r, const char *path)
{
    int32_t len;
    char *s = (char *)part(r, path, &len);
    Xml x;
    XTok t;
    if (!s) return;
    xml_init(&x, s, len);
    while (xml_next(&x, &t) != X_EOF)
        if (t.type == X_START && !strcmp(t.name, "Relationship") && r->nrel < 256) {
            Rel *e = &r->rel[r->nrel];
            const char *ty = xml_attr(&t, "Type"), *slash;
            const char *mode = xml_attr(&t, "TargetMode");
            e->ext = mode && ieq(mode, "External");
            if (e->ext && (!ty || !strstr(ty, "/hyperlink")))
                continue;                   /* nur externe Links behalten */
            cpy(e->id, xml_attr(&t, "Id"), sizeof(e->id));
            slash = ty ? strrchr(ty, '/') : NULL;
            cpy(e->type, slash ? slash + 1 : "", sizeof(e->type));
            cpy(e->target, xml_attr(&t, "Target"), sizeof(e->target));
            r->nrel++;
        }
    free(s);
}

/* Ziel einer Beziehung relativ zum Hauptteil aufloesen */
static void rel_path(R *r, const char *target, char *out, int n)
{
    if (target[0] == '/')
        cpy(out, target + 1, n);
    else {
        char tmp[256];
        strcpy(tmp, r->dir);
        strncat(tmp, target, sizeof(tmp) - strlen(tmp) - 1);
        cpy(out, tmp, n);
    }
}

static const Rel *rel_by_type(R *r, const char *type)
{
    int i;
    for (i = 0; i < r->nrel; i++)
        if (!strcmp(r->rel[i].type, type))
            return &r->rel[i];
    return NULL;
}

static const Rel *rel_any(R *r, const char *id)
{
    int i;
    for (i = 0; id && i < r->nrel; i++)
        if (!strcmp(r->rel[i].id, id))
            return &r->rel[i];
    return NULL;
}

/* nur Teile im Paket (Bilder, Kopf-/Fusszeilen) */
static const Rel *rel_by_id(R *r, const char *id)
{
    const Rel *rl = rel_any(r, id);
    return rl && !rl->ext ? rl : NULL;
}

static int onoff(const XTok *t, const char *wp)
{
    char k[40];
    const char *v;
    sprintf(k, "%s:val", wp);
    v = xml_attr(t, k);
    return !v || !(ieq(v, "0") || ieq(v, "false") || ieq(v, "off") || ieq(v, "none"));
}

static const char *wval(const XTok *t, const char *wp, const char *attr)
{
    char k[48];
    sprintf(k, "%s:%s", wp, attr);
    return xml_attr(t, k);
}

static int ival(const XTok *t, const char *wp, const char *attr, int def)
{
    const char *v = wval(t, wp, attr);
    long x;
    if (!v || !*v)
        return def;
    x = strtol(v, NULL, 10);
    return x > 1000000 ? 1000000 : x < -1000000 ? -1000000 : (int)x;
}

static int style_from_name(const char *nm)
{
    if (ieq(nm, "Normal")) return ST_NORMAL;
    if (ieq(nm, "No Spacing")) return ST_NOSPACING;
    if (ieq(nm, "Title")) return ST_TITLE;
    if (ieq(nm, "heading 1")) return ST_HEAD1;
    if (ieq(nm, "heading 2")) return ST_HEAD2;
    if (!strncmp(nm, "heading ", 8) || !strncmp(nm, "Heading ", 8)) return ST_HEAD3;
    return -1;
}

static void read_styles(R *r, const char *path, const char *wpre)
{
    int32_t len;
    char *s = (char *)part(r, path, &len);
    char wp[16];
    Xml x;
    XTok t;
    StyleDef *cur = NULL;
    int in_def_rpr = 0, in_rpr = 0, in_ppr = 0, tcur = -1;
    if (!s) return;
    cpy(wp, wpre, sizeof(wp));
    xml_init(&x, s, len);
    while (xml_next(&x, &t) != X_EOF) {
        if (t.type == X_START) {
            if (xml_is(t.name, NULL, "styles") || xml_is(t.name, wp, "styles")) {
                wprefix(&t, wp, sizeof(wp));
            } else if (xml_is(t.name, wp, "rPrDefault")) {
                in_def_rpr = 1;
            } else if (xml_is(t.name, wp, "style")) {
                const char *ty = wval(&t, wp, "type");
                cur = NULL;
                tcur = -1;
                if (ty && !strcmp(ty, "table") && r->ntsty < 16) {
                    tcur = r->ntsty++;
                    cpy(r->tsid[tcur], wval(&t, wp, "styleId"), sizeof(r->tsid[0]));
                    r->tssa[tcur] = -1;
                }
                if (ty && !strcmp(ty, "paragraph") && r->nsty < NSTY) {
                    cur = &r->sty[r->nsty];
                    memset(cur, 0, sizeof(*cur));
                    cur->ours = -1;
                    cur->outline = -1;
                    cpy(cur->id, wval(&t, wp, "styleId"), sizeof(cur->id));
                    if (wval(&t, wp, "default") && (ieq(wval(&t, wp, "default"), "1") || ieq(wval(&t, wp, "default"), "true")))
                        r->defsty = r->nsty;
                    r->nsty++;
                }
            } else if (cur && xml_is(t.name, wp, "name")) {
                const char *v = wval(&t, wp, "val");
                if (v) cur->ours = style_from_name(v);
            } else if (cur && xml_is(t.name, wp, "basedOn")) {
                cpy(cur->based, wval(&t, wp, "val"), sizeof(cur->based));
            } else if (cur && xml_is(t.name, wp, "outlineLvl")) {
                cur->outline = ival(&t, wp, "val", -1);
            } else if (tcur >= 0 && xml_is(t.name, wp, "spacing") && wval(&t, wp, "after")) {
                r->tssa[tcur] = ival(&t, wp, "after", -1);
            } else if (cur && xml_is(t.name, wp, "pPr")) {
                in_ppr = 1;
            } else if (cur && xml_is(t.name, wp, "rPr")) {
                in_rpr = 1;
            } else if (cur && in_ppr && xml_is(t.name, wp, "numId")) {
                cur->num = ival(&t, wp, "val", 0);
            } else if (cur && in_ppr && xml_is(t.name, wp, "ilvl")) {
                cur->ilvl = ival(&t, wp, "val", 0);
            } else if (in_def_rpr && xml_is(t.name, wp, "rFonts")) {
                const char *v = wval(&t, wp, "ascii");
                cpy(r->deffont, v ? v : wval(&t, wp, "hAnsi"), sizeof(r->deffont));
            } else if (xml_is(t.name, wp, "sz") && (in_def_rpr || (cur && in_rpr))) {
                int v = ival(&t, wp, "val", 0);
                if (in_def_rpr) r->defsz = v;
                else cur->sz = v;
            }
        } else if (t.type == X_END) {
            if (xml_is(t.name, wp, "rPrDefault")) in_def_rpr = 0;
            else if (xml_is(t.name, wp, "style")) { cur = NULL; tcur = -1; in_rpr = in_ppr = 0; }
            else if (xml_is(t.name, wp, "pPr")) in_ppr = 0;
            else if (xml_is(t.name, wp, "rPr")) in_rpr = 0;
        }
    }
    free(s);
}

static StyleDef *style_by_id(R *r, const char *id)
{
    int i;
    for (i = 0; id && i < r->nsty; i++)
        if (!strcmp(r->sty[i].id, id))
            return &r->sty[i];
    return NULL;
}

/* unsere Vorlage einer Word-Vorlage, ueber basedOn und Gliederungsebene */
static int style_ours(R *r, StyleDef *s)
{
    int k;
    for (k = 0; s && k < 12; k++) {
        if (s->ours >= 0) return s->ours;
        if (s->outline == 0) return ST_HEAD1;
        if (s->outline == 1) return ST_HEAD2;
        if (s->outline > 1 && s->outline < 9) return ST_HEAD3;
        s = style_by_id(r, s->based);
    }
    return ST_NORMAL;
}

/* Schriftgroesse (halbe Punkt) aus Vorlage oder Dokumentstandard */
static int style_sz(R *r, StyleDef *s)
{
    int k;
    for (k = 0; s && k < 12; k++) {
        if (s->sz) return s->sz;
        s = style_by_id(r, s->based);
    }
    return r->defsz ? r->defsz : 22;
}

static void read_numbering(R *r, const char *path, const char *wpre)
{
    int32_t len;
    char *s = (char *)part(r, path, &len);
    char wp[16];
    Xml x;
    XTok t;
    int ab = -1, lvl = -1, num = -1;
    if (!s) return;
    cpy(wp, wpre, sizeof(wp));
    xml_init(&x, s, len);
    while (xml_next(&x, &t) != X_EOF) {
        if (t.type == X_START) {
            if (xml_is(t.name, wp, "numbering")) {
                wprefix(&t, wp, sizeof(wp));
            } else if (xml_is(t.name, wp, "abstractNum") && r->nabs < NABS) {
                ab = r->nabs++;
                r->absid[ab] = ival(&t, wp, "abstractNumId", -1);
                memset(r->absfmt[ab], LI_NUMBER, LI_LEVELS);
            } else if (ab >= 0 && xml_is(t.name, wp, "lvl")) {
                lvl = ival(&t, wp, "ilvl", -1);
            } else if (ab >= 0 && lvl >= 0 && lvl < LI_LEVELS && xml_is(t.name, wp, "numFmt")) {
                const char *v = wval(&t, wp, "val");
                r->absfmt[ab][lvl] = v && !strcmp(v, "bullet") ? LI_BULLET : v && !strcmp(v, "none") ? LI_NONE : LI_NUMBER;
            } else if (xml_is(t.name, wp, "num") && r->nnum < NNUM) {
                num = r->nnum++;
                r->numid[num] = ival(&t, wp, "numId", -1);
                r->numabs[num] = -1;
            } else if (num >= 0 && xml_is(t.name, wp, "abstractNumId")) {
                r->numabs[num] = ival(&t, wp, "val", -1);
            }
        } else if (t.type == X_END) {
            if (xml_is(t.name, wp, "abstractNum")) ab = -1;
            else if (xml_is(t.name, wp, "lvl")) lvl = -1;
            else if (xml_is(t.name, wp, "num")) num = -1;
        }
    }
    free(s);
}

static int list_type(R *r, int numid, int ilvl)
{
    int i, j;
    if (numid <= 0) return LI_NONE;
    if (ilvl < 0) ilvl = 0;
    if (ilvl >= LI_LEVELS) ilvl = LI_LEVELS - 1;
    for (i = 0; i < r->nnum; i++)
        if (r->numid[i] == numid) {
            for (j = 0; j < r->nabs; j++)
                if (r->absid[j] == r->numabs[i])
                    return r->absfmt[j][ilvl];
            return LI_BULLET;
        }
    return LI_NONE;     /* unbekannte Liste: Word zeigt sie auch nicht */
}

/* ---------- Absatzaufbau ---------- */
typedef struct PP {             /* Absatzeigenschaften waehrend des Lesens */
    int style, align, numid, ilvl, has_num;
    int lind, rind, find, sb, sa, lsp, pbb, has_ind, keep;
    int base_sz;                /* Vorlagengroesse in halben Punkt */
    int toc;                    /* Inhaltsverzeichnis (Para.toc) */
    int bdr;                    /* Rahmen BD_* */
    uint32_t shd;               /* Schattierung 0x01RRGGBB */
    uint32_t cshd;              /* Schattierung der Zelle */
    int tbl, row, col, cx, cw;  /* Tabellenzelle */
} PP;

static void put_ch(R *r, wch c, uint16_t a);

static const char *lname(const char *n)
{
    const char *c = strchr(n, ':');
    return c ? c + 1 : n;
}

/* w:drawing: Bild "mit Text in Zeile" als Zeichen; frei positionierte (wp:anchor)
 * kommen auch in die Zeile, Diagramme/Formen bleiben aussen vor */
static void read_drawing(R *r, Xml *x, uint16_t a)
{
    XTok t;
    int depth = 1, anchor = 0, id = -1;
    long cx = 0, cy = 0;
    char rid[40] = "";
    while (depth > 0 && xml_next(x, &t) != X_EOF) {
        if (t.type == X_START) {
            const char *l = lname(t.name);
            depth++;                    /* leere Elemente liefern auch ein X_END */
            if (!strcmp(l, "anchor"))
                anchor = 1;
            else if (!strcmp(l, "extent") && !cx) {
                const char *v = xml_attr(&t, "cx"), *w = xml_attr(&t, "cy");
                cx = v ? atol(v) : 0;
                cy = w ? atol(w) : 0;
            } else if (!strcmp(l, "blip") && !rid[0]) {
                const char *v = xml_attr(&t, "r:embed");
                if (!v && t.attrs) {            /* anderes Praefix */
                    const char *e = strstr(t.attrs, ":embed=\"");
                    if (e) {
                        int k = 0;
                        for (e += 8; *e && *e != '"' && k < (int)sizeof(rid) - 1; e++)
                            rid[k++] = *e;
                        rid[k] = 0;
                    }
                } else
                    cpy(rid, v, sizeof(rid));
            }
        } else if (t.type == X_END)
            depth--;
    }
    if (rid[0] && cx > 0 && cy > 0) {
        const Rel *rl = rel_by_id(r, rid);
        if (rl) {
            char path[200];
            int32_t len;
            uint8_t *dat;
            rel_path(r, rl->target, path, sizeof(path));
            if ((dat = part(r, path, &len)))
                id = doc_img_add(dat, len, (int32_t)(cx / 635), (int32_t)(cy / 635));
        }
    }
    if (id >= 0)
        put_ch(r, IMG_CH(id), a);
    if (id < 0 || anchor)
        r->pg->lossy = 1;
}

static void put_ch(R *r, wch c, uint16_t a)
{
    if (r->n == r->tcap) {
        int32_t nc = r->tcap * 2 + 64;
        wch *nt = realloc(r->t, nc * sizeof(wch));
        uint16_t *na = nt ? realloc(r->a, nc * sizeof(uint16_t)) : NULL;
        if (nt) r->t = nt;
        if (!nt || !na) { r->err = 1; return; }
        r->a = na;
        r->tcap = nc;
    }
    r->t[r->n] = c;
    r->a[r->n++] = a;
}

static int16_t clamp16(int v)
{
    return v < -32000 ? -32000 : v > 32000 ? 32000 : v;
}

static void finish_para(R *r, PP *pp)
{
    Para *p;
    int lt = pp->has_num ? list_type(r, pp->numid, pp->ilvl) : LI_NONE;
    if (r->err) return;
    if (r->np == r->cap) {
        int32_t nc = r->cap * 2 + 32;
        Para **n = realloc(r->p, nc * sizeof(Para *));
        if (!n) { r->err = 1; return; }
        r->p = n;
        r->cap = nc;
    }
    if (!(p = para_new(r->t, r->a, r->n, pp->style))) { r->err = 1; return; }
    p->align = pp->align;
    p->list = lt;
    p->level = lt ? (pp->ilvl < 0 ? 0 : pp->ilvl >= LI_LEVELS ? LI_LEVELS - 1 : pp->ilvl) : 0;
    if (pp->has_ind && !lt) {
        p->lind = clamp16(pp->lind > 0 ? pp->lind : 0);
        p->rind = clamp16(pp->rind > 0 ? pp->rind : 0);
        p->find = clamp16(pp->find);
    }
    p->sb = pp->sb >= 0 ? clamp16(pp->sb) : -1;
    p->sa = pp->sa >= 0 ? clamp16(pp->sa) : -1;
    p->lsp = pp->lsp > 0 && pp->lsp != 100 ? (pp->lsp > 255 ? 255 : pp->lsp) : 0;
    p->pbb = pp->pbb && r->np > 0 && !pp->tbl;
    p->keep = pp->tbl || ST_IS_HEAD(p->style) ? 0 : pp->keep;   /* Ueberschriften halten ohnehin */
    p->toc = pp->tbl ? 0 : pp->toc;
    p->bdr = pp->tbl ? 0 : pp->bdr;
    p->shd = pp->tbl ? pp->cshd : pp->shd;
    if (pp->tbl) {
        p->tbl = 1;
        p->row = pp->row;
        p->col = pp->col > 255 ? 255 : pp->col;
        p->cx = clamp16(pp->cx);
        p->cw = clamp16(pp->cw > 200 ? pp->cw : 200);
    }
    r->p[r->np++] = p;
    r->n = 0;
}

/* Laufformat -> Attribut-Index */
typedef struct RP { int flags, sz, color, vanish, face, hilite, link, fx; } RP;

static int rd_rev, rd_rau;              /* offenes w:ins/w:del beim Lesen */
static uint16_t attr_of(const RP *rp, const PP *pp)
{
    Fmt f;
    int sz = rp->sz ? rp->sz : pp->base_sz;
    memset(&f, 0, sizeof(f));
    f.flags = rp->flags;
    if (sz && sz != doc_style_pt(pp->style) * 2) {
        int pt = (sz + 1) / 2;
        f.size = pt < 1 ? 1 : pt > 255 ? 255 : pt;
    }
    f.color = rp->color;
    f.face = rp->face;
    f.hilite = rp->hilite;
    f.fx = rp->fx;
    f.rev = (uint8_t)rd_rev;
    f.rau = (uint8_t)(rd_rev ? rd_rau : 0);
    if ((f.link = rp->link) && !f.color && doc_link_url(f.link)[0] != '#') {   /* Vorlage "Hyperlink" */
        f.color = LINK_COLOR;
        f.flags |= A_UNDER;
    }
    return fmt_id(&f);
}

static uint32_t hexcolor(const char *v)
{
    uint32_t c = 0;
    int i;
    if (!v || strlen(v) != 6) return 0;
    for (i = 0; i < 6; i++) {
        int d = v[i];
        d = d >= '0' && d <= '9' ? d - '0' : (d | 32) >= 'a' && (d | 32) <= 'f' ? (d | 32) - 'a' + 10 : -1;
        if (d < 0) return 0;
        c = c << 4 | d;
    }
    return c == 0 ? 0x01000000 : 0x01000000 | c;   /* Schwarz explizit */
}

static void add_text(R *r, const char *s, int32_t n, uint16_t a)
{
    int32_t i = 0;
    while (i < n) {
        uint32_t c = (uint8_t)s[i++];
        if (c >= 0xC0 && i < n) {
            int k = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            c &= 0x3F >> k;
            while (k-- && i < n) c = c << 6 | (s[i++] & 0x3F);
        }
        if (c == '\n' || c == '\r') c = ' ';
        if (c < 32 && c != '\t') continue;
        if (c > 0xFFFF) c = 0xFFFD;
        put_ch(r, c, a);
    }
}

/* Kopf-/Fusszeilenteil -> "links\tMitte\trechts" (malloc). Tabulatoren trennen die
   Spalten, sonst entscheidet die Ausrichtung des Absatzes. Feld PAGE -> *page */
static void hf_add(char *col, const char *s, int n, int sep)
{
    int l = strlen(col);
    if (sep && l && n && l < 250 && col[l - 1] != ' ')
        col[l++] = ' ', col[l] = 0;
    if (l + n > 254)
        n = 254 - l;
    if (n > 0) {
        memcpy(col + l, s, n);
        col[l + n] = 0;
    }
}

/* word/settings.xml: nur w:autoHyphenation */
static void read_settings(R *r)
{
    int32_t len;
    char *s = (char *)part(r, "word/settings.xml", &len);
    Xml x;
    XTok t;
    if (!s)
        return;
    xml_init(&x, s, len);
    while (xml_next(&x, &t) != X_EOF)
        if (t.type == X_START && (!strcmp(lname(t.name), "autoHyphenation") || !strcmp(lname(t.name), "trackRevisions"))) {
            const char *v = xml_attr(&t, "w:val");
            int on = !v || (strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "off"));
            if (lname(t.name)[0] == 'a')
                r->pg->autohyph = on;
            else
                r->pg->track = on;
        }
    free(s);
}

/* docProps/core.xml: dc:title, dc:creator (Praefix egal) */
static void read_core(R *r)
{
    int32_t len;
    char *s = (char *)part(r, "docProps/core.xml", &len);
    int which = -1;
    Xml x;
    XTok t;
    if (!s)
        return;
    xml_init(&x, s, len);
    while (xml_next(&x, &t) != X_EOF) {
        if (t.type == X_START) {
            const char *c = strchr(t.name, ':'), *ln = c ? c + 1 : t.name;
            which = !strcmp(ln, "title") ? PR_TITLE : !strcmp(ln, "creator") ? PR_AUTHOR : -1;
        } else if (t.type == X_TEXT && which >= 0 && !r->pg->prop[which]) {
            char *v = malloc(t.tlen + 1);
            if (v) {
                memcpy(v, t.text, t.tlen);
                v[t.tlen] = 0;
                r->pg->prop[which] = v;
            }
        } else if (t.type == X_END)
            which = -1;
    }
    free(s);
}

/* footnotes.xml / comments.xml: Text jeder Note (Absaetze mit Leerzeichen verbunden,
   hoechstens 254 Bytes); cm: 1 Kommentare mit Autor, 2 Endnoten */
static void read_footnotes(R *r, const char *path, int cm)
{
    int32_t len;
    char *s = (char *)part(r, path, &len), buf[256], wp[16] = "w", au[128];
    int in_t = 0, cur = -1, first = 1;
    Xml x;
    XTok t;
    if (!s)
        return;
    xml_init(&x, s, len);
    while (xml_next(&x, &t) != X_EOF) {
        if (t.type == X_START) {
            const char *n = t.name;
            if (first) {
                const char *c = strchr(n, ':');
                first = 0;
                if (c && c - n < (int)sizeof(wp)) { memcpy(wp, n, c - n); wp[c - n] = 0; }
            }
            if (xml_is(n, wp, cm == 1 ? "comment" : cm ? "endnote" : "footnote")) {
                const char *ty = wval(&t, wp, "type");
                cur = ty && strcmp(ty, "normal") ? -1 : ival(&t, wp, "id", -1);
                if (cm == 1 && cur == 0)
                    cur = 0x7FFF;               /* Kommentare duerfen bei 0 anfangen */
                buf[0] = 0;
                au[0] = 0;
                if (cm == 1 && (ty = wval(&t, wp, "author"))) {
                    strncpy(au, ty, sizeof(au) - 1);
                    au[sizeof(au) - 1] = 0;
                }
            } else if (cur > 0 && xml_is(n, wp, "p") && buf[0]) {
                hf_add(buf, " ", 1, 0);
            } else if (cur > 0 && (xml_is(n, wp, "tab") || xml_is(n, wp, "ptab"))) {
                hf_add(buf, " ", 1, 0);
            } else if (cur > 0 && xml_is(n, wp, "t") && !t.empty)
                in_t = 1;
            else if (xml_is(n, wp, "drawing") || xml_is(n, wp, "pict"))
                xml_skip(&x, &t);
        } else if (t.type == X_END) {
            const char *n = t.name;
            if (xml_is(n, wp, "t"))
                in_t = 0;
            else if (xml_is(n, wp, cm == 1 ? "comment" : cm ? "endnote" : "footnote") && cur > 0
                     && (cm == 1 ? r->ncm < CM_MAX : cm ? r->nen < FN_MAX : r->nfn < FN_MAX)) {
                int l = strlen(buf), id;
                while (l > 0 && ((unsigned char)buf[l - 1] & 0xC0) == 0x80)    /* angeschnittenes Zeichen */
                    l--;
                if (l > 0 && (unsigned char)buf[l - 1] >= 0xC0 && l == 254)
                    l--;
                buf[l] = 0;
                {
                    char *b = buf;              /* fuehrendes Leerzeichen hinter der Nummer */
                    while (*b == ' ') b++;
                    if (cm == 2) {
                        if ((id = doc_fn_new(b))) {
                            r->en_docx[r->nen] = cur;
                            r->en_our[r->nen++] = id;
                        }
                    } else if (cm) {
                        if ((id = doc_cm_new(b, au))) {
                            r->cm_docx[r->ncm] = cur == 0x7FFF ? 0 : cur;
                            r->cm_our[r->ncm++] = id;
                        }
                    } else if ((id = doc_fn_new(b))) {
                        r->fn_docx[r->nfn] = cur;
                        r->fn_our[r->nfn++] = id;
                    }
                }
                cur = -1;
            }
        } else if (t.type == X_TEXT && in_t && cur > 0)
            hf_add(buf, t.text, t.tlen, 0);
    }
    free(s);
}

/* Inhalt eines w:pict (Start schon gelesen) bis zu seinem Ende: Words Wasserzeichen
   (v:shape mit v:textpath, Text in string) -> r->pg->wmark. TRUE, wenn eins gefunden */
static int read_wmark(R *r, Xml *x)
{
    XTok t;
    int depth = 1, found = 0, diag = 0, wm_shape = 0;
    while (depth > 0 && xml_next(x, &t) != X_EOF) {
        if (t.type == X_START) {
            const char *c = strchr(t.name, ':'), *ln = c ? c + 1 : t.name;
            depth++;                        /* auch <a/>: danach kommt ein X_END */
            if (!strcmp(ln, "shape")) {
                const char *ty = xml_attr(&t, "type"), *id = xml_attr(&t, "id"), *st = xml_attr(&t, "style");
                wm_shape = (ty && strstr(ty, "_x0000_t136")) || (id && strstr(id, "WaterMark"));
                diag = st && strstr(st, "rotation:") && !strstr(st, "rotation:0;");
            } else if (!strcmp(ln, "textpath") && wm_shape && !r->pg->wmark) {
                const char *v = xml_attr(&t, "string"), *on = xml_attr(&t, "on");
                if (v && *v && !(on && (!strcmp(on, "f") || !strcmp(on, "false")))) {
                    int l = strlen(v);
                    if (l > 200) l = 200;
                    while (l > 0 && ((unsigned char)v[l] & 0xC0) == 0x80)
                        l--;
                    if ((r->pg->wmark = malloc(l + 1))) {
                        memcpy(r->pg->wmark, v, l);
                        r->pg->wmark[l] = 0;
                        r->pg->wmdiag = diag;
                        found = 1;
                    }
                }
            }
        } else if (t.type == X_END)
            depth--;
    }
    return found;
}

static char *read_hf(R *r, const char *path, int *page)
{
    int32_t len;
    char *s = (char *)part(r, path, &len), *res;
    char col[3][256], para[3][256], wp[16] = "w";
    int pc = 0, jc = 0, in_t = 0, in_ppr = 0, fld = 0, skip = 0, i, first = 1;
    Xml x;
    XTok t;
    if (!s)
        return NULL;
    col[0][0] = col[1][0] = col[2][0] = 0;
    para[0][0] = para[1][0] = para[2][0] = 0;
    xml_init(&x, s, len);
    while (xml_next(&x, &t) != X_EOF) {
        if (t.type == X_START) {
            const char *n = t.name;
            if (first) {                    /* Praefix vom Wurzelelement (w:hdr / w:ftr) */
                const char *c = strchr(n, ':');
                first = 0;
                if (c && c - n < (int)sizeof(wp)) { memcpy(wp, n, c - n); wp[c - n] = 0; }
            }
            if (xml_is(n, wp, "p")) {
                pc = jc = 0;
                para[0][0] = para[1][0] = para[2][0] = 0;
            } else if (xml_is(n, wp, "pPr"))
                in_ppr = 1;
            else if (in_ppr && xml_is(n, wp, "jc")) {
                const char *v = wval(&t, wp, "val");
                jc = v && !strcmp(v, "center") ? 1 : v && (!strcmp(v, "right") || !strcmp(v, "end")) ? 2 : 0;
            } else if (!in_ppr && (xml_is(n, wp, "tab") || xml_is(n, wp, "ptab"))) {
                if (pc < 2) pc++;
            } else if (xml_is(n, wp, "t") && !t.empty)
                in_t = 1;
            else if (xml_is(n, wp, "fldSimple")) {
                const char *v = wval(&t, wp, "instr");
                if (v && strstr(v, "NUMPAGES"))
                    r->pg->lossy = 1;
                else if (v && strstr(v, "PAGE")) {
                    *page = 1;
                    hf_add(para[pc], "{PAGE}", 6, 0);
                }
                skip++;
            } else if (xml_is(n, wp, "fldChar")) {
                const char *v = wval(&t, wp, "fldCharType");
                if (v && !strcmp(v, "begin")) fld = 1;
                else if (v && !strcmp(v, "separate")) fld = fld == 4 ? 2 : 0;   /* Ergebnis von PAGE weglassen */
                else if (v && !strcmp(v, "end")) fld = 0;
            } else if (xml_is(n, wp, "instrText") && !t.empty) {
                if (xml_next(&x, &t) == X_TEXT) {
                    char ins[64];
                    int l = t.tlen < 63 ? t.tlen : 63;
                    memcpy(ins, t.text, l);
                    ins[l] = 0;
                    if (strstr(ins, "NUMPAGES")) {
                        r->pg->lossy = 1;
                        fld = 4;
                    } else if (strstr(ins, "PAGE")) {
                        *page = 1;
                        hf_add(para[pc], "{PAGE}", 6, 0);
                        fld = 4;
                    } else
                        fld = 3;            /* anderes Feld: Ergebnis behalten */
                }
            } else if (xml_is(n, wp, "pict") && read_wmark(r, &x)) {
                ;                           /* Wasserzeichen uebernommen */
            } else if (xml_is(n, wp, "drawing") || xml_is(n, wp, "pict")) {
                r->pg->lossy = 1;
                if (!xml_is(n, wp, "pict"))
                    xml_skip(&x, &t);
            }
        } else if (t.type == X_END) {
            const char *n = t.name;
            if (xml_is(n, wp, "pPr"))
                in_ppr = 0;
            else if (xml_is(n, wp, "t"))
                in_t = 0;
            else if (xml_is(n, wp, "fldSimple"))
                skip--;
            else if (xml_is(n, wp, "p")) {
                if (pc == 0) {              /* ohne Tabulator: nach Ausrichtung */
                    hf_add(col[jc], para[0], strlen(para[0]), 1);
                } else
                    for (i = 0; i <= pc; i++)
                        hf_add(col[i], para[i], strlen(para[i]), 1);
            }
        } else if (t.type == X_TEXT && in_t && !skip && fld != 2) {
            hf_add(para[pc], t.text, t.tlen, 0);
        }
    }
    free(s);
    if (!col[0][0] && !col[1][0] && !col[2][0])
        return NULL;
    if ((res = malloc(strlen(col[0]) + strlen(col[1]) + strlen(col[2]) + 3)))
        sprintf(res, "%s\t%s\t%s", col[0], col[1], col[2]);
    return res;
}

static void read_sect(R *r, Xml *x, const char *wp)
{
    XTok t;
    int depth = 1;
    while (depth > 0 && xml_next(x, &t) != X_EOF) {
        if (t.type == X_START) {
            depth++;
            if (xml_is(t.name, wp, "pgSz")) {
                int w = ival(&t, wp, "w", 0), h = ival(&t, wp, "h", 0);
                if (w > 1000 && h > 1000 && w < 32000 && h < 32000) { r->pg->pg_w = w; r->pg->pg_h = h; }
            } else if (xml_is(t.name, wp, "top") || xml_is(t.name, wp, "left") ||
                       xml_is(t.name, wp, "bottom") || xml_is(t.name, wp, "right")) {
                const char *v = wval(&t, wp, "val");     /* nur in w:pgBorders */
                if (v && strcmp(v, "none") && strcmp(v, "nil"))
                    r->pg->pgborder = 1;
            } else if (xml_is(t.name, wp, "titlePg")) {
                r->pg->titlepg = onoff(&t, wp);
            } else if (xml_is(t.name, wp, "pgNumType")) {
                static const char *const fm[5] = { "decimal", "lowerRoman", "upperRoman", "lowerLetter", "upperLetter" };
                const char *v = wval(&t, wp, "fmt");
                int k, st = ival(&t, wp, "start", 0);
                for (k = 0; v && k < 5 && strcmp(v, fm[k]); k++)
                    ;
                if (v && k < 5)
                    r->pg->pgfmt = k;
                else if (v)
                    r->pg->lossy = 1;
                if (st > 0 && st < 10000)
                    r->pg->pgstart = st;
            } else if (xml_is(t.name, wp, "lnNumType")) {
                const char *v = wval(&t, wp, "restart");
                int by = ival(&t, wp, "countBy", 0);
                if (by > 0)
                    r->pg->lnnum = v && !strcmp(v, "newPage") ? LN_PAGE : LN_CONT;
                if (by > 1 || (v && !strcmp(v, "newSection")))
                    r->pg->lossy = 1;
            } else if (xml_is(t.name, wp, "pgMar")) {
                int v;
                if ((v = abs(ival(&t, wp, "top", -1))) >= 0 && v < 8000) r->pg->m_t = v;
                if ((v = abs(ival(&t, wp, "bottom", -1))) >= 0 && v < 8000) r->pg->m_b = v;
                if ((v = ival(&t, wp, "left", -1)) >= 0 && v < 8000) r->pg->m_l = v;
                if ((v = ival(&t, wp, "right", -1)) >= 0 && v < 8000) r->pg->m_r = v;
            } else if (xml_is(t.name, wp, "headerReference") || xml_is(t.name, wp, "footerReference")) {
                int which = xml_is(t.name, wp, "footerReference");
                const char *ty = wval(&t, wp, "type");
                const Rel *rl = rel_by_id(r, xml_attr(&t, "r:id"));
                if (ty && !strcmp(ty, "first") && rl) {    /* erste Seite: nur leer unterstuetzt */
                    char path[160], *h;
                    int page = 0;
                    rel_path(r, rl->target, path, sizeof(path));
                    if ((h = read_hf(r, path, &page)) || page)
                        r->pg->lossy = 1;
                    free(h);
                } else if (ty && strcmp(ty, "default")) {
                    r->pg->lossy = 1;       /* gerade Seiten: nicht unterstuetzt */
                } else if (rl) {
                    char path[160];
                    int page = 0;
                    rel_path(r, rl->target, path, sizeof(path));
                    free(r->pg->hf[which]);
                    r->pg->hf[which] = read_hf(r, path, &page);
                    if (page) {
                        if (which)
                            r->pg->pagenum = 1;
                        else
                            r->pg->lossy = 1;   /* Seitenzahl oben: nicht unterstuetzt */
                    }
                }
            }
        } else if (t.type == X_END)
            depth--;
    }
}

static void read_body(R *r, char *s, int32_t len)
{
    Xml x;
    XTok t;
    char wp[16] = "w";
    PP pp;
    RP rp;
    int in_p = 0, in_ppr = 0, in_r = 0, in_rpr = 0, in_body = 0, cur_link = 0;
    int tbl = 0;
    int pend_pbb = 0;
    /* Tabelle (nur die aeussere; verschachtelte landen in der Zelle) */
    int grid[64], ngrid = 0, trow = -1, tcol = 0, gcol = 0, span = 1, tcw = 0, rowx = 0, in_tcpr = 0;
    int ccx = 0, ccw = 0, tsa = -1;
    uint32_t cshd = 0;                  /* Zellschattierung (tcPr/shd) */
    StyleDef *def = r->nsty ? &r->sty[r->defsty] : NULL;
    memset(&pp, 0, sizeof(pp));
    memset(&rp, 0, sizeof(rp));
    xml_init(&x, s, len);
    while (!r->err && xml_next(&x, &t) != X_EOF) {
        const char *n = t.name;
        if (t.type == X_START) {
            if (xml_is(n, wp, "drawing") && in_r && !rp.vanish && in_body) {
                read_drawing(r, &x, attr_of(&rp, &pp));
                continue;
            }
            /* Aenderungsverfolgung: eingefuegte/geloeschte Laeufe */
            if (in_body && in_p && !in_ppr && !in_rpr && (xml_is(n, wp, "ins") || xml_is(n, wp, "del"))) {
                rd_rev = xml_is(n, wp, "ins") ? REV_INS : REV_DEL;
                rd_rau = doc_rev_author_id(wval(&t, wp, "author"));
                continue;
            }
            if (rd_rev == REV_DEL && in_r && !rp.vanish && xml_is(n, wp, "delText")) {
                uint16_t a = attr_of(&rp, &pp);
                while (xml_next(&x, &t) == X_TEXT)
                    add_text(r, t.text, t.tlen, a);
                continue;
            }
            /* ganze Teilbaeume, die nicht als Text zaehlen */
            if (xml_is(n, wp, "drawing") || xml_is(n, wp, "pict") || xml_is(n, wp, "object") ||
                xml_is(n, wp, "del") || xml_is(n, wp, "moveFrom") || xml_is(n, wp, "instrText") ||
                xml_is(n, wp, "delText") || xml_is(n, wp, "sdtPr") || xml_is(n, wp, "txbxContent") ||
                (strchr(n, ':') && !strcmp(strchr(n, ':') + 1, "AlternateContent")) ||
                (strchr(n, ':') && !strncmp(strchr(n, ':') + 1, "oMath", 5))) {
                if (!xml_is(n, wp, "instrText") && !xml_is(n, wp, "sdtPr") && !xml_is(n, wp, "del") &&
                    !xml_is(n, wp, "delText") && !xml_is(n, wp, "moveFrom"))
                    r->pg->lossy = 1;
                xml_skip(&x, &t);   /* auch leere: das End-Tag kommt danach */
                continue;
            }
            if (xml_is(n, wp, "document") || xml_is(n, NULL, "document")) {
                wprefix(&t, wp, sizeof(wp));
            } else if (xml_is(n, wp, "background")) {
                const char *v = wval(&t, wp, "color");
                uint32_t c = hexcolor(v);
                r->pg->pagecolor = v && strcmp(v, "auto") && c != 0xFFFFFF ? 0x01000000 | c : 0;
            } else if (xml_is(n, wp, "body")) {
                in_body = 1;
            } else if (!in_body) {
                continue;
            } else if (xml_is(n, wp, "sectPr") && !in_ppr) {
                read_sect(r, &x, wp);       /* letzte gilt */
            } else if (xml_is(n, wp, "tbl")) {
                if (++tbl == 1) {
                    ngrid = 0;
                    trow = -1;
                    tsa = -1;
                } else
                    r->pg->lossy = 1;       /* verschachtelt: Inhalt in die aeussere Zelle */
            } else if (tbl == 1 && xml_is(n, wp, "tblStyle")) {
                const char *v = wval(&t, wp, "val");
                int k;
                for (k = 0; v && k < r->ntsty; k++)
                    if (!strcmp(r->tsid[k], v))
                        tsa = r->tssa[k];
            } else if (tbl == 1 && xml_is(n, wp, "gridCol")) {
                if (ngrid < 64)
                    grid[ngrid++] = ival(&t, wp, "w", 0);
            } else if (xml_is(n, wp, "footnoteReference")) {
                int k, id = ival(&t, wp, "id", -1);
                for (k = 0; k < r->nfn && r->fn_docx[k] != id; k++)
                    ;
                if (k < r->nfn) {
                    RP plain = rp;              /* hochgestellt zeichnet die Ansicht selbst */
                    plain.flags &= ~(A_SUP | A_SUB);
                    put_ch(r, FN_CH(r->fn_our[k]), attr_of(&plain, &pp));
                }
                else
                    r->pg->lossy = 1;
            } else if (in_p && xml_is(n, wp, "bookmarkStart")) {
                const char *v = wval(&t, wp, "name");   /* _GoBack: Words letzte Stelle */
                int id = v && strcmp(v, "_GoBack") ? doc_bm_new(v) : 0;
                if (id)
                    put_ch(r, BM_CH(id), attr_of(&rp, &pp));
            } else if (xml_is(n, wp, "commentReference")) {
                int k, id = ival(&t, wp, "id", -1);     /* Anker an der Stelle des Verweises */
                for (k = 0; k < r->ncm && r->cm_docx[k] != id; k++)
                    ;
                if (k < r->ncm)
                    put_ch(r, CM_CH(r->cm_our[k]), attr_of(&rp, &pp));
                else
                    r->pg->lossy = 1;
            } else if (xml_is(n, wp, "endnoteReference")) {
                int k, id = ival(&t, wp, "id", -1);
                for (k = 0; k < r->nen && r->en_docx[k] != id; k++)
                    ;
                if (k < r->nen) {
                    RP plain = rp;
                    plain.flags &= ~(A_SUP | A_SUB);
                    put_ch(r, EN_CH(r->en_our[k]), attr_of(&plain, &pp));
                } else
                    r->pg->lossy = 1;
            } else if (tbl == 1 && xml_is(n, wp, "tr")) {
                trow++;
                tcol = gcol = rowx = 0;
            } else if (tbl == 1 && xml_is(n, wp, "tc")) {
                span = 1;
                tcw = 0;
                cshd = 0;
            } else if (in_tcpr && xml_is(n, wp, "shd")) {
                const char *v = wval(&t, wp, "fill");
                unsigned long c = v ? strtoul(v, NULL, 16) : 0;
                cshd = v && strcmp(v, "auto") && c != 0xFFFFFF ? 0x01000000 | c : 0;
            } else if (tbl == 1 && xml_is(n, wp, "tcPr")) {
                in_tcpr = 1;
            } else if (in_tcpr && xml_is(n, wp, "gridSpan")) {
                span = ival(&t, wp, "val", 1);
                if (span < 1) span = 1;
            } else if (in_tcpr && xml_is(n, wp, "tcW")) {
                const char *ty = wval(&t, wp, "type");
                if (!ty || !strcmp(ty, "dxa"))
                    tcw = ival(&t, wp, "w", 0);
            } else if (in_tcpr && xml_is(n, wp, "vMerge")) {
                r->pg->lossy = 1;           /* verbundene Zellen: bleiben getrennt */
            } else if (xml_is(n, wp, "p")) {
                {   /* verschachtelte Tabellen: ihre Absaetze landen in der aeusseren Zelle */
                    memset(&pp, 0, sizeof(pp));
                    pp.style = def ? style_ours(r, def) : ST_NORMAL;
                    pp.base_sz = def ? style_sz(r, def) : 22;
                    pp.sb = pp.sa = -1;
                    pp.pbb = pend_pbb;
                    pend_pbb = 0;
                    if (def && def->num) { pp.numid = def->num; pp.ilvl = def->ilvl; pp.has_num = 1; }
                    r->n = 0;
                    if (tbl) {
                        pp.sa = tsa;            /* Tabellenvorlage, eigener Abstand geht vor */
                        pp.tbl = 1;
                        pp.row = trow < 0 ? 0 : trow;
                        pp.col = tcol;
                        pp.cx = ccx;
                        pp.cw = ccw;
                        pp.cshd = cshd;
                    }
                }
                in_p = 1;
            } else if (in_p && xml_is(n, wp, "pPr")) {
                in_ppr = 1;
            } else if (in_ppr && !in_rpr && xml_is(n, wp, "rPr")) {
                xml_skip(&x, &t);   /* Format der Absatzmarke */
            } else if (in_ppr && xml_is(n, wp, "sectPr")) {
                xml_skip(&x, &t);
            } else if (in_ppr && xml_is(n, wp, "pStyle")) {
                const char *sv = wval(&t, wp, "val");
                StyleDef *sd = style_by_id(r, sv);
                if (sv && (!strncmp(sv, "TOC", 3) || !strncmp(sv, "Verzeichnis", 11) || !strncmp(sv, "toc", 3))) {
                    const char *dg = sv + strcspn(sv, "0123456789");
                    if (*dg >= '1' && *dg <= '9')
                        pp.toc = *dg > '3' ? 3 : *dg - '0';
                    else if (strstr(sv, "Heading") || strstr(sv, "berschrift"))
                        pp.toc = TOC_HEAD;
                }
                if (sd) {
                    pp.style = style_ours(r, sd);
                    pp.base_sz = style_sz(r, sd);
                    if (sd->num && !pp.has_num) { pp.numid = sd->num; pp.ilvl = sd->ilvl; pp.has_num = 1; }
                }
            } else if (in_ppr && (xml_is(n, wp, "top") || xml_is(n, wp, "bottom") || xml_is(n, wp, "left") ||
                                  xml_is(n, wp, "right") || xml_is(n, wp, "start") || xml_is(n, wp, "end"))) {
                const char *v = wval(&t, wp, "val");     /* Rahmenlinie in w:pBdr */
                int bit = xml_is(n, wp, "top") ? BD_TOP : xml_is(n, wp, "bottom") ? BD_BOTTOM :
                          xml_is(n, wp, "left") || xml_is(n, wp, "start") ? BD_LEFT : BD_RIGHT;
                if (v && strcmp(v, "none") && strcmp(v, "nil"))
                    pp.bdr |= bit;
                else
                    pp.bdr &= ~bit;
            } else if (in_ppr && xml_is(n, wp, "shd")) {
                const char *v = wval(&t, wp, "fill");
                uint32_t c = hexcolor(v);
                pp.shd = v && strcmp(v, "auto") && c != 0xFFFFFF ? 0x01000000 | c : 0;
            } else if (in_ppr && xml_is(n, wp, "tab")) {      /* Tabstopp rechts mit Punkten: Verzeichnis */
                const char *v = wval(&t, wp, "val"), *ld = wval(&t, wp, "leader");
                if (v && (!strcmp(v, "right") || !strcmp(v, "end")) && ld && !strcmp(ld, "dot") && !pp.toc)
                    pp.toc = 1;
            } else if (in_ppr && xml_is(n, wp, "jc")) {
                const char *v = wval(&t, wp, "val");
                if (v)
                    pp.align = !strcmp(v, "center") ? AL_CENTER : !strcmp(v, "right") || !strcmp(v, "end") ? AL_RIGHT :
                               !strcmp(v, "both") || !strcmp(v, "distribute") ? AL_JUSTIFY : AL_LEFT;
            } else if (in_ppr && xml_is(n, wp, "numId")) {
                pp.numid = ival(&t, wp, "val", 0);
                pp.has_num = 1;
            } else if (in_ppr && xml_is(n, wp, "ilvl")) {
                pp.ilvl = ival(&t, wp, "val", 0);
            } else if (in_ppr && xml_is(n, wp, "ind")) {
                const char *v;
                pp.has_ind = 1;
                pp.lind = ival(&t, wp, "left", ival(&t, wp, "start", 0));
                pp.rind = ival(&t, wp, "right", ival(&t, wp, "end", 0));
                if ((v = wval(&t, wp, "hanging")) != NULL) pp.find = -ival(&t, wp, "hanging", 0);
                else pp.find = ival(&t, wp, "firstLine", 0);
            } else if (in_ppr && xml_is(n, wp, "spacing")) {
                const char *rule = wval(&t, wp, "lineRule");
                pp.sb = ival(&t, wp, "before", pp.sb);
                pp.sa = ival(&t, wp, "after", pp.sa);
                if (wval(&t, wp, "line") && (!rule || !strcmp(rule, "auto")))
                    pp.lsp = ival(&t, wp, "line", 240) * 100 / 240;
            } else if (in_ppr && xml_is(n, wp, "pageBreakBefore")) {
                pp.pbb = onoff(&t, wp);
            } else if (in_ppr && xml_is(n, wp, "keepNext")) {
                pp.keep = onoff(&t, wp) ? pp.keep | KP_NEXT : pp.keep & ~KP_NEXT;
            } else if (in_ppr && xml_is(n, wp, "keepLines")) {
                pp.keep = onoff(&t, wp) ? pp.keep | KP_LINES : pp.keep & ~KP_LINES;
            } else if (in_p && xml_is(n, wp, "hyperlink")) {
                const Rel *rl = rel_any(r, xml_attr(&t, "r:id"));
                const char *anc = wval(&t, wp, "anchor");
                cur_link = rl && rl->ext ? doc_link_id(rl->target) : 0;
                if (!cur_link && anc && anc[0]) {     /* Sprungmarke im Dokument: "#name" */
                    char u[80];
                    sprintf(u, "#%.70s", anc);
                    cur_link = doc_link_id(u);
                }
            } else if (in_p && xml_is(n, wp, "r")) {
                in_r = 1;
                memset(&rp, 0, sizeof(rp));
                rp.link = cur_link;
            } else if (in_r && xml_is(n, wp, "rPr")) {
                in_rpr = 1;
            } else if (in_rpr) {
                if (xml_is(n, wp, "b")) rp.flags = onoff(&t, wp) ? rp.flags | A_BOLD : rp.flags & ~A_BOLD;
                else if (xml_is(n, wp, "i")) rp.flags = onoff(&t, wp) ? rp.flags | A_ITALIC : rp.flags & ~A_ITALIC;
                else if (xml_is(n, wp, "u")) {
                    const char *v = wval(&t, wp, "val");
                    int dbl = v && (!strcmp(v, "double") || !strcmp(v, "wavyDouble"));
                    rp.flags = onoff(&t, wp) && !dbl ? rp.flags | A_UNDER : rp.flags & ~A_UNDER;
                    rp.fx = dbl ? rp.fx | FX_DUNDER : rp.fx & ~FX_DUNDER;
                } else if (xml_is(n, wp, "strike"))
                    rp.flags = onoff(&t, wp) ? rp.flags | A_STRIKE : rp.flags & ~A_STRIKE;
                else if (xml_is(n, wp, "dstrike"))
                    rp.fx = onoff(&t, wp) ? rp.fx | FX_DSTRIKE : rp.fx & ~FX_DSTRIKE;
                else if (xml_is(n, wp, "caps"))
                    rp.fx = onoff(&t, wp) ? rp.fx | FX_CAPS : rp.fx & ~FX_CAPS;
                else if (xml_is(n, wp, "smallCaps"))
                    rp.fx = onoff(&t, wp) ? rp.fx | FX_SMALL : rp.fx & ~FX_SMALL;
                else if (xml_is(n, wp, "sz")) rp.sz = ival(&t, wp, "val", 0);
                else if (xml_is(n, wp, "vertAlign")) {
                    const char *v = wval(&t, wp, "val");
                    rp.flags &= ~(A_SUB | A_SUP);
                    if (v && !strcmp(v, "superscript")) rp.flags |= A_SUP;
                    else if (v && !strcmp(v, "subscript")) rp.flags |= A_SUB;
                } else if (xml_is(n, wp, "highlight")) {
                    const char *v = wval(&t, wp, "val");
                    int k;
                    rp.hilite = 0;
                    for (k = 1; v && k < HL_NUM; k++)
                        if (!strcmp(v, hl_name[k])) rp.hilite = k;
                } else if (xml_is(n, wp, "rFonts")) {
                    const char *v = wval(&t, wp, "ascii");
                    if (!v) v = wval(&t, wp, "hAnsi");
                    if (v && !ieq(v, r->deffont)) rp.face = doc_face_id(v);
                }
                else if (xml_is(n, wp, "color")) rp.color = hexcolor(wval(&t, wp, "val"));
                else if (xml_is(n, wp, "vanish")) rp.vanish = onoff(&t, wp);
            } else if (in_r && !rp.vanish) {
                if (xml_is(n, wp, "t")) {
                    uint16_t a = attr_of(&rp, &pp);
                    while (xml_next(&x, &t) == X_TEXT)
                        add_text(r, t.text, t.tlen, a);
                    /* t ist jetzt das End-Tag von w:t */
                } else if (xml_is(n, wp, "tab") || xml_is(n, wp, "ptab")) {
                    put_ch(r, '\t', attr_of(&rp, &pp));
                } else if (xml_is(n, wp, "noBreakHyphen")) {
                    put_ch(r, 0x2011, attr_of(&rp, &pp));
                } else if (xml_is(n, wp, "br") || xml_is(n, wp, "cr")) {
                    const char *ty = wval(&t, wp, "type");
                    if (ty && !strcmp(ty, "page") && !tbl) {
                        if (r->n) {
                            PP keep = pp;
                            finish_para(r, &pp);
                            pp = keep;
                            pp.sb = -1;
                        }
                        pp.pbb = 1;
                    } else if (ty && !strcmp(ty, "column")) {
                        put_ch(r, ' ', 0);
                    } else {                /* Zeilenumbruch: neuer Absatz (auch in Zellen) */
                        PP keep = pp;
                        finish_para(r, &pp);
                        pp = keep;
                        pp.pbb = 0;
                    }
                }
            }
        } else if (t.type == X_END) {
            if (xml_is(n, wp, "body")) in_body = 0;
            else if (xml_is(n, wp, "pPr")) in_ppr = 0;
            else if (in_tcpr && xml_is(n, wp, "tcPr")) {
                /* Lage der Zelle aus dem Raster (sonst aus tcW) */
                int k;
                in_tcpr = 0;
                if (ngrid) {
                    ccx = ccw = 0;
                    for (k = 0; k < gcol && k < ngrid; k++) ccx += grid[k];
                    for (k = gcol; k < gcol + span && k < ngrid; k++) ccw += grid[k];
                    if (!ccw) ccw = tcw ? tcw : 2000;
                } else {
                    ccx = rowx;
                    ccw = tcw ? tcw : 2000;
                }
            }
            else if (xml_is(n, wp, "rPr")) in_rpr = 0;
            else if (xml_is(n, wp, "r")) in_r = in_rpr = 0;
            else if (xml_is(n, wp, "hyperlink")) cur_link = 0;
            else if (!in_ppr && !in_rpr && (xml_is(n, wp, "ins") || xml_is(n, wp, "del"))) rd_rev = 0;
            else if (xml_is(n, wp, "p")) {
                if (in_p) finish_para(r, &pp);
                in_p = in_ppr = in_r = in_rpr = 0;
            } else if (tbl == 1 && xml_is(n, wp, "tc")) {
                gcol += span;
                rowx = ccx + ccw;
                tcol++;
            } else if (xml_is(n, wp, "tbl") && tbl > 0)
                tbl--;
        }
    }
}

int docx_sniff(const uint8_t *d, int32_t len)
{
    Zip *z;
    int32_t n;
    uint8_t *s;
    int ok = 0;
    if (len < 4 || d[0] != 'P' || d[1] != 'K' || !(z = zip_open(d, len)))
        return 0;
    if ((s = zip_get(z, "_rels/.rels", &n))) {
        ok = strstr((char *)s, "/officeDocument") != NULL;
        free(s);
    }
    zip_close(z);
    return ok;
}

Frag *docx_read(const uint8_t *d, int32_t len, DocxPage *pg)
{
    R *r = calloc(1, sizeof(R));
    Frag *f = NULL;
    char main[160] = "word/document.xml", path[200], wp[16] = "w";
    const Rel *rl;
    int32_t n;
    char *s;
    int i;
    pg->pg_w = 11906; pg->pg_h = 16838;
    pg->m_t = pg->m_b = pg->m_l = pg->m_r = 1440;
    pg->pagenum = 0;
    pg->titlepg = 0;
    pg->pagecolor = 0;
    pg->pgborder = 0;
    pg->lnnum = 0;
    pg->pgfmt = pg->pgstart = 0;
    pg->wmark = NULL;
    pg->wmdiag = 0;
    pg->autohyph = 0;
    pg->track = 0;
    pg->lossy = 0;
    rd_rev = rd_rau = 0;
    pg->hf[0] = pg->hf[1] = NULL;
    pg->prop[0] = pg->prop[1] = NULL;
    if (!r)
        return NULL;
    r->pg = pg;
    if (!(r->z = zip_open(d, len)))
        goto out;
    read_rels(r, "_rels/.rels");
    read_core(r);
    read_settings(r);
    if ((rl = rel_by_type(r, "officeDocument")))
        cpy(main, rl->target[0] == '/' ? rl->target + 1 : rl->target, sizeof(main));
    {
        char *sl = strrchr(main, '/');
        if (sl) {
            int l = sl - main + 1;
            if (l >= (int)sizeof(r->dir))
                goto out;
            memcpy(r->dir, main, l);
            r->dir[l] = 0;
            sprintf(path, "%s_rels/%s.rels", r->dir, sl + 1);
        } else {
            r->dir[0] = 0;
            sprintf(path, "_rels/%s.rels", main);
        }
    }
    r->nrel = 0;
    read_rels(r, path);
    if ((rl = rel_by_type(r, "styles"))) {
        rel_path(r, rl->target, path, sizeof(path));
        read_styles(r, path, wp);
    }
    if ((rl = rel_by_type(r, "numbering"))) {
        rel_path(r, rl->target, path, sizeof(path));
        read_numbering(r, path, wp);
    }
    r->nfn = r->ncm = r->nen = 0;
    if ((rl = rel_by_type(r, "footnotes"))) {
        rel_path(r, rl->target, path, sizeof(path));
        read_footnotes(r, path, 0);
    }
    if ((rl = rel_by_type(r, "comments"))) {
        rel_path(r, rl->target, path, sizeof(path));
        read_footnotes(r, path, 1);
    }
    if ((rl = rel_by_type(r, "endnotes"))) {
        rel_path(r, rl->target, path, sizeof(path));
        read_footnotes(r, path, 2);
    }
    if (!(s = (char *)part(r, main, &n)))
        goto out;
    read_body(r, s, n);
    free(s);
    if (r->err)
        goto out;
    if (!r->np) {
        PP pp;
        memset(&pp, 0, sizeof(pp));
        pp.sb = pp.sa = -1;
        finish_para(r, &pp);
    }
    if (r->err || !(f = calloc(1, sizeof(Frag))))
        goto out;
    f->p = r->p;
    f->n = r->np;
    r->p = NULL;
    r->np = 0;
out:
    for (i = 0; i < r->np; i++)
        para_free(r->p[i]);
    free(r->p);
    free(r->t);
    free(r->a);
    zip_close(r->z);
    free(r);
    if (!f)
        docx_page_free(pg);
    return f;
}

void docx_page_free(DocxPage *pg)
{
    int i;
    for (i = 0; i < 2; i++) {
        free(pg->hf[i]);
        free(pg->prop[i]);
        pg->hf[i] = pg->prop[i] = NULL;
    }
    free(pg->wmark);
    pg->wmark = NULL;
}

/* ===================== Schreiben ===================== */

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
    char b[96];
    sprintf(b, fmt, v);
    sb_s(s, b);
}

static void sb_wch(SB *s, wch c)
{
    char b[4];
    int n = 0;
    if (c >= 32 && c < 0x80 && c != '&' && c != '<' && c != '>' && s->n + 2 <= s->cap) {
        s->b[s->n++] = (char)c;         /* haeufigster Fall direkt (68030) */
        s->b[s->n] = 0;
        return;
    }
    if (c == '&') { sb_s(s, "&amp;"); return; }
    if (c == '<') { sb_s(s, "&lt;"); return; }
    if (c == '>') { sb_s(s, "&gt;"); return; }
    if (c < 32) return;
    if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
    if (c < 0x80) b[n++] = c;
    else if (c < 0x800) { b[n++] = 0xC0 | (c >> 6); b[n++] = 0x80 | (c & 63); }
    else { b[n++] = 0xE0 | (c >> 12); b[n++] = 0x80 | ((c >> 6) & 63); b[n++] = 0x80 | (c & 63); }
    sb_n(s, b, n);
}

#define XHDR "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
static void sb_attr(SB *s, const char *v);

/* Kopf-/Fusszeile: ein Absatz mit Tabstopps Mitte/rechts; {PAGE} -> Feld PAGE */
static void w_hf(SB *s, Doc *d, int which)
{
    char col[3][256];
    long tw = d->pg_w - d->m_l - d->m_r;
    int i, last = 0, tok = d->hf[which] && strstr(d->hf[which], "{PAGE}");
    for (i = 0; i < 3; i++) {
        hf_col(d->hf[which], i, col[i], sizeof(col[i]) - 8);
        if (col[i][0]) last = i;
    }
    if (which == 1 && d->pagenum && !tok) {    /* wie in der Ansicht: Mitte, sonst rechts */
        i = !col[1][0] ? 1 : 2;
        strcat(col[i], col[i][0] ? " {PAGE}" : "{PAGE}");
        if (i > last) last = i;
    }
    sb_s(s, XHDR);
    sb_s(s, which ? "<w:ftr" : "<w:hdr");
    sb_s(s, " xmlns:w=\"" W_NS "\" xmlns:r=\"" R_NS "\" xmlns:v=\"urn:schemas-microsoft-com:vml\""
            " xmlns:o=\"urn:schemas-microsoft-com:office:office\"><w:p><w:pPr>");
    sb_i(s, "<w:tabs><w:tab w:val=\"center\" w:pos=\"%ld\"/>", tw / 2);
    sb_i(s, "<w:tab w:val=\"right\" w:pos=\"%ld\"/></w:tabs><w:spacing w:after=\"0\"/></w:pPr>", tw);
    if (which == 0 && d->wmark) {       /* Wasserzeichen: Words VML-Form, auf den Rand zentriert */
        long w = d->pg_w / 40, h = w * 100 / (55 * (long)(strlen(d->wmark) ? strlen(d->wmark) : 1));
        if (h < 12) h = 12;
        if (h > 400) h = 400;
        sb_s(s, "<w:r><w:pict><v:shape id=\"PowerPlusWaterMarkObject1\" o:spid=\"_x0000_s1025\" type=\"#_x0000_t136\"");
        sb_i(s, " style=\"position:absolute;margin-left:0;margin-top:0;width:%ldpt;", w);
        sb_i(s, "height:%ldpt;", h);
        if (d->wmdiag)
            sb_s(s, "rotation:315;");
        sb_s(s, "z-index:-251657216;mso-position-horizontal:center;mso-position-horizontal-relative:margin;"
                "mso-position-vertical:center;mso-position-vertical-relative:margin\" o:allowincell=\"f\" fillcolor=\"silver\" stroked=\"f\">"
                "<v:fill opacity=\".5\"/><v:textpath style=\"font-family:&quot;Source Sans 3&quot;;font-size:1pt\" string=\"");
        sb_attr(s, d->wmark);
        sb_s(s, "\"/></v:shape></w:pict></w:r>");
    }
    for (i = 0; i <= last; i++) {
        const char *p = col[i], *q;
        if (i > 0)
            sb_s(s, "<w:r><w:tab/></w:r>");
        while (*p) {
            q = strstr(p, "{PAGE}");
            if (q != p) {
                char seg[256];
                int n = q ? q - p : (int)strlen(p);
                memcpy(seg, p, n);
                seg[n] = 0;
                sb_s(s, "<w:r><w:t xml:space=\"preserve\">");
                sb_attr(s, seg);
                sb_s(s, "</w:t></w:r>");
                p += n;
            }
            if (q == p) {
                if (d->pagenum)
                    sb_s(s, "<w:fldSimple w:instr=\" PAGE \"><w:r><w:t>1</w:t></w:r></w:fldSimple>");
                p += 6;
            }
        }
    }
    sb_s(s, which ? "</w:p></w:ftr>" : "</w:p></w:hdr>");
}

/* Attributwert (UTF-8) mit Entities */
static void sb_attr(SB *s, const char *v)
{
    for (; *v; v++) {
        if (*v == '&') sb_s(s, "&amp;");
        else if (*v == '<') sb_s(s, "&lt;");
        else if (*v == '"') sb_s(s, "&quot;");
        else if ((unsigned char)*v >= 32) sb_n(s, v, 1);
    }
}

static void w_rpr(SB *s, uint16_t a)
{
    const Fmt *f = fmt_get(a);
    if (!a || (!f->flags && !f->size && !f->color && !f->face && !f->hilite && !f->fx))
        return;
    sb_s(s, "<w:rPr>");
    if (doc_face_name(f->face)) {
        static const char *const at[3] = { "<w:rFonts w:ascii=\"", "\" w:hAnsi=\"", "\" w:cs=\"" };
        int k;
        for (k = 0; k < 3; k++) {
            sb_s(s, at[k]);
            sb_attr(s, doc_face_name(f->face));
        }
        sb_s(s, "\"/>");
    }
    if (f->flags & A_BOLD) sb_s(s, "<w:b/><w:bCs/>");
    if (f->flags & A_ITALIC) sb_s(s, "<w:i/><w:iCs/>");
    if (f->fx & FX_CAPS) sb_s(s, "<w:caps/>");
    if (f->fx & FX_SMALL) sb_s(s, "<w:smallCaps/>");
    if (f->flags & A_STRIKE) sb_s(s, "<w:strike/>");
    if (f->fx & FX_DSTRIKE) sb_s(s, "<w:dstrike/>");
    if (f->color) {
        char b[48];
        sprintf(b, "<w:color w:val=\"%06lX\"/>", (unsigned long)(f->color & 0xFFFFFF));
        sb_s(s, b);
    }
    if (f->size) {
        sb_i(s, "<w:sz w:val=\"%ld\"/>", f->size * 2L);
        sb_i(s, "<w:szCs w:val=\"%ld\"/>", f->size * 2L);
    }
    if (f->hilite && f->hilite < HL_NUM) {
        sb_s(s, "<w:highlight w:val=\"");
        sb_s(s, hl_name[f->hilite]);
        sb_s(s, "\"/>");
    }
    if (f->fx & FX_DUNDER) sb_s(s, "<w:u w:val=\"double\"/>");
    else if (f->flags & A_UNDER) sb_s(s, "<w:u w:val=\"single\"/>");
    if (f->flags & A_SUP) sb_s(s, "<w:vertAlign w:val=\"superscript\"/>");
    if (f->flags & A_SUB) sb_s(s, "<w:vertAlign w:val=\"subscript\"/>");
    sb_s(s, "</w:rPr>");
}

/* Bilder, die das Dokument benutzt (fuer word/media und die Beziehungen) */
static uint8_t img_used[IMG_MAX];
static int pic_no;

static void w_image(SB *s, int id)
{
    Img *im = doc_img(id);
    long cx, cy;
    if (!im)
        return;
    img_used[id] = 1;
    cx = (long)im->w * 635;
    cy = (long)im->h * 635;
    pic_no++;
    sb_s(s, "<w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">");
    sb_i(s, "<wp:extent cx=\"%ld\"", cx);
    sb_i(s, " cy=\"%ld\"/>", cy);
    sb_i(s, "<wp:docPr id=\"%ld\"", (long)pic_no);
    sb_i(s, " name=\"Picture %ld\"/>", (long)pic_no);
    sb_s(s, "<wp:cNvGraphicFramePr><a:graphicFrameLocks noChangeAspect=\"1\"/></wp:cNvGraphicFramePr>"
            "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
            "<pic:pic><pic:nvPicPr>");
    sb_i(s, "<pic:cNvPr id=\"0\" name=\"image%ld.", (long)id);
    sb_s(s, im->ext);
    sb_s(s, "\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill>");
    sb_i(s, "<a:blip r:embed=\"rIdImg%ld\"/>", (long)id);
    sb_s(s, "<a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/>");
    sb_i(s, "<a:ext cx=\"%ld\"", cx);
    sb_i(s, " cy=\"%ld\"/>", cy);
    sb_s(s, "</a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>"
            "</a:graphicData></a:graphic></wp:inline></w:drawing>");
}

static uint8_t link_used[LINK_MAX];

static uint8_t fn_used[FN_MAX], cm_used[CM_MAX];
static int fn_any, cm_any;

/* comments.xml: ein Absatz je benutzten Kommentar */
static void w_comments(SB *s)
{
    int i;
    sb_s(s, XHDR "<w:comments xmlns:w=\"" W_NS "\" xmlns:r=\"" R_NS "\">");
    for (i = 1; i < CM_MAX; i++)
        if (cm_used[i]) {
            sb_i(s, "<w:comment w:id=\"%ld\" w:author=\"", (long)i);
            sb_attr(s, doc_cm_author(i)[0] ? doc_cm_author(i) : "AmiWordCraft");
            sb_s(s, "\"><w:p><w:r><w:annotationRef/></w:r><w:r><w:t xml:space=\"preserve\">");
            sb_attr(s, doc_cm_text(i));
            sb_s(s, "</w:t></w:r></w:p></w:comment>");
        }
    sb_s(s, "</w:comments>");
}

/* footnotes.xml / endnotes.xml: Trenner (-1, 0) und die benutzten Noten als ein Absatz je Note */
static uint8_t en_used[FN_MAX];
static int en_any;
static void w_footnotes(SB *s, int en)
{
    const char *el = en ? "endnote" : "footnote";
    int i;
    sb_s(s, XHDR);
    sb_s(s, en ? "<w:endnotes" : "<w:footnotes");
    sb_s(s, " xmlns:w=\"" W_NS "\" xmlns:r=\"" R_NS "\">");
    for (i = 0; i < 2; i++) {
        sb_s(s, "<w:");
        sb_s(s, el);
        sb_s(s, i ? " w:type=\"continuationSeparator\" w:id=\"0\">" : " w:type=\"separator\" w:id=\"-1\">");
        sb_s(s, "<w:p><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>");
        sb_s(s, i ? "<w:r><w:continuationSeparator/></w:r></w:p></w:" : "<w:r><w:separator/></w:r></w:p></w:");
        sb_s(s, el);
        sb_s(s, ">");
    }
    for (i = 1; i < FN_MAX; i++)
        if (en ? en_used[i] : fn_used[i]) {
            const char *t = doc_fn_text(i);
            sb_s(s, "<w:");
            sb_s(s, el);
            sb_i(s, " w:id=\"%ld\">", (long)i);
            sb_s(s, "<w:p><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>");
            sb_s(s, "<w:r><w:rPr><w:vertAlign w:val=\"superscript\"/><w:sz w:val=\"20\"/></w:rPr>");
            sb_s(s, en ? "<w:endnoteRef/>" : "<w:footnoteRef/>");
            sb_s(s, "</w:r><w:r><w:rPr><w:sz w:val=\"20\"/></w:rPr><w:t xml:space=\"preserve\"> ");
            sb_attr(s, t);                  /* UTF-8, Sonderzeichen maskiert */
            sb_s(s, "</w:t></w:r></w:p></w:");
            sb_s(s, el);
            sb_s(s, ">");
        }
    sb_s(s, en ? "</w:endnotes>" : "</w:footnotes>");
}

static long rev_wid = 10000;           /* w:id der Aenderungen, getrennt von Kommentaren/Textmarken */
static void w_runs(SB *s, const Para *p)
{
    int32_t i = 0;
    int lk = 0, rv;                     /* offener w:hyperlink */
    const char *tc;
    while (i < p->len) {
        uint16_t a = p->a[i];
        int open = 0, l = fmt_get(a)->link;
        if (l != lk) {
            if (lk) sb_s(s, "</w:hyperlink>");
            if (l) {
                const char *u = doc_link_url(l);
                if (u[0] == '#') {
                    sb_s(s, "<w:hyperlink w:anchor=\"");
                    sb_attr(s, u + 1);
                    sb_s(s, "\">");
                } else {
                    link_used[l] = 1;
                    sb_i(s, "<w:hyperlink r:id=\"rIdLink%ld\">", (long)l);
                }
            }
            lk = l;
        }
        rv = fmt_get(a)->rev;
        tc = rv == REV_DEL ? "</w:delText>" : "</w:t>";
        if (rv) {                       /* nachverfolgte Aenderung um den Lauf */
            sb_i(s, rv == REV_INS ? "<w:ins w:id=\"%ld\" w:author=\"" : "<w:del w:id=\"%ld\" w:author=\"", ++rev_wid);
            sb_attr(s, doc_rev_author(fmt_get(a)->rau));
            sb_s(s, "\">");
        }
        sb_s(s, "<w:r>");
        w_rpr(s, a);
        for (; i < p->len && p->a[i] == a; i++) {
            if (p->t[i] == '\t') {
                if (open) { sb_s(s, tc); open = 0; }
                sb_s(s, "<w:tab/>");
            } else if (IS_IMG(p->t[i])) {
                if (open) { sb_s(s, tc); open = 0; }
                w_image(s, IMG_ID(p->t[i]));
            } else if (IS_BM(p->t[i])) {    /* Textmarke: leerer Bereich */
                long id = BM_ID(p->t[i]);
                if (open) { sb_s(s, tc); open = 0; }
                sb_i(s, "</w:r><w:bookmarkStart w:id=\"%ld\" w:name=\"", id);
                sb_attr(s, doc_bm_name(id));
                sb_i(s, "\"/><w:bookmarkEnd w:id=\"%ld\"/><w:r>", id);
                w_rpr(s, a);
            } else if (IS_CM(p->t[i])) {    /* Kommentar: leerer Bereich + Verweis */
                long id = CM_ID(p->t[i]);
                if (open) { sb_s(s, tc); open = 0; }
                sb_i(s, "</w:r><w:commentRangeStart w:id=\"%ld\"/>", id);
                sb_i(s, "<w:commentRangeEnd w:id=\"%ld\"/>", id);
                sb_i(s, "<w:r><w:commentReference w:id=\"%ld\"/></w:r><w:r>", id);
                w_rpr(s, a);
                cm_used[id] = 1;
                cm_any = 1;
            } else if (IS_EN(p->t[i])) {    /* Endnote: wie Fussnote */
                if (open) { sb_s(s, tc); open = 0; }
                sb_s(s, "</w:r><w:r><w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr>");
                sb_i(s, "<w:endnoteReference w:id=\"%ld\"/></w:r><w:r>", (long)EN_ID(p->t[i]));
                w_rpr(s, a);
                en_used[EN_ID(p->t[i])] = 1;
                en_any = 1;
            } else if (IS_FN(p->t[i])) {    /* eigener Lauf, hochgestellt */
                if (open) { sb_s(s, tc); open = 0; }
                sb_s(s, "</w:r><w:r><w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr>");
                sb_i(s, "<w:footnoteReference w:id=\"%ld\"/></w:r><w:r>", (long)FN_ID(p->t[i]));
                w_rpr(s, a);
                fn_used[FN_ID(p->t[i])] = 1;
                fn_any = 1;
            } else {
                if (!open) { sb_s(s, rv == REV_DEL ? "<w:delText xml:space=\"preserve\">" : "<w:t xml:space=\"preserve\">"); open = 1; }
                sb_wch(s, p->t[i]);
            }
        }
        if (open) sb_s(s, tc);
        sb_s(s, "</w:r>");
        if (rv)
            sb_s(s, rv == REV_INS ? "</w:ins>" : "</w:del>");
    }
    if (lk) sb_s(s, "</w:hyperlink>");
}

static const char *const style_id[ST_NUM] = { "Normal", "NoSpacing", "Title", "Heading1", "Heading2", "Heading3" };

/* Tabellenanfang: Raster aus allen Zellgrenzen */
static int w_tbl_open(SB *s, Doc *d, int32_t t0, int32_t t1, int *xs)
{
    int n = 0, i, k, j;
    for (i = t0; i <= t1; i++) {
        int e[2];
        e[0] = d->p[i]->cx;
        e[1] = d->p[i]->cx + d->p[i]->cw;
        for (k = 0; k < 2; k++) {
            for (j = 0; j < n && xs[j] != e[k]; j++)
                ;
            if (j == n && n < 64)
                xs[n++] = e[k];
        }
    }
    for (i = 1; i < n; i++)             /* sortieren */
        for (k = i; k > 0 && xs[k - 1] > xs[k]; k--) {
            int t = xs[k];
            xs[k] = xs[k - 1];
            xs[k - 1] = t;
        }
    sb_s(s, "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>");
    if (n && xs[0] > 0) sb_i(s, "<w:tblInd w:w=\"%ld\" w:type=\"dxa\"/>", (long)xs[0]);
    sb_s(s, "<w:tblBorders>");
    {
        static const char *const b[6] = { "top", "left", "bottom", "right", "insideH", "insideV" };
        for (k = 0; k < 6; k++) {
            sb_s(s, "<w:");
            sb_s(s, b[k]);
            sb_s(s, " w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>");
        }
    }
    sb_s(s, "</w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblCellMar><w:left w:w=\"108\" w:type=\"dxa\"/>"
            "<w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar><w:tblLook w:val=\"04A0\"/></w:tblPr><w:tblGrid>");
    for (i = 0; i + 1 < n; i++)
        sb_i(s, "<w:gridCol w:w=\"%ld\"/>", (long)(xs[i + 1] - xs[i]));
    sb_s(s, "</w:tblGrid>");
    return n;
}

static void w_tc_open(SB *s, const Para *p, const int *xs, int n)
{
    int a = 0, b = 0, k;
    for (k = 0; k < n; k++) {
        if (xs[k] == p->cx) a = k;
        if (xs[k] == p->cx + p->cw) b = k;
    }
    sb_i(s, "<w:tc><w:tcPr><w:tcW w:w=\"%ld\" w:type=\"dxa\"/>", (long)p->cw);
    if (b - a > 1) sb_i(s, "<w:gridSpan w:val=\"%ld\"/>", (long)(b - a));
    if (p->shd) {
        char h[80];
        sprintf(h, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06lX\"/>", (unsigned long)(p->shd & 0xFFFFFF));
        sb_s(s, h);
    }
    sb_s(s, "</w:tcPr>");
}

static void w_document(SB *s, Doc *d, int *nnum)
{
    int32_t i, t0 = -1, t1 = -1;
    int num = 2, in_list = 0, xs[64], nx = 0;
    sb_s(s, XHDR "<w:document xmlns:w=\"" W_NS "\" xmlns:r=\"" R_NS "\""
             " xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\""
             " xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
             " xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">");
    if (d->pagecolor) {
        char b[48];
        sprintf(b, "<w:background w:color=\"%06lX\"/>", (unsigned long)(d->pagecolor & 0xFFFFFF));
        sb_s(s, b);
    }
    sb_s(s, "<w:body>");
    for (i = 0; i < d->n; i++) {
        const Para *p = d->p[i];
        if (p->tbl) {                   /* Tabelle, Zeile, Zelle oeffnen */
            if (i > t1) {
                doc_table_bounds(d, i, &t0, &t1);
                nx = w_tbl_open(s, d, t0, t1, xs);
            }
            if (i == t0 || p->row != d->p[i - 1]->row) {
                if (i > t0) sb_s(s, "</w:tc></w:tr>");
                sb_s(s, "<w:tr>");
                w_tc_open(s, p, xs, nx);
            } else if (!same_cell(d->p[i - 1], p)) {
                sb_s(s, "</w:tc>");
                w_tc_open(s, p, xs, nx);
            }
        }
        int entry = p->toc && p->toc != TOC_HEAD;
        int ppr = p->style != ST_NORMAL || p->pbb || p->keep || p->list || p->sb >= 0 || p->sa >= 0 || p->lsp || p->toc ||
                  p->bdr || p->shd ||
                  p->lind > 0 || p->rind > 0 || (p->find != 0 && p->find != -1) || p->align != AL_LEFT;
        if (!p->list)
            in_list = 0;
        else if (!in_list) {
            in_list = 1;
            num++;          /* neue Liste: Nummerierung beginnt neu (wie in der Ansicht) */
        }
        sb_s(s, "<w:p>");
        if (ppr) {
            sb_s(s, "<w:pPr>");
            if (p->style != ST_NORMAL && p->style < ST_NUM) {
                sb_s(s, "<w:pStyle w:val=\"");
                sb_s(s, style_id[p->style]);
                sb_s(s, "\"/>");
            }
            if (p->toc && p->style == ST_NORMAL) {
                if (entry) sb_i(s, "<w:pStyle w:val=\"TOC%ld\"/>", (long)p->toc);
                else sb_s(s, "<w:pStyle w:val=\"TOCHeading\"/>");
            }
            if (p->keep & KP_NEXT) sb_s(s, "<w:keepNext/>");
            if (p->keep & KP_LINES) sb_s(s, "<w:keepLines/>");
            if (p->pbb && i > 0) sb_s(s, "<w:pageBreakBefore/>");
            if (p->list) {
                sb_i(s, "<w:numPr><w:ilvl w:val=\"%ld\"/>", (long)p->level);
                sb_i(s, "<w:numId w:val=\"%ld\"/></w:numPr>", p->list == LI_BULLET ? 1L : (long)num);
            }
            if (p->bdr && !p->tbl) {
                static const char *const side[4] = { "top", "left", "bottom", "right" };
                static const int bit[4] = { BD_TOP, BD_LEFT, BD_BOTTOM, BD_RIGHT };
                int k;
                sb_s(s, "<w:pBdr>");
                for (k = 0; k < 4; k++)
                    if (p->bdr & bit[k]) {
                        sb_s(s, "<w:");
                        sb_s(s, side[k]);
                        sb_s(s, k & 1 ? " w:val=\"single\" w:sz=\"4\" w:space=\"4\" w:color=\"auto\"/>"
                                      : " w:val=\"single\" w:sz=\"4\" w:space=\"1\" w:color=\"auto\"/>");
                    }
                sb_s(s, "</w:pBdr>");
            }
            if (p->shd && !p->tbl) {
                char b[64];
                sprintf(b, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06lX\"/>", (unsigned long)(p->shd & 0xFFFFFF));
                sb_s(s, b);
            }
            if (entry)
                sb_i(s, "<w:tabs><w:tab w:val=\"right\" w:leader=\"dot\" w:pos=\"%ld\"/></w:tabs>",
                     (long)(d->pg_w - d->m_l - d->m_r - (p->rind > 0 ? p->rind : 0)));
            if (p->sb >= 0 || p->sa >= 0 || p->lsp) {
                sb_s(s, "<w:spacing");
                if (p->sb >= 0) sb_i(s, " w:before=\"%ld\"", (long)p->sb);
                if (p->sa >= 0) sb_i(s, " w:after=\"%ld\"", (long)p->sa);
                if (p->lsp) sb_i(s, " w:line=\"%ld\" w:lineRule=\"auto\"", p->lsp * 240L / 100);
                sb_s(s, "/>");
            }
            if (!p->list && (p->lind > 0 || p->rind > 0 || (p->find != 0 && p->find != -1))) {
                sb_s(s, "<w:ind");
                if (p->lind > 0) sb_i(s, " w:left=\"%ld\"", (long)p->lind);
                if (p->rind > 0) sb_i(s, " w:right=\"%ld\"", (long)p->rind);
                if (p->find > 0) sb_i(s, " w:firstLine=\"%ld\"", (long)p->find);
                else if (p->find < -1) sb_i(s, " w:hanging=\"%ld\"", -(long)p->find);
                sb_s(s, "/>");
            }
            if (p->align != AL_LEFT)
                sb_s(s, p->align == AL_CENTER ? "<w:jc w:val=\"center\"/>" :
                        p->align == AL_RIGHT ? "<w:jc w:val=\"right\"/>" : "<w:jc w:val=\"both\"/>");
            sb_s(s, "</w:pPr>");
        }
        if (entry && (i == 0 || !d->p[i - 1]->toc || d->p[i - 1]->toc == TOC_HEAD))
            sb_s(s, "<w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText xml:space=\"preserve\">"
                    " TOC \\o &quot;1-3&quot; \\h \\z \\u </w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/></w:r>");
        w_runs(s, p);
        if (entry && (i == d->n - 1 || !d->p[i + 1]->toc || d->p[i + 1]->toc == TOC_HEAD))
            sb_s(s, "<w:r><w:fldChar w:fldCharType=\"end\"/></w:r>");
        sb_s(s, "</w:p>");
        if (p->tbl && i == t1) {
            sb_s(s, "</w:tc></w:tr></w:tbl>");
            if (i == d->n - 1)
                sb_s(s, "<w:p/>");      /* Word erwartet einen Absatz nach der Tabelle */
        }
    }
    sb_s(s, "<w:sectPr>");
    if (d->hf[0] || d->wmark) sb_s(s, "<w:headerReference w:type=\"default\" r:id=\"rId5\"/>");
    if (d->pagenum || d->hf[1]) sb_s(s, "<w:footerReference w:type=\"default\" r:id=\"rId4\"/>");
    sb_i(s, "<w:pgSz w:w=\"%ld\"", (long)d->pg_w);
    sb_i(s, " w:h=\"%ld\"", (long)d->pg_h);
    if (d->pg_w > d->pg_h) sb_s(s, " w:orient=\"landscape\"");
    sb_s(s, "/>");
    sb_i(s, "<w:pgMar w:top=\"%ld\"", (long)d->m_t);
    sb_i(s, " w:right=\"%ld\"", (long)d->m_r);
    sb_i(s, " w:bottom=\"%ld\"", (long)d->m_b);
    sb_i(s, " w:left=\"%ld\" w:header=\"708\" w:footer=\"708\" w:gutter=\"0\"/>", (long)d->m_l);
    if (d->pgborder)
        sb_s(s, "<w:pgBorders w:offsetFrom=\"page\">"
                "<w:top w:val=\"single\" w:sz=\"4\" w:space=\"24\" w:color=\"auto\"/>"
                "<w:left w:val=\"single\" w:sz=\"4\" w:space=\"24\" w:color=\"auto\"/>"
                "<w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"24\" w:color=\"auto\"/>"
                "<w:right w:val=\"single\" w:sz=\"4\" w:space=\"24\" w:color=\"auto\"/></w:pgBorders>");
    if (d->lnnum)
        sb_s(s, d->lnnum == LN_PAGE ? "<w:lnNumType w:countBy=\"1\" w:restart=\"newPage\"/>"
                                    : "<w:lnNumType w:countBy=\"1\" w:restart=\"continuous\"/>");
    if (d->pgfmt || d->pgstart > 1) {
        static const char *const fm[5] = { "decimal", "lowerRoman", "upperRoman", "lowerLetter", "upperLetter" };
        sb_s(s, "<w:pgNumType w:fmt=\"");
        sb_s(s, fm[d->pgfmt]);
        sb_s(s, "\"");
        if (d->pgstart > 1)
            sb_i(s, " w:start=\"%ld\"", (long)d->pgstart);
        sb_s(s, "/>");
    }
    if (d->titlepg && (d->hf[0] || d->hf[1] || d->pagenum))
        sb_s(s, "<w:titlePg/>");
    sb_s(s, "</w:sectPr></w:body></w:document>");
    *nnum = num;
}

static void w_style(SB *s, int st, const char *name)
{
    int pt = doc_style_pt(st), sb = doc_style_sb(st), sa = doc_style_sa(st);
    sb_s(s, "<w:style w:type=\"paragraph\"");
    if (st == ST_NORMAL) sb_s(s, " w:default=\"1\"");
    sb_s(s, " w:styleId=\"");
    sb_s(s, style_id[st]);
    sb_s(s, "\"><w:name w:val=\"");
    sb_s(s, name);
    sb_s(s, "\"/>");
    if (st != ST_NORMAL) sb_s(s, "<w:basedOn w:val=\"Normal\"/>");
    if (st >= ST_TITLE) sb_s(s, "<w:next w:val=\"Normal\"/>");
    sb_i(s, "<w:uiPriority w:val=\"%ld\"/><w:qFormat/>", st == ST_NORMAL ? 0L : st == ST_NOSPACING ? 1L : st == ST_TITLE ? 10L : 9L + st - ST_HEAD1 + 1);
    sb_s(s, "<w:pPr>");
    if (ST_IS_HEAD(st)) sb_s(s, "<w:keepNext/><w:keepLines/>");
    sb_i(s, "<w:spacing w:before=\"%ld\"", (long)sb);
    sb_i(s, " w:after=\"%ld\"/>", (long)sa);
    if (ST_IS_HEAD(st)) sb_i(s, "<w:outlineLvl w:val=\"%ld\"/>", (long)(st - ST_HEAD1));
    sb_s(s, "</w:pPr><w:rPr>");
    if (st >= ST_TITLE) sb_s(s, "<w:rFonts w:asciiTheme=\"majorHAnsi\" w:hAnsiTheme=\"majorHAnsi\" w:ascii=\"Aptos Display\" w:hAnsi=\"Aptos Display\"/>");
    if (ST_IS_HEAD(st)) sb_s(s, "<w:color w:val=\"0F4761\"/>");
    sb_i(s, "<w:sz w:val=\"%ld\"/>", pt * 2L);
    sb_i(s, "<w:szCs w:val=\"%ld\"/>", pt * 2L);
    sb_s(s, "</w:rPr></w:style>");
}

static void w_styles(SB *s)
{
    sb_s(s, XHDR "<w:styles xmlns:w=\"" W_NS "\"><w:docDefaults><w:rPrDefault><w:rPr>"
            "<w:rFonts w:ascii=\"Aptos\" w:hAnsi=\"Aptos\" w:eastAsia=\"Aptos\" w:cs=\"Aptos\"/>"
            "<w:sz w:val=\"22\"/><w:szCs w:val=\"22\"/><w:lang w:val=\"de-DE\" w:eastAsia=\"en-US\" w:bidi=\"ar-SA\"/>"
            "</w:rPr></w:rPrDefault><w:pPrDefault><w:pPr><w:spacing w:after=\"160\" w:line=\"240\" w:lineRule=\"auto\"/>"
            "</w:pPr></w:pPrDefault></w:docDefaults>");
    w_style(s, ST_NORMAL, "Normal");
    w_style(s, ST_NOSPACING, "No Spacing");
    w_style(s, ST_TITLE, "Title");
    w_style(s, ST_HEAD1, "heading 1");
    w_style(s, ST_HEAD2, "heading 2");
    w_style(s, ST_HEAD3, "heading 3");
    sb_s(s, "</w:styles>");
}

static void w_numbering(SB *s, int nnum)
{
    static const char *const bul[3] = { "\xE2\x80\xA2", "o", "\xE2\x96\xAA" };
    static const char *const fmt[3] = { "decimal", "lowerLetter", "lowerRoman" };
    int k, l;
    sb_s(s, XHDR "<w:numbering xmlns:w=\"" W_NS "\">");
    for (k = 0; k < 2; k++) {
        sb_i(s, "<w:abstractNum w:abstractNumId=\"%ld\"><w:multiLevelType w:val=\"hybridMultilevel\"/>", (long)k);
        for (l = 0; l < LI_LEVELS; l++) {
            sb_i(s, "<w:lvl w:ilvl=\"%ld\"><w:start w:val=\"1\"/>", (long)l);
            if (k == 0) {
                sb_s(s, "<w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"");
                sb_s(s, bul[l % 3]);
                sb_s(s, "\"/>");
            } else {
                sb_s(s, "<w:numFmt w:val=\"");
                sb_s(s, fmt[l % 3]);
                sb_i(s, "\"/><w:lvlText w:val=\"%%%ld.\"/>", l + 1L);
            }
            sb_i(s, "<w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%ld\" w:hanging=\"360\"/></w:pPr></w:lvl>", 720L * l + 360);
        }
        sb_s(s, "</w:abstractNum>");
    }
    sb_s(s, "<w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num>");
    for (k = 2; k <= nnum; k++) {
        sb_i(s, "<w:num w:numId=\"%ld\"><w:abstractNumId w:val=\"1\"/>", (long)k);
        for (l = 0; l < LI_LEVELS; l++)
            sb_i(s, "<w:lvlOverride w:ilvl=\"%ld\"><w:startOverride w:val=\"1\"/></w:lvlOverride>", (long)l);
        sb_s(s, "</w:num>");
    }
    sb_s(s, "</w:numbering>");
}

static int add_sb(ZipW *z, const char *name, SB *s)
{
    int ok = !s->err && zipw_add(z, name, (const uint8_t *)s->b, s->n);
    free(s->b);
    memset(s, 0, sizeof(*s));
    return ok;
}

uint8_t *docx_write(Doc *d, int32_t *len)
{
    ZipW *z = zipw_new();
    SB s, doc;
    int nnum = 2, ok = 1, i;
    static const char *const kinds[4] = { "png", "jpeg", "gif", "bmp" };
    if (!z)
        return NULL;
    memset(&s, 0, sizeof(s));
    memset(&doc, 0, sizeof(doc));
    memset(img_used, 0, sizeof(img_used));
    memset(link_used, 0, sizeof(link_used));
    memset(fn_used, 0, sizeof(fn_used));
    memset(cm_used, 0, sizeof(cm_used));
    memset(en_used, 0, sizeof(en_used));
    en_any = 0;
    cm_any = 0;
    rev_wid = 10000;
    fn_any = 0;
    pic_no = 0;
    w_document(&doc, d, &nnum);         /* zuerst: sammelt die benutzten Bilder */
    sb_s(&s, XHDR "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
             "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
             "<Default Extension=\"xml\" ContentType=\"application/xml\"/>");
    for (i = 0; i < 4; i++) {
        int k, any = 0;
        for (k = 0; k < IMG_MAX; k++)
            if (img_used[k] && !strcmp(doc_img(k)->ext, kinds[i]))
                any = 1;
        if (any) {
            sb_s(&s, "<Default Extension=\"");
            sb_s(&s, kinds[i]);
            sb_s(&s, "\" ContentType=\"image/");
            sb_s(&s, kinds[i]);
            sb_s(&s, "\"/>");
        }
    }
    sb_s(&s,
             "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
             "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>"
             "<Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml\"/>"
             "<Override PartName=\"/word/settings.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml\"/>");
    if (d->hf[0] || d->wmark)
        sb_s(&s, "<Override PartName=\"/word/header1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.header+xml\"/>");
    if (d->pagenum || d->hf[1])
        sb_s(&s, "<Override PartName=\"/word/footer1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.footer+xml\"/>");
    if (d->prop[0] || d->prop[1])
        sb_s(&s, "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>");
    if (fn_any)
        sb_s(&s, "<Override PartName=\"/word/footnotes.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.footnotes+xml\"/>");
    if (en_any)
        sb_s(&s, "<Override PartName=\"/word/endnotes.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.endnotes+xml\"/>");
    if (cm_any)
        sb_s(&s, "<Override PartName=\"/word/comments.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.comments+xml\"/>");
    sb_s(&s, "</Types>");
    ok &= add_sb(z, "[Content_Types].xml", &s);
    sb_s(&s, XHDR "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
             "<Relationship Id=\"rId1\" Type=\"" REL_T "officeDocument\" Target=\"word/document.xml\"/>");
    if (d->prop[0] || d->prop[1])
        sb_s(&s, "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>");
    sb_s(&s, "</Relationships>");
    ok &= add_sb(z, "_rels/.rels", &s);
    if (d->prop[0] || d->prop[1]) {
        sb_s(&s, XHDR "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\""
                 " xmlns:dc=\"http://purl.org/dc/elements/1.1/\">");
        if (d->prop[PR_TITLE]) {
            sb_s(&s, "<dc:title>");
            sb_attr(&s, d->prop[PR_TITLE]);
            sb_s(&s, "</dc:title>");
        }
        if (d->prop[PR_AUTHOR]) {
            sb_s(&s, "<dc:creator>");
            sb_attr(&s, d->prop[PR_AUTHOR]);
            sb_s(&s, "</dc:creator>");
        }
        sb_s(&s, "</cp:coreProperties>");
        ok &= add_sb(z, "docProps/core.xml", &s);
    }
    ok &= add_sb(z, "word/document.xml", &doc);
    for (i = 0; i < IMG_MAX; i++)
        if (img_used[i]) {
            Img *im = doc_img(i);
            char nm[40];
            sprintf(nm, "word/media/image%ld.%s", (long)i, im->ext);
            ok &= zipw_add(z, nm, im->data, im->len);
        }
    sb_s(&s, XHDR "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
             "<Relationship Id=\"rId1\" Type=\"" REL_T "styles\" Target=\"styles.xml\"/>"
             "<Relationship Id=\"rId2\" Type=\"" REL_T "numbering\" Target=\"numbering.xml\"/>"
             "<Relationship Id=\"rId3\" Type=\"" REL_T "settings\" Target=\"settings.xml\"/>");
    if (d->pagenum || d->hf[1])
        sb_s(&s, "<Relationship Id=\"rId4\" Type=\"" REL_T "footer\" Target=\"footer1.xml\"/>");
    if (d->hf[0] || d->wmark)
        sb_s(&s, "<Relationship Id=\"rId5\" Type=\"" REL_T "header\" Target=\"header1.xml\"/>");
    if (fn_any)
        sb_s(&s, "<Relationship Id=\"rId6\" Type=\"" REL_T "footnotes\" Target=\"footnotes.xml\"/>");
    if (en_any)
        sb_s(&s, "<Relationship Id=\"rId8\" Type=\"" REL_T "endnotes\" Target=\"endnotes.xml\"/>");
    if (cm_any)
        sb_s(&s, "<Relationship Id=\"rId7\" Type=\"" REL_T "comments\" Target=\"comments.xml\"/>");
    for (i = 1; i < LINK_MAX; i++)
        if (link_used[i] && doc_link_url(i)) {
            sb_i(&s, "<Relationship Id=\"rIdLink%ld\"", (long)i);
            sb_s(&s, " Type=\"" REL_T "hyperlink\" Target=\"");
            sb_attr(&s, doc_link_url(i));
            sb_s(&s, "\" TargetMode=\"External\"/>");
        }
    for (i = 0; i < IMG_MAX; i++)
        if (img_used[i]) {
            sb_i(&s, "<Relationship Id=\"rIdImg%ld\"", (long)i);
            sb_s(&s, " Type=\"" REL_T "image\"");
            sb_i(&s, " Target=\"media/image%ld.", (long)i);
            sb_s(&s, doc_img(i)->ext);
            sb_s(&s, "\"/>");
        }
    sb_s(&s, "</Relationships>");
    ok &= add_sb(z, "word/_rels/document.xml.rels", &s);
    w_styles(&s);
    ok &= add_sb(z, "word/styles.xml", &s);
    w_numbering(&s, nnum);
    ok &= add_sb(z, "word/numbering.xml", &s);
    sb_s(&s, XHDR "<w:settings xmlns:w=\"" W_NS "\">");
    if (d->pagecolor)
        sb_s(&s, "<w:displayBackgroundShape/>");
    if (d->track)
        sb_s(&s, "<w:trackRevisions/>");
    sb_s(&s, "<w:defaultTabStop w:val=\"709\"/>");
    if (d->autohyph)
        sb_s(&s, "<w:autoHyphenation/>");
    if (fn_any)
        sb_s(&s, "<w:footnotePr><w:footnote w:id=\"-1\"/><w:footnote w:id=\"0\"/></w:footnotePr>");
    if (en_any)
        sb_s(&s, "<w:endnotePr><w:endnote w:id=\"-1\"/><w:endnote w:id=\"0\"/></w:endnotePr>");
    sb_s(&s, "<w:compat><w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"15\"/></w:compat>"
             "</w:settings>");
    ok &= add_sb(z, "word/settings.xml", &s);
    if (d->hf[0] || d->wmark) {
        w_hf(&s, d, 0);
        ok &= add_sb(z, "word/header1.xml", &s);
    }
    if (fn_any) {
        w_footnotes(&s, 0);
        ok &= add_sb(z, "word/footnotes.xml", &s);
    }
    if (ok && en_any) {
        w_footnotes(&s, 1);
        ok &= add_sb(z, "word/endnotes.xml", &s);
    }
    if (ok && cm_any) {
        w_comments(&s);
        ok &= add_sb(z, "word/comments.xml", &s);
    }
    if (d->pagenum || d->hf[1]) {
        w_hf(&s, d, 1);
        ok &= add_sb(z, "word/footer1.xml", &s);
    }
    if (!ok) {
        free(zipw_finish(z, NULL));
        return NULL;
    }
    return zipw_finish(z, len);
}
