/* view.h - Dokumentansicht */
#ifndef VIEW_H
#define VIEW_H
#include "doc.h"

extern Doc *D;
extern LONG pagex, pagew, textx, textw, vtop, vbot, sbx, sbw, caretw, hl, scrolly, navw;

enum { MV_LEFT, MV_RIGHT, MV_UP, MV_DOWN, MV_WORDLEFT, MV_WORDRIGHT, MV_HOME, MV_END,
       MV_TOP, MV_BOTTOM, MV_PGUP, MV_PGDN, MV_PARAUP, MV_PARADOWN };

void  view_setup(LONG top, LONG bot);
void  view_resize(LONG bot);                   /* neue Fenstergroesse (Workbench-Fenster) */          /* Geometrie nach Ribbon/Statusleiste */
void  view_geom(void);
enum { ZM_PCT, ZM_WIDTH, ZM_PAGE };
extern LONG view_zoom, view_zoom_mode, view_zoom_eff;   /* Zoom: Prozent, Art, tatsaechlich */
void  view_area(LONG top, LONG bot);           /* Lineal ein/aus */                         /* Seiteneinrichtung/Navigation geaendert: neu setzen */
LONG  view_tw(LONG twips);                     /* Twips -> Pixel */
LONG  view_px2tw(LONG px);
Font *view_font(LONG style, LONG attr);
extern BOOL view_show_marks;         /* Formatierungszeichen anzeigen */
LONG  view_pt_px(LONG pt);
void  view_page(LONG *cur, LONG *tot);         /* Seite der Schreibmarke, Seitenzahl */
void  view_draw_all(void);
void  view_hyph_free(void);
BOOL  view_hyph_ok(void);           /* Trennmuster der Pruefsprache geladen? */         /* Trennmuster freigeben (Ende, Sprachwechsel) */
void  view_redraw(LONG y0, LONG y1);           /* Bildschirmzeilen neu (z.B. nach Klappliste) */
void  view_draw_scrollbar(void);
void  view_flush(void);
void  view_changed(Pos oc, Pos oa);            /* nach doc_* (D->chg) */
void  view_caret_moved(Pos oc, Pos oa);        /* nach Cursor/Auswahl */
void  view_scroll_to(LONG y);
void  view_scroll_by(LONG d);
void  view_ensure_caret(void);
Pos   view_hit(LONG x, LONG y);
Pos   view_move(LONG dir);
void  view_word_at(Pos c, Pos *a, Pos *b);
void  view_pos_xy(Pos c, LONG *x, LONG *y, LONG *h);
void  view_goto_page(LONG pg);
LONG  view_para_page(LONG i);                  /* Seite (ab 1), auf der Absatz i beginnt */
void  view_layout_all(void);                   /* Umbruch fuer das ganze Dokument sicherstellen */                 /* Schreibmarke an den Anfang von Seite pg (ab 1) */   /* Bildschirmlage einer Stelle (Zeilenoberkante, Hoehe) */
void  view_fonts_free(void);
void  view_fonts_flush(void);
LONG  view_scrollbar_hit(LONG y);              /* -1 drueber, 0 Daumen, 1 drunter */
LONG  view_thumb_drag(LONG dy_screen);
/* Drucken: Layout fuer dpi, liefert Seitenzahl und Seitengroesse in Pixeln */
LONG  view_print_begin(LONG dpi, LONG *w, LONG *h);
void  view_print_band(LONG pg, LONG y0, LONG h);
void  view_print_end(void);         /* Daumen ziehen: Bildschirm-dy */
#endif
