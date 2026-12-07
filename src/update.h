/* update.h - Updater ueber GitHub-Releases (signierte Pakete) */
#ifndef AWC_UPDATE_H
#define AWC_UPDATE_H
#include <exec/types.h>
extern BOOL upd_restart;
void  upd_check(BOOL manual);       /* Hintergrundpruefung starten */
ULONG upd_sigmask(void);            /* Signal fuer Wait() */
void  upd_poll(void);               /* nach dem Signal: Ergebnis auswerten */
void  upd_tick(void);               /* Ladefortschritt (IntuiTicks) */
void  upd_shutdown(void);
void  upd_relaunch(const char *args);
BOOL  upd_verify(const UBYTE *data, LONG *len, char *err);
void  upd_verify_file(const char *path, BOOL install);
#endif
