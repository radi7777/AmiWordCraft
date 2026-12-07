/* spell.h - Rechtschreibpruefung (Hunspell-Teilmenge, Latin-1) */
#ifndef SPELL_H
#define SPELL_H
#include <stdint.h>

#define SPELL_WMAX 48
typedef struct Spell Spell;

/* uebernimmt aff und dic (malloc); dic muss dlen+1 Bytes haben, dic[dlen] = 0 */
Spell *spell_load(unsigned char *aff, int32_t alen, unsigned char *dic, int32_t dlen);
void   spell_free(Spell *s);
int    spell_check(Spell *s, const unsigned char *w, int len);     /* 1 = richtig */
int    spell_suggest(Spell *s, const unsigned char *w, int len, char out[][SPELL_WMAX], int max);
int    spell_add_word(Spell *s, const unsigned char *w, int len);   /* nur fuer diese Sitzung */
int    spell_isalpha(int c);                                        /* Latin-1-Buchstabe */
/* Speicherfunktionen statt malloc/realloc/free (vor dem ersten spell_load setzen) */
#include <stddef.h>
void   spell_mem(void *(*al)(size_t), void *(*re)(void *, size_t), void (*fr)(void *));
extern volatile int spell_abort;   /* != 0: laufendes spell_load bricht ab */
/* Vorschlaege nach n Woerterbuch-Abfragen beenden (0 = unbegrenzt); fuer langsame CPUs */
void   spell_set_budget(Spell *s, long n);
#endif
