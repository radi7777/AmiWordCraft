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

/* Zeichenattribute: Bits 0-3 Format, Bits 8-15 Farbe (0 = automatisch) */
enum { A_BOLD = 1, A_ITALIC = 2, A_UNDER = 4, A_STRIKE = 8 };

/* Formatvorlagen (Namen wie in WordCraft) */
enum { ST_NORMAL, ST_NOSPACING, ST_TITLE, ST_HEAD1, ST_HEAD2, ST_NUM };
/* Ausrichtung */
enum { AL_LEFT, AL_CENTER, AL_RIGHT, AL_JUSTIFY };

typedef struct Para {
    wch      *t;
    uint16_t *a;
    int32_t  len, cap;
    uint8_t  style, align;
    /* Umbruch-Cache, gehoert der Ansicht (view.c); nl == 0: neu setzen */
    int32_t  *ls;           /* Zeilenanfaenge, ls[nl] = len */
    int32_t  nl, lcap;
    int32_t  lnl;           /* Zeilen in ls beim letzten Setzen */
    int32_t  top;           /* Dokument-y der ersten Zeile */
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
int   doc_enter(Doc *d);
int   doc_delete_sel(Doc *d);
int   doc_insert_frag(Doc *d, const Frag *f);
int   doc_toggle_attr(Doc *d, uint16_t flag);    /* Auswahl oder Tipp-Attribut */
uint16_t doc_attr_at_caret(Doc *d);
int   doc_set_style(Doc *d, int style);          /* Absaetze der Auswahl */
int   doc_set_align(Doc *d, int align);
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

#endif
