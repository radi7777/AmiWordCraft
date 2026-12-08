/* hyph.h - Silbentrennung nach Liang (portabel, Host-Tests) */
#ifndef HYPH_H
#define HYPH_H
#include <stdint.h>
typedef struct Hyph Hyph;
Hyph *hyph_load(const uint8_t *pat, int32_t len);   /* Inhalt von hyphenation.pat */
void  hyph_free(Hyph *h);
/* Trennstellen des Worts w[0..n): pts[i] = 1 heisst Trennung vor w[i].
   lmin/rmin: Mindestbuchstaben vorn/hinten. Liefert die Anzahl */
int   hyph_word(const Hyph *h, const uint32_t *w, int n, int lmin, int rmin, uint8_t *pts);
#endif
