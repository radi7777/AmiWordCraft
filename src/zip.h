/* zip.h - ZIP lesen/schreiben im Speicher (fuer DOCX), portabel */
#ifndef ZIP_H
#define ZIP_H
#include <stdint.h>

typedef struct Zip Zip;
Zip     *zip_open(const uint8_t *d, int32_t len);          /* NULL: kein ZIP */
uint8_t *zip_get(Zip *z, const char *name, int32_t *len);  /* malloc, +1 Byte 0 */
void     zip_close(Zip *z);

typedef struct ZipW ZipW;
ZipW    *zipw_new(void);
int      zipw_add(ZipW *w, const char *name, const uint8_t *d, int32_t len);
uint8_t *zipw_finish(ZipW *w, int32_t *len);               /* malloc; gibt w frei */
#endif
