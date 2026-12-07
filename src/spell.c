/*
 * spell.c - Rechtschreibpruefung mit Hunspell-Woerterbuechern (Teilmenge)
 *
 * Gelesen werden .aff/.dic wie in craft-i18n/LibreOffice: Ein-Zeichen-Flags,
 * PFX/SFX mit Bedingungen und Kreuzprodukt, zweistufige Suffixe,
 * Komposita (COMPOUNDBEGIN/MIDDLE/END bzw. COMPOUNDFLAG, PERMITFLAG,
 * ONLYINCOMPOUND, COMPOUNDMIN), NEEDAFFIX, KEEPCASE, CIRCUMFIX,
 * FORBIDDENWORD, NOSUGGEST, CHECKSHARPS, BREAK, ICONV, REP, MAP, TRY.
 * Intern ist alles Latin-1 (UTF-8-Woerterbuecher werden beim Laden
 * umgesetzt, Woerter mit anderen Zeichen fallen weg).
 * Kein Amiga-Code: laeuft auch in den Tests auf dem Mac.
 */
#include <stdlib.h>
#include <string.h>
#include "spell.h"

typedef unsigned char u8;

/* Speicher: Standard malloc/free, in der App umschaltbar (Laden in einem eigenen Prozess) */
static void *(*m_al)(size_t) = malloc;
static void *(*m_re)(void *, size_t) = realloc;
static void  (*m_fr)(void *) = free;
#define S_MALLOC(n)     m_al(n)
#define S_REALLOC(p, n) m_re(p, n)
#define S_FREE(p)       m_fr(p)
static void *s_calloc(size_t n, size_t sz)
{
    void *p = m_al(n * sz);
    if (p) memset(p, 0, n * sz);
    return p;
}

void spell_mem(void *(*al)(size_t), void *(*re)(void *, size_t), void (*fr)(void *))
{
    m_al = al; m_re = re; m_fr = fr;
}

volatile int spell_abort;       /* != 0: spell_load bricht ab (anderer Prozess beendet) */

typedef struct Aff {
    u8   pfx, flag, cross;
    u8   slen, alen;
    u8   strip[16], app[32];
    u8   cont[24];          /* Flags des Affixes (0-terminiert) */
    u8   cond[64];          /* Bedingung wie in der Datei */
    u8   ccnt;              /* Anzahl Positionen der Bedingung, 0 = "." */
} Aff;

typedef struct Ent { const u8 *w, *fl; int32_t len; } Ent;

/* Zwischenspeicher fuer form_ok waehrend der Vorschlaege (Kandidaten teilen Wortteile) */
#define MEMO 8192
typedef struct Memo { uint32_t h; u8 n, pos, r, used; u8 w[32]; } Memo;

struct Spell {
    u8      *buf;           /* .dic-Text (wird zerlegt) */
    Ent     *e;
    int32_t  ne, cap;
    int32_t *ht;            /* offene Adressierung: Index+1 */
    uint16_t *htag;         /* Hash-Kennung je Platz: Fehlversuche ohne Zugriff auf Ent */
    uint32_t hmask;
    Aff     *af;
    int32_t  naf, afcap;
    int16_t *sfx_by[257], nsfx_by[257];     /* Suffixe nach letztem Zeichen der Anhaengung, 256 = leer */
    int16_t *pfx_by[257], npfx_by[257];
    u8 cbeg, cmid, cend, cflag, cpermit, conly, needaff, keepcase, circum, forbid, nosug;
    int  cmin, sharps;
    u8   try_[64];
    u8   rep[64][2][16];
    int  nrep;
    u8   map[16][24];       /* Gruppen gleichwertiger Zeichen (nur Einzelzeichen) */
    int  nmap;
    u8   brk[8];
    int  nbrk;
    u8   iconv_from[8], iconv_to[8];
    int  niconv;
    int  altcase;           /* gerade eine Variante mit anderer Schreibung: KEEPCASE gilt */
    u8   inner[256];
    Memo *memo;        /* Flag f steht in den Folge-Flags eines Suffixes (zweistufig moeglich) */
    long  budget;           /* Vorschlaege: hoechstens so viele Nachschlagungen (0 = frei) */
    /* eigene Woerter */
    u8  *user;
    int32_t ulen, ucap;
};

/* ---------- Latin-1 ---------- */
static int lower1(int c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7))
        return c + 32;
    return c;
}
static int upper1(int c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7))
        return c - 32;
    return c;
}
static int is_up(int c) { return lower1(c) != c; }
static int is_lo(int c) { return upper1(c) != c || c == 0xDF; }
int spell_isalpha(int c) { return is_up(c) || is_lo(c); }

/* UTF-8 -> Latin-1 an Ort und Stelle; Zeichen > 0xFF werden 0x01 */
static int32_t utf8_to_l1(u8 *s, int32_t n)
{
    int32_t i = 0, o = 0;
    while (i < n) {
        u8 c = s[i];
        if (c < 0x80) { s[o++] = c; i++; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < n) {
            int v = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F);
            s[o++] = v < 256 ? (u8)v : 1;
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < n) {
            int v = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
            s[o++] = v == 0x2019 ? '\'' : 1;        /* typografischer Apostroph */
            i += 3;
        } else {
            s[o++] = 1;
            i++;
            while (i < n && (s[i] & 0xC0) == 0x80) i++;
        }
    }
    return o;
}

/* ---------- Hash der Staemme ---------- */
static uint32_t hsh(const u8 *w, int32_t n)
{
    uint32_t h = 2166136261u;
    while (n--) h = (h ^ *w++) * 16777619u;
    return h;
}

static int add_ent(Spell *s, const u8 *w, int32_t len, const u8 *fl)
{
    uint32_t h;
    if (s->ne == s->cap) {
        int32_t nc = s->cap * 2 + 1024;
        Ent *ne = S_REALLOC(s->e, nc * sizeof(Ent));
        if (!ne) return 0;
        s->e = ne;
        s->cap = nc;
    }
    s->e[s->ne].w = w;
    s->e[s->ne].len = len;
    s->e[s->ne].fl = fl;
    s->ne++;
    if (s->ht) {
        uint32_t full = hsh(w, len);
        h = full & s->hmask;
        while (s->ht[h]) h = (h + 1) & s->hmask;
        s->ht[h] = s->ne;
        s->htag[h] = (uint16_t)(full >> 16);
    }
    return 1;
}

static int build_hash(Spell *s)
{
    uint32_t sz = 1024;
    int32_t i;
    while (sz < (uint32_t)s->ne + (uint32_t)s->ne / 2 + 4096) sz <<= 1;     /* Fuellgrad unter 2/3 */
    s->ht = s_calloc(sz, sizeof(int32_t));
    s->htag = S_MALLOC(sz * sizeof(uint16_t));
    if (!s->ht || !s->htag) return 0;
    s->hmask = sz - 1;
    for (i = 0; i < s->ne; i++) {
        uint32_t full = hsh(s->e[i].w, s->e[i].len), h = full & s->hmask;
        while (s->ht[h]) h = (h + 1) & s->hmask;
        s->ht[h] = i + 1;
        s->htag[h] = (uint16_t)(full >> 16);
    }
    return 1;
}

/* naechster Eintrag mit diesem Stamm; *it ab 0 */
static long work;           /* Nachschlagungen seit Beginn der Vorschlaege */

static const Ent *look(const Spell *s, const u8 *w, int32_t n, uint32_t *it)
{
    uint32_t full = hsh(w, n), h = *it ? *it : (full & s->hmask) + 1;
    for (;;) {
        int32_t k = s->ht[h - 1];
        uint16_t tg = s->htag[h - 1];
        const Ent *e;
        work++;
        if (!k) return NULL;
        h = (h & s->hmask) + 1;
        *it = h;
        if (tg != (uint16_t)(full >> 16)) continue;
        e = &s->e[k - 1];
        if (e->len == n && !memcmp(e->w, w, n))
            return e;
    }
}

static int has(const u8 *fl, u8 f) { return f && fl && strchr((const char *)fl, f) != NULL; }

/* ---------- Affixdatei ---------- */
static const u8 *next_line(const u8 *p, const u8 *e, u8 *line, int max)
{
    int k = 0;
    while (p < e && *p != '\n') {
        if (k < max - 1 && *p != '\r') line[k++] = *p;
        p++;
    }
    line[k] = 0;
    return p < e ? p + 1 : p;
}

static int isdigitstr(const u8 *s)
{
    if (!*s) return 0;
    for (; *s; s++)
        if (*s < '0' || *s > '9') return 0;
    return 1;
}

static int fields(u8 *l, u8 **f, int max)
{
    int n = 0;
    while (*l && n < max) {
        while (*l == ' ' || *l == '\t') *l++ = 0;
        if (!*l || *l == '#') break;
        f[n++] = l;
        while (*l && *l != ' ' && *l != '\t') l++;
    }
    return n;
}

static void cpyn(u8 *d, const u8 *s, int max)
{
    int k = 0;
    while (s[k] && k < max - 1) { d[k] = s[k]; k++; }
    d[k] = 0;
}

static int cond_cnt(const u8 *c)        /* Anzahl der Positionen; 0 fuer "." */
{
    const u8 *q;
    int cnt = 0;
    if (c[0] == '.' && !c[1]) return 0;
    for (q = c; *q; cnt++) {
        if (*q == '[') { while (*q && *q != ']') q++; if (*q) q++; }
        else q++;
    }
    return cnt;
}

static int parse_aff(Spell *s, u8 *a, int32_t n)
{
    const u8 *p = a, *e = a + n;
    u8 line[512], *f[8];
    int utf8 = 0, i, j, brk_set = 0;
    /* zuerst SET suchen, dann ggf. alles umsetzen */
    while (p < e) {
        p = next_line(p, e, line, sizeof(line));
        if (fields(line, f, 8) >= 2 && !strcmp((char *)f[0], "SET"))
            utf8 = !strcmp((char *)f[1], "UTF-8");
    }
    if (utf8)
        n = utf8_to_l1(a, n);
    p = a;
    e = a + n;
    s->cmin = 3;
    while (p < e) {
        int nf;
        p = next_line(p, e, line, sizeof(line));
        nf = fields(line, f, 8);
        if (nf == 1 && !strcmp((char *)f[0], "CHECKSHARPS")) s->sharps = 1;
        if (nf < 2) continue;
#define K(x) (!strcmp((char *)f[0], x))
        if (K("COMPOUNDBEGIN")) s->cbeg = f[1][0];
        else if (K("COMPOUNDMIDDLE")) s->cmid = f[1][0];
        else if (K("COMPOUNDEND")) s->cend = f[1][0];
        else if (K("COMPOUNDFLAG")) s->cflag = f[1][0];
        else if (K("COMPOUNDPERMITFLAG")) s->cpermit = f[1][0];
        else if (K("ONLYINCOMPOUND")) s->conly = f[1][0];
        else if (K("NEEDAFFIX") || K("PSEUDOROOT")) s->needaff = f[1][0];
        else if (K("KEEPCASE")) s->keepcase = f[1][0];
        else if (K("CIRCUMFIX")) s->circum = f[1][0];
        else if (K("FORBIDDENWORD")) s->forbid = f[1][0];
        else if (K("NOSUGGEST")) s->nosug = f[1][0];
        else if (K("COMPOUNDMIN")) s->cmin = atoi((char *)f[1]) < 1 ? 1 : atoi((char *)f[1]);
        else if (K("TRY")) cpyn(s->try_, f[1], sizeof(s->try_));
        else if (K("FLAG")) {
            if (strcmp((char *)f[1], "UTF-8"))
                return 0;               /* lange/numerische Flags: nicht unterstuetzt */
        } else if (K("REP") && nf >= 3 && s->nrep < 64) {
            cpyn(s->rep[s->nrep][0], f[1], 16);
            cpyn(s->rep[s->nrep][1], f[2], 16);
            for (j = 0; j < 2; j++)     /* "_" steht fuer Leerzeichen */
                for (i = 0; s->rep[s->nrep][j][i]; i++)
                    if (s->rep[s->nrep][j][i] == '_') s->rep[s->nrep][j][i] = ' ';
            s->nrep++;
        } else if (K("MAP") && nf >= 2 && s->nmap < 16 && !isdigitstr(f[1])) {
            int k = 0;                  /* nur Einzelzeichen, (..)-Gruppen weglassen */
            for (i = 0; f[1][i] && k < 23; i++) {
                if (f[1][i] == '(') { while (f[1][i] && f[1][i] != ')') i++; continue; }
                s->map[s->nmap][k++] = f[1][i];
            }
            s->map[s->nmap][k] = 0;
            if (k > 1) s->nmap++;
        } else if (K("BREAK") && nf >= 2) {
            brk_set = 1;                /* "BREAK 0": gar nicht trennen */
            if (!isdigitstr(f[1]) && s->nbrk < 8 && f[1][0] && !f[1][1]) s->brk[s->nbrk++] = f[1][0];
        } else if (K("ICONV") && nf >= 3 && s->niconv < 8) {
            if (f[1][0] && !f[1][1] && f[2][0] && !f[2][1]) {
                s->iconv_from[s->niconv] = f[1][0];
                s->iconv_to[s->niconv++] = f[2][0];
            }
        } else if (K("CHECKSHARPS")) s->sharps = 1;
        else if ((K("PFX") || K("SFX")) && nf >= 4) {
            Aff *x;
            u8 *sl;
            if (nf == 4 && (f[2][0] == 'Y' || f[2][0] == 'N') && !f[2][1] && isdigitstr(f[3]))
                continue;               /* Kopfzeile */
            if (s->naf == s->afcap) {       /* verdoppeln: einzeln waere quadratisch viel Kopieren */
                int32_t nc = s->afcap * 2 + 64;
                x = S_REALLOC(s->af, nc * sizeof(Aff));
                if (!x) return 0;
                s->af = x;
                s->afcap = nc;
            }
            x = &s->af[s->naf++];
            memset(x, 0, sizeof(*x));
            x->pfx = f[0][0] == 'P';
            x->flag = f[1][0];
            x->cross = 1;
            if (strcmp((char *)f[2], "0")) cpyn(x->strip, f[2], sizeof(x->strip));
            sl = (u8 *)strchr((char *)f[3], '/');
            if (sl) { *sl = 0; cpyn(x->cont, sl + 1, sizeof(x->cont)); }
            if (strcmp((char *)f[3], "0")) cpyn(x->app, f[3], sizeof(x->app));
            cpyn(x->cond, nf >= 5 ? f[4] : (u8 *)".", sizeof(x->cond));
            x->ccnt = cond_cnt(x->cond);
            x->slen = strlen((char *)x->strip);
            x->alen = strlen((char *)x->app);
        }
#undef K
    }
    if (!brk_set)                       /* Hunspell-Vorgabe: am Bindestrich */
        s->brk[s->nbrk++] = '-';
    /* Kreuzprodukt aus den Kopfzeilen */
    p = a;
    while (p < e) {
        int nf;
        p = next_line(p, e, line, sizeof(line));
        nf = fields(line, f, 8);
        if (nf == 4 && (!strcmp((char *)f[0], "PFX") || !strcmp((char *)f[0], "SFX")) && f[2][0] == 'N' && !f[2][1])
            for (i = 0; i < s->naf; i++)
                if (s->af[i].flag == f[1][0] && s->af[i].pfx == (f[0][0] == 'P'))
                    s->af[i].cross = 0;
    }
    for (i = 0; i < s->naf; i++)
        if (!s->af[i].pfx)
            for (j = 0; s->af[i].cont[j]; j++)
                s->inner[s->af[i].cont[j]] = 1;
    /* Verzeichnisse nach Anfangs-/Endzeichen */
    for (j = 0; j < 2; j++) {
        int16_t **by = j ? s->pfx_by : s->sfx_by, *nby = j ? s->npfx_by : s->nsfx_by;
        for (i = 0; i < s->naf; i++) {
            Aff *x = &s->af[i];
            int b;
            if (x->pfx != j) continue;
            b = !x->alen ? 256 : j ? x->app[0] : x->app[x->alen - 1];
            nby[b]++;
        }
        for (i = 0; i < 257; i++) {
            by[i] = nby[i] ? S_MALLOC(nby[i] * sizeof(int16_t)) : NULL;
            if (nby[i] && !by[i]) return 0;
            nby[i] = 0;
        }
        for (i = 0; i < s->naf; i++) {
            Aff *x = &s->af[i];
            int b;
            if (x->pfx != j) continue;
            b = !x->alen ? 256 : j ? x->app[0] : x->app[x->alen - 1];
            by[b][nby[b]++] = i;
        }
    }
    return 1;
}

/* Bedingung: "." beliebig, [abc], [^abc], sonst das Zeichen.
 * Suffix: gilt fuer das Ende des Stamms, Praefix fuer den Anfang */
static int cond_ok(const Aff *a, const u8 *w, int32_t n, int sfx)
{
    const u8 *q, *c = a->cond;
    int cnt = a->ccnt, pos;
    if (!cnt) return 1;
    if (cnt > n) return 0;
    pos = sfx ? n - cnt : 0;
    for (q = c; *q; pos++) {
        u8 ch = w[pos];
        if (*q == '[') {
            int neg = q[1] == '^', hit = 0;
            q += neg ? 2 : 1;
            for (; *q && *q != ']'; q++)
                if (*q == ch) hit = 1;
            if (*q) q++;
            if (hit == neg) return 0;
        } else {
            if (*q != '.' && *q != ch) return 0;
            q++;
        }
    }
    return 1;
}

/* ---------- Pruefen ---------- */
/* pos: 0 allein, 1 Anfang, 2 Mitte, 3 Ende eines Kompositums */
static int valid(const Spell *s, const Ent *e, const Aff *p, const Aff *x, const Aff *x2, int pos)
{
    u8 req;
    int fp, fs;
    if (has(e->fl, s->forbid)) return 0;
    if (s->altcase && has(e->fl, s->keepcase)) return 0;
    if (!p && !x && has(e->fl, s->needaff)) return 0;
    if (x && !p && !x2 && has(x->cont, s->needaff)) return 0;
    fp = p && has(p->cont, s->circum);
    fs = (x && has(x->cont, s->circum)) || (x2 && has(x2->cont, s->circum));
    if (fp != fs) return 0;
    if (pos == 0) {
        return !has(e->fl, s->conly) && !(p && has(p->cont, s->conly)) &&
               !(x && has(x->cont, s->conly)) && !(x2 && has(x2->cont, s->conly));
    }
    req = pos == 1 ? s->cbeg : pos == 2 ? s->cmid : s->cend;
    if (!((req && (has(e->fl, req) || (p && has(p->cont, req)) || (x && has(x->cont, req)) || (x2 && has(x2->cont, req)))) ||
          (s->cflag && (has(e->fl, s->cflag) || (p && has(p->cont, s->cflag)) || (x && has(x->cont, s->cflag))))))
        return 0;
    if (p && pos != 1 && !has(p->cont, s->cpermit)) return 0;
    if (x && pos != 3 && !has(x->cont, s->cpermit) && !(x2 && has(x2->cont, s->cpermit))) return 0;
    return 1;
}

/* Stamm stem mit Flag need (und need2) */
static int stem_ok(const Spell *s, const u8 *w, int32_t n, u8 need, u8 need2,
                   const Aff *p, const Aff *x, const Aff *x2, int pos)
{
    uint32_t it = 0;
    const Ent *e;
    while ((e = look(s, w, n, &it)))
        if ((!need || has(e->fl, need)) && (!need2 || has(e->fl, need2)) && valid(s, e, p, x, x2, pos))
            return 1;
    return 0;
}

/* Suffixe; p: schon abgetrenntes Praefix (Kreuzprodukt) */
static int sfx_check(const Spell *s, const u8 *w, int32_t n, const Aff *p, int pos)
{
    int b, k;
    u8 st[128];
    for (b = 0; b < 2; b++) {
        int idx = b ? 256 : n ? w[n - 1] : 256;
        if (!b && !n) continue;
        for (k = 0; k < s->nsfx_by[idx]; k++) {
            const Aff *x = &s->af[s->sfx_by[idx][k]];
            int32_t sn = n - x->alen + x->slen, j;
            if (x->alen > n || n - x->alen + x->slen <= 0 || sn >= (int32_t)sizeof(st)) continue;
            if (p && (!p->cross || !x->cross)) continue;
            if (x->alen && memcmp(w + n - x->alen, x->app, x->alen)) continue;
            memcpy(st, w, n - x->alen);
            memcpy(st + n - x->alen, x->strip, x->slen);
            if (!cond_ok(x, st, sn, 1)) continue;
            if (stem_ok(s, st, sn, x->flag, p ? p->flag : 0, p, x, NULL, pos))
                return 1;
            /* zweistufig: st selbst mit Suffix x1, dessen Flags x erlauben */
            for (j = 0; !p && s->inner[x->flag] && j < s->naf; j++) {
                const Aff *x1 = &s->af[j];
                u8 st2[128];
                int32_t sn2 = sn - x1->alen + x1->slen;
                if (x1->pfx || !has(x1->cont, x->flag) || x1->alen > sn || sn2 <= 0 || sn2 >= (int32_t)sizeof(st2)) continue;
                if (x1->alen && memcmp(st + sn - x1->alen, x1->app, x1->alen)) continue;
                memcpy(st2, st, sn - x1->alen);
                memcpy(st2 + sn - x1->alen, x1->strip, x1->slen);
                if (cond_ok(x1, st2, sn2, 1) && stem_ok(s, st2, sn2, x1->flag, 0, NULL, x1, x, pos))
                    return 1;
            }
        }
    }
    return 0;
}

static int form_ok2(const Spell *s, const u8 *w, int32_t n, int pos);

static int form_ok(const Spell *s, const u8 *w, int32_t n, int pos)
{
    Memo *m;
    uint32_t h;
    if (!s->memo || n <= 0 || n > 32)
        return form_ok2(s, w, n, pos);
    pos |= s->altcase << 2;             /* KEEPCASE haengt von altcase ab */
    h = hsh(w, n) * 31 + pos;
    m = &s->memo[h & (MEMO - 1)];
    if (m->used && m->h == h && m->n == n && m->pos == pos && !memcmp(m->w, w, n))
        return m->r;
    m->r = form_ok2(s, w, n, pos & 3);
    m->h = h;
    m->n = n;
    m->pos = pos;
    m->used = 1;
    memcpy(m->w, w, n);
    return m->r;
}

static int form_ok2(const Spell *s, const u8 *w, int32_t n, int pos)
{
    int b, k;
    u8 st[128];
    if (n <= 0 || n >= (int32_t)sizeof(st)) return 0;
    if (stem_ok(s, w, n, 0, 0, NULL, NULL, NULL, pos)) return 1;
    if (sfx_check(s, w, n, NULL, pos)) return 1;
    for (b = 0; b < 2; b++) {
        int idx = b ? 256 : w[0];
        for (k = 0; k < s->npfx_by[idx]; k++) {
            const Aff *p = &s->af[s->pfx_by[idx][k]];
            int32_t sn = n - p->alen + p->slen;
            if (p->alen > n || sn <= 0 || sn >= (int32_t)sizeof(st)) continue;
            if (p->alen && memcmp(w, p->app, p->alen)) continue;
            memcpy(st, p->strip, p->slen);
            memcpy(st + p->slen, w + p->alen, n - p->alen);
            if (!cond_ok(p, st, sn, 0)) continue;
            if (stem_ok(s, st, sn, p->flag, 0, p, NULL, NULL, pos)) return 1;
            if (p->cross && sfx_check(s, st, sn, p, pos)) return 1;
        }
    }
    return 0;
}

static int compound(const Spell *s, const u8 *w, int32_t n, int pos, int depth)
{
    int32_t i;
    if (!s->cbeg && !s->cflag) return 0;
    for (i = s->cmin; i <= n - s->cmin; i++)
        if (form_ok(s, w, i, pos) &&
            (form_ok(s, w + i, n - i, 3) || (depth < 4 && compound(s, w + i, n - i, 2, depth + 1))))
            return 1;
    return 0;
}

static int user_has(const Spell *s, const u8 *w, int32_t n)
{
    int32_t i = 0;
    while (i < s->ulen) {
        int32_t l = strlen((char *)s->user + i);
        if (l == n && !memcmp(s->user + i, w, n)) return 1;
        i += l + 1;
    }
    return 0;
}

static int exact(Spell *s, const u8 *w, int32_t n)
{
    return form_ok(s, w, n, 0) || compound(s, w, n, 1, 0) || user_has(s, w, n);
}

static int check_case(Spell *s, const u8 *w, int32_t n)
{
    u8 v[128];
    int32_t i, up = 0;
    int r = 0;
    if (exact(s, w, n)) return 1;
    for (i = 0; i < n; i++) up += is_up(w[i]);
    if (!up) return 0;
    s->altcase = 1;
    if (up == 1 && is_up(w[0])) {               /* Satzanfang: kleingeschrieben im Woerterbuch? */
        memcpy(v, w, n);
        v[0] = lower1(v[0]);
        r = exact(s, v, n);
    } else if (up == n || (up == n - 1 && w[n - 1] == 0xDF)) {  /* GROSS */
        for (i = 0; i < n; i++) v[i] = lower1(w[i]);
        r = exact(s, v, n);
        if (!r) { v[0] = w[0]; r = exact(s, v, n); }
        if (!r && s->sharps) {                  /* SS -> ss oder ß */
            u8 t[128];
            int32_t m, k;
            for (k = 0; k < 2 && !r; k++) {
                for (i = m = 0; i < n; i++) {
                    if (i + 1 < n && w[i] == 'S' && w[i + 1] == 'S') { t[m++] = 0xDF; i++; }
                    else t[m++] = lower1(w[i]);
                }
                if (k) t[0] = upper1(t[0]);
                s->altcase = 0;                 /* ß-Woerter tragen KEEPCASE, SS ist trotzdem richtig */
                r = exact(s, t, m);
            }
        }
    }
    s->altcase = 0;
    return r;
}

int spell_check(Spell *s, const unsigned char *w, int len)
{
    u8 v[128];
    int32_t i, k, st;
    if (!s || len <= 0) return 1;
    if (len >= (int)sizeof(v)) return 1;
    for (i = 0; i < len; i++) {
        v[i] = w[i];
        for (k = 0; k < s->niconv; k++)
            if (v[i] == s->iconv_from[k]) v[i] = s->iconv_to[k];
        if (v[i] >= '0' && v[i] <= '9') return 1;  /* Zahlen pruefen wir nicht */
    }
    if (check_case(s, v, len)) return 1;
    /* BREAK: an Bindestrichen trennen, jedes Stueck muss stimmen */
    for (k = 0; k < s->nbrk; k++) {
        int any = 0, ok = 1;
        for (i = st = 0; i <= len; i++)
            if (i == len || v[i] == s->brk[k]) {
                if (i < len) any = 1;
                if (i > st && !check_case(s, v + st, i - st)) ok = 0;
                st = i + 1;
            }
        if (any && ok) return 1;
    }
    return 0;
}

/* ---------- Vorschlaege ---------- */
typedef struct Sug { char (*out)[SPELL_WMAX]; int n, max, bonus, *bon, *simp; } Sug;

/* ohne Zusammensetzung im Woerterbuch (auch am Satzanfang)? Solche Woerter gehen bei
 * gleicher Korrekturart vor zufaelligen Komposita ("Wohnung" vor "Wohnaug") */
static int simple_ok(Spell *s, const u8 *w, int32_t n)
{
    u8 v[SPELL_WMAX];
    if (form_ok(s, w, n, 0)) return 1;
    if (n < SPELL_WMAX && is_up(w[0])) {
        memcpy(v, w, n);
        v[0] = lower1(v[0]);
        return form_ok(s, v, n, 0);
    }
    return 0;
}

static void sug_add(Spell *s, Sug *g, const u8 *w, int32_t n)
{
    int i;
    if (g->n >= g->max || n <= 0 || n >= SPELL_WMAX) return;
    if (s->budget && work > s->budget) return;     /* langsamer Rechner: genug gesucht */
    for (i = 0; i < g->n; i++)
        if ((int32_t)strlen(g->out[i]) == n && !memcmp(g->out[i], w, n)) return;
    if (!spell_check(s, w, n)) return;
    {   /* NOSUGGEST: nur, wenn der Stamm direkt so markiert ist */
        uint32_t it = 0;
        const Ent *e = look(s, w, n, &it);
        if (e && has(e->fl, s->nosug)) return;
    }
    memcpy(g->out[g->n], w, n);
    g->out[g->n][n] = 0;
    g->bon[g->n] = g->bonus;
    g->simp[g->n] = simple_ok(s, w, n);
    g->n++;
}

/* Aehnlichkeit: gemeinsame Zeichenpaare (ohne Gross/klein), Laengenunterschied zaehlt doppelt */
static int score(const u8 *a, int na, const u8 *b, int nb)
{
    int i, j, r = 0;
    for (i = 0; i + 1 < na; i++)
        for (j = 0; j + 1 < nb; j++)
            if (lower1(a[i]) == lower1(b[j]) && lower1(a[i + 1]) == lower1(b[j + 1])) {
                r += 2;
                break;
            }
    if (na && nb && a[0] == b[0]) r += 1;          /* gleicher Anfang, gleiche Schreibung */
    return r - 2 * (na > nb ? na - nb : nb - na);
}

#define SUG_POOL 48
int spell_suggest(Spell *s, const unsigned char *w, int len, char out[][SPELL_WMAX], int max)
{
    static char pool[SUG_POOL][SPELL_WMAX];
    int sc[SUG_POOL], ord[SUG_POOL], bon[SUG_POOL], simp[SUG_POOL], np;
    Sug g;
    u8 t[SPELL_WMAX + 8];
    int32_t i, k, j, tl = s ? strlen((char *)s->try_) : 0;
    if (!s || len <= 0 || len >= SPELL_WMAX - 2) return 0;
    g.out = pool; g.n = 0; g.max = SUG_POOL; g.bon = bon; g.simp = simp;
    work = 0;
    /* Art der Korrektur zaehlt zuerst (wie Hunspell), Aehnlichkeit entscheidet bei Gleichstand */
    g.bonus = 10;                       /* Gross/klein */
    memcpy(t, w, len);
    t[0] = is_up(w[0]) ? lower1(w[0]) : upper1(w[0]);
    sug_add(s, &g, t, len);
    g.bonus = 8;                        /* vertauscht */
    for (i = 0; i + 1 < len; i++) {
        memcpy(t, w, len);
        t[i] = w[i + 1];
        t[i + 1] = w[i];
        sug_add(s, &g, t, len);
    }
    g.bonus = 7;                        /* Buchstabe verdoppeln (haeufiger Fehler, frueh pruefen) */
    for (i = 0; i < len; i++) {
        memcpy(t, w, i + 1);
        memcpy(t + i + 1, w + i, len - i);
        sug_add(s, &g, t, len + 1);
    }
    g.bonus = 5;                        /* ein Zeichen zu viel */
    for (i = 0; i < len; i++) {
        memcpy(t, w, i);
        memcpy(t + i, w + i + 1, len - i - 1);
        sug_add(s, &g, t, len - 1);
    }
    g.bonus = 8;                        /* REP-Tabelle */
    for (k = 0; k < s->nrep; k++) {
        int32_t a = strlen((char *)s->rep[k][0]), b = strlen((char *)s->rep[k][1]);
        for (i = 0; i + a <= len; i++)
            if (!memcmp(w + i, s->rep[k][0], a) && len - a + b < SPELL_WMAX) {
                memcpy(t, w, i);
                memcpy(t + i, s->rep[k][1], b);
                memcpy(t + i + b, w + i + a, len - i - a);
                if (memchr(t, ' ', len - a + b)) continue;
                sug_add(s, &g, t, len - a + b);
            }
    }
    /* MAP: verwandte Zeichen */
    g.bonus = 8;
    for (k = 0; k < s->nmap; k++)
        for (i = 0; i < len; i++)
            if (strchr((char *)s->map[k], w[i]))
                for (j = 0; s->map[k][j]; j++) {
                    memcpy(t, w, len);
                    t[i] = s->map[k][j];
                    sug_add(s, &g, t, len);
                }
    /* ein Zeichen falsch / fehlt (TRY-Reihenfolge = Haeufigkeit) */
    for (k = 0; k < tl; k++) {
        u8 c = s->try_[k];
        g.bonus = 4;                    /* ersetzt */
        for (i = 0; i < len; i++) {
            if (w[i] == c || (i && is_up(c))) continue;     /* Grossbuchstaben nur vorne */
            memcpy(t, w, len);
            t[i] = c;
            sug_add(s, &g, t, len);
        }
        g.bonus = 6;                    /* fehlt */
        for (i = 0; i <= len; i++) {
            if (i && is_up(c)) continue;
            memcpy(t, w, i);
            t[i] = c;
            memcpy(t + i + 1, w + i, len - i);
            sug_add(s, &g, t, len + 1);
        }
    }
    /* zwei Woerter */
    for (i = 3; i <= len - 3 && g.n < g.max && !(s->budget && work > s->budget); i++)   /* Teile ab 3 Zeichen */
        if (spell_check(s, w, i) && spell_check(s, w + i, len - i) && len + 1 < SPELL_WMAX) {
            memcpy(g.out[g.n], w, i);
            g.out[g.n][i] = ' ';
            memcpy(g.out[g.n] + i + 1, w + i, len - i);
            g.out[g.n][len + 1] = 0;
            g.bon[g.n] = 0;
            g.simp[g.n] = 0;
            g.n++;
        }
    np = g.n;
    for (i = 0; i < np; i++) {
        int32_t pl = strlen(pool[i]);
        sc[i] = bon[i] * 8 + score(w, len, (u8 *)pool[i], pl) + (simp[i] ? 4 : 0);
        ord[i] = i;
    }
    for (i = 1; i < np; i++)            /* stabil absteigend */
        for (k = i; k > 0 && sc[ord[k - 1]] < sc[ord[k]]; k--) {
            j = ord[k]; ord[k] = ord[k - 1]; ord[k - 1] = j;
        }
    for (i = 0; i < np && i < max; i++)
        strcpy(out[i], pool[ord[i]]);
    return np < max ? np : max;
}

/* ---------- Laden ---------- */
Spell *spell_load(unsigned char *aff, int32_t alen, unsigned char *dic, int32_t dlen)
{
    Spell *s = s_calloc(1, sizeof(Spell));
    u8 *p, *e;
    int utf8 = 0;
    if (!s) goto fail;
    if (!parse_aff(s, aff, alen)) goto fail;
    /* SET UTF-8? Dann auch das .dic umsetzen */
    {
        const char *q = strstr((const char *)aff, "SET UTF-8");
        utf8 = q != NULL;
    }
    if (utf8) dlen = utf8_to_l1(dic, dlen);
    s->buf = dic;
    p = dic;
    e = dic + dlen;
    while (p < e && *p != '\n') p++;    /* erste Zeile: Anzahl */
    while (p < e) {
        u8 *w, *fl = (u8 *)"", *q;
        int32_t n;
        int bad = 0;
        if (spell_abort) goto fail;
        p++;
        if (p >= e) break;
        w = p;
        while (p < e && *p != '\n') p++;
        *p = 0;                         /* dic[dlen] ist 0 (Puffer eins laenger) */
        /* Stamm bis "/" (nicht "\/"), Tab oder Leerzeichen (Morphologie) */
        for (q = w; *q && *q != '/' && *q != '\t' && *q != ' ' && *q != '\r'; q++)
            if (*q == 1) bad = 1;
        n = q - w;
        if (*q == '/') {
            u8 *r;
            *q = 0;
            fl = q + 1;
            for (r = fl; *r && *r != '\t' && *r != ' ' && *r != '\r'; r++)
                ;
            *r = 0;
        } else
            *q = 0;
        if (n <= 0 || bad || w[0] == '#') continue;
        if (!add_ent(s, w, n, fl)) goto fail;
    }
    if (!build_hash(s)) goto fail;
    s->memo = s_calloc(MEMO, sizeof(Memo));      /* ohne geht es auch, nur langsamer */
    S_FREE(aff);
    return s;
fail:
    if (s) { s->buf = dic; spell_free(s); }
    else S_FREE(dic);
    S_FREE(aff);
    return NULL;
}

void spell_set_budget(Spell *s, long n)
{
    if (s) s->budget = n;
}

void spell_free(Spell *s)
{
    int i;
    if (!s) return;
    for (i = 0; i < 257; i++) { S_FREE(s->sfx_by[i]); S_FREE(s->pfx_by[i]); }
    S_FREE(s->af);
    S_FREE(s->e);
    S_FREE(s->ht);
    S_FREE(s->htag);
    S_FREE(s->buf);
    S_FREE(s->user);
    S_FREE(s->memo);
    S_FREE(s);
}

int spell_add_word(Spell *s, const unsigned char *w, int len)
{
    if (!s || len <= 0 || len >= SPELL_WMAX) return 0;
    if (user_has(s, w, len)) return 1;
    if (s->ulen + len + 1 > s->ucap) {
        int32_t nc = s->ucap * 2 + len + 256;
        u8 *nu = S_REALLOC(s->user, nc);
        if (!nu) return 0;
        s->user = nu;
        s->ucap = nc;
    }
    memcpy(s->user + s->ulen, w, len);
    s->user[s->ulen + len] = 0;
    s->ulen += len + 1;
    return 1;
}
