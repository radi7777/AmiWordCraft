/*
 * proof.c - Rechtschreibpruefung in der App: Woerterbuecher laden,
 * Absaetze pruefen (Ergebnis haengt am Absatz), eigene Woerter,
 * deutsches Woerterbuch herunterladen.
 *
 * Englisch (SCOWL, frei) liegt bei: PROGDIR:dict/en-us/.
 * Deutsch (igerman98 / LibreOffice, GPL) wird wie bei WordCraft nur auf
 * Wunsch geladen, von der Adresse und mit den Pruefsummen aus dem
 * craft-i18n-Manifest, nach PROGDIR:dict/de/.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "awc.h"
#include "doc.h"
#include "ui.h"
#include "net.h"
#include "spell.h"
#include "proof.h"

LONG proof_lang = PL_DE;
BOOL proof_show = TRUE;
static Spell *dict[PL_NUM];
static BOOL tried[PL_NUM];
static ULONG gen = 1;           /* zaehlt hoch, wenn sich Ergebnisse aendern koennen */

static const char *const ldir[PL_NUM] = { "de", "en-us" };

/* ---------- Woerter-Zwischenspeicher (Tippen prueft Absaetze oft neu) ---------- */
#define WC 4096
typedef struct WE { ULONG h; UBYTE n, ok, lang; UBYTE w[SPELL_WMAX]; } WE;
static WE *wc;

static ULONG fnv(const UBYTE *w, LONG n)
{
    ULONG h = 2166136261UL;
    while (n--) h = (h ^ *w++) * 16777619UL;
    return h;
}

static void wc_clear(void)
{
    if (wc) memset(wc, 0, WC * sizeof(WE));
    gen++;
}

static void path_of(char *out, LONG lang, const char *file)
{
    sprintf(out, "PROGDIR:dict/%s/%s", ldir[lang], file);
}

static void user_path(char *out, LONG lang)
{
    sprintf(out, "PROGDIR:dict/user-%s.txt", ldir[lang]);
}

BOOL proof_have(LONG lang)
{
    char p[80];
    BPTR l;
    path_of(p, lang, "spelling.dic");
    if (!(l = Lock((STRPTR)p, ACCESS_READ)))
        return FALSE;
    UnLock(l);
    return TRUE;
}

/* ---------- Laden im Hintergrund ----------
 * Das deutsche Woerterbuch braucht auf einem 68030 rund 20 s (Lesen und Aufbereiten).
 * Ein eigener Prozess mit niedriger Prioritaet laedt, waehrend man schreibt; danach
 * erscheinen die Unterstreichungen. Speicher kommt dabei von AllocVec (prozessfest),
 * libnix-malloc darf nur der Hauptprozess benutzen. */
static void *pa(size_t n)
{
    ULONG *p = AllocVec(n + 8, MEMF_ANY);
    if (!p) return NULL;
    p[0] = n;
    return p + 2;
}

static void pf(void *q)
{
    if (q) FreeVec((ULONG *)q - 2);
}

static void *pr(void *q, size_t n)
{
    void *r;
    ULONG old;
    if (!q) return pa(n);
    old = ((ULONG *)q)[-2];
    if (n <= old) return q;
    if (!(r = pa(n))) return NULL;
    memcpy(r, q, old);
    pf(q);
    return r;
}

/* ganze Datei, mit 0 dahinter; nur DOS und pa(): laeuft im Ladeprozess */
static UBYTE *read_all(const char *path, LONG *len)
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    UBYTE *b = NULL;
    LONG n;
    if (!fh) return NULL;
    Seek(fh, 0, OFFSET_END);
    n = Seek(fh, 0, OFFSET_BEGINNING);
    if (n >= 0 && (b = pa(n + 1))) {
        if (Read(fh, b, n) != n) {
            pf(b);
            b = NULL;
        } else
            b[n] = 0;
    }
    Close(fh);
    *len = n;
    return b;
}

typedef struct LdJob {
    volatile LONG done;
    LONG lang;
    char aff[80], dic[80], usr[80];     /* im Hauptprozess gesetzt: kein sprintf im Ladeprozess */
    Spell *sp;
    struct Task *parent;
} LdJob;
static LdJob *lj;
static BYTE ld_sig = -1;

static void ld_worker(void)
{
    LdJob *j = lj;
    UBYTE *a, *d, *u, *s, *e;
    LONG al, dl, ul;
    a = read_all(j->aff, &al);
    d = a ? read_all(j->dic, &dl) : NULL;
    if (a && d) {
        j->sp = spell_load(a, al, d, dl);
#ifdef __mc68030__
        spell_set_budget(j->sp, 60000);    /* 68030: Vorschlaege in etwa 2 Sekunden */
#else
        spell_set_budget(j->sp, 1000000);
#endif
    } else {
        pf(a);
        pf(d);
    }
    if (j->sp) {                        /* eigene Woerter, eines je Zeile */
        if ((u = read_all(j->usr, &ul))) {
            for (s = u; s < u + ul; s = e + 1) {
                for (e = s; e < u + ul && *e != '\n'; e++)
                    ;
                if (e > s)
                    spell_add_word(j->sp, s, e - s);
            }
            pf(u);
        }
    }
    Forbid();                           /* fertig melden; der Prozess endet sofort danach */
    j->done = 1;
    Signal(j->parent, 1UL << ld_sig);
}

ULONG proof_sigmask(void)
{
    return ld_sig >= 0 ? 1UL << ld_sig : 0;
}

/* nach dem Signal: fertiges Woerterbuch uebernehmen; TRUE = neu zeichnen */
BOOL proof_poll(void)
{
    LONG l;
    if (!lj || !lj->done)
        return FALSE;
    l = lj->lang;
    dict[l] = lj->sp;
    FreeVec(lj);
    lj = NULL;
    ui_status_msg(dict[l] ? NULL : T("The dictionary could not be loaded."));
    wc_clear();
    return TRUE;                        /* neu zeichnen; startet ggf. die andere Sprache */
}

static void ld_start(LONG l)
{
    if (lj || !proof_have(l))
        return;
    if (!(lj = AllocVec(sizeof(LdJob), MEMF_ANY | MEMF_CLEAR)))
        return;
    lj->lang = l;
    lj->parent = FindTask(NULL);
    path_of(lj->aff, l, "spelling.aff");
    path_of(lj->dic, l, "spelling.dic");
    user_path(lj->usr, l);
    SetSignal(0, 1UL << ld_sig);
    if (!CreateNewProcTags(NP_Entry, (ULONG)ld_worker, NP_Name, (ULONG)"AmiWordCraft Spelling",
                           NP_StackSize, 32768, NP_Priority, -1, NP_Output, 0, NP_Input, 0,
                           NP_CloseOutput, FALSE, NP_CloseInput, FALSE, TAG_DONE)) {
        FreeVec(lj);
        lj = NULL;
        return;
    }
    ui_status_msg(T("Loading the dictionary..."));
}

/* Woerterbuch der Pruefsprache, sofern schon geladen; startet sonst das Laden */
Spell *proof_get(void)
{
    LONG l = proof_lang;
    if (dict[l])
        return dict[l];
    if (!tried[l] && !lj) {
        tried[l] = TRUE;
        ld_start(l);
    }
    return NULL;
}

/* wie proof_get, wartet aber (Busy-Zeiger, Esc bricht ab) */
Spell *proof_wait(void)
{
    if (proof_get())
        return dict[proof_lang];
    if (!lj)
        return NULL;
    sys_busy(TRUE);
    while (lj && !lj->done && !sys_esc())
        Delay(5);
    sys_busy(FALSE);
    if (lj && lj->done)
        proof_poll();
    return dict[proof_lang];
}

void proof_set_lang(LONG l)
{
    char b[8];
    if (l < 0 || l >= PL_NUM)
        return;
    proof_lang = l;
    strcpy(b, ldir[l]);
    SetVar((STRPTR)"AmiWordCraft/proof", (STRPTR)b, -1, GVF_GLOBAL_ONLY | LV_VAR);
    wc_clear();
}

void proof_init(BOOL de)
{
    char b[16];
    LONG i;
    proof_lang = de ? PL_DE : PL_EN;
    if (GetVar((STRPTR)"AmiWordCraft/proof", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) > 0)
        for (i = 0; i < PL_NUM; i++)
            if (!strcmp(b, ldir[i]))
                proof_lang = i;
    if (GetVar((STRPTR)"AmiWordCraft/proofoff", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) >= 0)
        proof_show = FALSE;
    wc = AllocVec(WC * sizeof(WE), MEMF_ANY | MEMF_CLEAR);
    spell_mem(pa, pr, pf);
    ld_sig = AllocSignal(-1);
}

void proof_free(void)
{
    LONG i;
    if (lj) {                           /* Laden laeuft noch: abbrechen und abwarten */
        spell_abort = 1;
        while (!lj->done)
            Delay(2);
        spell_free(lj->sp);
        FreeVec(lj);
        lj = NULL;
    }
    if (ld_sig >= 0) {
        FreeSignal(ld_sig);
        ld_sig = -1;
    }
    for (i = 0; i < PL_NUM; i++) {
        spell_free(dict[i]);
        dict[i] = NULL;
    }
    if (wc) FreeVec(wc);
    wc = NULL;
}

/* ---------- Woerter im Text ---------- */
/* Buchstabe oder Ziffer (Latin-1): Tabelle statt Aufruf je Zeichen (68030: Zerlegen
   eines Absatzes kostete sonst rund 6 us je Zeichen) */
static UBYTE alpha_tab[256];
static BOOL alpha_init;
static void alpha_fill(void)
{
    int c;
    for (c = 0; c < 256; c++)
        alpha_tab[c] = spell_isalpha(c) || (c >= '0' && c <= '9');
    alpha_init = TRUE;
}
static inline BOOL wch_alpha(wch c) { return c < 256 && alpha_tab[c]; }
static BOOL joiner(wch c) { return c == '\'' || c == 0x2019 || c == '-' || c == '.'; }

/* naechstes Wort ab i: [*s, *e) */
BOOL proof_token(const Para *p, LONG i, LONG *s, LONG *e)
{
    if (!alpha_init)
        alpha_fill();
    while (i < p->len && !wch_alpha(p->t[i]))
        i++;
    if (i >= p->len)
        return FALSE;
    *s = i;
    while (i < p->len && (wch_alpha(p->t[i]) ||
                          (joiner(p->t[i]) && i + 1 < p->len && wch_alpha(p->t[i + 1]) && i > *s)))
        i++;
    *e = i;
    return TRUE;
}

static BOOL word_ok(Spell *sp, const UBYTE *w, LONG n)
{
    ULONG h = fnv(w, n);
    WE *x = wc ? &wc[h & (WC - 1)] : NULL;
    BOOL r;
    if (x && x->n == n && x->h == h && x->lang == proof_lang + 1 && !memcmp(x->w, w, n))
        return x->ok;
    r = spell_check(sp, w, n) != 0;
    if (x) {
        x->h = h;
        x->n = n;
        x->ok = r;
        x->lang = proof_lang + 1;
        memcpy(x->w, w, n);
    }
    return r;
}

/* Wort [s, e) als Latin-1; FALSE, wenn es nicht darstellbar ist oder zu lang */
static BOOL latin1(const Para *p, LONG s, LONG e, UBYTE *w)
{
    LONG i;
    if (e - s >= SPELL_WMAX - 1)
        return FALSE;
    for (i = s; i < e; i++)
        w[i - s] = p->t[i] == 0x2019 ? '\'' : p->t[i] < 256 ? (UBYTE)p->t[i] : 0;
    for (i = 0; i < e - s; i++)
        if (!w[i])
            return FALSE;
    return TRUE;
}

BOOL proof_range_ok(const Para *p, LONG s, LONG e)
{
    Spell *sp = proof_get();
    UBYTE w[SPELL_WMAX];
    if (!sp || !latin1(p, s, e, w))
        return TRUE;
    if (word_ok(sp, w, e - s))
        return TRUE;
    if (e < p->len && p->t[e] == '.' && e - s < SPELL_WMAX - 2) {     /* Abkuerzung "usw." */
        w[e - s] = '.';
        return word_ok(sp, w, e - s + 1);
    }
    return FALSE;
}

/* Fehlerliste des Absatzes aktuell halten: p->sp = Paare (Anfang, Ende) */
void proof_para(Para *p)
{
    ULONG h = gen * 2654435761UL;
    LONG i, s, e, n = 0;
    if (!proof_show || !proof_get()) {
        p->nsp = 0;
        return;
    }
    for (i = 0; i < p->len; i++)
        h = (h ^ p->t[i]) * 16777619UL;
    h |= 1;
    if (p->sph == h)
        return;
    p->sph = h;
    p->nsp = 0;
    for (i = 0; proof_token(p, i, &s, &e); i = e) {
        if (s > 0 && p->t[s - 1] == 0xAB)  /* Seriendruckfeld «Name» */
            continue;
        if (proof_range_ok(p, s, e))
            continue;
        if (n + 2 > p->spcap) {
            LONG nc = p->spcap * 2 + 8;
            int32_t *x = realloc(p->sp, nc * sizeof(int32_t));
            if (!x) break;
            p->sp = x;
            p->spcap = nc;
        }
        p->sp[n++] = s;
        p->sp[n++] = e;
    }
    p->nsp = n;
}

void proof_ignore(const UBYTE *w, LONG n)
{
    Spell *sp = proof_get();
    if (sp && spell_add_word(sp, w, n))
        wc_clear();
}

void proof_add(const UBYTE *w, LONG n)
{
    char p[80];
    BPTR fh;
    proof_ignore(w, n);
    UnLock(CreateDir((STRPTR)"PROGDIR:dict"));
    user_path(p, proof_lang);
    if ((fh = Open((STRPTR)p, MODE_READWRITE))) {
        Seek(fh, 0, OFFSET_END);
        Write(fh, (APTR)w, n);
        Write(fh, (APTR)"\n", 1);
        Close(fh);
    }
}

int proof_suggest(const UBYTE *w, LONG n, char out[][SPELL_WMAX], int max)
{
    Spell *sp = proof_wait();
    return sp ? spell_suggest(sp, w, n, out, max) : 0;
}

/* ---------- SHA-256 (FIPS 180-4) ---------- */
static const ULONG K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(ULONG *h, const UBYTE *b)
{
    ULONG w[64], a, bb, c, d, e, f, g, hh, t1, t2;
    LONG i;
    for (i = 0; i < 16; i++)
        w[i] = (ULONG)b[i * 4] << 24 | (ULONG)b[i * 4 + 1] << 16 | (ULONG)b[i * 4 + 2] << 8 | b[i * 4 + 3];
    for (i = 16; i < 64; i++) {
        ULONG s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        ULONG s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = h[0]; bb = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (i = 0; i < 64; i++) {
        t1 = hh + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void sha256_hex(const UBYTE *d, LONG n, char *out)
{
    ULONG h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    UBYTE last[128];
    LONG i, r = n & 63, nb;
    for (i = 0; i + 64 <= n; i += 64)
        sha_block(h, d + i);
    memset(last, 0, sizeof(last));
    memcpy(last, d + n - r, r);
    last[r] = 0x80;
    nb = r < 56 ? 64 : 128;
    last[nb - 4] = (UBYTE)(((ULONG)n << 3) >> 24);
    last[nb - 3] = (UBYTE)(((ULONG)n << 3) >> 16);
    last[nb - 2] = (UBYTE)(((ULONG)n << 3) >> 8);
    last[nb - 1] = (UBYTE)((ULONG)n << 3);
    last[nb - 5] = (UBYTE)((ULONG)n >> 29);
    sha_block(h, last);
    if (nb == 128)
        sha_block(h, last + 64);
    for (i = 0; i < 64; i++)            /* von Hand: sprintf("%lx") schreibt hier Grossbuchstaben */
        out[i] = "0123456789abcdef"[(h[i >> 3] >> (28 - (i & 7) * 4)) & 15];
    out[64] = 0;
}

/* ---------- Deutsches Woerterbuch laden ---------- */
#define DE_BASE "https://raw.githubusercontent.com/LibreOffice/dictionaries/4f1df64b2e8e14751aa7c2205d170ca016071315/de/"
static const struct { const char *url, *file, *sha; } de_files[3] = {
    { DE_BASE "de_DE_frami.aff", "spelling.aff", "646bf3333ac69c23e9d794533ee5241d6f755c359e8fe10a648f87613743d594" },
    { DE_BASE "de_DE_frami.dic", "spelling.dic", "4ca3c958b0e5545910999bc246f668840bf8ede3df8e5e6790d05edd5a586c38" },
    { DE_BASE "README_de_DE_frami.txt", "README_de_DE_frami.txt", "c141f4f79c428b7348b5012836f4ad3db4d124f288f15effc22696dc876512ae" },
};

typedef struct DlJob {
    struct Task *parent;
    NetCtl ctl;
    volatile LONG done;
    BOOL ok;
    UBYTE *data[3];
    LONG len[3];
    char err[128];
} DlJob;
static DlJob *dj;

static void dl_worker(void)     /* eigener Prozess: kein malloc, keine stdio */
{
    DlJob *j = dj;
    NetResp r;
    LONG k;
    j->ok = TRUE;
    for (k = 0; k < 3 && j->ok; k++) {
        if (!net_get_url(de_files[k].url, NULL, &r, &j->ctl)) {
            strcpy(j->err, r.err);
            j->ok = FALSE;
        } else if (r.status != 200) {
            strcpy(j->err, "Download failed");
            net_free(&r);
            j->ok = FALSE;
        } else {
            j->data[k] = r.body;
            j->len[k] = r.len;
        }
    }
    Forbid();
    j->done = 1;
    Signal(j->parent, SIGBREAKF_CTRL_F);
}

/* fragt nicht selbst: der Aufrufer hat zugestimmt */
BOOL proof_download_de(void)
{
    DlJob *j;
    LONG k;
    BOOL ok = FALSE;
    char msg[96], hex[65], p[80];
    if (dj || !(j = AllocVec(sizeof(DlJob), MEMF_ANY | MEMF_CLEAR)))
        return FALSE;
    j->parent = FindTask(NULL);
    j->ctl.timeout = 30;
    dj = j;
    SetSignal(0, SIGBREAKF_CTRL_F);
    if (!CreateNewProcTags(NP_Entry, (ULONG)dl_worker, NP_Name, (ULONG)"AmiWordCraft Dictionary",
                           NP_StackSize, 32768, NP_Priority, -1, NP_Output, 0, NP_Input, 0,
                           NP_CloseOutput, FALSE, NP_CloseInput, FALSE, TAG_DONE)) {
        FreeVec(j);
        dj = NULL;
        return FALSE;
    }
    sys_busy(TRUE);
    while (!j->done) {                  /* warten, Fortschritt zeigen, Esc bricht ab */
        Delay(10);
        sprintf(msg, "%s %ld KB", T("Downloading the dictionary..."), (long)(j->ctl.recvd / 1024));
        ui_status_msg(msg);
        if (sys_esc())
            j->ctl.cancel = 1;
    }
    sys_busy(FALSE);
    if (j->ok) {
        ok = TRUE;
        for (k = 0; k < 3; k++) {       /* Pruefsummen wie im craft-i18n-Manifest */
            sha256_hex(j->data[k], j->len[k], hex);
            if (strcmp(hex, de_files[k].sha))
                ok = FALSE;
        }
        if (!ok)
            strcpy(j->err, "Checksum mismatch");
        else {
            UnLock(CreateDir((STRPTR)"PROGDIR:dict"));
            UnLock(CreateDir((STRPTR)"PROGDIR:dict/de"));
            for (k = 2; k >= 0 && ok; k--) {    /* das .dic zuletzt: erst dann gilt es als da */
                path_of(p, PL_DE, de_files[k].file);
                ok = sys_save(p, j->data[k], j->len[k]);
            }
            if (!ok)
                strcpy(j->err, "Could not write PROGDIR:dict/de");
        }
    }
    if (ok) {
        tried[PL_DE] = FALSE;
        ui_status_msg(NULL);
    } else {
        sprintf(msg, "%s (%s)", T("The dictionary could not be downloaded."), j->err);
        ui_status_msg(msg);
    }
    for (k = 0; k < 3; k++)
        net_freemem(j->data[k]);
    FreeVec(j);
    dj = NULL;
    return ok;
}
