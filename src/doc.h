/*
 * doc.h - Dokumentmodell (portabel: Amiga und Host-Tests)
 *
 * Dokument = Liste von Absaetzen. Absatz = UTF-16-Text (BMP) mit einem
 * Attribut je Zeichen (Fett/Kursiv/...), Formatvorlage und Ausrichtung.
 * Ein Attribut je Zeichen kostet 2 Bytes, macht aber Einfuegen/Loeschen
 * trivial; der Umbruch fasst gleiche Attribute zu Laeufen zusammen.
 *
 * Rueckgaengig: jede Aenderung ersetzt einen Bereich von Absaetzen; der
 * alte Bereich wandert (als Kopie bzw. als Objekte) in den Undo-Stapel.
 * Undo und Redo sind dieselbe Tausch-Operation.
 */
#ifndef DOC_H
#define DOC_H

#include <stdint.h>

typedef uint16_t wch;

/* Zeichenformat: Attribut je Zeichen = Index in eine globale Formattabelle.
 * Index 0 = Standard (nichts gesetzt, Groesse/Farbe aus der Vorlage). */
enum { A_BOLD = 1, A_ITALIC = 2, A_UNDER = 4, A_STRIKE = 8, A_SUB = 16, A_SUP = 32 };
typedef struct Fmt {
    uint8_t  flags;         /* A_* */
    uint8_t  size;          /* Punkt, 0 = aus der Formatvorlage */
    uint32_t color;         /* 0 = automatisch, sonst 0x01RRGGBB */
    uint8_t  face;          /* Schriftart (doc_face_name), 0 = aus der Formatvorlage */
    uint8_t  hilite;        /* Textmarker 1..HL_NUM-1 (Word-Farben), 0 = keiner */
    uint16_t link;          /* Hyperlink (doc_link_url), 0 = keiner */
    uint8_t  fx;            /* FX_* Schrifteffekte */
    uint8_t  rev, rau;      /* Aenderungsverfolgung: REV_INS/REV_DEL, Autor (doc_rev_author) */
} Fmt;
enum { REV_NONE, REV_INS, REV_DEL };
enum { FX_CAPS = 1, FX_SMALL = 2, FX_DUNDER = 4, FX_DSTRIKE = 8 };
#define LINK_COLOR 0x010563C1   /* Word-Formatvorlage "Hyperlink" */
#define LINK_MAX 1024
int         doc_link_id(const char *url);   /* 0 bei leerer Adresse oder voller Tabelle */
const char *doc_link_url(int id);           /* NULL fuer 0 */
/* Textmarkerfarben wie Word (w:highlight) */
enum { HL_NONE, HL_YELLOW, HL_GREEN, HL_CYAN, HL_MAGENTA, HL_BLUE, HL_RED, HL_DKBLUE, HL_DKCYAN,
       HL_DKGREEN, HL_DKMAGENTA, HL_DKRED, HL_DKYELLOW, HL_DKGRAY, HL_LTGRAY, HL_BLACK, HL_NUM };
extern const char *const hl_name[HL_NUM];   /* DOCX-Namen */
extern const uint32_t hl_rgb[HL_NUM];
/* Schriftnamen: einmal vergeben, gelten fuer alle Dokumente */
#define FACE_MAX 96
int         doc_face_id(const char *name);  /* 0 bei leerem Namen oder voller Tabelle */
const char *doc_face_name(int id);          /* NULL fuer 0 */
const Fmt *fmt_get(uint16_t id);
uint16_t   fmt_id(const Fmt *f);

/* Bilder: ein Zeichen U+E000+id im Text (wie Words "mit Text in Zeile").
 * Die Bilddaten (PNG/JPEG/GIF/BMP, unveraendert) liegen in einer globalen
 * Tabelle; w/h ist die Anzeigegroesse in Twips. */
#define IMG_MAX  256
#define IMG_CH(id) ((wch)(0xE000 + (id)))
#define IS_IMG(c)  ((c) >= 0xE000 && (c) < 0xE000 + IMG_MAX)
#define IMG_ID(c)  ((c) - 0xE000)
/* Fussnoten: Verweis = Zeichen U+E100+id im Text, der Text (UTF-8) steht in einer Tabelle */
#define FN_MAX   256
#define FN_CH(id) ((wch)(0xE100 + (id)))
#define IS_FN(c)  ((c) > 0xE100 && (c) < 0xE100 + FN_MAX)
#define FN_ID(c)  ((c) - 0xE100)
/* Endnoten: Text in derselben Tabelle, eigenes Verweiszeichen */
#define EN_CH(id) ((wch)(0xE400 + (id)))
#define IS_EN(c)  ((c) > 0xE400 && (c) < 0xE400 + FN_MAX)
#define EN_ID(c)  ((c) - 0xE400)
#define IS_NOTE(c) (IS_FN(c) || IS_EN(c))
#define NOTE_ID(c) (IS_EN(c) ? EN_ID(c) : FN_ID(c))
int         doc_fn_new(const char *utf8);       /* 0: Tabelle voll */
const char *doc_fn_text(int id);                /* "" wenn unbekannt */
void        doc_fn_set(int id, const char *utf8);
int         doc_fn_count(void);                 /* je angelegt (0: keine Fussnoten im Spiel) */
/* Kommentare: Ankerzeichen im Text, Text und Autor in einer Tabelle */
#define CM_MAX   256
#define CM_CH(id) ((wch)(0xE200 + (id)))
#define IS_CM(c)  ((c) > 0xE200 && (c) < 0xE200 + CM_MAX)
#define CM_ID(c)  ((c) - 0xE200)
int         doc_cm_new(const char *utf8, const char *author);  /* 0: Tabelle voll */
const char *doc_cm_text(int id);
const char *doc_cm_author(int id);
void        doc_cm_set(int id, const char *utf8);
int         doc_cm_count(void);
/* Textmarken: unsichtbares Zeichen an der Stelle, Name in einer Tabelle */
#define BM_MAX   512
#define BM_CH(id) ((wch)(0xE600 + (id)))
#define IS_BM(c)  ((c) > 0xE600 && (c) < 0xE600 + BM_MAX)
#define BM_ID(c)  ((c) - 0xE600)
#define IS_MARK(c) (IS_NOTE(c) || IS_CM(c) || IS_BM(c))     /* Verweis/Anker statt Text */
int         doc_bm_new(const char *name);       /* 0: Tabelle voll oder leerer Name */
const char *doc_bm_name(int id);                /* "" wenn unbekannt */
typedef struct Img {
    uint8_t *data;
    int32_t  len;
    char     ext[5];        /* "png", "jpeg", "gif", "bmp" */
    int32_t  w, h;          /* Twips */
} Img;
const char *img_kind(const uint8_t *d, int32_t len);       /* Endung aus den Magic-Bytes, NULL: unbekannt */
int        doc_img_add(uint8_t *data, int32_t len, int32_t w, int32_t h);  /* uebernimmt data; -1 bei Fehler */
Img       *doc_img(int id);                                  /* NULL, wenn frei */
void       doc_img_free_all(void);

/* Listen */
enum { LI_NONE, LI_BULLET, LI_NUMBER };
#define LI_LEVELS 9

/* Formatvorlagen (Namen wie in WordCraft) */
enum { ST_NORMAL, ST_NOSPACING, ST_TITLE, ST_HEAD1, ST_HEAD2, ST_HEAD3, ST_NUM };
#define ST_IS_HEAD(s) ((s) >= ST_HEAD1 && (s) <= ST_HEAD3)
/* Ausrichtung */
enum { AL_LEFT, AL_CENTER, AL_RIGHT, AL_JUSTIFY };

enum { BD_TOP = 1, BD_BOTTOM = 2, BD_LEFT = 4, BD_RIGHT = 8, BD_BOX = 15 };
typedef struct Para {
    wch      *t;
    uint16_t *a;
    int32_t  len, cap;
    uint8_t  style, align;
    uint8_t  list, level;   /* LI_*, Ebene 0..8 */
    /* Absatzformat in Twips (1/1440 Zoll, wie DOCX); -1 = aus der Vorlage */
    int16_t  lind, rind;    /* Einzug links/rechts */
    int16_t  find;          /* Erstzeile relativ zu lind (negativ = haengend) */
    int16_t  sb, sa;        /* Abstand vor/nach, -1 = Vorlage */
    uint8_t  lsp;           /* Zeilenabstand in %, 0 = einfach */
    uint8_t  pbb;           /* Seitenumbruch davor */
    uint8_t  keep;          /* KP_NEXT: mit naechstem zusammen, KP_LINES: Zeilen nicht trennen */
    uint8_t  toc;           /* Inhaltsverzeichnis: 1..3 Eintrag dieser Ebene, TOC_HEAD Ueberschrift */
    uint8_t  bdr;           /* Rahmenlinien BD_* (einfach, 1/2 pt) */
    uint32_t shd;           /* Schattierung 0x01RRGGBB, 0 = keine */
    /* Tabelle: der Absatz liegt in Zelle (row, col); tbl == 0: keine Tabelle.
       Zellen stehen zeilenweise hintereinander, eine Zelle = aufeinander folgende
       Absaetze mit gleichem (row, col). cx/cw: Lage der Zelle in Twips ab dem linken Rand */
    uint8_t  tbl, col;
    uint16_t row;
    int16_t  cx, cw;
    /* Umbruch-Cache, gehoert der Ansicht (view.c); nl == 0: neu setzen */
    int32_t  *ls;           /* Zeilenanfaenge, ls[nl] = len */
    int32_t  *ly;           /* Oberkante je Zeile (Dokument-y, mit Seiten) */
    int16_t  *lh, *la;      /* Hoehe und Grundlinie je Zeile */
    uint8_t  *lhy;          /* Zeile endet mit Trennstrich (automatische Trennung) */
    int32_t  nl, lcap;
    int32_t  lnum;          /* Zeilennummer (fortlaufend, ab 0) der ersten Zeile */
    int32_t  lnl;           /* Zeilen in ls beim letzten Setzen */
    int32_t  top;           /* = ly[0] */
    int32_t  num;           /* Listennummer (von der Ansicht berechnet) */
    int32_t  rtop;          /* Tabellenzeile: Oberkante und Hoehe (Ansicht) */
    int32_t  rh;
    /* Rechtschreibung (proof.c): Fehler als Paare Anfang/Ende; sph = Pruefsumme des Texts */
    int32_t  *sp, nsp, spcap;
    uint32_t sph;
} Para;

typedef struct Pos { int32_t p, o; } Pos;

typedef struct Frag {       /* Ausschnitt (Zwischenablage) */
    Para   **p;
    int32_t  n;
} Frag;

typedef struct Undo {
    int32_t  p0, n_old, n_new;
    Para   **old;           /* n_old Absaetze */
    Pos      c_before, c_after;
    int      kind;
} Undo;

/* Was hat sich zuletzt geaendert? (fuer inkrementelles Neuzeichnen)
 * Absaetze [p0, p0+n_new) sind neu/geaendert und ersetzen n_old alte.
 * inplace: genau ein Absatz, Objekt unveraendert, Text an pos um delta
 * Zeichen geaendert (delta = +1/-1). */
typedef struct Change {
    int32_t p0, n_old, n_new;
    int     inplace;
    int32_t pos, delta;
} Change;

enum { K_EDIT, K_TYPE, K_DEL };

#define UNDO_MAX 400

typedef struct Doc {
    Para   **p;
    int32_t  n, cap;
    Pos      caret, anchor;     /* anchor != caret: Auswahl */
    uint16_t pend;              /* Attribut fuer naechstes Zeichen */
    int      pend_valid;
    Undo    *undo[UNDO_MAX], *redo[UNDO_MAX];
    int      nundo, nredo;
    int      undo_break;        /* naechste Eingabe beginnt neuen Undo-Schritt */
    Change   chg;
    int      modified;
    int      enc;               /* Textkodierung beim Laden/Speichern */
    int      pagenum;           /* Seitenzahlen in der Fusszeile */
    char    *hf[2];             /* Kopf-/Fusszeile (UTF-8): "links\tMitte\trechts", NULL = keine */
    int      titlepg;           /* erste Seite anders: ohne Kopf-/Fusszeile und Seitenzahl */
    uint32_t pagecolor;         /* Seitenfarbe 0x01RRGGBB (nur Bildschirm, wie Word), 0 = weiss */
    int      pgborder;          /* Seitenrahmen: Kasten 24 pt vom Blattrand */
    int      lnnum;             /* Zeilennummern: LN_NONE, LN_CONT, LN_PAGE */
    int      pgfmt, pgstart;    /* Seitenzahlen: PF_*, erste Nummer (0 = 1) */
    char    *wmark;             /* Wasserzeichen (UTF-8), NULL = keins */
    int      wmdiag;            /* in der DOCX diagonal (wird hier waagerecht gezeigt) */
    int      autohyph;          /* automatische Silbentrennung (w:autoHyphenation) */
    int      track;             /* Aenderungen nachverfolgen (w:trackRevisions) */
    char    *prop[2];           /* Eigenschaften (UTF-8): PR_TITLE, PR_AUTHOR; NULL = keine */
    int32_t  pg_w, pg_h;        /* Seite in Twips (A4 hoch: 11906 x 16838) */
    int32_t  m_t, m_b, m_l, m_r;/* Raender in Twips */
} Doc;

enum { ENC_LATIN1, ENC_UTF8, ENC_AUTO = -1 };

/* Absatz */
Para *para_new(const wch *t, const uint16_t *a, int32_t n, int style);
Para *para_dup(const Para *p);
void  para_free(Para *p);

/* Dokument */
Doc  *doc_new(void);
void  doc_free(Doc *d);
int   pos_cmp(Pos a, Pos b);
int   doc_has_sel(Doc *d);
void  doc_sel(Doc *d, Pos *a, Pos *b);          /* geordnet */
void  doc_set_caret(Doc *d, Pos c, int extend);  /* extend: Auswahl erweitern */
void  doc_break_undo(Doc *d);
int32_t doc_words(Doc *d);

/* Bearbeiten (alle mit Undo, setzen d->chg) */
int   doc_type(Doc *d, wch c);
int   doc_backspace(Doc *d);
int   doc_delete(Doc *d);
int   doc_enter(Doc *d);                         /* leerer Listenpunkt: Liste beenden */
int   doc_delete_sel(Doc *d);
int   doc_insert_frag(Doc *d, const Frag *f);
int   doc_toggle_fx(Doc *d, uint8_t fx);         /* FX_* ebenso */
int   doc_toggle_attr(Doc *d, uint16_t flag);    /* Auswahl oder Tipp-Attribut */
int   doc_set_size(Doc *d, int pt);              /* 0 = Vorlage */
int   doc_set_face(Doc *d, int face);            /* 0 = Vorlage */
int   doc_style_pt(int style);                   /* Standardgroesse der Vorlage */
int   doc_style_sb(int style);                   /* Abstand vor/nach der Vorlage (Twips) */
int   doc_style_sa(int style);
int   doc_grow(Doc *d, int dir);                 /* naechste Groesse aus der Liste */
int   doc_set_color(Doc *d, uint32_t rgb);       /* 0 = automatisch */
int   doc_set_hilite(Doc *d, int hl);            /* HL_*, 0 = keiner */
int   doc_clear_format(Doc *d);                  /* Zeichen- und Absatzformat auf Standard */
enum { CASE_SENTENCE, CASE_LOWER, CASE_UPPER, CASE_WORDS, CASE_TOGGLE };
int   doc_change_case(Doc *d, int mode);         /* nur mit Auswahl */
uint16_t doc_attr_at_caret(Doc *d);
void  doc_set_hf(Doc *d, int which, const char *s);
enum { PR_TITLE, PR_AUTHOR };
enum { LN_NONE, LN_CONT, LN_PAGE };
enum { PF_DEC, PF_LROMAN, PF_UROMAN, PF_LALPHA, PF_UALPHA };
void  doc_page_str(const Doc *d, long n, char *out);   /* Seite n (ab 1, physisch) als Text, max. 16 Zeichen */
void  doc_set_prop(Doc *d, int which, const char *s);
void  doc_set_wmark(Doc *d, const char *s);                       /* ""/NULL = weg */            /* ""/NULL = weg */               /* 0 Kopf, 1 Fuss; ""/NULL = weg */
int   hf_col(const char *s, int col, char *out, int max);         /* Spalte 0..2 von s */
#define TOC_HEAD 9
/* Serienbrief: Empfaengerliste (CSV/TSV, erste Zeile Feldnamen), Briefe mit «Feld» */
#define MERGE_FIELDS 64
#define MERGE_ROWS   5000
#define MERGE_CELL   255
typedef struct MergeData { int nf, nr; char **f, **v; } MergeData;   /* v[rec * nf + feld], UTF-8 */
int   merge_parse(MergeData *m, const char *buf, int32_t len);      /* 0: keine Felder / Speicher */
void  merge_free(MergeData *m);
const char *merge_val(const MergeData *m, int rec, const char *field);  /* NULL: Feld unbekannt */
Doc  *doc_merge(const Doc *src, const MergeData *m);    /* je Datensatz eine Kopie, neue Seite */
int   doc_replace_paras(Doc *d, int32_t at, int32_t ndel, const Frag *f);   /* mit Undo */
void  doc_undo_squash(Doc *d);  /* letzten Schritt verwerfen (gleiche Absatzzahl wie der davor) */
int   doc_set_border(Doc *d, int bits, int mode);   /* BD_*; mode 1: umschalten */
int   doc_set_shading(Doc *d, uint32_t rgb);
int   doc_sort_paras(Doc *d, int desc);     /* markierte (sonst alle) Absaetze; ein Undo-Schritt */
int   doc_para_cmp(const Para *x, const Para *y);
int   doc_table_sort(Doc *d, int desc);
/* Aenderungsverfolgung */
#define REV_AUTH_MAX 64
int         doc_rev_author_id(const char *name);    /* 0 bei voller Tabelle */
const char *doc_rev_author(int id);
extern const char *doc_rev_user;            /* Autor neuer Aenderungen (UTF-8) */
int   doc_rev_resolve(Doc *d, int all, int accept); /* Auswahl/Stelle bzw. alles annehmen/ablehnen */
int   doc_rev_next(Doc *d, int dir);        /* Schreibmarke zur naechsten/vorigen Aenderung, markiert sie */
int   doc_rev_count(const Doc *d);
extern int doc_autocorr;                    /* AutoKorrektur an (Standard) */
int   doc_autocorrect(Doc *d, wch typed, int de);   /* nach doc_type: Anfuehrungszeichen, (c), ... */     /* Tabelle an der Schreibmarke nach Spalte 1 */
int   doc_toc_block(Doc *d, int32_t near, int32_t *t0, int32_t *t1);    /* Verzeichnis finden */
int   doc_set_link(Doc *d, const char *url);     /* Auswahl verlinken; NULL/"" = Link entfernen */
int   doc_link_range(Doc *d, Pos at, Pos *a, Pos *b);   /* Link um at: Grenzen, 0 = keiner */
int   doc_paint_format(Doc *d, uint16_t attr, const Para *src);    /* Format uebertragen */
int   doc_set_list(Doc *d, int type);            /* umschalten fuer die Auswahl */
int   doc_list_level(Doc *d, int delta);
int   doc_autolist(Doc *d);                      /* nach Leerzeichen aufrufen */
int   doc_set_style(Doc *d, int style);          /* Absaetze der Auswahl */
int   doc_set_align(Doc *d, int align);
/* Absatzeigenschaft fuer alle Absaetze der Auswahl setzen */
enum { PF_LIND, PF_RIND, PF_FIND, PF_SB, PF_SA, PF_LSP, PF_PBB, PF_KEEP };
enum { KP_NEXT = 1, KP_LINES = 2 };
int   doc_set_pf(Doc *d, int field, int value);
int   doc_indent(Doc *d, int delta_tw);
int   doc_set_indents(Doc *d, int l, int f, int r);  /* ein Schritt (Lineal) */          /* Liste: Ebene, sonst Einzug links */
int   doc_page_break(Doc *d);
/* Tabellen */
int   same_cell(const Para *a, const Para *b);  /* gleiche Zelle bzw. beide ausserhalb */
int   doc_table_bounds(Doc *d, int32_t p, int32_t *t0, int32_t *t1);  /* 0: keine Tabelle */
int   doc_insert_table(Doc *d, int rows, int cols);
enum { TB_ROW_ABOVE, TB_ROW_BELOW, TB_COL_LEFT, TB_COL_RIGHT, TB_DEL_ROW, TB_DEL_COL, TB_DEL_TABLE };
int   doc_table_op(Doc *d, int op);
int   doc_table_to_text(Doc *d);                /* Tabelle -> Absaetze mit Tabulatoren */
int   doc_text_to_table(Doc *d);                /* markierte Absaetze -> Tabelle */
int   doc_table_distribute(Doc *d);             /* Spalten gleich breit */
int   doc_next_cell(Doc *d, int dir);           /* Tab/Umschalt+Tab; letzte Zelle: neue Zeile */
/* Treffer ersetzen (ein Undo-Schritt), liefert die Anzahl */
int   doc_replace_matches(Doc *d, const Pos *m, int32_t n, int32_t qlen, const wch *r, int32_t rlen);                    /* Absatz teilen, neuer beginnt neue Seite */
void  para_copy_fmt(Para *dst, const Para *src); /* ohne Vorlage und Seitenumbruch */
int   doc_undo(Doc *d);
int   doc_redo(Doc *d);

/* Ausschnitte und Text */
Frag *frag_copy(Doc *d, Pos a, Pos b);
Frag *frag_from_bytes(const uint8_t *s, int32_t len, int enc, int *enc_out);
uint8_t *frag_to_bytes(const Frag *f, int enc, int32_t *len);
void  frag_free(Frag *f);
/* ganzes Dokument ersetzen (Laden) bzw. als Ausschnitt */
void  doc_replace_all(Doc *d, Frag *f);         /* uebernimmt f->p */
Frag *doc_all(Doc *d);

int doc_insert_image(Doc *d, int id);     /* Bild an der Schreibmarke */
#endif
