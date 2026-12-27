/*
 * fontdb.c - Schriftfamilien
 *
 * Mitgeliefert (PROGDIR:fonts): Source Sans 3 (Standard), Source Serif 4, JetBrains Mono -
 * dieselben Schriften wie WordCraft. Dazu alle TrueType-/OpenType-Dateien, die zusaetzlich
 * in PROGDIR:fonts liegen, und alle unter FONTS: (jeweils bis drei Ebenen tief),
 * gruppiert nach dem Familiennamen (name-ID 1) und den Stilbits aus head/OS2. Gesucht
 * wird erst, wenn eine Schrift gebraucht wird.
 *
 * Schriften aus Word-Dateien, die es hier nicht gibt, werden wie bei WordCraft
 * ersetzt: Serifenschriften durch eine Serifenschrift, Festbreiten durch eine
 * Festbreitenschrift, alles andere durch eine serifenlose.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/exall.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#include "doc.h"
#include "fontdb.h"

#define MAXFAM 96
#define FNLEN  108

typedef struct Fam {
    char name[48];
    char *file[5];          /* 0 normal, 1 fett, 2 kursiv, 3 fett-kursiv, 4 halbfett */
} Fam;

static Fam *fam;
static LONG nfam = -1;
static BYTE facemap[FACE_MAX];   /* doc-Schrift -> Familie, 0 = ungeklaert */

static char *dupstr(const char *s)
{
    char *d = AllocVec(strlen(s) + 1, MEMF_ANY);
    if (d)
        strcpy(d, s);
    return d;
}

static int lc(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static BOOL ieq(const char *a, const char *b)
{
    while (*a && lc((UBYTE)*a) == lc((UBYTE)*b))
        a++, b++;
    return !*a && !*b;
}
static BOOL has(const char *s, const char *sub)        /* ohne Gross/klein */
{
    LONG n = strlen(sub);
    for (; *s; s++) {
        LONG i;
        for (i = 0; i < n && s[i] && lc((UBYTE)s[i]) == sub[i]; i++)
            ;
        if (i == n)
            return TRUE;
    }
    return FALSE;
}

static Fam *add_fam(const char *name)
{
    LONG i;
    for (i = 0; i < nfam; i++)
        if (ieq(fam[i].name, name))
            return &fam[i];
    if (nfam >= MAXFAM)
        return NULL;
    memset(&fam[nfam], 0, sizeof(Fam));
    strncpy(fam[nfam].name, name, sizeof(fam[0].name) - 1);
    return &fam[nfam++];
}

static void set_file(Fam *f, LONG slot, const char *path)
{
    if (f && !f->file[slot])
        f->file[slot] = dupstr(path);
}

/* ---------- TrueType-Kopf lesen ---------- */
static ULONG be32(const UBYTE *p) { return (ULONG)p[0] << 24 | (ULONG)p[1] << 16 | p[2] << 8 | p[3]; }
static UWORD be16(const UBYTE *p) { return (UWORD)(p[0] << 8 | p[1]); }

static BOOL rd(BPTR fh, LONG off, UBYTE *buf, LONG n)
{
    return Seek(fh, off, OFFSET_BEGINNING) >= 0 && Read(fh, buf, n) == n;
}

/* Familienname (ID 1, Windows Englisch bevorzugt) nach out (UTF-8) */
static BOOL fam_name(const UBYTE *nt, LONG len, char *out, LONG max)
{
    LONG cnt, sto, i, best = -1, bq = 0;
    if (len < 6)
        return FALSE;
    cnt = be16(nt + 2);
    sto = be16(nt + 4);
    for (i = 0; i < cnt && 6 + i * 12 + 12 <= len; i++) {
        const UBYTE *r = nt + 6 + i * 12;
        LONG pl = be16(r), en = be16(r + 2), la = be16(r + 4), id = be16(r + 6), q = 0;
        if (id != 1)
            continue;
        if (pl == 3 && (en == 1 || en == 0))
            q = la == 0x409 ? 4 : 3;
        else if (pl == 1 && en == 0)
            q = la == 0 ? 2 : 1;
        else if (pl == 0)
            q = 2;
        if (q > bq)
            bq = q, best = i;
    }
    if (best < 0)
        return FALSE;
    {
        const UBYTE *r = nt + 6 + best * 12;
        LONG pl = be16(r), n = be16(r + 8), off = sto + be16(r + 10), k = 0, j;
        if (off + n > len)
            return FALSE;
        if (pl == 1) {                          /* Mac Roman: ASCII-Teil uebernehmen */
            for (j = 0; j < n && k < max - 1; j++)
                if (nt[off + j] >= 32 && nt[off + j] < 127)
                    out[k++] = nt[off + j];
        } else {                                /* UTF-16BE -> UTF-8 (BMP) */
            for (j = 0; j + 1 < n && k < max - 4; j += 2) {
                UWORD c = be16(nt + off + j);
                if (c < 32)
                    continue;
                if (c < 0x80)
                    out[k++] = c;
                else if (c < 0x800) {
                    out[k++] = 0xC0 | (c >> 6);
                    out[k++] = 0x80 | (c & 63);
                } else {
                    out[k++] = 0xE0 | (c >> 12);
                    out[k++] = 0x80 | ((c >> 6) & 63);
                    out[k++] = 0x80 | (c & 63);
                }
            }
        }
        out[k] = 0;
        return k > 0;
    }
}

static void probe(const char *path)
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    UBYTE hdr[12 + 16 * 40], *nt;
    LONG n, i, noff = 0, nlen = 0, hoff = 0, ooff = 0, slot;
    UWORD mac = 0, sel = 0;
    char name[48];
    if (!fh)
        return;
    if (!rd(fh, 0, hdr, 12) || (be32(hdr) != 0x00010000 && be32(hdr) != 0x4F54544F /* OTTO */)) {
        Close(fh);
        return;
    }
    n = be16(hdr + 4);
    if (n > 40)
        n = 40;
    if (!rd(fh, 12, hdr + 12, n * 16)) {
        Close(fh);
        return;
    }
    for (i = 0; i < n; i++) {
        const UBYTE *t = hdr + 12 + i * 16;
        ULONG tag = be32(t);
        if (tag == 0x6E616D65) noff = be32(t + 8), nlen = be32(t + 12);      /* name */
        else if (tag == 0x68656164) hoff = be32(t + 8);                       /* head */
        else if (tag == 0x4F532F32) ooff = be32(t + 8);                       /* OS/2 */
    }
    if (hoff) {
        UBYTE b[2];
        if (rd(fh, hoff + 44, b, 2))
            mac = be16(b);
    }
    if (ooff) {
        UBYTE b[2];
        if (rd(fh, ooff + 62, b, 2))
            sel = be16(b);
    }
    if (nlen > 0 && nlen <= 65536 && (nt = AllocVec(nlen, MEMF_ANY))) {
        if (rd(fh, noff, nt, nlen) && fam_name(nt, nlen, name, sizeof(name))) {
            BOOL b = (mac & 1) || (sel & 0x20), it = (mac & 2) || (sel & 1);
            slot = it ? (b ? 3 : 2) : b ? 1 : 0;
            set_file(add_fam(name), slot, path);
        }
        FreeVec(nt);
    }
    Close(fh);
}

/* Mitgelieferte Schriften: feste Familien (die Semibold-Datei nennt sich sonst eine eigene Familie) */
static const struct { const char *n; const char *f[5]; } own_fonts[] = {
    { "Source Sans 3", { "SourceSans3-Regular", "SourceSans3-Bold", "SourceSans3-It", NULL, "SourceSans3-Semibold" } },
    { "Source Serif 4", { "SourceSerif4-Regular", "SourceSerif4-Bold", "SourceSerif4-It", "SourceSerif4-BoldIt", NULL } },
    { "JetBrains Mono", { "JetBrainsMono-Regular", NULL, NULL, NULL, NULL } },
};

static BOOL bundled(const char *file)
{
    LONG i, k, n;
    for (i = 0; i < 3; i++)
        for (k = 0; k < 5; k++)
            if (own_fonts[i].f[k] && (n = strlen(own_fonts[i].f[k])) &&
                !strnicmp(file, own_fonts[i].f[k], n) && !stricmp(file + n, ".ttf"))
                return TRUE;
    return FALSE;
}

/* own: PROGDIR:fonts, dort den Glyphen-Cache (fonts/cache) und die mitgelieferten auslassen */
static void scan(const char *dir, LONG depth, BOOL own)
{
    BPTR lock = Lock((STRPTR)dir, ACCESS_READ);
    struct FileInfoBlock *fib;
    char path[FNLEN];
    if (!lock)
        return;
    if ((fib = AllocDosObject(DOS_FIB, NULL))) {
        if (Examine(lock, fib))
            while (ExNext(lock, fib)) {
                LONG n = strlen(fib->fib_FileName);
                strncpy(path, dir, sizeof(path) - 1);
                path[sizeof(path) - 1] = 0;
                if (!AddPart((STRPTR)path, (STRPTR)fib->fib_FileName, sizeof(path)))
                    continue;
                if (fib->fib_DirEntryType > 0) {
                    if (depth < 3 && !(own && !depth && !stricmp(fib->fib_FileName, "cache")))
                        scan(path, depth + 1, own);
                } else if (n > 4 && (!stricmp(fib->fib_FileName + n - 4, ".ttf") ||
                                     !stricmp(fib->fib_FileName + n - 4, ".otf")) &&
                           !(own && !depth && bundled(fib->fib_FileName)))
                    probe(path);
            }
        FreeDosObject(DOS_FIB, fib);
    }
    UnLock(lock);
}

static void init(void)
{
    LONG i, k;
    char path[FNLEN];
    if (nfam >= 0)
        return;
    nfam = 0;
    if (!(fam = AllocVec(sizeof(Fam) * MAXFAM, MEMF_ANY | MEMF_CLEAR)))
        return;
    for (i = 0; i < 3; i++) {
        Fam *f = add_fam(own_fonts[i].n);
        for (k = 0; k < 5; k++)
            if (own_fonts[i].f[k]) {
                BPTR l;
                strcpy(path, "PROGDIR:fonts/");
                strcat(path, own_fonts[i].f[k]);
                strcat(path, ".ttf");
                if (k == 0 || (l = Lock((STRPTR)path, ACCESS_READ))) {
                    if (k)
                        UnLock(l);
                    set_file(f, k, path);
                }
            }
    }
    scan("PROGDIR:fonts", 0, TRUE);    /* ohne die mitgelieferten, die sind schon da */
    scan("FONTS:", 0, FALSE);
    /* Familien ohne normale Datei: erste vorhandene nehmen */
    for (i = 0; i < nfam; i++)
        if (!fam[i].file[0])
            for (k = 1; k < 4; k++)
                if (fam[i].file[k]) {
                    fam[i].file[0] = dupstr(fam[i].file[k]);
                    break;
                }
}

LONG fontdb_count(void)
{
    init();
    return nfam > 0 ? nfam : 1;
}

const char *fontdb_name(LONG f)
{
    init();
    return f >= 0 && f < nfam ? fam[f].name : "Source Sans 3";
}

LONG fontdb_find(const char *name)
{
    LONG i;
    init();
    for (i = 0; i < nfam; i++)
        if (ieq(fam[i].name, name))
            return i;
    return -1;
}

/* Ersatz wie WordCraft (crates/fonts/src/word.rs), um Amiga-Schriften ergaenzt */
static const char *const SANS[] = { "Carlito", "Helvetica Neue", "Arial", "Liberation Sans", "Noto Sans",
                                    "DejaVu Sans", "DejaVu LGC Sans", "Bitstream Vera Sans", "Source Sans 3", NULL };
static const char *const SERIF[] = { "Caladea", "Times New Roman", "Liberation Serif", "Georgia", "Noto Serif",
                                     "DejaVu Serif", "DejaVu LGC Serif", "Bitstream Vera Serif", "Source Serif 4", NULL };
static const char *const MONO[] = { "Courier New", "Liberation Mono", "Cousine", "Consolas", "DejaVu Sans Mono",
                                    "DejaVu LGC Sans Mono", "Bitstream Vera Sans Mono", "JetBrains Mono", NULL };
static const char *const ARIAL[] = { "Liberation Sans", "Arimo", "Helvetica", "Helvetica Neue", "Source Sans 3", NULL };
static const char *const TIMES[] = { "Times New Roman", "Liberation Serif", "Tinos", "Times", "Source Serif 4", NULL };

static const char *const *subst(const char *n)
{
    static const char *const serifs[] = { "cambria", "georgia", "garamond", "constantia", "century",
                                          "book antiqua", "palatino", "bookman", "sitka", "aptos serif", NULL };
    LONG i;
    if (ieq(n, "arial") || ieq(n, "helvetica") || ieq(n, "arial nova"))
        return ARIAL;
    if (ieq(n, "times new roman") || ieq(n, "times"))
        return TIMES;
    if (has(n, "courier") || has(n, "consolas") || has(n, "mono") || has(n, "lucida console") || has(n, "cascadia") ||
        has(n, "code"))
        return MONO;
    for (i = 0; serifs[i]; i++)
        if (has(n, serifs[i]))
            return SERIF;
    if (has(n, "serif") && !has(n, "sans"))
        return SERIF;
    return SANS;
}

LONG fontdb_for_face(LONG face)
{
    const char *n = doc_face_name(face);
    const char *const *l;
    LONG f;
    if (!n || face >= FACE_MAX)
        return 0;
    if (facemap[face])
        return facemap[face] - 1;
    init();
    f = fontdb_find(n);
    for (l = subst(n); f < 0 && *l; l++)
        f = fontdb_find(*l);
    if (f < 0)
        f = 0;
    facemap[face] = f + 1;
    return f;
}

const char *fontdb_file(LONG f, LONG var, BOOL *fake)
{
    Fam *m;
    init();
    *fake = FALSE;
    if (f < 0 || f >= nfam)
        f = 0;
    if (nfam <= 0)
        return var == 1 ? "PROGDIR:fonts/SourceSans3-Bold.ttf" : "PROGDIR:fonts/SourceSans3-Regular.ttf";
    m = &fam[f];
    switch (var) {
    case 4:                                     /* Ueberschrift: halbfett, sonst fett */
        if (m->file[4]) return m->file[4];
        /* fall through */
    case 1:
        if (m->file[1]) return m->file[1];
        *fake = TRUE;
        return m->file[0];
    case 2:
        return m->file[2] ? m->file[2] : m->file[0];
    case 3:
    case 5:
        if (m->file[3]) return m->file[3];
        if (m->file[2]) { *fake = TRUE; return m->file[2]; }
        if (m->file[1]) return m->file[1];
        *fake = TRUE;
        return m->file[0];
    }
    return m->file[0];
}

void fontdb_free(void)
{
    LONG i, k;
    if (fam) {
        for (i = 0; i < nfam; i++)
            for (k = 0; k < 5; k++)
                FreeVec(fam[i].file[k]);
        FreeVec(fam);
    }
    fam = NULL;
    nfam = -1;
    memset(facemap, 0, sizeof(facemap));
}
