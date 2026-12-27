/*
 * kbd.c - Tastaturbelegungen, die nicht Latin-1 liefern
 *
 * Intuition gibt Zeichen als Byte weiter. Welcher Zeichensatz gemeint ist, sagt
 * AmigaOS nicht; eine griechische Belegung (ISO-8859-7, z.B. ELOT928) verraet
 * sich aber an ihren Buchstaben: auf den Tasten B, D und G liegen Beta, Delta
 * und Gamma. Geprueft wird bei jedem Zeichen, das davon abhaengt - so wirkt auch
 * ein Wechsel der Belegung bei laufendem Programm.
 */
#include <exec/types.h>
#include <intuition/intuition.h>
#include <devices/inputevent.h>
#include <proto/exec.h>
#include <proto/keymap.h>
#include "awc.h"
#include "doc.h"

struct Library *KeymapBase;

/* Byte der Taste bei diesen Umschalttasten, 0 = keins oder mehrere */
static UBYTE key_byte(UWORD raw, UWORD qual)
{
    struct InputEvent ie = { 0 };
    UBYTE b[8];
    ie.ie_Class = IECLASS_RAWKEY;
    ie.ie_Code = raw;
    ie.ie_Qualifier = qual;
    return MapRawKey(&ie, (STRPTR)b, sizeof(b), NULL) == 1 ? b[0] : 0;
}

static BOOL is_greek(void)
{
    UWORD q;
    if (!KeymapBase)
        return FALSE;
    for (q = 0; ; q = IEQUALIFIER_LALT) {
        if (key_byte(0x35, q) == 0xE2 && key_byte(0x22, q) == 0xE4 && key_byte(0x24, q) == 0xE3)
            return TRUE;
        if (q)
            return FALSE;
    }
}

static BOOL check(void)
{
    BOOL g = is_greek();
    doc_enc8 = g ? ENC_GREEK : ENC_LATIN1;      /* gilt auch fuer Zwischenablage und Textdateien */
    return g;
}

static const UWORD qs[4] = { 0, IEQUALIFIER_LSHIFT, IEQUALIFIER_LALT, IEQUALIFIER_LALT | IEQUALIFIER_LSHIFT };

/* lateinischer Kleinbuchstabe auf der Taste, 0 = keiner */
static UBYTE key_latin(UWORD raw)
{
    LONG k;
    for (k = 0; k < 4; k++) {
        UBYTE l = key_byte(raw, qs[k]) | 0x20;
        if (l >= 'a' && l <= 'z')
            return l;
    }
    return 0;
}

/* dasselbe fuer die Taste, die dieses griechische Zeichen liefert */
static UBYTE latin_of(UBYTE c)
{
    UWORD raw;
    LONG i;
    if (!c)
        return 0;
    for (raw = 0x10; raw < 0x3A; raw++)
        for (i = 0; i < 4; i++)
            if (key_byte(raw, qs[i]) == c)
                return key_latin(raw);
    return 0;
}

void kbd_open(void)
{
    KeymapBase = OpenLibrary((STRPTR)"keymap.library", 36);
    check();
}

void kbd_close(void)
{
    if (KeymapBase)
        CloseLibrary(KeymapBase);
    KeymapBase = NULL;
}

/* VANILLAKEY: m->Code auf Unicode bringen */
void kbd_fix(struct IntuiMessage *m)
{
    UWORD c = m->Code;
    BOOL ctrl = (m->Qualifier & IEQUALIFIER_CONTROL) != 0;
    if (m->Class == IDCMP_RAWKEY && ctrl && c >= 0x10 && c < 0x3A && check() && (c = key_latin(c))) {
        m->Class = IDCMP_VANILLAKEY;    /* Strg+V: die Belegung liefert gar kein Zeichen */
        m->Code = c & 0x1F;
        return;
    }
    c = m->Code;
    if (m->Class != IDCMP_VANILLAKEY || !(c >= 0x80 || (ctrl && !c)) || !check())
        return;
    if (!ctrl) {
        m->Code = doc_from_8859_7((UBYTE)c);
        return;
    }
    /* Strg loescht Bit 5 und 6 des griechischen Buchstabens: Strg+Psi (Taste C) kommt
       als 0x98 statt 3. Die Taste V liefert 0. */
    if (!c)
        m->Code = 'V' & 0x1F;
    else if (c < 0xA0 && (c = latin_of((UBYTE)(c | 0x60))))
        m->Code = c & 0x1F;
}

/* Amiga+Buchstabe: Intuition vergleicht das griechische Zeichen mit dem lateinischen
   Menuekuerzel und findet nichts. Liefert den Menuecode oder MENUNULL. */
UWORD kbd_menu(const struct IntuiMessage *m, struct Menu *mn)
{
    UBYTE c, k;
    LONG i, j, s;
    if (m->Class != IDCMP_VANILLAKEY || !(m->Qualifier & IEQUALIFIER_RCOMMAND) ||
        m->Code == ' ' || !check() || !(c = latin_of(doc_to_8859_7(m->Code))))
        return MENUNULL;
    for (i = 0; mn; mn = mn->NextMenu, i++) {
        struct MenuItem *it = mn->FirstItem, *su;
        for (j = 0; it; it = it->NextItem, j++) {
            k = it->Command | 0x20;
            if ((it->Flags & COMMSEQ) && (it->Flags & ITEMENABLED) && k == c)
                return FULLMENUNUM(i, j, NOSUB);
            for (su = it->SubItem, s = 0; su; su = su->NextItem, s++) {
                k = su->Command | 0x20;
                if ((su->Flags & COMMSEQ) && (su->Flags & ITEMENABLED) && k == c)
                    return FULLMENUNUM(i, j, s);
            }
        }
    }
    return MENUNULL;
}
