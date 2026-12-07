/* fontdb.h - Schriftfamilien: mitgelieferte (PROGDIR:fonts) und TrueType aus FONTS: */
#ifndef AWC_FONTDB_H
#define AWC_FONTDB_H
#include <exec/types.h>
LONG        fontdb_count(void);                 /* Familien (sucht beim ersten Aufruf) */
const char *fontdb_name(LONG fam);
LONG        fontdb_find(const char *name);      /* genauer Name, sonst -1 */
LONG        fontdb_for_face(LONG face);         /* doc_face_id -> Familie (mit Ersatz), 0 = Standard */
/* Datei fuer eine Variante (0 normal, 1 fett, 2 kursiv, 3 fett-kursiv, 4 halbfett, 5 halbfett-kursiv);
   *fake: Fett nachbilden */
const char *fontdb_file(LONG fam, LONG var, BOOL *fake);
void        fontdb_free(void);
#endif
