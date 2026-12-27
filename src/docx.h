/* docx.h - Word-Dokumente (.docx, WordprocessingML) lesen und schreiben */
#ifndef DOCX_H
#define DOCX_H
#include "doc.h"

typedef struct DocxPage {
    int32_t pg_w, pg_h, m_t, m_b, m_l, m_r;     /* Twips */
    int     pagenum;                            /* Fusszeile mit Seitenzahl */
    int     lossy;                              /* Inhalte weggelassen (Tabellen, Bilder ...) */
    char   *hf[2];                              /* Kopf-/Fusszeile wie Doc.hf (malloc) */
    int     titlepg;                            /* erste Seite anders (leer) */
    uint32_t pagecolor;                         /* w:background */
    int     pgborder;                           /* w:pgBorders */
    int     lnnum;                              /* w:lnNumType: LN_* */
    int     pgfmt, pgstart;                     /* w:pgNumType */
    char   *wmark;                              /* VML-Wasserzeichen im Kopf (malloc) */
    int     wmdiag;
    int     autohyph;                           /* settings.xml w:autoHyphenation */
    int     track;                              /* settings.xml w:trackRevisions */
    char   *prop[2];                            /* docProps/core.xml: Titel, Autor (malloc) */
    StyDef  sty[ST_NUM];                        /* unsere Vorlagen aus styles.xml */
} DocxPage;

int      docx_sniff(const uint8_t *d, int32_t len);     /* ZIP mit word/document.xml? */
/* NULL bei Fehler; pg erhaelt die Seiteneinrichtung (Standard: A4) */
Frag    *docx_read(const uint8_t *d, int32_t len, DocxPage *pg);
uint8_t *docx_write(Doc *d, int32_t *len);              /* malloc */
void     docx_page_free(DocxPage *pg);                  /* hf und prop freigeben */
#endif
