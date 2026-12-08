/* export.h - Ausgabe als Markdown bzw. RTF (malloc, len ohne 0) */
#ifndef EXPORT_H
#define EXPORT_H
#include "doc.h"
uint8_t *export_md(Doc *d, int32_t *len);
uint8_t *export_rtf(Doc *d, int32_t *len);
uint8_t *export_html(Doc *d, int32_t *len);  /* HTML5, Bilder eingebettet */
#endif
