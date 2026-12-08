#ifndef IFF_H
#define IFF_H
#include <stdint.h>

/* FORM ILBM oder FORM PBM? */
int      iff_is_ilbm(const uint8_t *d, int32_t len);
/* IFF-Bild als PNG (malloc), NULL bei Fehler oder nicht unterstuetzt */
uint8_t *iff_to_png(const uint8_t *d, int32_t len, int32_t *outlen);

#endif
