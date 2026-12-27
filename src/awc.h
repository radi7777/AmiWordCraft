/*
 * awc.h - AmiWordCraft, gemeinsame Definitionen
 *
 * Zwei Builds aus einem Quellbaum:
 *   AmiWordCraft     68040 + FPU (PiStorm/Emu68), RTG
 *   AmiWordCraft030  68020/030 ohne FPU, ECS 4 Farben oder RTG
 * Layout und Zeichnen rechnen nur mit Ganzzahlen (1/64 Pixel).
 */
#ifndef AWC_H
#define AWC_H

#include <exec/types.h>

/* ---- Logische Farben ----
 * RTG bildet sie auf ARGB ab, ECS auf 4 Paletteneintraege:
 *   0 Hellgrau (Rahmen, Ribbon, Arbeitsflaeche)  1 Schwarz (Text)
 *   2 Weiss (Papier, Felder)                       3 Blau (Akzent) */
enum {
    C_CHROME,       /* Titel-, Tab- und Ribbonflaeche */
    C_CANVAS,       /* Flaeche hinter der Seite */
    C_PAPER,        /* Seite */
    C_TEXT,         /* Dokumenttext */
    C_UITEXT,       /* Beschriftungen */
    C_UIDIM,        /* Gruppennamen, Statusleiste */
    C_ACCENT,       /* aktiver Tab, Hervorhebung */
    C_HEADING,      /* Ueberschriften */
    C_FIELD,        /* Eingabefelder, Galerie */
    C_SEP,          /* senkrechte Trenner */
    C_SHADOW,       /* Seitenschatten (nur RTG sichtbar) */
    C_STATUS,       /* Statusleiste */
    C_SELBG,        /* Auswahl Hintergrund */
    C_SELTEXT,      /* Auswahl Text */
    C_BTNON,        /* aktiver Knopf */
    C_THUMB,        /* Rollbalken */
    C_SIDE,         /* Backstage: Leiste */
    C_SIDEHOT,      /* Backstage: gewaehlter Eintrag */
    C_SIDEDIM,      /* Backstage: gesperrter Eintrag */
    C_NUM
};

/* Direkte Farbe statt logischer: GFX_RGB(0xRRGGBB) */
#define GFX_RGB(rgb) ((LONG)(0x01000000 | (rgb)))

#define GFX_ECS 0
#define GFX_RTG 1
/* farbig zeichnen? RTG immer, Chipsatz ab 8 Farben (gfx_planes: Bitplanes des Chipsatz-Bildschirms) */
#define GFX_RICH (gfx_mode == GFX_RTG || gfx_planes > 2)
#define GFX_WB  2          /* nur als Wunsch fuer gfx_open: Fenster auf der RTG-Workbench */

extern LONG SW, SH;         /* Bildschirmgroesse */
extern LONG gfx_mode;       /* GFX_ECS / GFX_RTG */
extern struct Window *win;

/* gfx.c */
BOOL gfx_open(LONG want, ULONG modeid);  /* want: -1 automatisch, sonst GFX_ECS/GFX_RTG */
extern LONG gfx_planes;     /* ECS/AGA: gewuenschte (vor gfx_open) bzw. geoeffnete Bitplanes, 2..8 */
LONG gfx_max_planes(void);  /* so viele kann der offene Modus */
extern ULONG gfx_modeid;    /* geoeffneter Bildschirmmodus */
BOOL  gfx_mode_ok(ULONG id);
ULONG gfx_choose_mode(ULONG initial, const char *title, const char *ok, const char *cancel);
void gfx_close(void);
extern BOOL gfx_inwin;      /* Fenster auf der Workbench statt eigener Bildschirm */
extern char gfx_wb_err[160];   /* Grund, wenn das Workbench-Fenster nicht aufging */
BOOL gfx_wb_ok(void);       /* RTG-Workbench vorhanden? */
struct IntuiMessage;
/* kbd.c */
struct Menu;
void kbd_open(void);
void kbd_close(void);
void kbd_fix(struct IntuiMessage *m);   /* griechische Belegung: Code -> Unicode */
UWORD kbd_menu(const struct IntuiMessage *m, struct Menu *mn);

void gfx_msg(struct IntuiMessage *m);   /* Mauskoordinaten auf den Innenbereich */
BOOL gfx_resized(void);     /* Fenstergroesse geaendert: TRUE = neu zeichnen */
void gfx_title(const char *s);
void gfx_clip(LONG x0, LONG y0, LONG x1, LONG y1);
void gfx_noclip(void);
void gfx_fill(LONG x, LONG y, LONG w, LONG h, LONG col);
void gfx_flush(LONG x, LONG y, LONG w, LONG h);
void gfx_press(LONG x, LONG y, LONG w, LONG h);        /* gedrueckt zeigen; gfx_flush nimmt es zurueck */
void gfx_target(ULONG *buf, LONG w, LONG h);
extern BOOL gfx_hicontrast, gfx_dark;
void gfx_darkmode(BOOL on);   /* RTG: dunkle Oberflaeche, Seite bleibt weiss */
void gfx_contrast(BOOL on);  /* RTG: dunklere Grautoene fuer Ribbon, Hintergrund, Linien */    /* Drucken: in ARGB-Puffer zeichnen, NULL = Bildschirm */
/* Rechteck um dy Zeilen verschieben (Puffer + Bildschirm, Blitter) */
void gfx_scroll(LONG x, LONG y, LONG w, LONG h, LONG dy);
const char *gfx_name(void);

/* Zeitmessung in Mikrosekunden (timer.device EClock) */
BOOL  tmr_open(void);
void  tmr_close(void);
ULONG tmr_us(void);

/* font.c */
typedef struct Glyph {
    WORD  w, h;             /* Bitmapgroesse */
    WORD  xoff, yoff;       /* Versatz zur Grundlinie */
    LONG  adv;              /* Vorschub in 1/64 Pixel */
    UBYTE *cov;             /* RTG: Deckung 0..255, w*h */
    ULONG *m_full;          /* ECS: Masken je Zeile (h+1), MSB = links */
    ULONG *m_mid;           /*      Halbton (Kantenglaettung, Deflicker) */
    ULONG *m_mono;          /*      einfarbig, wenn kein Halbton passt */
    UWORD src;              /* gerastertes Zeichen (Ersatz fuer fehlende) */
    UBYTE ras;              /* Bild schon gerastert? Sonst nur Vorschub (Messen) */
} Glyph;
#define GLYPH_NS(g) (((g)->w + 31) >> 5)    /* ECS: Streifen zu 32 Pixeln je Maske */

typedef struct Font {
    UBYTE *data;
    LONG  len;              /* Groesse der Fontdatei (PDF bettet sie ein) */
    void  *info;            /* stbtt_fontinfo */
    LONG  px;               /* Pixelgroesse (em) */
    LONG  ascent, descent, lineh;   /* Pixel */
    LONG  scale16;          /* Skalierung * 65536 */
    Glyph **pg[256];        /* Unicode-BMP: 256 Seiten zu 256 Glyphen */
    BOOL  fakebold;         /* Fett nachbilden (doppelt zeichnen) */
    char  path[128];
    BOOL  dirty;            /* neue Glyphen, Cache-Datei schreiben */
    LONG  mode;             /* GFX_RTG/GFX_ECS beim Laden (Format der Glyphen) */
} Font;

Font  *font_load(const char *path, LONG px);
void   font_flush(Font *f);          /* Cache leeren und von Disk neu laden */
void   font_free(Font *f);
Glyph *font_glyph(Font *f, UWORD c);
/* ein Zeichen an x64 (1/64 px), Grundlinie y; gibt Vorschub zurueck.
   mid: Farbe fuer Halbton-Pixel (ECS) oder -1 */
LONG   font_char(Font *f, LONG x64, LONG y, UWORD c, LONG col, LONG mid);
/* UI-Text in UTF-8; y = Oberkante; gibt rechte Kante (px) zurueck */
LONG   font_text(Font *f, LONG x, LONG y, const char *s, LONG col, LONG mid);
LONG   font_textw(Font *f, const char *s);              /* Breite in px */
UWORD  utf8_next(const char **s);

/* gfx.c, von font.c benutzt */
void gfx_glyph(LONG x, LONG y, Glyph *g, LONG col, LONG mid);
/* Bild w*h aus ARGB-Pixeln (ECS: gerastert auf Schwarz/Grau/Weiss) */
void gfx_image(LONG x, LONG y, LONG w, LONG h, const ULONG *px);
ULONG gfx_rgb(LONG col);            /* logische oder direkte Farbe -> 0xRRGGBB */

#endif
