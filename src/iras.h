#ifndef IRAS_H
#define IRAS_H
#include <stdint.h>
/* Glyph ganzzahlig rastern (wie stbtt_GetCodepointBitmap, Skalierung als 16.16);
   Ergebnis mit free() freigeben, NULL: leer oder zu gross (dann stb nehmen) */
unsigned char *iras_glyph(const stbtt_fontinfo *fi, int cp, int32_t scale16,
                          int *w, int *h, int *xoff, int *yoff);
#endif
