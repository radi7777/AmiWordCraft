/* print.h - Drucken ueber printer.device */
#ifndef PRINT_H
#define PRINT_H
enum { PR_OK, PR_NODEVICE, PR_NOMEM, PR_CANCEL, PR_FAILED };
extern LONG print_err;                  /* letzter Fehler von OpenDevice, -1 Speicher */
const char *print_name(void);           /* Druckertreiber oder NULL */
/* ganzes Dokument; progress(seite, seiten) vor jeder Seite */
LONG print_doc(LONG copies, void (*progress)(LONG page, LONG pages));
#endif
