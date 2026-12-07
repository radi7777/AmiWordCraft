/*
 * tpl.c - Vorlagen fuer "Neu" im Backstage: Beispieldokument und Brief
 */
#include <exec/types.h>
#include <stdlib.h>
#include "awc.h"
#include "doc.h"
#include "tpl.h"

/* ---------- Beispieldokument ---------- */
static Para *add_para(Doc *d, const char *s, int style, int align)
{
    /* *fett*  ~kursiv~  _unterstrichen_  ^16 pt^  `rot` im Beispieltext */
    wch t[600];
    uint16_t a[600];
    LONG n = 0;
    Fmt f = { 0, 0, 0 };
    Para *p;
    while (*s && n < 600) {
        UWORD c = utf8_next(&s);
        if (c == '*') { f.flags ^= A_BOLD; continue; }
        if (c == '~') { f.flags ^= A_ITALIC; continue; }
        if (c == '_') { f.flags ^= A_UNDER; continue; }
        if (c == '^') { f.size = f.size ? 0 : 16; continue; }
        if (c == '`') { f.color = f.color ? 0 : 0x01C00000; continue; }
        t[n] = c;
        a[n++] = fmt_id(&f);
    }
    if (d->n == 1 && d->p[0]->len == 0) {
        para_free(d->p[0]);
        d->n = 0;
    }
    if ((p = para_new(t, a, n, style))) {
        Para **np = realloc(d->p, (d->n + 1) * sizeof(Para *));
        if (!np) { para_free(p); return NULL; }
        d->p = np;
        d->cap = d->n + 1;
        p->align = align;
        d->p[d->n++] = p;
    }
    return p;
}

static void add_li(Doc *d, const char *s, int type, int level)
{
    Para *p = add_para(d, s, ST_NORMAL, AL_LEFT);
    if (p) {
        p->list = type;
        p->level = level;
    }
}

void tpl_sample(Doc *d)
{
    add_para(d, "AmiWordCraft", ST_TITLE, AL_LEFT);
    add_para(d, "AmiWordCraft is a word processor for the Amiga in the spirit of WordCraft: "
                "the ribbon, styles, rulers and pages you know, rewritten in C for AmigaOS 3.2. "
                "It runs on a plain *68030 with ECS* as well as on a ~PiStorm with RTG~.", ST_NORMAL, AL_LEFT);
    add_para(d, "Was schon geht", ST_HEAD1, AL_LEFT);
    add_para(d, "Text eingeben, markieren (Maus oder Shift+Cursor), *fett*, ~kursiv~ und "
                "_unterstrichen_ formatieren, Formatvorlagen und Ausrichtung w\xc3\xa4hlen, "
                "R\xc3\xbc" "ckg\xc3\xa4ngig machen, die Zwischenablage nutzen sowie Textdateien "
                "\xc3\xb6" "ffnen und speichern. Die rechte Maustaste zeigt die Men\xc3\xbcs.",
            ST_NORMAL, AL_JUSTIFY);
    add_para(d, "Tastenk\xc3\xbcrzel", ST_HEAD2, AL_LEFT);
    add_para(d, "Ctrl+B/I/U formatieren, Ctrl+Z/Y r\xc3\xbc" "ckg\xc3\xa4ngig/wiederholen, "
                "Ctrl+C/X/V Zwischenablage, Ctrl+A alles, Ctrl+O/S \xc3\xb6" "ffnen/speichern, "
                "Ctrl+E/L/R/J Ausrichtung, Ctrl+1/2 \xc3\x9c" "berschriften, Ctrl+Q beenden.",
            ST_NORMAL, AL_LEFT);
    add_para(d, "Neu: Seiten, Gr\xc3\xb6\xc3\x9f" "en, Farben, Listen", ST_HEAD1, AL_LEFT);
    add_para(d, "Jedes Zeichen kann eine eigene ^Schriftgr\xc3\xb6\xc3\x9f" "e^ und `Farbe` haben "
                "(Ribbon: Gr\xc3\xb6\xc3\x9f" "enfeld, A+ und A-, Schriftfarbe). Die Zeilenh\xc3\xb6he "
                "richtet sich nach dem gr\xc3\xb6\xc3\x9ften Zeichen.", ST_NORMAL, AL_LEFT);
    add_li(d, "Aufz\xc3\xa4hlungen und Nummerierung mit bis zu neun Ebenen", LI_BULLET, 0);
    add_li(d, "Tab und Shift+Tab \xc3\xa4ndern die Ebene", LI_BULLET, 1);
    add_li(d, "\xe2\x80\x9e- \xe2\x80\x9c oder \xe2\x80\x9e" "1. \xe2\x80\x9c am Absatzanfang startet eine Liste", LI_BULLET, 1);
    add_li(d, "Enter in einem leeren Punkt beendet die Liste", LI_BULLET, 0);
    add_li(d, "DIN-A4-Seiten mit R\xc3\xa4ndern und Seitenzahlen", LI_NUMBER, 0);
    add_li(d, "Tabulatoren alle 1,25 cm", LI_NUMBER, 0);
    add_li(d, "Unterpunkte werden mit Buchstaben gez\xc3\xa4hlt", LI_NUMBER, 1);
    add_li(d, "und darunter r\xc3\xb6misch", LI_NUMBER, 2);
    add_li(d, "Scrollen per Blitter, auch \xc3\xbc" "ber Seitengrenzen", LI_NUMBER, 0);
    add_para(d, "*Nr.\tEuro\tArtikel*", ST_NOSPACING, AL_LEFT);
    add_para(d, "1\t9,90\tDisketten (10 St\xc3\xbc" "ck)", ST_NOSPACING, AL_LEFT);
    add_para(d, "2\t24,00\tMaus", ST_NOSPACING, AL_LEFT);
    add_para(d, "3\t19,50\tJoystick", ST_NORMAL, AL_LEFT);
    add_para(d, "\xe2\x80\x9e" "Gute Software ist wie ein gutes Werkzeug \xe2\x80\x93 man merkt sie nicht.\xe2\x80\x9c",
            ST_NORMAL, AL_CENTER);
    add_para(d, "Mehrseitig", ST_HEAD2, AL_LEFT);
    {
        LONG i;
        for (i = 0; i < 6; i++)
            add_para(d, "Dieser Absatz f\xc3\xbcllt die erste Seite, damit der Seitenumbruch zu sehen ist. "
                        "Die Zeilen werden auf die n\xc3\xa4" "chste Seite verteilt, sobald der untere Rand "
                        "erreicht ist; \xc3\x9c" "berschriften und Abst\xc3\xa4nde bleiben dabei erhalten.",
                     ST_NORMAL, AL_JUSTIFY);
    }
    d->caret.p = d->anchor.p = 1;
    d->caret.o = d->anchor.o = d->p[1]->len;
    d->modified = 0;
}

/* Brief nach DIN 5008 (deutsch) bzw. wie die Upstream-Vorlage (englisch) */
void tpl_letter(Doc *d, BOOL de)
{
    if (de) {
        add_para(d, "*Vorname Nachname*", ST_NOSPACING, AL_LEFT);
        add_para(d, "Musterstra\xc3\x9f" "e 1 \xc2\xb7 12345 Musterstadt \xc2\xb7 name@example.com", ST_NORMAL, AL_LEFT);
        add_para(d, "Empf\xc3\xa4nger GmbH", ST_NOSPACING, AL_LEFT);
        add_para(d, "Frau Erika Beispiel", ST_NOSPACING, AL_LEFT);
        add_para(d, "Hauptstra\xc3\x9f" "e 10", ST_NOSPACING, AL_LEFT);
        add_para(d, "54321 Beispielort", ST_NORMAL, AL_LEFT);
        add_para(d, "Musterstadt, 1. Januar 2027", ST_NORMAL, AL_RIGHT);
        add_para(d, "*Betreff*", ST_NORMAL, AL_LEFT);
        add_para(d, "Sehr geehrte Frau Beispiel,", ST_NORMAL, AL_LEFT);
        add_para(d, "beginnen Sie hier mit einem Satz, der sagt, worum es geht. Der Rest des Briefs "
                    "erkl\xc3\xa4rt die Einzelheiten und schlie\xc3\x9ft mit dem, was als N\xc3\xa4" "chstes passieren soll.",
                 ST_NORMAL, AL_LEFT);
        add_para(d, "Mit freundlichen Gr\xc3\xbc\xc3\x9f" "en", ST_NORMAL, AL_LEFT);
        add_para(d, "", ST_NORMAL, AL_LEFT);
        add_para(d, "Vorname Nachname", ST_NORMAL, AL_LEFT);
    } else {
        add_para(d, "*Your Name*", ST_NOSPACING, AL_LEFT);
        add_para(d, "123 Your Street \xc2\xb7 City, ST 00000 \xc2\xb7 you@example.com", ST_NORMAL, AL_LEFT);
        add_para(d, "January 1, 2027", ST_NORMAL, AL_LEFT);
        add_para(d, "Recipient Name", ST_NOSPACING, AL_LEFT);
        add_para(d, "Title, Company", ST_NOSPACING, AL_LEFT);
        add_para(d, "Street Address", ST_NORMAL, AL_LEFT);
        add_para(d, "Dear Recipient,", ST_NORMAL, AL_LEFT);
        add_para(d, "Start with a sentence that says why you are writing. Keep paragraphs short and "
                    "specific, and close with what you would like to happen next.", ST_NORMAL, AL_LEFT);
        add_para(d, "Sincerely,", ST_NORMAL, AL_LEFT);
        add_para(d, "", ST_NORMAL, AL_LEFT);
        add_para(d, "Your Name", ST_NORMAL, AL_LEFT);
    }
    d->caret.p = d->anchor.p = 0;
    d->caret.o = d->anchor.o = 0;
    d->modified = 0;
}
