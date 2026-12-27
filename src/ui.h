/* ui.h - Oberflaeche, Befehle, Systemdienste */
#ifndef UI_H
#define UI_H
#include "doc.h"

#define N_(s) s                 /* zum Uebersetzen markiert (tools/i18n.py) */
const char *T(const char *s);

extern char  ui_file[256];
extern BOOL  lang_de;
extern Font *fui, *fuib, *fuii;
extern BOOL  ui_quit_req;
extern ULONG ui_t_last, ui_t_sum, ui_t_max, ui_t_n;

void ui_set_lang(LONG de);      /* -1: aus den Locale-Einstellungen */
BOOL ui_setup(void);
void ui_free(void);
void ui_fonts_flush(void);
void ui_draw_all(void);
void ui_title(void);
void ui_status(void);
void ui_update(void);
const char *ui_btn_at(LONG x, LONG y);
BOOL ui_press(LONG x, LONG y);          /* Knopf im Menueband gedrueckt: hervorheben */
void ui_press_move(LONG x, LONG y);
void ui_press_up(LONG x, LONG y);       /* loslassen: ausfuehren, wenn noch darueber */
BOOL ui_run(const char *id);
void ui_resize(void);       /* Workbench-Fenster: neue Groesse */
void ui_type(UWORD c);
void ui_mouse_up(void);
void ui_tick(void);             /* IntuiTicks: automatisch speichern */
void ui_recover_check(void);    /* beim Start: Wiederherstellung anbieten */
extern BOOL ui_focus;                  /* Fokusmodus */
BOOL ui_footnote_at(Pos at);           /* Fussnote an at bearbeiten */
BOOL ui_follow_link(Pos at);    /* Strg+Klick: Link oeffnen */         /* Maustaste im Text losgelassen (Format uebertragen) */
void ui_tab(BOOL shift);
BOOL ui_ruler_down(LONG x, LONG y);
void ui_ruler_drag(LONG x, LONG y);
void ui_ruler_up(void);
void ui_key_edit(LONG what);    /* 0 Backspace, 1 Entf, 2 Return */
void ui_move(LONG dir, BOOL extend);
void ui_set_sel(Pos anchor, Pos caret);
BOOL ui_save(BOOL as);
void ui_open_file(const char *path);
LONG ui_ask_save(void);         /* 0 = abgebrochen */
void ui_export(LONG kind);
BOOL ui_pdf_test(const char *path);  /* Shell: PDFTEST <datei> */
void ui_status_msg(const char *s);      /* Statusleiste links: Meldung, NULL = normal */
void ui_save_mode(ULONG id);            /* Bildschirmmodus merken (INVALID_ID = automatisch) */
extern BOOL ui_mode_changed;
void ui_cycle_case(void);
void ui_load_zoom(void);             /* vor dem ersten Zeichnen */            /* Umschalt+F3 */
void ui_after_edit(Pos oc, Pos oa, BOOL ok);   /* nach einer doc_*-Aenderung neu zeichnen */      /* 0 docx, 1 txt, 2 md, 3 rtf - Kopie, Datei bleibt */
void ui_new_from(LONG kind);    /* 0 leer, 1 Beispiel, 2 Brief (ohne Neuzeichnen) */

/* bs.c - Backstage (Reiter "Datei") */
void bs_run(void);
extern LONG bs_start;           /* 1: mit der Seite "Info/About" beginnen (einmal) */
void bs_recent_add(const char *path);
void bs_free(void);

/* nav.c - Navigationsbereich */
void nav_draw(void);
void nav_update(void);
void nav_show(BOOL on);
void nav_find(void);
void nav_next(void);
void nav_replace(void);
void nav_blur(void);
BOOL nav_has_focus(void);
BOOL nav_click(LONG x, LONG y);
BOOL nav_key(UWORD c, BOOL shift);
BOOL ui_menus(struct Screen *scr);
void ui_menus_free(void);
void ui_menupick(UWORD code);
BOOL ui_menukey(const struct IntuiMessage *m);

/* sys.c */
LONG   sys_ask(const char *body, const char *b1, const char *b2, const char *b3);
BOOL   sys_file_req(const char *title, const char *cur, char *out, BOOL save);
UBYTE *sys_load(const char *path, LONG *len);           /* malloc */
void   sys_busy(BOOL on);                               /* Wartezeiger */
BOOL   sys_open_url(const char *url);                   /* openurl.library; FALSE: nicht da */
BOOL   sys_esc(void);                                   /* Esc gedrueckt (liest das Fenster leer) */
BOOL   sys_save(const char *path, const UBYTE *s, LONG len);
void   clip_write(const UBYTE *s, LONG len);
UBYTE *clip_read(LONG *len);                            /* malloc, Text */
#endif
