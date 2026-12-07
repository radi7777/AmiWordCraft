/*
 * xml.c - minimaler XML-Pull-Parser: Start-/End-Tags, Text, Entities.
 * Kommentare, Verarbeitungsanweisungen und DOCTYPE werden uebersprungen,
 * CDATA wird als Text geliefert. Namen bleiben 0-terminiert im Puffer.
 */
#include <string.h>
#include <stdlib.h>
#include "xml.h"

void xml_init(Xml *x, char *buf, int32_t len)
{
    x->p = buf;
    x->e = buf + len;
    x->pend_end = 0;
    if (len >= 3 && (uint8_t)buf[0] == 0xEF && (uint8_t)buf[1] == 0xBB && (uint8_t)buf[2] == 0xBF)
        x->p += 3;
}

static void put_utf8(char **o, uint32_t c)
{
    char *p = *o;
    if (c < 0x80) *p++ = c;
    else if (c < 0x800) { *p++ = 0xC0 | (c >> 6); *p++ = 0x80 | (c & 63); }
    else if (c < 0x10000) { *p++ = 0xE0 | (c >> 12); *p++ = 0x80 | ((c >> 6) & 63); *p++ = 0x80 | (c & 63); }
    else { *p++ = 0xF0 | (c >> 18); *p++ = 0x80 | ((c >> 12) & 63); *p++ = 0x80 | ((c >> 6) & 63); *p++ = 0x80 | (c & 63); }
    *o = p;
}

/* Entities in [s, e) nach o dekodieren (o <= s erlaubt); liefert Ende */
static char *decode(char *o, const char *s, const char *e)
{
    while (s < e) {
        if (*s == '&') {
            const char *q = s + 1;
            while (q < e && *q != ';' && q - s < 12) q++;
            if (q < e && *q == ';') {
                int n = q - s - 1;
                const char *nm = s + 1;
                uint32_t c = 0;
                if (n == 3 && !memcmp(nm, "amp", 3)) c = '&';
                else if (n == 2 && !memcmp(nm, "lt", 2)) c = '<';
                else if (n == 2 && !memcmp(nm, "gt", 2)) c = '>';
                else if (n == 4 && !memcmp(nm, "quot", 4)) c = '"';
                else if (n == 4 && !memcmp(nm, "apos", 4)) c = '\'';
                else if (n > 1 && nm[0] == '#') {
                    const char *d = nm + 1;
                    if (*d == 'x' || *d == 'X')
                        c = strtoul(d + 1, NULL, 16);
                    else
                        c = strtoul(d, NULL, 10);
                    if (c > 0x10FFFF) c = '?';
                }
                if (c) {
                    put_utf8(&o, c);
                    s = q + 1;
                    continue;
                }
            }
        }
        *o++ = *s++;
    }
    return o;
}

int xml_next(Xml *x, XTok *t)
{
    char *p;
    memset(t, 0, sizeof(*t));
    if (x->pend_end) {
        x->pend_end = 0;
        t->type = X_END;
        t->name = x->pend_name;
        return X_END;
    }
again:
    p = x->p;
    if (p >= x->e)
        return t->type = X_EOF;
    if (*p != '<') {
        char *s = p, *o;
        while (p < x->e && *p != '<') p++;
        o = decode(s, s, p);
        x->p = p;
        t->type = X_TEXT;
        t->text = s;
        t->tlen = o - s;
        return X_TEXT;
    }
    if (p + 4 <= x->e && !memcmp(p, "<!--", 4)) {
        char *q = p + 4;
        while (q + 3 <= x->e && memcmp(q, "-->", 3)) q++;
        x->p = q + 3 <= x->e ? q + 3 : x->e;
        goto again;
    }
    if (p + 9 <= x->e && !memcmp(p, "<![CDATA[", 9)) {
        char *s = p + 9, *q = s;
        while (q + 3 <= x->e && memcmp(q, "]]>", 3)) q++;
        x->p = q + 3 <= x->e ? q + 3 : x->e;
        t->type = X_TEXT;
        t->text = s;
        t->tlen = q - s;
        return X_TEXT;
    }
    if (p + 1 < x->e && (p[1] == '?' || p[1] == '!')) {
        while (p < x->e && *p != '>') p++;
        x->p = p < x->e ? p + 1 : x->e;
        goto again;
    }
    if (p + 1 < x->e && p[1] == '/') {
        char *n = p + 2;
        p = n;
        while (p < x->e && *p != '>' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
        if (p < x->e && *p != '>') { *p++ = 0; while (p < x->e && *p != '>') p++; }
        else if (p < x->e) *p = 0;
        x->p = p < x->e ? p + 1 : x->e;
        t->type = X_END;
        t->name = n;
        return X_END;
    }
    {
        char *n = p + 1, *q;
        char quote = 0;
        p = n;
        while (p < x->e && *p != '>' && *p != '/' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
        q = p;
        while (q < x->e && (quote || (*q != '>'))) {
            if (quote) { if (*q == quote) quote = 0; }
            else if (*q == '"' || *q == '\'') quote = *q;
            q++;
        }
        if (q >= x->e)
            return t->type = X_EOF;
        t->empty = q > n && q[-1] == '/';
        t->attrs = p;
        if (t->empty) q[-1] = 0;
        *q = 0;
        if (p < q && *p != 0) {
            if (*p == '/') *p = 0;
            else { *p = 0; t->attrs = p + 1; }
        } else
            t->attrs = q;
        x->p = q + 1;
        t->type = X_START;
        t->name = n;
        if (t->empty) {
            x->pend_end = 1;
            x->pend_name = n;
        }
        return X_START;
    }
}

const char *xml_attr(const XTok *t, const char *name)
{
    static char ring[4][256];
    static int ri;
    const char *p = t->attrs;
    int nl = strlen(name);
    if (!p)
        return NULL;
    while (*p) {
        const char *a, *v, *ve;
        char q;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        a = p;
        while (*p && *p != '=' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
        if (p == a)
            break;
        {
            const char *an = a;
            int al = p - a;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p != '=')
                continue;
            p++;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            q = *p;
            if (q != '"' && q != '\'')
                break;
            v = ++p;
            while (*p && *p != q) p++;
            ve = p;
            if (*p) p++;
            if (al == nl && !memcmp(an, name, nl)) {
                char *o = ring[ri = (ri + 1) & 3], *oe;
                if (ve - v > 250) ve = v + 250;
                oe = decode(o, v, ve);
                *oe = 0;
                return o;
            }
        }
    }
    return NULL;
}

int xml_is(const char *qname, const char *pfx, const char *local)
{
    int pl = pfx ? strlen(pfx) : 0;
    if (pl) {
        if (strncmp(qname, pfx, pl) || qname[pl] != ':')
            return 0;
        qname += pl + 1;
    } else if (strchr(qname, ':'))
        return 0;
    return !strcmp(qname, local);
}

void xml_skip(Xml *x, const XTok *start)
{
    XTok t;
    int depth = 1;
    (void)start;
    while (depth > 0 && xml_next(x, &t) != X_EOF) {
        if (t.type == X_START) depth++;
        else if (t.type == X_END) depth--;
    }
}
