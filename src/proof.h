/* proof.h - Rechtschreibpruefung in der App */
#ifndef PROOF_H
#define PROOF_H
#include "doc.h"
#include "spell.h"

enum { PL_DE, PL_EN, PL_NUM };
extern LONG proof_lang;         /* Pruefsprache */
extern BOOL proof_show;         /* Fehler unterstreichen */

void   proof_init(BOOL de);
void   proof_free(void);
BOOL   proof_have(LONG lang);   /* Woerterbuch vorhanden? */
Spell *proof_get(void);         /* geladen? sonst NULL und Laden im Hintergrund starten */
Spell *proof_wait(void);        /* wie proof_get, wartet aber aufs Laden */
ULONG  proof_sigmask(void);     /* Signal "fertig geladen" fuer Wait() */
BOOL   proof_poll(void);        /* nach dem Signal; TRUE = Text neu zeichnen */
void   proof_set_lang(LONG l);
BOOL   proof_token(const Para *p, LONG i, LONG *s, LONG *e);
BOOL   proof_range_ok(const Para *p, LONG s, LONG e);
void   proof_para(Para *p);     /* p->sp/nsp aktuell halten */
void   proof_ignore(const UBYTE *w, LONG n);    /* fuer diese Sitzung */
void   proof_add(const UBYTE *w, LONG n);       /* ins eigene Woerterbuch */
int    proof_suggest(const UBYTE *w, LONG n, char out[][SPELL_WMAX], int max);
BOOL   proof_download_de(void);
#endif
