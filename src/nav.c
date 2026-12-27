/*
 * nav.c - Navigationsbereich links (Ansicht > Navigationsbereich, Ctrl+F):
 * Suchfeld "Dokument durchsuchen", darunter die Gliederung aus den
 * Ueberschriften oder die Suchergebnisse. Klick springt an die Stelle.
 */
#include <exec/types.h>
#include <intuition/intuition.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "awc.h"
#include "doc.h"
#include "view.h"
#include "ui.h"

#define QMAX 40
#define RMAX 2000
static wch q[QMAX + 1], rq[QMAX + 1];   /* Suchen nach / Ersetzen durch */
static LONG qn, rqn;
static LONG focus;                      /* 0 keins, 1 Suchfeld, 2 Ersetzenfeld */
static BOOL rmode, mcase, whole;        /* Ersetzen sichtbar, Gross/klein, ganze Woerter */
static LONG nrep = -1;                  /* zuletzt ersetzt (Anzeige) */
static LONG rfx, rfy;                   /* Ersetzenfeld (Breite/Hoehe wie Suchfeld) */
static LONG b1x, b1w, b2x, b2w, b2y, by, bh;   /* Knoepfe Ersetzen / Alle ersetzen */
static LONG cy1, cy2, ch;               /* Optionszeilen */
static Pos res[RMAX];
static LONG nres, cur = -1;             /* aktuelles Ergebnis */
static ULONG sig;                       /* Gliederung/Ergebnisse zuletzt gezeichnet */
static LONG fx, fy, fw, fh;             /* Suchfeld */
static LONG ly0, rowh;                  /* Liste: erste Zeile, Zeilenhoehe */
static LONG rowp[64], nrow, top_row;    /* Absatz bzw. Ergebnis je Zeile */

static wch low(wch c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7))
        return c + 32;
    return c;
}

static BOOL isw(wch c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= 0xC0 && c != 0xD7 && c != 0xF7 && c < 0x2000);
}

static BOOL is_head(const Para *p) { return ST_IS_HEAD(p->style); }

/* wch -> UTF-8, hoechstens n Zeichen ab s */
static void utf8(char *o, LONG omax, const wch *s, LONG n)
{
    LONG k = 0, i;
    for (i = 0; i < n && k < omax - 4; i++) {
        wch c = s[i];
        if (c == 9) c = ' ';
        if (c < 0x80)
            o[k++] = c;
        else if (c < 0x800) {
            o[k++] = 0xC0 | (c >> 6);
            o[k++] = 0x80 | (c & 63);
        } else {
            o[k++] = 0xE0 | (c >> 12);
            o[k++] = 0x80 | ((c >> 6) & 63);
            o[k++] = 0x80 | (c & 63);
        }
    }
    o[k] = 0;
}

/* Text auf Breite w kuerzen ("...") */
static void fit(Font *f, char *s, LONG w)
{
    LONG n = strlen(s);
    if (font_textw(f, s) <= w)
        return;
    while (n > 0) {
        do n--; while (n > 0 && (s[n] & 0xC0) == 0x80);
        strcpy(s + n, "...");
        if (font_textw(f, s) <= w)
            return;
    }
}

/* Treffer zaehlen; buf (falls gegeben) bekommt die ersten max */
static LONG find_all(Pos *buf, LONG max)
{
    LONG i, j, k, n = 0;
    if (!qn)
        return 0;
    for (i = 0; i < D->n && (!buf || n < max); i++) {
        Para *p = D->p[i];
        for (j = 0; j + qn <= p->len && (!buf || n < max); j++) {
            if (mcase)
                for (k = 0; k < qn && p->t[j + k] == q[k]; k++)
                    ;
            else
                for (k = 0; k < qn && low(p->t[j + k]) == low(q[k]); k++)
                    ;
            if (k == qn && whole && ((j > 0 && isw(p->t[j - 1])) || (j + qn < p->len && isw(p->t[j + qn]))))
                k = 0;
            if (k == qn) {
                if (buf) {
                    buf[n].p = i;
                    buf[n].o = j;
                }
                n++;
                j += qn - 1;
            }
        }
    }
    return n;
}

static void search(void)
{
    cur = -1;
    nres = find_all(res, RMAX);
}

/* aktuelle Ueberschrift: letzte vor dem Cursor */
static LONG cur_head(void)
{
    LONG i;
    for (i = D->caret.p; i >= 0; i--)
        if (i < D->n && is_head(D->p[i]))
            return i;
    return -1;
}

static ULONG state_sig(void)
{
    ULONG h = 5381 + qn * 7 + focus + cur * 131 + rqn * 977 + rmode * 3 + mcase * 5 + whole * 11 + nrep * 13;
    LONG i, j;
    if (qn)
        return h ^ (nres << 16);
    for (i = 0; i < D->n; i++)
        if (is_head(D->p[i])) {
            Para *p = D->p[i];
            h = h * 33 + i + p->style;
            for (j = 0; j < p->len && j < 30; j++)
                h = h * 33 + p->t[j];
        }
    return h * 33 + cur_head();
}

void nav_draw(void)
{
    BOOL ecs = gfx_mode == GFX_ECS;
    LONG u = fui->lineh, pad = ecs ? 8 : 14, x = pad, y = vtop + (ecs ? 6 : 12), w = navw - 2 * pad, i;
    char buf[200];
    if (!navw)
        return;
    sig = state_sig();
    gfx_noclip();
    gfx_fill(0, vtop, navw, vbot - vtop, C_CHROME);
    gfx_fill(navw - 1, vtop, 1, vbot - vtop, C_UIDIM);
    font_text(fuib, x, y, T("Navigation"), C_UITEXT, C_CHROME);
    y += u + (ecs ? 6 : 10);
    /* Suchfeld */
    fx = x; fy = y; fw = w; fh = u + (ecs ? 4 : 8);
    gfx_fill(fx, fy, fw, fh, focus == 1 ? C_ACCENT : C_UIDIM);
    gfx_fill(fx + 1, fy + 1, fw - 2, fh - 2, C_FIELD);
    if (qn) {
        utf8(buf, sizeof(buf), q, qn);
        font_text(fui, fx + 5, fy + (fh - u) / 2, buf, C_UITEXT, C_FIELD);
    } else if (focus != 1)
        font_text(fui, fx + 5, fy + (fh - u) / 2, T("Search document"), C_UIDIM, C_FIELD);
    if (focus == 1)
        gfx_fill(fx + 5 + (qn ? font_textw(fui, buf) : 0) + 1, fy + 3, 1, fh - 6, C_UITEXT);
    y += fh + (ecs ? 8 : 14);
    if (rmode) {
        LONG g = ecs ? 6 : 10, bw;
        /* Ersetzen durch */
        rfx = x; rfy = y;
        gfx_fill(rfx, rfy, fw, fh, focus == 2 ? C_ACCENT : C_UIDIM);
        gfx_fill(rfx + 1, rfy + 1, fw - 2, fh - 2, C_FIELD);
        if (rqn) {
            utf8(buf, sizeof(buf), rq, rqn);
            font_text(fui, rfx + 5, rfy + (fh - u) / 2, buf, C_UITEXT, C_FIELD);
        } else if (focus != 2)
            font_text(fui, rfx + 5, rfy + (fh - u) / 2, T("Replace with:"), C_UIDIM, C_FIELD);
        if (focus == 2)
            gfx_fill(rfx + 5 + (rqn ? font_textw(fui, buf) : 0) + 1, rfy + 3, 1, fh - 6, C_UITEXT);
        y += fh + g;
        /* Knoepfe nebeneinander, sonst untereinander */
        bh = u + (ecs ? 6 : 10);
        b1w = font_textw(fui, T("Replace")) + (ecs ? 14 : 24);
        b2w = font_textw(fui, T("Replace All")) + (ecs ? 14 : 24);
        b1x = x;
        by = y;
        if (b1w + b2w + g <= w) { b2x = x + b1w + g; b2y = y; }
        else { b2x = x; b2y = y + bh + g; }
        for (bw = 0; bw < 2; bw++) {
            LONG xx = bw ? b2x : b1x, yy = bw ? b2y : by, ww = bw ? b2w : b1w;
            const char *t = bw ? T("Replace All") : T("Replace");
            gfx_fill(xx, yy, ww, bh, C_UIDIM);
            gfx_fill(xx + 1, yy + 1, ww - 2, bh - 2, C_FIELD);
            font_text(fui, xx + (ww - font_textw(fui, t)) / 2, yy + (bh - u) / 2, t, C_UITEXT, C_FIELD);
        }
        y = b2y + bh + g;
        /* Optionen */
        ch = u + 4;
        for (bw = 0; bw < 2; bw++) {
            LONG bx = ecs ? 9 : 12;
            BOOL on = bw ? whole : mcase;
            if (bw) cy2 = y; else cy1 = y;
            gfx_fill(x, y + (ch - bx) / 2, bx, bx, C_UIDIM);
            gfx_fill(x + 1, y + (ch - bx) / 2 + 1, bx - 2, bx - 2, on ? C_ACCENT : C_FIELD);
            strcpy(buf, bw ? T(N_("Whole words")) : T(N_("Match case")));
            fit(fui, buf, w - bx - 6);
            font_text(fui, x + bx + 6, y + 2, buf, C_UITEXT, C_CHROME);
            y += ch + 2;
        }
        y += ecs ? 4 : 8;
    }
    rowh = u + (ecs ? 4 : 8);
    nrow = 0;
    if (qn) {
        /* Ergebnisse */
        if (nrep >= 0) {
            char tmp[80];
            strcpy(tmp, T("{count} replaced"));
            {
                char *ph = strstr(tmp, "{count}");
                if (ph) {
                    char rest[80];
                    strcpy(rest, ph + 7);
                    sprintf(ph, "%ld", (long)nrep);
                    strcat(tmp, rest);
                }
            }
            strcpy(buf, tmp);
        } else if (nres) {
            sprintf(buf, "%s: %ld%s", T("Results"), (long)nres, nres == RMAX ? "+" : "");
        } else
            strcpy(buf, T("No results"));
        font_text(fui, x, y, buf, C_UIDIM, C_CHROME);
        y += u + (ecs ? 6 : 10);
        ly0 = y;
        if (cur >= 0 && cur - top_row >= (vbot - ly0) / rowh)
            top_row = cur - (vbot - ly0) / rowh + 1;
        if (cur >= 0 && cur < top_row)
            top_row = cur;
        for (i = top_row; i < nres && y + rowh <= vbot && nrow < 64; i++) {
            Para *p = D->p[res[i].p < D->n ? res[i].p : 0];
            LONG o = res[i].o, a = o > 12 ? o - 12 : 0, xx = x + 4;
            char pre[80], mid[80], post[120];
            if (o + qn > p->len)
                continue;
            if (a > 0)
                while (a < o && p->t[a - 1] != ' ' && o - a > 4) a++;
            utf8(pre, sizeof(pre), p->t + a, o - a);
            utf8(mid, sizeof(mid), p->t + o, qn);
            utf8(post, sizeof(post), p->t + o + qn, p->len - o - qn < 40 ? p->len - o - qn : 40);
            if (i == cur)
                gfx_fill(x, y - 2, w, rowh, C_SELBG);
            if (a > 0)
                xx = font_text(fui, xx, y + 2, "...", i == cur ? C_SELTEXT : C_UIDIM, i == cur ? C_SELBG : C_CHROME);
            xx = font_text(fui, xx, y + 2, pre, i == cur ? C_SELTEXT : C_UITEXT, i == cur ? C_SELBG : C_CHROME);
            xx = font_text(fuib, xx, y + 2, mid, i == cur ? C_SELTEXT : C_UITEXT, i == cur ? C_SELBG : C_CHROME);
            fit(fui, post, x + w - xx - 2);
            font_text(fui, xx, y + 2, post, i == cur ? C_SELTEXT : C_UITEXT, i == cur ? C_SELBG : C_CHROME);
            rowp[nrow++] = i;
            y += rowh;
        }
    } else {
        /* Gliederung */
        LONG ch = cur_head(), any = 0;
        ly0 = y;
        for (i = 0; i < D->n && y + rowh <= vbot && nrow < 64; i++) {
            Para *p = D->p[i];
            LONG ind;
            Font *f;
            if (!is_head(p))
                continue;
            any = 1;
            ind = (p->style - ST_HEAD1) * (ecs ? 12 : 20);
            f = p->style == ST_HEAD1 ? fuib : fui;
            utf8(buf, sizeof(buf), p->t, p->len < 80 ? p->len : 80);
            fit(f, buf, w - ind - 10);
            if (i == ch) {
                gfx_fill(x, y - 2, w, rowh, C_SELBG);
                gfx_fill(x, y - 2, ecs ? 2 : 3, rowh, C_ACCENT);
            }
            font_text(f, x + 6 + ind, y + 2, buf, i == ch ? C_SELTEXT : C_UITEXT, i == ch ? C_SELBG : C_CHROME);
            rowp[nrow++] = i;
            y += rowh;
        }
        if (!any) {
            /* Hinweis wie upstream, umgebrochen */
            const char *s = T("Create an interactive outline of your document.\n\nIt's a great way to keep track of where you are or quickly move your content around.\n\nTo get started, go to the Home tab and apply Heading styles to the headings in your document.");
            char line[200];
            LONG n = 0;
            while (*s && y + u <= vbot) {
                const char *wd = s;
                LONG wl;
                if (*s == '\n') {
                    if (n) { font_text(fui, x, y, line, C_UIDIM, C_CHROME); y += u + 2; n = 0; }
                    y += u / 3;
                    while (*s == '\n') s++;
                    continue;
                }
                while (*s && *s != ' ' && *s != '\n')
                    s++;
                wl = s - wd;
                if (n + wl + 1 >= (LONG)sizeof(line))
                    break;
                line[n] = 0;
                {
                    char tmp[200];
                    strcpy(tmp, line);
                    if (n) strcat(tmp, " ");
                    strncat(tmp, wd, wl);
                    if (n && font_textw(fui, tmp) > w) {
                        font_text(fui, x, y, line, C_UIDIM, C_CHROME);
                        y += u + 2;
                        memcpy(line, wd, wl);
                        n = wl;
                    } else {
                        strcpy(line, tmp);
                        n = strlen(line);
                    }
                    line[n] = 0;
                }
                if (*s == ' ')
                    s++;
            }
            if (n && y + u <= vbot)
                font_text(fui, x, y, line, C_UIDIM, C_CHROME);
        }
    }
    gfx_flush(0, vtop, navw, vbot - vtop);
}

/* nach jeder Aenderung/Cursorbewegung: nur neu zeichnen, wenn noetig */
void nav_update(void)
{
    if (navw && state_sig() != sig)
        nav_draw();
}

static void go(Pos a, Pos b, BOOL to_top)
{
    if (a.p >= D->n || b.o > D->p[b.p]->len)
        return;
    ui_set_sel(a, b);
    if (to_top)
        view_scroll_to(D->p[a.p]->top > 2 * fui->lineh ? D->p[a.p]->top - 2 * fui->lineh : 0);
    view_ensure_caret();
    view_flush();
}

static void select_res(LONG i)
{
    Pos a, b;
    if (i < 0 || i >= nres)
        return;
    cur = i;
    a = res[i];
    b = a;
    b.o += qn;
    go(a, b, FALSE);
    nav_draw();
}

void nav_show(BOOL on)
{
    BOOL ecs = gfx_mode == GFX_ECS;
    navw = on ? (ecs ? 168 : SH >= 1000 ? 300 : 240) : 0;
    if (!on) {
        focus = 0;
        rmode = FALSE;
    }
    ui_draw_all();
}

/* Ctrl+F / Suchen: Bereich oeffnen, Suchfeld aktiv */
void nav_find(void)
{
    focus = 1;
    if (!navw)
        nav_show(TRUE);
    else
        nav_draw();
}

/* F3: naechster Treffer ab der Schreibmarke, ohne Suchbegriff das Suchfeld */
void nav_next(void)
{
    LONG i;
    if (!qn) {
        nav_find();
        return;
    }
    search();
    for (i = 0; i < nres; i++)
        if (pos_cmp(res[i], D->caret) >= 0)
            break;
    if (nres)
        select_res(i < nres ? i : 0);
    else
        nav_draw();
}

/* Ctrl+H / Ersetzen: wie Suchen, mit Ersetzenfeld */
void nav_replace(void)
{
    rmode = TRUE;
    focus = qn ? 2 : 1;
    if (!navw)
        nav_show(TRUE);
    else
        nav_draw();
}

/* Ersetzen: aktuellen Treffer (wenn markiert) ersetzen, dann zum naechsten */
static void do_replace(BOOL all)
{
    Pos oc = D->caret, oa = D->anchor, a, b;
    LONG i, n;
    if (!qn)
        return;
    search();
    nrep = -1;
    if (all) {
        /* alle Treffer, auch ueber RMAX hinaus, in einem Rueckgaengig-Schritt */
        LONG tot = nres < RMAX ? nres : find_all(NULL, 0);
        Pos *all_m = tot > RMAX ? malloc(tot * sizeof(Pos)) : NULL;
        if (all_m)
            find_all(all_m, tot);
        n = !nres ? 0 : all_m ? doc_replace_matches(D, all_m, tot, qn, rq, rqn)
                              : doc_replace_matches(D, res, nres, qn, rq, rqn);
        free(all_m);
        if (n)
            ui_after_edit(oc, oa, TRUE);
        search();
        nrep = n;
        nav_draw();
        return;
    }
    if (!nres) {
        nav_draw();
        return;
    }
    doc_sel(D, &a, &b);
    for (i = 0; i < nres; i++)
        if (res[i].p == a.p && res[i].o == a.o && b.p == a.p && b.o == a.o + qn)
            break;
    if (i < nres) {
        doc_replace_matches(D, &res[i], 1, qn, rq, rqn);
        ui_after_edit(oc, oa, TRUE);
        search();
    }
    /* naechster Treffer ab dem Cursor, sonst wieder von vorn */
    for (i = 0; i < nres; i++)
        if (pos_cmp(res[i], D->caret) >= 0)
            break;
    if (nres)
        select_res(i < nres ? i : 0);
    else
        nav_draw();
}

void nav_blur(void)
{
    if (focus) {
        focus = 0;
        nav_draw();
    }
}

BOOL nav_has_focus(void) { return focus != 0; }

BOOL nav_click(LONG x, LONG y)
{
    LONG r;
    if (!navw || x >= navw || y < vtop || y >= vbot)
        return FALSE;
    if (y >= fy && y < fy + fh) {
        focus = 1;
        nav_draw();
        return TRUE;
    }
    if (rmode) {
        if (y >= rfy && y < rfy + fh) { focus = 2; nav_draw(); return TRUE; }
        if (y >= by && y < by + bh && x >= b1x && x < b1x + b1w) { do_replace(FALSE); return TRUE; }
        if (y >= b2y && y < b2y + bh && x >= b2x && x < b2x + b2w) { do_replace(TRUE); return TRUE; }
        if (y >= cy1 && y < cy1 + ch) { mcase = !mcase; search(); nrep = -1; nav_draw(); return TRUE; }
        if (y >= cy2 && y < cy2 + ch) { whole = !whole; search(); nrep = -1; nav_draw(); return TRUE; }
    }
    if (y >= ly0 - 2 && (r = (y - ly0 + 2) / rowh) < nrow) {
        if (qn)
            select_res(rowp[r]);
        else {
            Pos a;
            a.p = rowp[r];
            a.o = 0;
            focus = 0;
            go(a, a, TRUE);
            nav_draw();
        }
    }
    return TRUE;
}

/* Tasten bei aktivem Suchfeld; TRUE = verbraucht */
BOOL nav_key(UWORD c, BOOL shift)
{
    if (!focus)
        return FALSE;
    nrep = -1;
    if (c == 27) {
        focus = 0;
        if (qn) { qn = 0; nres = 0; cur = -1; }
        rmode = FALSE;
        nav_draw();
        return TRUE;
    }
    if (c == 9) {                       /* Tab: zwischen den Feldern */
        if (rmode)
            focus = focus == 1 ? 2 : 1;
        nav_draw();
        return TRUE;
    }
    if (c == 13) {
        if (focus == 2)
            do_replace(FALSE);
        else if (nres)
            select_res(cur < 0 ? 0 : shift ? (cur + nres - 1) % nres : (cur + 1) % nres);
        return TRUE;
    }
    if (focus == 2) {
        if (c == 8) {
            if (rqn) rqn--;
        } else if (c >= 32 && (c < 127 || c >= 160) && rqn < QMAX)
            rq[rqn++] = c;
        else
            return FALSE;
        nav_draw();
        return TRUE;
    }
    if (c == 8) {
        if (qn) {
            qn--;
            top_row = 0;
            search();
        }
    } else if (c >= 32 && (c < 127 || c >= 160) && qn < QMAX) {
        q[qn++] = c;
        top_row = 0;
        search();
    } else
        return FALSE;
    nav_draw();
    return TRUE;
}
