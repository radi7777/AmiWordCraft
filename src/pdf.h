/* pdf.h - PDF-Export ueber den Druckweg (288 dpi, 1 Pixel = 1/4 pt) */
#ifndef PDF_H
#define PDF_H
#include "awc.h"

#define PDF_DPI 288
extern BOOL pdf_on;
extern LONG pdf_tscale;         /* Textgroesse x/256 (nur fuers Wasserzeichen) */             /* Zeichnen geht an den PDF-Schreiber */
BOOL   pdf_begin(void);
void   pdf_page_begin(LONG w_tw, LONG h_tw);
void   pdf_page_end(void);
UBYTE *pdf_finish(LONG *len);   /* malloc; NULL bei Speichermangel */
void   pdf_abort(void);
void   pdf_text(Font *f, LONG x64, LONG y, UWORD c, ULONG rgb);
void   pdf_rect(LONG x, LONG y, LONG w, LONG h, ULONG rgb);
void   pdf_image(int id, LONG x, LONG y, LONG w, LONG h);
void   pdf_link(LONG x, LONG y, LONG w, LONG h, int id);   /* Hyperlink-Flaeche (Pixel) */
#endif
