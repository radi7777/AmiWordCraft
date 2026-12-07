/* xml.h - kleiner Pull-Parser fuer XML im Speicher (aendert den Puffer) */
#ifndef XML_H
#define XML_H
#include <stdint.h>

enum { X_EOF, X_START, X_END, X_TEXT };
typedef struct XTok {
    int   type;
    char *name;             /* X_START/X_END, mit Praefix ("w:p") */
    char *attrs;            /* X_START: roher Attributtext */
    int   empty;            /* X_START "<a/>": danach folgt ein X_END */
    char *text;             /* X_TEXT: dekodiert, nicht 0-terminiert */
    int32_t tlen;
} XTok;
typedef struct Xml { char *p, *e; int pend_end; char *pend_name; } Xml;

void xml_init(Xml *x, char *buf, int32_t len);
int  xml_next(Xml *x, XTok *t);
/* Attributwert (dekodiert, statischer Ringpuffer) oder NULL */
const char *xml_attr(const XTok *t, const char *name);
/* lokaler Name mit Praefix pfx vergleichen: xml_is(t->name, "w", "p") */
int  xml_is(const char *qname, const char *pfx, const char *local);
/* Element samt Inhalt ueberspringen (nach seinem X_START) */
void xml_skip(Xml *x, const XTok *start);
#endif
