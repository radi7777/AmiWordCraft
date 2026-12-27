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
    int  b, i;              /* -1 nicht gesetzt, sonst 0/1 */
    int  has_col, has_font; /* color bzw. rFonts vorhanden (auch "auto" bzw. nur Theme) */
    uint32_t color;         /* 0x01RRGGBB, 0 = auto */
    char font[48];          /* rFonts ascii/hAnsi, "" = Theme */
    int  sb, sa;            /* Twips, -1 = keiner */
    char name[48];
    int  jc;                /* AL_*, -1 = keiner */
    int  has_line, lsp, lex;
    int  lind, rind, find;  /* NOIND = nicht gesetzt */
    int  k_next, k_lines, k_ctx;    /* -1 nicht gesetzt */
    int  has_tabs, tabs;    /* tabs: doc_tabs-Index */
    int  custom, slot;      /* w:customStyle; eigene Vorlage ST_USER.., 0 = noch nicht angelegt */
} StyleDef;
#define NOIND 0x7FFFFFFF

#define NSTY 256
#define NABS 128
#define NNUM 512
/* eine Ebene einer Liste aus numbering.xml */
typedef struct NSim { int32_t cnt[LI_LEVELS]; uint8_t on[LI_LEVELS]; } NSim;

/* naechste Nummer wie Word: ein Zaehler je abstractNum und Ebene. start: Anfangswerte der
   w:num; so: w:startOverride je Ebene (-1 = keiner), wirkt beim ersten Absatz der w:num */
static int32_t num_step(NSim *a, const int16_t *start, const int16_t *so, int first, int lvl)
{
    int k;
    for (k = 0; first && k < LI_LEVELS; k++)
        if (so[k] >= 0)
            a->on[k] = 0;
    for (k = 0; k <= lvl; k++)
        if (!a->on[k]) {                /* uebersprungene Ebenen zeigen ihren Anfangswert */
            a->cnt[k] = k < lvl ? start[k] : start[k] - 1;
            a->on[k] = 1;
        }
    a->cnt[lvl]++;
    for (k = lvl + 1; k < LI_LEVELS; k++)
        a->on[k] = 0;
    return a->cnt[lvl];
}
typedef struct NLvl { uint8_t type, nfmt, odd; int16_t start; int32_t left, hang; } NLvl;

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
    int      tslsp[16];         /* und Zeilenabstand (-1 = keiner) */
    int      tsbd[16];          /* deren Rahmen: Bits TB_* */
    char     tsbase[16][48];
    StyDef   defpp;             /* pPrDefault */
    NLvl     lv[NABS][LI_LEVELS];
    int      absid[NABS], nabs;
    int      numid[NNUM], numabs[NNUM], nnum;
    int16_t  numso[NNUM][LI_LEVELS];        /* startOverride, -1 = keiner */
    uint8_t  numused[NNUM];
    NSim     wsim[NABS];                    /* Zaehler wie Word: je abstractNum */
    int32_t  ocnt[LI_LEVELS];               /* Zaehler wie bei uns (para_count) */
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

static int16_t clamp16(int v)
{
    return v < -32000 ? -32000 : v > 32000 ? 32000 : v;
}

static int style_from_name(const char *nm)
{
    if (ieq(nm, "Normal")) return ST_NORMAL;
    if (ieq(nm, "No Spacing")) return ST_NOSPACING;
    if (ieq(nm, "Title")) return ST_TITLE;
    if (ieq(nm, "Subtitle")) return ST_SUBTITLE;
    if (ieq(nm, "Quote")) return ST_QUOTE;
    if (ieq(nm, "List Paragraph")) return ST_LISTPARA;
    if ((!strncmp(nm, "heading ", 8) || !strncmp(nm, "Heading ", 8)) && nm[8] >= '1' && nm[8] <= '9')
        return ST_HEAD1 + (nm[8] > '6' ? 5 : nm[8] - '1');
    return -1;
}

/* w:tab in w:tabs: Tabstopp setzen bzw. (val="clear") aufheben */
static void rd_tab(const XTok *t, const char *wp, TabSet *ts)
{
    const char *v = wval(t, wp, "val"), *ld = wval(t, wp, "leader");
    int pos = ival(t, wp, "pos", 0);
    if (!v || pos < -31000 || pos > 31000)
        return;
    if (!strcmp(v, "clear"))
        doc_tabs_del(ts, pos);
    else if (strcmp(v, "bar") && strcmp(v, "num"))
        doc_tabs_put(ts, pos, !strcmp(v, "center") ? TA_CENTER : !strcmp(v, "right") || !strcmp(v, "end") ? TA_RIGHT :
                     !strcmp(v, "decimal") ? TA_DEC : TA_LEFT,
                     !ld ? TL_NONE : !strcmp(ld, "dot") || !strcmp(ld, "middleDot") ? TL_DOT :
                     !strcmp(ld, "hyphen") ? TL_DASH : !strcmp(ld, "underscore") || !strcmp(ld, "heavy") ? TL_LINE : TL_NONE);
}

/* w:line/w:lineRule -> Prozent bzw. Twips (genau > 0, mindestens < 0); 0: kein Zeilenabstand angegeben */
static int rd_line(const XTok *t, const char *wp, int *lsp, int *lex)
{
    const char *rule = wval(t, wp, "lineRule");
    int v = ival(t, wp, "line", 0);
    if (v <= 0)
        return 0;
    *lsp = *lex = 0;
    if (!rule || !strcmp(rule, "auto")) {
        v = (v * 100 + 120) / 240;
        *lsp = v == 100 ? 0 : v > 255 ? 255 : v < 20 ? 20 : v;
    } else {
        if (v > 31000) v = 31000;
        *lex = !strcmp(rule, "atLeast") ? -v : v;
    }
    return 1;
}

static int rd_jc(const char *v)
{
    return !v ? AL_LEFT : !strcmp(v, "center") ? AL_CENTER : !strcmp(v, "right") || !strcmp(v, "end") ? AL_RIGHT :
           !strcmp(v, "both") || !strcmp(v, "distribute") ? AL_JUSTIFY : AL_LEFT;
}

/* w:ind: nur die angegebenen Werte aendern */
static void rd_ind(const XTok *t, const char *wp, int *l, int *rr, int *f)
{
    if (wval(t, wp, "left") || wval(t, wp, "start")) *l = ival(t, wp, "left", ival(t, wp, "start", 0));
    if (wval(t, wp, "right") || wval(t, wp, "end")) *rr = ival(t, wp, "right", ival(t, wp, "end", 0));
    if (wval(t, wp, "hanging")) *f = -ival(t, wp, "hanging", 0);
    else if (wval(t, wp, "firstLine")) *f = ival(t, wp, "firstLine", 0);
}

/* Rahmenlinien einer Tabelle */
enum { TB_TOP = 1, TB_BOTTOM = 2, TB_LEFT = 4, TB_RIGHT = 8, TB_INH = 16, TB_INV = 32 };
static int tb_bit(const char *n, const char *wp)
{
    return xml_is(n, wp, "top") ? TB_TOP : xml_is(n, wp, "bottom") ? TB_BOTTOM :
           xml_is(n, wp, "left") || xml_is(n, wp, "start") ? TB_LEFT :
           xml_is(n, wp, "right") || xml_is(n, wp, "end") ? TB_RIGHT :
           xml_is(n, wp, "insideH") ? TB_INH : xml_is(n, wp, "insideV") ? TB_INV : 0;
}
static int bd_on(const XTok *t, const char *wp)
{
    const char *v = wval(t, wp, "val");
    return v && strcmp(v, "none") && strcmp(v, "nil");
}

static void read_styles(R *r, const char *path, const char *wpre)
{
    int32_t len;
    char *s = (char *)part(r, path, &len);
    char wp[16];
    Xml x;
    XTok t;
    StyleDef *cur = NULL;
    int in_def_rpr = 0, in_def_ppr = 0, in_rpr = 0, in_ppr = 0, tcur = -1, in_tb = 0, sk = 0;
    TabSet ts;
    if (!s) return;
    ts.n = 0;
    cpy(wp, wpre, sizeof(wp));
    xml_init(&x, s, len);
    while (xml_next(&x, &t) != X_EOF) {
        if (t.type == X_START) {
            if (xml_is(t.name, NULL, "styles") || xml_is(t.name, wp, "styles")) {
                wprefix(&t, wp, sizeof(wp));
            } else if (xml_is(t.name, wp, "rPrDefault")) {
                in_def_rpr = 1;
            } else if (xml_is(t.name, wp, "pPrDefault")) {
                in_def_ppr = 1;
                r->defpp.sb = r->defpp.sa = 0;
            } else if (in_def_ppr) {
                int a, b, c;
                if (xml_is(t.name, wp, "spacing")) {
                    r->defpp.sb = clamp16(ival(&t, wp, "before", 0));
                    r->defpp.sa = clamp16(ival(&t, wp, "after", 0));
                    if (rd_line(&t, wp, &a, &b)) r->defpp.lsp = a, r->defpp.lex = b;
                } else if (xml_is(t.name, wp, "jc"))
                    r->defpp.align = rd_jc(wval(&t, wp, "val"));
                else if (xml_is(t.name, wp, "ind")) {
                    a = b = c = 0;
                    rd_ind(&t, wp, &a, &b, &c);
                    r->defpp.lind = clamp16(a); r->defpp.rind = clamp16(b); r->defpp.find = clamp16(c);
                }
            } else if (sk) {                    /* bedingte Formate einer Tabellenvorlage */
                sk++;
            } else if (tcur >= 0 && xml_is(t.name, wp, "tblStylePr")) {
                sk = 1;
            } else if (tcur >= 0 && xml_is(t.name, wp, "tblBorders")) {
                in_tb = 1;
                r->tsbd[tcur] = 0;
            } else if (tcur >= 0 && in_tb && tb_bit(t.name, wp)) {
                if (bd_on(&t, wp)) r->tsbd[tcur] |= tb_bit(t.name, wp);
            } else if (tcur >= 0 && xml_is(t.name, wp, "basedOn")) {
                cpy(r->tsbase[tcur], wval(&t, wp, "val"), sizeof(r->tsbase[0]));
            } else if (xml_is(t.name, wp, "style")) {
                const char *ty = wval(&t, wp, "type");
                cur = NULL;
                tcur = -1;
                if (ty && !strcmp(ty, "table") && r->ntsty < 16) {
                    tcur = r->ntsty++;
                    cpy(r->tsid[tcur], wval(&t, wp, "styleId"), sizeof(r->tsid[0]));
                    r->tssa[tcur] = r->tslsp[tcur] = -1;
                    r->tsbd[tcur] = -1;
                    r->tsbase[tcur][0] = 0;
                }
                if (ty && !strcmp(ty, "paragraph") && r->nsty < NSTY) {
                    cur = &r->sty[r->nsty];
                    memset(cur, 0, sizeof(*cur));
                    cur->ours = -1;
                    cur->outline = -1;
                    cur->b = cur->i = -1;
                    cur->sb = cur->sa = cur->jc = -1;
                    cur->lind = cur->rind = cur->find = NOIND;
                    cur->k_next = cur->k_lines = cur->k_ctx = -1;
                    cur->custom = wval(&t, wp, "customStyle") && !ieq(wval(&t, wp, "customStyle"), "0") &&
                                  !ieq(wval(&t, wp, "customStyle"), "false");
                    ts.n = 0;
                    cpy(cur->id, wval(&t, wp, "styleId"), sizeof(cur->id));
                    if (wval(&t, wp, "default") && (ieq(wval(&t, wp, "default"), "1") || ieq(wval(&t, wp, "default"), "true")))
                        r->defsty = r->nsty;
                    r->nsty++;
                }
            } else if (cur && xml_is(t.name, wp, "name")) {
                const char *v = wval(&t, wp, "val");
                if (v) {
                    cur->ours = style_from_name(v);
                    cpy(cur->name, v, sizeof(cur->name));
                }
            } else if (cur && xml_is(t.name, wp, "basedOn")) {
                cpy(cur->based, wval(&t, wp, "val"), sizeof(cur->based));
            } else if (cur && xml_is(t.name, wp, "outlineLvl")) {
                cur->outline = ival(&t, wp, "val", -1);
            } else if (tcur >= 0 && xml_is(t.name, wp, "spacing")) {
                int a, b;
                r->tssa[tcur] = ival(&t, wp, "after", -1);
                if (rd_line(&t, wp, &a, &b) && !b) r->tslsp[tcur] = a;
            } else if (cur && xml_is(t.name, wp, "pPr")) {
                in_ppr = 1;
            } else if (cur && xml_is(t.name, wp, "rPr")) {
                in_rpr = 1;
            } else if (cur && in_ppr && xml_is(t.name, wp, "numId")) {
                cur->num = ival(&t, wp, "val", 0);
            } else if (cur && in_ppr && xml_is(t.name, wp, "ilvl")) {
                cur->ilvl = ival(&t, wp, "val", 0);
            } else if (cur && in_ppr && xml_is(t.name, wp, "spacing")) {
                cur->sb = ival(&t, wp, "before", cur->sb);
                cur->sa = ival(&t, wp, "after", cur->sa);
                if (rd_line(&t, wp, &cur->lsp, &cur->lex)) cur->has_line = 1;
            } else if (cur && in_ppr && xml_is(t.name, wp, "jc")) {
                cur->jc = rd_jc(wval(&t, wp, "val"));
            } else if (cur && in_ppr && xml_is(t.name, wp, "ind")) {
                rd_ind(&t, wp, &cur->lind, &cur->rind, &cur->find);
            } else if (cur && in_ppr && xml_is(t.name, wp, "keepNext")) {
                cur->k_next = onoff(&t, wp);
            } else if (cur && in_ppr && xml_is(t.name, wp, "keepLines")) {
                cur->k_lines = onoff(&t, wp);
            } else if (cur && in_ppr && xml_is(t.name, wp, "contextualSpacing")) {
                cur->k_ctx = onoff(&t, wp);
            } else if (cur && in_ppr && xml_is(t.name, wp, "tab")) {
                rd_tab(&t, wp, &ts);
                cur->has_tabs = 1;
                cur->tabs = doc_tabs_id(&ts);
            } else if (cur && in_rpr && xml_is(t.name, wp, "b")) {
                cur->b = onoff(&t, wp);
            } else if (cur && in_rpr && xml_is(t.name, wp, "i")) {
                cur->i = onoff(&t, wp);
            } else if (cur && in_rpr && xml_is(t.name, wp, "color")) {
                const char *v = wval(&t, wp, "val");
                cur->has_col = 1;
                cur->color = v && *v && !ieq(v, "auto") ? 0x01000000 | (strtoul(v, NULL, 16) & 0xFFFFFF) : 0;
            } else if (cur && in_rpr && xml_is(t.name, wp, "rFonts")) {
                const char *v = wval(&t, wp, "ascii");
                cur->has_font = 1;                      /* Schrift des Designs = unsere Standardschrift */
                cpy(cur->font, wval(&t, wp, "asciiTheme") ? "" : v ? v : wval(&t, wp, "hAnsi"), sizeof(cur->font));
            } else if (in_def_rpr && xml_is(t.name, wp, "rFonts")) {
                const char *v = wval(&t, wp, "ascii");
                cpy(r->deffont, v ? v : wval(&t, wp, "hAnsi"), sizeof(r->deffont));
            } else if (xml_is(t.name, wp, "sz") && (in_def_rpr || (cur && in_rpr))) {
                int v = ival(&t, wp, "val", 0);
                if (in_def_rpr) r->defsz = v;
                else cur->sz = v;
            }
        } else if (t.type == X_END) {
            if (sk) { sk--; continue; }
            if (xml_is(t.name, wp, "rPrDefault")) in_def_rpr = 0;
            else if (xml_is(t.name, wp, "pPrDefault")) in_def_ppr = 0;
            else if (xml_is(t.name, wp, "tblBorders")) in_tb = 0;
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

/* Wert ueber basedOn erben wie Word (what: 0 Fett, 1 Kursiv, 2 Farbe, 3 Schrift) */
static StyleDef *style_has(R *r, StyleDef *s, int what)
{
    int k;
    for (k = 0; s && k < 12; k++) {
        if (what == 0 ? s->b >= 0 : what == 1 ? s->i >= 0 : what == 2 ? s->has_col : s->has_font)
            return s;
        s = style_by_id(r, s->based);
    }
    return NULL;
}

/* Word-Standardfarben fuer Ueberschriften: bleiben bei uns "automatisch" (blau) */
static int word_head_col(uint32_t c)
{
    static const uint32_t w[] = { 0x0F4761, 0x2F5496, 0x1F3763, 0x365F91, 0x4F81BD, 0x243F60, 0x17365D };
    unsigned k;
    for (k = 0; k < sizeof(w) / sizeof(w[0]); k++)
        if ((c & 0xFFFFFF) == w[k])
            return 1;
    return 0;
}

/* Gliederungsebene 0..8 einer Vorlage (auch geerbt), sonst -1 */
static int style_outline(R *r, StyleDef *s)
{
    int k;
    for (k = 0; s && k < 12; k++) {
        if (s->ours >= 0) return ST_IS_HEAD(s->ours) ? s->ours - ST_HEAD1 : -1;
        if (s->outline >= 0 && s->outline < 9) return s->outline;
        s = style_by_id(r, s->based);
    }
    return -1;
}

/* fertige Werte der Vorlage s samt allem Geerbten */
static void sty_resolve(R *r, StyleDef *s, StyDef *o)
{
    StyleDef *c[12], *h;
    int n = 0, pt = (style_sz(r, s) + 1) / 2, head = style_outline(r, s) >= 0 || s->ours == ST_TITLE;
    *o = r->defpp;
    o->pt = pt < 1 ? 1 : pt > 255 ? 255 : pt;
    if ((h = style_has(r, s, 0)) && h->b > 0) o->fl |= SF_BOLD;
    if ((h = style_has(r, s, 1)) && h->i > 0) o->fl |= SF_ITALIC;
    if ((h = style_has(r, s, 2)) && h->color && !(head && word_head_col(h->color)))
        o->color = h->color;
    if ((h = style_has(r, s, 3)) && h->font[0] && !ieq(h->font, r->deffont))
        o->face = doc_face_id(h->font);
    for (h = s; h && n < 12; h = style_by_id(r, h->based))
        c[n++] = h;
    while (n-- > 0) {
        h = c[n];
        if (h->sb >= 0) o->sb = clamp16(h->sb);
        if (h->sa >= 0) o->sa = clamp16(h->sa);
        if (h->jc >= 0) o->align = h->jc;
        if (h->has_line) o->lsp = h->lsp, o->lex = h->lex;
        if (h->lind != NOIND) o->lind = clamp16(h->lind > 0 ? h->lind : 0);
        if (h->rind != NOIND) o->rind = clamp16(h->rind > 0 ? h->rind : 0);
        if (h->find != NOIND) o->find = clamp16(h->find);
        if (h->k_next >= 0) o->keep = h->k_next ? o->keep | KP_NEXT : o->keep & ~KP_NEXT;
        if (h->k_lines >= 0) o->keep = h->k_lines ? o->keep | KP_LINES : o->keep & ~KP_LINES;
        if (h->k_ctx >= 0) o->keep = h->k_ctx ? o->keep | KP_CTX : o->keep & ~KP_CTX;
        if (h->has_tabs) o->tabs = h->tabs;
    }
    if (o->find < -o->lind) o->find = -o->lind;
    if (head) o->keep &= KP_CTX;        /* Ueberschriften halten ohnehin zusammen */
}

/* eigene Vorlage des Dokuments in einen freien Platz ab ST_USER uebernehmen; 0: keiner frei */
static int style_slot(R *r, StyleDef *s)
{
    int st;
    if (s->slot)
        return s->slot;
    for (st = ST_USER; st < ST_NUM && r->pg->sty[st].name; st++)
        ;
    if (st == ST_NUM || !s->name[0])
        return 0;
    sty_resolve(r, s, &r->pg->sty[st]);
    if (!(r->pg->sty[st].name = doc_sname_id(s->name)))
        return 0;
    return s->slot = st;
}

/* unsere Vorlage einer Word-Vorlage: gleichnamig, sonst Ueberschrift ueber die Gliederung,
   sonst als eigene Vorlage */
static int style_ours(R *r, StyleDef *s)
{
    int k = style_outline(r, s);
    if (s->ours >= 0) return s->ours;
    if (k >= 0) return ST_HEAD1 + (k > 5 ? 5 : k);
    if (!strncmp(s->id, "TOC", 3) || !strncmp(s->id, "toc", 3) || !strncmp(s->id, "Verzeichnis", 11))
        return ST_NORMAL;
    if ((k = style_slot(r, s)))
        return k;
    for (k = 0; s && k < 12; k++) {
        if (s->ours >= 0) return s->ours;
        s = style_by_id(r, s->based);
    }
    return ST_NORMAL;
}

/* w:numFmt + w:lvlText -> Para.nfmt */
static void lvl_fmt(NLvl *l, int lvl, const char *fmt, const char *txt)
{
    static const char *const kn[5] = { "decimal", "lowerLetter", "upperLetter", "lowerRoman", "upperRoman" };
    static const uint8_t def[3] = { NF_DEC, NF_LALPHA, NF_LROMAN };
    int k, n = 0, suf, e = strlen(txt);
    const char *q;
    if (l->type == LI_BULLET) {
        const uint8_t *u = (const uint8_t *)txt;
        k = !strcmp(txt, "o") ? NB_CIRC : u[0] == '-' || (u[0] == 0xE2 && u[1] == 0x80 && (u[2] == 0x93 || u[2] == 0x94)) ? NB_DASH :
            (u[0] == 0xEF && u[1] == 0x82 && u[2] == 0xA7) || (u[0] == 0xE2 && u[1] == 0x96) ? NB_SQUARE :
            (u[0] == 0xEF && u[1] == 0x83 && u[2] == 0x98) || (u[0] == 0xC2 && u[1] == 0xBB) ? NB_RAQUO : NB_DISC;
        l->nfmt = k == lvl % 3 + 1 ? 0 : k;
        return;
    }
    for (k = 0; k < 5 && strcmp(fmt, kn[k]); k++)
        ;
    if (k == 5) {
        k = 0;
        if (strcmp(fmt, "decimalZero") && strcmp(fmt, "ordinal"))
            l->odd = 1;
    }
    for (q = txt; (q = strchr(q, '%')); q++)
        n++;
    if (!n || (txt[0] != '%' && txt[0] != '('))
        l->odd = 1;                         /* "Kapitel 1", Text ohne Nummer */
    suf = e && txt[e - 1] == '.' ? NF_DOT : e && txt[e - 1] == ')' ? (txt[0] == '(' ? NF_PAREN2 : NF_PAREN) : NF_PLAIN;
    if (e > 1 && (txt[e - 1] == ' ' && txt[e - 2] == '.'))
        suf = NF_DOT;
    l->nfmt = (NF_DEC + k) | suf | (n > 1 ? NF_LEGAL : 0);
    if (l->nfmt == def[lvl % 3])
        l->nfmt = 0;
}

static void read_numbering(R *r, const char *path, const char *wpre)
{
    int32_t len;
    char *s = (char *)part(r, path, &len);
    char wp[16], fmt[24] = "", txt[48] = "";
    Xml x;
    XTok t;
    int ab = -1, lvl = -1, num = -1, ov = -1, k;
    NLvl *l = NULL;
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
                for (k = 0; k < LI_LEVELS; k++) {
                    memset(&r->lv[ab][k], 0, sizeof(NLvl));
                    r->lv[ab][k].type = LI_NUMBER;
                    r->lv[ab][k].start = 1;
                    r->lv[ab][k].left = 720 * k + 720;
                    r->lv[ab][k].hang = 360;
                }
            } else if (ab >= 0 && xml_is(t.name, wp, "lvl")) {
                lvl = ival(&t, wp, "ilvl", -1);
                l = lvl >= 0 && lvl < LI_LEVELS ? &r->lv[ab][lvl] : NULL;
                fmt[0] = txt[0] = 0;
            } else if (l && xml_is(t.name, wp, "numFmt")) {
                cpy(fmt, wval(&t, wp, "val"), sizeof(fmt));
                l->type = !strcmp(fmt, "bullet") ? LI_BULLET : !strcmp(fmt, "none") ? LI_NONE : LI_NUMBER;
            } else if (l && xml_is(t.name, wp, "lvlText")) {
                cpy(txt, wval(&t, wp, "val"), sizeof(txt));
            } else if (l && xml_is(t.name, wp, "start")) {
                l->start = clamp16(ival(&t, wp, "val", 1));
            } else if (l && xml_is(t.name, wp, "ind")) {
                int a = l->left, b = 0, c = 0;
                rd_ind(&t, wp, &a, &b, &c);
                l->left = a;
                l->hang = -c;
            } else if (xml_is(t.name, wp, "num") && r->nnum < NNUM) {
                num = r->nnum++;
                r->numid[num] = ival(&t, wp, "numId", -1);
                r->numabs[num] = -1;
                for (k = 0; k < LI_LEVELS; k++)
                    r->numso[num][k] = -1;
            } else if (num >= 0 && xml_is(t.name, wp, "abstractNumId")) {
                int id = ival(&t, wp, "val", -1);
                for (k = 0; k < r->nabs; k++)
                    if (r->absid[k] == id)
                        r->numabs[num] = k;
            } else if (num >= 0 && xml_is(t.name, wp, "lvlOverride")) {
                ov = ival(&t, wp, "ilvl", -1);
            } else if (num >= 0 && ov >= 0 && ov < LI_LEVELS && xml_is(t.name, wp, "startOverride")) {
                r->numso[num][ov] = clamp16(ival(&t, wp, "val", 1));
            }
        } else if (t.type == X_END) {
            if (xml_is(t.name, wp, "abstractNum")) ab = -1;
            else if (xml_is(t.name, wp, "lvl")) {
                if (l && l->type != LI_NONE)
                    lvl_fmt(l, lvl, fmt[0] ? fmt : "decimal", txt);
                lvl = -1;
                l = NULL;
            } else if (xml_is(t.name, wp, "num")) num = -1;
            else if (xml_is(t.name, wp, "lvlOverride")) ov = -1;
        }
    }
    free(s);
}

static int num_idx(R *r, int numid)
{
    int i;
    for (i = 0; numid > 0 && i < r->nnum; i++)
        if (r->numid[i] == numid)
            return i;
    return -1;                              /* unbekannte Liste: Word zeigt sie auch nicht */
}

static int word_num(R *r, int ni, int lvl)
{
    int ab = r->numabs[ni], k, first = !r->numused[ni];
    int16_t st[LI_LEVELS];
    for (k = 0; k < LI_LEVELS; k++)
        st[k] = r->numso[ni][k] >= 0 ? r->numso[ni][k] : r->lv[ab][k].start;
    r->numused[ni] = 1;
    return num_step(&r->wsim[ab], st, r->numso[ni], first, lvl);
}

/* ---------- Absatzaufbau ---------- */
typedef struct PP {             /* Absatzeigenschaften waehrend des Lesens */
    int style, align, numid, ilvl, has_num;
    int lind, rind, find, sb, sa, lsp, pbb, keep;
    int base_sz;                /* Vorlagengroesse in halben Punkt */
    int toc;                    /* Inhaltsverzeichnis (Para.toc) */
    int bdr;                    /* Rahmen BD_* */
    uint32_t shd;               /* Schattierung 0x01RRGGBB */
    uint32_t cshd;              /* Schattierung der Zelle */
    int tbl, row, col, cx, cw;  /* Tabellenzelle */
    int lex, toc_ind;
    TabSet ts;                  /* Tabstopps: Vorlage + eigene */
    int snum;                   /* Liste kommt aus der Vorlage */
    int dl, dh;                 /* direkter Einzug links/haengend (NOIND = keiner) */
    int xfl, xface;             /* Zeichenformat einer Vorlage, die wir nur annaehern */
    uint32_t xcol;
    int rht, tfl, cbd;          /* Zeile/Zelle */
    int tsa, tlsp;              /* Tabellenvorlage: Abstand danach, Zeilenabstand (-1 = keiner) */
} PP;

/* Absatz beginnt mit der Vorlage sd (NULL: Standard) */
static void pp_style(R *r, PP *pp, StyleDef *sd)
{
    const StyDef *ref;
    StyDef v;
    if (sd) {
        pp->style = style_ours(r, sd);
        sty_resolve(r, sd, &v);
        pp->base_sz = style_sz(r, sd);
    } else {
        pp->style = ST_NORMAL;
        v = r->pg->sty[ST_NORMAL];
        pp->base_sz = v.pt * 2;
    }
    ref = &r->pg->sty[pp->style];
    if (pp->tbl) {                      /* die Tabellenvorlage geht vor den Dokumentstandard */
        if (pp->tsa >= 0 && v.sa == r->defpp.sa) v.sa = pp->tsa;
        if (pp->tlsp >= 0 && v.lsp == r->defpp.lsp && v.lex == r->defpp.lex) v.lsp = pp->tlsp, v.lex = 0;
    }
    pp->align = v.align;
    pp->lsp = v.lsp;
    pp->lex = v.lex;
    pp->lind = v.lind;
    pp->rind = v.rind;
    pp->find = v.find;
    pp->keep = v.keep;
    pp->ts = *doc_tabs(v.tabs);
    pp->sb = v.sb != ref->sb ? v.sb : -1;
    pp->sa = v.sa != ref->sa ? v.sa : -1;
    pp->xfl = v.fl & ~ref->fl;
    pp->xcol = v.color != ref->color ? v.color : 0;
    pp->xface = v.face != ref->face ? v.face : 0;
}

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

static void finish_para(R *r, PP *pp)
{
    Para *p;
    int ni = pp->has_num ? num_idx(r, pp->numid) : -1, lv = pp->ilvl < 0 ? 0 : pp->ilvl >= LI_LEVELS ? LI_LEVELS - 1 : pp->ilvl;
    NLvl *l = ni >= 0 && r->numabs[ni] >= 0 ? &r->lv[r->numabs[ni]][lv] : NULL;
    int lt = l ? l->type : ni >= 0 ? LI_BULLET : LI_NONE;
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
    p->level = lt ? lv : 0;
    p->rind = clamp16(pp->rind > 0 ? pp->rind : 0);
    if (!lt) {
        p->lind = clamp16(pp->lind > 0 ? pp->lind : 0);
        p->find = clamp16(pp->find < -p->lind ? -p->lind : pp->find);
    } else {                            /* unser Raster: Text bei 720 * Ebene + 360, Zeichen 360 davor */
        int left = l ? l->left : 720 * lv + 720, hang = l ? l->hang : 360;
        if (pp->snum && pp->lind > 0) {     /* Liste und Einzug aus derselben Vorlage */
            left = pp->lind;
            if (pp->find < 0) hang = -pp->find;
        }
        if (pp->dl != NOIND) left = pp->dl;
        if (pp->dh != NOIND) hang = -pp->dh;
        if (hang < 100) left += 360, hang = 360;
        p->lind = clamp16(left - (720 * lv + 360));
        p->find = hang == 360 ? 0 : clamp16(-hang);
        p->nfmt = l ? l->nfmt : 0;
        if (l && l->odd)
            r->pg->lossy = 1;
    }
    p->sb = pp->sb >= 0 ? clamp16(pp->sb) : -1;
    p->sa = pp->sa >= 0 ? clamp16(pp->sa) : -1;
    p->lsp = pp->lsp;
    p->lex = pp->lex;
    p->pbb = pp->pbb && r->np > 0 && !pp->tbl;
    p->keep = ST_IS_HEAD(p->style) ? pp->keep & KP_CTX : pp->tbl ? pp->keep & ~(KP_NEXT | KP_LINES) : pp->keep;
    p->toc = pp->tbl ? 0 : pp->toc;
    p->tabs = p->toc ? 0 : doc_tabs_id(&pp->ts);
    p->bdr = pp->tbl ? pp->cbd : pp->bdr;   /* Zelle: vorlaeufig, siehe tbl_done */
    p->shd = pp->tbl ? pp->cshd : pp->shd;
    if (pp->tbl) {
        p->tbl = 1;
        p->row = pp->row;
        p->col = pp->col > 255 ? 255 : pp->col;
        p->cx = clamp16(pp->cx);
        p->cw = clamp16(pp->cw > 200 ? pp->cw : 200);
        p->rht = clamp16(pp->rht);
        p->tfl = pp->tfl;
    }
    r->p[r->np++] = p;
    r->n = 0;
    {                                   /* Nummern wie in Word: weicht unsere Zaehlung ab, fest angeben */
        int32_t save[LI_LEVELS];
        int w = lt == LI_NUMBER && l ? word_num(r, ni, lv) : 0, k;
        memcpy(save, r->ocnt, sizeof(save));
        para_count(r->p, r->np - 1, r->ocnt);
        for (k = 0; k < 2 && lt == LI_NUMBER && l && p->num != w && w >= 0 && w < 0xFFFE; k++) {
            memcpy(r->ocnt, save, sizeof(save));
            p->nstart = k ? w + 1 : NS_CONT;
            para_count(r->p, r->np - 1, r->ocnt);
        }
    }
}

/* Tabelle fertig (Absaetze ab p0): p->bdr traegt unten die gezeigten, oben (<< 4) die
   abgeschalteten Linien der Zelle; daraus mit den Tabellenrahmen tb die fehlenden */
static void tbl_done(R *r, int32_t p0, int tb)
{
    int32_t i;
    int last = r->np > p0 ? r->p[r->np - 1]->row : 0;
    for (i = p0; i < r->np; i++) {
        Para *p = r->p[i];
        int32_t j = i;
        int v = 0, lc;
        while (j + 1 < r->np && r->p[j + 1]->row == p->row)
            j++;
        lc = r->p[j]->col;
        if (tb & (p->row == 0 ? TB_TOP : TB_INH)) v |= BD_TOP;
        if (tb & (p->row == last ? TB_BOTTOM : TB_INH)) v |= BD_BOTTOM;
        if (tb & (p->col == 0 ? TB_LEFT : TB_INV)) v |= BD_LEFT;
        if (tb & (p->col == lc ? TB_RIGHT : TB_INV)) v |= BD_RIGHT;
        v = (v & ~(p->bdr >> 4)) | (p->bdr & BD_BOX);
        p->bdr = ~v & BD_BOX;
    }
}

/* Laufformat -> Attribut-Index */
typedef struct RP { int flags, sz, color, vanish, face, hilite, link, fx; } RP;

static int rd_rev, rd_rau;              /* offenes w:ins/w:del beim Lesen */
static const StyDef *rd_sty;            /* Vorlagen des gelesenen Dokuments */
static uint16_t attr_of(const RP *rp, const PP *pp)
{
    Fmt f;
    int sz = rp->sz ? rp->sz : pp->base_sz;
    int spt = rd_sty && pp->style < ST_NUM ? rd_sty[pp->style].pt : doc_style_pt(pp->style);
    memset(&f, 0, sizeof(f));
    f.flags = rp->flags | (pp->xfl & SF_BOLD ? A_BOLD : 0) | (pp->xfl & SF_ITALIC ? A_ITALIC : 0);
    if (sz && sz != spt * 2) {
        int pt = (sz + 1) / 2;
        f.size = pt < 1 ? 1 : pt > 255 ? 255 : pt;
    }
    f.color = rp->color ? rp->color : pp->xcol;
    f.face = rp->face ? rp->face : pp->xface;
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
                if (v && strstr(v, "NUMPAGES")) {
                    hf_add(para[pc], "{PAGES}", 7, 0);
                    skip = 1;
                } else if (v && strstr(v, "PAGE")) {
                    *page = 1;
                    hf_add(para[pc], "{PAGE}", 6, 0);
                    skip = 1;
                }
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
                        hf_add(para[pc], "{PAGES}", 7, 0);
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
                skip = 0;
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
                    if (page)               /* oben oder unten: {PAGE} steht im Text */
                        r->pg->pagenum = 1;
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
    int ccx = 0, ccw = 0, tsa = -1, tlsp = -1, tbd = 0, in_tbd = 0, in_tcb = 0, cbd = 0, ctf = 0, rht = 0, rtf = 0;
    int32_t tp0 = 0;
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
                    tsa = tlsp = -1;
                    tbd = in_tbd = in_tcb = 0;
                    tp0 = r->np;
                } else
                    r->pg->lossy = 1;       /* verschachtelt: Inhalt in die aeussere Zelle */
            } else if (tbl == 1 && xml_is(n, wp, "tblStyle")) {
                const char *v = wval(&t, wp, "val");
                int k, l, bd = -1;
                for (l = 0; l < 8 && v && *v; l++) {        /* samt den Vorlagen, auf denen sie beruht */
                    for (k = 0; k < r->ntsty && strcmp(r->tsid[k], v); k++)
                        ;
                    if (k == r->ntsty)
                        break;
                    if (tsa < 0) tsa = r->tssa[k];
                    if (tlsp < 0) tlsp = r->tslsp[k];
                    if (bd < 0) bd = r->tsbd[k];
                    v = r->tsbase[k];
                }
                if (bd > 0) tbd = bd;
            } else if (tbl == 1 && xml_is(n, wp, "tblBorders")) {
                in_tbd = 1;
            } else if (in_tbd && tb_bit(n, wp)) {
                tbd = bd_on(&t, wp) ? tbd | tb_bit(n, wp) : tbd & ~tb_bit(n, wp);
            } else if (in_tcpr && xml_is(n, wp, "tcBorders")) {
                in_tcb = 1;
            } else if (in_tcb) {
                int k = tb_bit(n, wp), b = k == TB_TOP ? BD_TOP : k == TB_BOTTOM ? BD_BOTTOM : k == TB_LEFT ? BD_LEFT :
                                           k == TB_RIGHT ? BD_RIGHT : 0;
                cbd |= bd_on(&t, wp) ? b : b << 4;
            } else if (in_tcpr && xml_is(n, wp, "vAlign")) {
                const char *v = wval(&t, wp, "val");
                ctf |= !v ? 0 : !strcmp(v, "center") ? TF_CENTER : !strcmp(v, "bottom") ? TF_BOTTOM : 0;
            } else if (tbl == 1 && xml_is(n, wp, "trHeight")) {
                rht = ival(&t, wp, "val", 0);
            } else if (tbl == 1 && xml_is(n, wp, "tblHeader")) {
                rtf = onoff(&t, wp) ? TF_HEAD : 0;
            } else if (tbl == 1 && xml_is(n, wp, "gridBefore")) {
                gcol = ival(&t, wp, "val", 0);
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
                rht = rtf = 0;
            } else if (tbl == 1 && xml_is(n, wp, "tc")) {
                span = 1;
                tcw = 0;
                cshd = 0;
                cbd = 0;
                ctf = rtf;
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
                const char *v = wval(&t, wp, "val");
                if (!v || strcmp(v, "restart"))
                    ctf |= TF_VM;
            } else if (xml_is(n, wp, "p")) {
                {   /* verschachtelte Tabellen: ihre Absaetze landen in der aeusseren Zelle */
                    memset(&pp, 0, sizeof(pp));
                    pp.dl = pp.dh = NOIND;
                    pp.tsa = tsa;
                    pp.tlsp = tlsp;
                    pp.tbl = tbl > 0;
                    pp_style(r, &pp, def);
                    pp.pbb = pend_pbb;
                    pend_pbb = 0;
                    if (def && def->num) { pp.numid = def->num; pp.ilvl = def->ilvl; pp.has_num = pp.snum = 1; }
                    r->n = 0;
                    if (tbl) {
                        pp.rht = rht;
                        pp.tfl = ctf;
                        pp.cbd = cbd;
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
                    StyleDef *h = sd;
                    int k;
                    pp_style(r, &pp, sd);
                    pp.has_num = pp.snum = pp.numid = pp.ilvl = 0;
                    for (k = 0; h && k < 12 && !h->num; k++)
                        h = style_by_id(r, h->based);
                    if (h && h->num) { pp.numid = h->num; pp.ilvl = sd->ilvl ? sd->ilvl : h->ilvl; pp.has_num = pp.snum = 1; }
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
            } else if (in_ppr && xml_is(n, wp, "tab")) {
                rd_tab(&t, wp, &pp.ts);
            } else if (in_ppr && xml_is(n, wp, "contextualSpacing")) {
                pp.keep = onoff(&t, wp) ? pp.keep | KP_CTX : pp.keep & ~KP_CTX;
            } else if (in_ppr && xml_is(n, wp, "jc")) {
                pp.align = rd_jc(wval(&t, wp, "val"));
            } else if (in_ppr && xml_is(n, wp, "numId")) {
                pp.numid = ival(&t, wp, "val", 0);
                pp.has_num = 1;
                pp.snum = 0;
                if (!pp.numid) pp.lind = pp.find = 0;       /* Liste der Vorlage aufgehoben */
            } else if (in_ppr && xml_is(n, wp, "ilvl")) {
                pp.ilvl = ival(&t, wp, "val", 0);
            } else if (in_ppr && xml_is(n, wp, "ind")) {
                rd_ind(&t, wp, &pp.lind, &pp.rind, &pp.find);
                rd_ind(&t, wp, &pp.dl, &pp.rind, &pp.dh);
            } else if (in_ppr && xml_is(n, wp, "spacing")) {
                pp.sb = ival(&t, wp, "before", pp.sb);
                pp.sa = ival(&t, wp, "after", pp.sa);
                rd_line(&t, wp, &pp.lsp, &pp.lex);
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
                            pp.numid = 0;       /* keine zweite Nummer */
                        }
                        pp.pbb = 1;
                    } else if (ty && !strcmp(ty, "column")) {
                        put_ch(r, ' ', 0);
                    } else
                        put_ch(r, LBR, attr_of(&rp, &pp));
                }
            }
        } else if (t.type == X_END) {
            if (xml_is(n, wp, "body")) in_body = 0;
            else if (xml_is(n, wp, "pPr")) in_ppr = 0;
            else if (xml_is(n, wp, "tblBorders")) in_tbd = 0;
            else if (xml_is(n, wp, "tcBorders")) in_tcb = 0;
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
            } else if (xml_is(n, wp, "tbl") && tbl > 0) {
                if (--tbl == 0)
                    tbl_done(r, tp0, tbd);
            }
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

/* die festen Vorlagen aus styles.xml; was dort fehlt, bleibt Standard */
static void our_styles(R *r, StyDef *t)
{
    int st, k;
    doc_sty_defaults(t);
    for (st = 0; st < ST_USER; st++)
        for (k = 0; k < r->nsty; k++)
            if (r->sty[k].ours == st) {
                sty_resolve(r, &r->sty[k], &t[st]);
                break;
            }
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
    doc_sty_defaults(pg->sty);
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
    our_styles(r, pg->sty);
    rd_sty = pg->sty;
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
        pp_style(r, &pp, r->nsty ? &r->sty[r->defsty] : NULL);
        finish_para(r, &pp);
    }
    if (r->err || !(f = calloc(1, sizeof(Frag))))
        goto out;
    f->p = r->p;
    f->n = r->np;
    r->p = NULL;
    r->np = 0;
out:
    rd_sty = NULL;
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
    int i, last = 0, tok = (d->hf[0] && strstr(d->hf[0], "{PAGE}")) ||
        (d->hf[1] && strstr(d->hf[1], "{PAGE}"));   /* wie view.c: eigene Seitenzahl nur, wenn keine da ist */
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
            const char *q2 = strstr(p, "{PAGES}");
            q = strstr(p, "{PAGE}");
            if (q2 && (!q || q2 < q))
                q = q2;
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
            if (q && q == q2) {
                sb_s(s, "<w:fldSimple w:instr=\" NUMPAGES \"><w:r><w:t>1</w:t></w:r></w:fldSimple>");
                p += 7;
            } else if (q) {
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
            } else if (p->t[i] == LBR) {
                if (open) { sb_s(s, tc); open = 0; }
                sb_s(s, "<w:br/>");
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

static const char *style_id(int st)
{
    static const char *const n[ST_USER] = { "Normal", "NoSpacing", "Title", "Heading1", "Heading2", "Heading3",
                                            "Heading4", "Heading5", "Heading6", "Subtitle", "Quote", "ListParagraph" };
    static char b[16];
    if (st < ST_USER)
        return n[st];
    sprintf(b, "Custom%ld", (long)(st - ST_USER + 1));      /* ohne l liest libnix nur 16 Bit */
    return b;
}

/* ---- Listen: w:num und w:abstractNum entstehen beim Schreiben der Absaetze ---- */
typedef struct WNum { int abs; int16_t so[LI_LEVELS]; } WNum;
typedef struct WAbs { uint8_t type, fmt[LI_LEVELS]; NSim sim; } WAbs;
typedef struct WLists {
    WNum *num; int nnum, cnum;
    WAbs *abs; int nabs, cabs;
    int cur[2], used;           /* laufende w:num der Punkte/Nummern (0 = keine) */
    int32_t cnt[LI_LEVELS];     /* unsere Zaehler */
} WLists;

/* neue w:num ab Absatz i: die Formate der Ebenen stehen in den folgenden Absaetzen der Liste */
static int wl_new(WLists *w, Doc *d, int32_t i)
{
    WAbs a;
    WNum *n;
    int32_t j;
    int l, k;
    uint8_t have[LI_LEVELS];
    memset(&a, 0, sizeof(a));
    memset(have, 0, sizeof(have));
    a.type = d->p[i]->list;
    if (a.type == LI_NUMBER && (d->p[i]->nfmt & NF_LEGAL))
        memset(a.fmt, d->p[i]->nfmt, sizeof(a.fmt));
    for (j = i; j < d->n && d->p[j]->list; j++) {
        const Para *p = d->p[j];
        if (p->list == a.type && p->level < LI_LEVELS && !have[p->level]) {
            a.fmt[p->level] = p->nfmt;
            have[p->level] = 1;
        }
    }
    for (k = 0; k < w->nabs; k++)
        if (w->abs[k].type == a.type && !memcmp(w->abs[k].fmt, a.fmt, sizeof(a.fmt)))
            break;
    if (k == w->nabs) {
        if (k == w->cabs) {
            WAbs *na = realloc(w->abs, (w->cabs + 8) * sizeof(WAbs));
            if (!na) return 0;
            w->abs = na;
            w->cabs += 8;
        }
        w->abs[w->nabs++] = a;
    }
    if (a.type == LI_BULLET)            /* Punkte zaehlen nicht: eine w:num je Format genuegt */
        for (l = 0; l < w->nnum; l++)
            if (w->num[l].abs == k)
                return l + 1;
    if (w->nnum == w->cnum) {
        WNum *nn = realloc(w->num, (w->cnum + 32) * sizeof(WNum));
        if (!nn) return 0;
        w->num = nn;
        w->cnum += 32;
    }
    n = &w->num[w->nnum++];
    n->abs = k;
    for (l = 0; l < LI_LEVELS; l++)
        n->so[l] = a.type == LI_BULLET ? -1 : 1;
    return w->nnum;
}

/* w:numId fuer Absatz i; zaehlt wie Word mit und beginnt eine neue w:num, wo die Nummer sonst
   nicht stimmen wuerde */
static int wl_num(WLists *w, Doc *d, int32_t i)
{
    Para *p = d->p[i];
    int t = p->list == LI_NUMBER, id, lv = p->level < LI_LEVELS ? p->level : LI_LEVELS - 1, l, again;
    para_count(d->p, i, w->cnt);
    if (!p->list) {
        w->used = 0;
        return 0;
    }
    if (t && !w->used && p->nstart != NS_CONT)
        w->cur[1] = 0;                  /* neue Liste */
    if (t)
        w->used = 1;
    for (again = 0; again < 2; again++) {
        int first = 0;
        if (!(id = w->cur[t]) || w->abs[w->num[id - 1].abs].fmt[lv] != p->nfmt) {
            if (!(id = w->cur[t] = wl_new(w, d, i)))
                return 0;
            first = 1;
            for (l = 0; t && l < lv; l++)
                if (w->cnt[l] > 0)
                    w->num[id - 1].so[l] = clamp16(w->cnt[l]);
            if (t)
                w->num[id - 1].so[lv] = clamp16(p->num);
        }
        if (!t)
            return id;
        {
            WAbs *a = &w->abs[w->num[id - 1].abs];
            NSim save = a->sim;
            if (num_step(&a->sim, w->num[id - 1].so, w->num[id - 1].so, first, lv) == p->num || first)
                return id;
            a->sim = save;
            w->cur[1] = 0;
        }
    }
    return id;
}

/* Tabstopps: was gegenueber der Vorlage dazukommt oder wegfaellt */
static void w_tabs(SB *s, int id, int base)
{
    static const char *const al[] = { "left", "center", "right", "decimal" };
    static const char *const ld[] = { "", "dot", "hyphen", "underscore" };
    const TabSet *t = doc_tabs(id), *b = doc_tabs(base);
    int i, k;
    if (id == base)
        return;
    sb_s(s, "<w:tabs>");
    for (k = 0; k < b->n; k++) {
        for (i = 0; i < t->n && t->t[i].pos != b->t[k].pos; i++)
            ;
        if (i == t->n)
            sb_i(s, "<w:tab w:val=\"clear\" w:pos=\"%ld\"/>", (long)b->t[k].pos);
    }
    for (i = 0; i < t->n; i++) {
        sb_s(s, "<w:tab w:val=\"");
        sb_s(s, al[t->t[i].al < TA_NUM ? t->t[i].al : 0]);
        sb_s(s, "\"");
        if (t->t[i].ld && t->t[i].ld < TL_NUM) {
            sb_s(s, " w:leader=\"");
            sb_s(s, ld[t->t[i].ld]);
            sb_s(s, "\"");
        }
        sb_i(s, " w:pos=\"%ld\"/>", (long)t->t[i].pos);
    }
    sb_s(s, "</w:tabs>");
}

static void w_line(SB *s, int lsp, int lex)
{
    if (lex)
        sb_i(s, lex < 0 ? " w:line=\"%ld\" w:lineRule=\"atLeast\"" : " w:line=\"%ld\" w:lineRule=\"exact\"",
             lex < 0 ? -(long)lex : (long)lex);
    else
        sb_i(s, " w:line=\"%ld\" w:lineRule=\"auto\"", (lsp ? lsp : 100) * 240L / 100);
}

/* w:ind: Werte, die von der Vorlage (bl, br, bf) abweichen */
static void w_ind(SB *s, int l, int r, int f, int bl, int br, int bf)
{
    if (l == bl && r == br && f == bf)
        return;
    sb_s(s, "<w:ind");
    if (l != bl) sb_i(s, " w:left=\"%ld\"", (long)l);
    if (r != br) sb_i(s, " w:right=\"%ld\"", (long)r);
    if (f != bf) {
        if (f < 0) sb_i(s, " w:hanging=\"%ld\"", -(long)f);
        else sb_i(s, " w:firstLine=\"%ld\"", (long)f);
    }
    sb_s(s, "/>");
}

static void w_flag(SB *s, const char *el, int on, int base)
{
    if (!on == !base)
        return;
    sb_s(s, "<w:");
    sb_s(s, el);
    sb_s(s, on ? "/>" : " w:val=\"0\"/>");
}

static const char *const jc_xml[4] = { "<w:jc w:val=\"left\"/>", "<w:jc w:val=\"center\"/>",
                                       "<w:jc w:val=\"right\"/>", "<w:jc w:val=\"both\"/>" };

/* Tabellenanfang: Raster aus allen Zellgrenzen */
static int w_tbl_open(SB *s, Doc *d, int32_t t0, int32_t t1, int *xs)
{
    int n = 0, i, k, j, bare = 1;
    for (i = t0; i <= t1; i++)
        if ((d->p[i]->bdr & BD_BOX) != BD_BOX)
            bare = 0;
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
            sb_s(s, bare ? " w:val=\"none\" w:sz=\"0\" w:space=\"0\" w:color=\"auto\"/>"
                         : " w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>");
        }
    }
    sb_s(s, "</w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblCellMar><w:left w:w=\"108\" w:type=\"dxa\"/>"
            "<w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar><w:tblLook w:val=\"04A0\"/></w:tblPr><w:tblGrid>");
    for (i = 0; i + 1 < n; i++)
        sb_i(s, "<w:gridCol w:w=\"%ld\"/>", (long)(xs[i + 1] - xs[i]));
    sb_s(s, "</w:tblGrid>");
    return n;
}

/* Zelle i ist die oberste eines senkrechten Verbunds? */
static int vm_start(Doc *d, int32_t i, int32_t t1)
{
    const Para *p = d->p[i];
    int32_t j;
    if (p->tfl & TF_VM)
        return 0;
    for (j = i + 1; j <= t1 && d->p[j]->row <= p->row + 1; j++)
        if (d->p[j]->row == p->row + 1 && d->p[j]->cx == p->cx)
            return (d->p[j]->tfl & TF_VM) != 0;
    return 0;
}

static void w_tr_open(SB *s, const Para *p, const int *xs, int n)
{
    int gb;
    for (gb = 0; gb < n && xs[gb] < p->cx; gb++)
        ;
    sb_s(s, "<w:tr>");
    if (!gb && p->rht <= 0 && !(p->tfl & TF_HEAD))
        return;
    sb_s(s, "<w:trPr>");
    if (gb) sb_i(s, "<w:gridBefore w:val=\"%ld\"/>", (long)gb);
    if (p->rht > 0) sb_i(s, "<w:trHeight w:val=\"%ld\" w:hRule=\"atLeast\"/>", (long)p->rht);
    if (p->tfl & TF_HEAD) sb_s(s, "<w:tblHeader/>");
    sb_s(s, "</w:trPr>");
}

static void w_tc_open(SB *s, Doc *d, int32_t i, int32_t t0, int32_t t1, const int *xs, int n)
{
    static const char *const side[4] = { "top", "left", "bottom", "right" };
    static const int bit[4] = { BD_TOP, BD_LEFT, BD_BOTTOM, BD_RIGHT };
    const Para *p = d->p[i];
    int a = 0, b = 0, k, bare = 1;
    int32_t j;
    for (j = t0; j <= t1; j++)
        if ((d->p[j]->bdr & BD_BOX) != BD_BOX)
            bare = 0;
    for (k = 0; k < n; k++) {
        if (xs[k] == p->cx) a = k;
        if (xs[k] == p->cx + p->cw) b = k;
    }
    sb_i(s, "<w:tc><w:tcPr><w:tcW w:w=\"%ld\" w:type=\"dxa\"/>", (long)p->cw);
    if (b - a > 1) sb_i(s, "<w:gridSpan w:val=\"%ld\"/>", (long)(b - a));
    if (p->tfl & TF_VM) sb_s(s, "<w:vMerge/>");
    else if (vm_start(d, i, t1)) sb_s(s, "<w:vMerge w:val=\"restart\"/>");
    if ((p->bdr & BD_BOX) && !bare) {
        sb_s(s, "<w:tcBorders>");
        for (k = 0; k < 4; k++) {
            sb_s(s, "<w:");
            sb_s(s, side[k]);
            sb_s(s, p->bdr & bit[k] ? " w:val=\"nil\"/>" : " w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>");
        }
        sb_s(s, "</w:tcBorders>");
    }
    if (p->shd) {
        char h[80];
        sprintf(h, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06lX\"/>", (unsigned long)(p->shd & 0xFFFFFF));
        sb_s(s, h);
    }
    if (p->tfl & (TF_CENTER | TF_BOTTOM))
        sb_s(s, p->tfl & TF_CENTER ? "<w:vAlign w:val=\"center\"/>" : "<w:vAlign w:val=\"bottom\"/>");
    sb_s(s, "</w:tcPr>");
}

static void w_document(SB *s, Doc *d, WLists *wl)
{
    int32_t i, t0 = -1, t1 = -1, mark;
    int num, xs[64], nx = 0;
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
                w_tr_open(s, p, xs, nx);
                w_tc_open(s, d, i, t0, t1, xs, nx);
            } else if (!same_cell(d->p[i - 1], p)) {
                sb_s(s, "</w:tc>");
                w_tc_open(s, d, i, t0, t1, xs, nx);
            }
        }
        int entry = p->toc && p->toc != TOC_HEAD;
        int st = p->style < ST_NUM && (p->style < ST_USER || doc_sty[p->style].name) ? p->style : ST_NORMAL;
        const StyDef *sd = &doc_sty[st];
        num = wl_num(wl, d, i);
        sb_s(s, "<w:p>");
        mark = s->n;                    /* leeres w:pPr faellt wieder weg */
        sb_s(s, "<w:pPr>");
        {
            int32_t full = s->n;
            if (p->toc && st == ST_NORMAL) {
                if (entry) sb_i(s, "<w:pStyle w:val=\"TOC%ld\"/>", (long)p->toc);
                else sb_s(s, "<w:pStyle w:val=\"TOCHeading\"/>");
            } else if (st != ST_NORMAL) {
                sb_s(s, "<w:pStyle w:val=\"");
                sb_s(s, style_id(st));
                sb_s(s, "\"/>");
            }
            if (ST_IS_HEAD(st)) {       /* die Vorlage haelt zusammen, siehe w_style */
                if (p->keep & KP_NEXT) sb_s(s, "<w:keepNext/>");
                if (p->keep & KP_LINES) sb_s(s, "<w:keepLines/>");
            } else {
                w_flag(s, "keepNext", p->keep & KP_NEXT, sd->keep & KP_NEXT);
                w_flag(s, "keepLines", p->keep & KP_LINES, sd->keep & KP_LINES);
            }
            if (p->pbb && i > 0) sb_s(s, "<w:pageBreakBefore/>");
            if (p->list && num) {
                sb_i(s, "<w:numPr><w:ilvl w:val=\"%ld\"/>", (long)p->level);
                sb_i(s, "<w:numId w:val=\"%ld\"/></w:numPr>", (long)num);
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
            else
                w_tabs(s, p->tabs, sd->tabs);
            if (p->sb >= 0 || p->sa >= 0 || p->lsp != sd->lsp || p->lex != sd->lex) {
                sb_s(s, "<w:spacing");
                if (p->sb >= 0) sb_i(s, " w:before=\"%ld\"", (long)p->sb);
                if (p->sa >= 0) sb_i(s, " w:after=\"%ld\"", (long)p->sa);
                if (p->lsp != sd->lsp || p->lex != sd->lex) w_line(s, p->lsp, p->lex);
                sb_s(s, "/>");
            }
            if (p->list) {              /* gegenueber den Einzuegen der Listenebene (w_numbering) */
                int l = 720 * p->level + 360, h = p->find < 0 ? p->find : -360;
                w_ind(s, l + p->lind, p->rind, h, l, sd->rind, -360);
            } else
                w_ind(s, p->lind, p->rind, p->find == -1 ? 0 : p->find, sd->lind, sd->rind, sd->find);
            w_flag(s, "contextualSpacing", p->keep & KP_CTX, sd->keep & KP_CTX);
            if (p->align != sd->align)
                sb_s(s, jc_xml[p->align & 3]);
            if (s->n == full)
                s->n = mark;
            else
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
}

static void w_style(SB *s, int st, const char *name)
{
    static const StyDef zero;           /* Normal beruht auf w:docDefaults */
    int pt = doc_style_pt(st), sb = doc_style_sb(st), sa = doc_style_sa(st);
    const StyDef *sd = &doc_sty[st], *nm = &doc_sty[ST_NORMAL], *bs = st == ST_NORMAL ? &zero : nm;
    const char *fn = sd->face ? doc_face_name(sd->face) : NULL;
    sb_s(s, "<w:style w:type=\"paragraph\"");
    if (st == ST_NORMAL) sb_s(s, " w:default=\"1\"");
    if (st >= ST_USER) sb_s(s, " w:customStyle=\"1\"");
    sb_s(s, " w:styleId=\"");
    sb_s(s, style_id(st));
    sb_s(s, "\"><w:name w:val=\"");
    sb_attr(s, name);
    sb_s(s, "\"/>");
    if (st != ST_NORMAL) sb_s(s, "<w:basedOn w:val=\"Normal\"/>");
    if (ST_IS_DISPLAY(st) || st == ST_SUBTITLE || st == ST_QUOTE) sb_s(s, "<w:next w:val=\"Normal\"/>");
    sb_i(s, "<w:uiPriority w:val=\"%ld\"/><w:qFormat/>",
         st == ST_NORMAL ? 0L : st == ST_NOSPACING ? 1L : st == ST_TITLE ? 10L : ST_IS_HEAD(st) ? 9L :
         st == ST_SUBTITLE ? 11L : st == ST_QUOTE ? 29L : st == ST_LISTPARA ? 34L : 99L);
    sb_s(s, "<w:pPr>");
    if (ST_IS_HEAD(st)) sb_s(s, "<w:keepNext/><w:keepLines/>");
    else {
        w_flag(s, "keepNext", sd->keep & KP_NEXT, bs->keep & KP_NEXT);
        w_flag(s, "keepLines", sd->keep & KP_LINES, bs->keep & KP_LINES);
    }
    w_tabs(s, sd->tabs, bs->tabs);
    sb_i(s, "<w:spacing w:before=\"%ld\"", (long)sb);
    sb_i(s, " w:after=\"%ld\"", (long)sa);
    if (sd->lsp != bs->lsp || sd->lex != bs->lex) w_line(s, sd->lsp, sd->lex);
    sb_s(s, "/>");
    w_ind(s, sd->lind, sd->rind, sd->find, bs->lind, bs->rind, bs->find);
    w_flag(s, "contextualSpacing", sd->keep & KP_CTX, bs->keep & KP_CTX);
    if (sd->align != bs->align)
        sb_s(s, jc_xml[sd->align & 3]);
    if (ST_IS_HEAD(st)) sb_i(s, "<w:outlineLvl w:val=\"%ld\"/>", (long)(st - ST_HEAD1));
    sb_s(s, "</w:pPr><w:rPr>");
    /* basedOn Normal: was Normal setzt und diese Vorlage nicht, ausdruecklich zuruecknehmen */
    if (fn) {
        sb_s(s, "<w:rFonts w:ascii=\"");
        sb_attr(s, fn);
        sb_s(s, "\" w:hAnsi=\"");
        sb_attr(s, fn);
        sb_s(s, "\" w:cs=\"");
        sb_attr(s, fn);
        sb_s(s, "\"/>");
    } else if (ST_IS_DISPLAY(st))
        sb_s(s, "<w:rFonts w:asciiTheme=\"majorHAnsi\" w:hAnsiTheme=\"majorHAnsi\" w:ascii=\"Aptos Display\" w:hAnsi=\"Aptos Display\"/>");
    else if (st != ST_NORMAL && nm->face)
        sb_s(s, "<w:rFonts w:asciiTheme=\"minorHAnsi\" w:hAnsiTheme=\"minorHAnsi\"/>");
    if (sd->fl & SF_BOLD) sb_s(s, "<w:b/><w:bCs/>");
    else if (st != ST_NORMAL && (nm->fl & SF_BOLD)) sb_s(s, "<w:b w:val=\"0\"/><w:bCs w:val=\"0\"/>");
    if (sd->fl & SF_ITALIC) sb_s(s, "<w:i/><w:iCs/>");
    else if (st != ST_NORMAL && (nm->fl & SF_ITALIC)) sb_s(s, "<w:i w:val=\"0\"/><w:iCs w:val=\"0\"/>");
    if (sd->color) sb_i(s, "<w:color w:val=\"%06lX\"/>", (long)(sd->color & 0xFFFFFF));
    else if (ST_IS_HEAD(st)) sb_s(s, "<w:color w:val=\"0F4761\"/>");
    else if (st != ST_NORMAL && nm->color) sb_s(s, "<w:color w:val=\"auto\"/>");
    sb_i(s, "<w:sz w:val=\"%ld\"/>", pt * 2L);
    sb_i(s, "<w:szCs w:val=\"%ld\"/>", pt * 2L);
    sb_s(s, "</w:rPr></w:style>");
}

static void w_styles(SB *s)
{
    int st;
    sb_s(s, XHDR "<w:styles xmlns:w=\"" W_NS "\"><w:docDefaults><w:rPrDefault><w:rPr>"
            "<w:rFonts w:ascii=\"Aptos\" w:hAnsi=\"Aptos\" w:eastAsia=\"Aptos\" w:cs=\"Aptos\"/>"
            "<w:sz w:val=\"22\"/><w:szCs w:val=\"22\"/><w:lang w:val=\"de-DE\" w:eastAsia=\"en-US\" w:bidi=\"ar-SA\"/>"
            "</w:rPr></w:rPrDefault><w:pPrDefault><w:pPr><w:spacing w:after=\"160\" w:line=\"240\" w:lineRule=\"auto\"/>"
            "</w:pPr></w:pPrDefault></w:docDefaults>");
    for (st = 0; st < ST_NUM; st++) {
        char b[16];
        if (st >= ST_USER && !doc_sty[st].name)
            continue;
        sprintf(b, "heading %ld", (long)(st - ST_HEAD1 + 1));        /* so heissen sie in Word */
        w_style(s, st, ST_IS_HEAD(st) ? b : doc_sty_name(st));
    }
    sb_s(s, "</w:styles>");
}

static void w_numbering(SB *s, const WLists *w)
{
    static const char *const bul[5] = { "\xE2\x80\xA2", "o", "\xE2\x96\xAA", "\xE2\x80\x93", "\xC2\xBB" };
    static const char *const fmt[5] = { "decimal", "lowerLetter", "upperLetter", "lowerRoman", "upperRoman" };
    static const uint8_t def[3] = { NF_DEC, NF_LALPHA, NF_LROMAN };
    int k, l, m;
    sb_s(s, XHDR "<w:numbering xmlns:w=\"" W_NS "\">");
    for (k = 0; k < w->nabs; k++) {
        const WAbs *a = &w->abs[k];
        sb_i(s, "<w:abstractNum w:abstractNumId=\"%ld\">", (long)k);
        sb_s(s, a->type == LI_NUMBER && (a->fmt[0] & NF_LEGAL) ? "<w:multiLevelType w:val=\"multilevel\"/>"
                                                              : "<w:multiLevelType w:val=\"hybridMultilevel\"/>");
        for (l = 0; l < LI_LEVELS; l++) {
            int f = a->fmt[l], n = NF_KIND(f);
            sb_i(s, "<w:lvl w:ilvl=\"%ld\"><w:start w:val=\"1\"/>", (long)l);
            if (a->type == LI_BULLET) {
                sb_s(s, "<w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"");
                sb_s(s, bul[n >= 1 && n <= 5 ? n - 1 : l % 3]);
            } else {
                if (n < 1 || n > 5)
                    n = f & NF_LEGAL ? NF_DEC : def[l % 3];
                sb_s(s, "<w:numFmt w:val=\"");
                sb_s(s, fmt[n - 1]);
                sb_s(s, "\"/><w:lvlText w:val=\"");
                if (NF_SUF(f) == NF_PAREN2) sb_s(s, "(");
                for (m = 0; (f & NF_LEGAL) && m < l; m++)
                    sb_i(s, "%%%ld.", m + 1L);
                sb_i(s, "%%%ld", l + 1L);
                if (NF_SUF(f) != NF_PLAIN) sb_s(s, NF_SUF(f) == NF_DOT ? "." : ")");
            }
            sb_i(s, "\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%ld\" w:hanging=\"360\"/></w:pPr></w:lvl>", 720L * l + 360);
        }
        sb_s(s, "</w:abstractNum>");
    }
    for (k = 0; k < w->nnum; k++) {
        sb_i(s, "<w:num w:numId=\"%ld\">", k + 1L);
        sb_i(s, "<w:abstractNumId w:val=\"%ld\"/>", (long)w->num[k].abs);
        for (l = 0; l < LI_LEVELS && w->num[k].so[0] >= 0; l++) {
            sb_i(s, "<w:lvlOverride w:ilvl=\"%ld\">", (long)l);
            sb_i(s, "<w:startOverride w:val=\"%ld\"/></w:lvlOverride>", (long)w->num[k].so[l]);
        }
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
    WLists wl;
    int ok = 1, i;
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
    memset(&wl, 0, sizeof(wl));
    w_document(&doc, d, &wl);         /* zuerst: sammelt die benutzten Bilder */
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
    w_numbering(&s, &wl);
    free(wl.num);
    free(wl.abs);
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
