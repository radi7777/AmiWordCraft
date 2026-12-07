/*
 * print.c - Drucken ueber printer.device (Grafikausdruck)
 *
 * Jede Seite wird mit DPI Punkten je Zoll in Streifen (BH Zeilen) in einen
 * ARGB-Puffer gezeichnet, in eine planare Bitmap mit 8 Ebenen gewandelt
 * (16 Graustufen + 6x6x6-Farbwuerfel) und per PRD_DUMPRPORT in echter
 * Groesse (1/1000 Zoll) ausgegeben. Der Treiber rastert fuer den Drucker.
 * Druckereinheit 0, oder ENV:AmiWordCraft/printunit (0..9).
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/var.h>
#include <devices/printer.h>
#include <devices/prtbase.h>
#include <graphics/gfx.h>
#include <graphics/rastport.h>
#include <graphics/view.h>
#include <utility/hooks.h>
#include <clib/alib_protos.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/graphics.h>
#include <string.h>
#include <stdlib.h>
#include "awc.h"
#include "doc.h"
#include "view.h"
#include "print.h"

#define DPI 150
#define BH  60                          /* Streifenhoehe: 60 Zeilen = 0,4 Zoll */

static struct MsgPort *port;
static struct IODRPTagsReq *pio;
static char pname[40];
LONG print_err;

static LONG unit(void)
{
    char b[8];
    if (GetVar((STRPTR)"AmiWordCraft/printunit", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) > 0 &&
        b[0] >= '0' && b[0] <= '9')
        return b[0] - '0';
    return 0;
}

static void prt_close(void)
{
    if (pio) {
        if (pio->io_Device)
            CloseDevice((struct IORequest *)pio);
        DeleteIORequest((struct IORequest *)pio);
        pio = NULL;
    }
    if (port) {
        DeleteMsgPort(port);
        port = NULL;
    }
}

static BOOL prt_open(void)
{
    print_err = -1;
    if (!(port = CreateMsgPort()) ||
        !(pio = (struct IODRPTagsReq *)CreateIORequest(port, sizeof(struct IODRPTagsReq)))) {
        prt_close();
        return FALSE;
    }
    if (OpenDevice((STRPTR)"printer.device", unit(), (struct IORequest *)pio, 0)) {
        print_err = pio->io_Error;
        pio->io_Device = NULL;
        prt_close();
        return FALSE;
    }
    return TRUE;
}

/* Treibername aus ENV:Sys/printer[N].prefs (Kapitel PTXT), ohne Datei "Generic" */
const char *print_name(void)
{
    char path[32];
    UBYTE buf[400];
    LONG u = unit(), n = 0, i;
    BPTR fh;
    if (!prt_open())
        return NULL;
    prt_close();
    strcpy(pname, "Generic");
    strcpy(path, "ENV:Sys/printer");
    if (u) {
        path[15] = '0' + u;
        path[16] = 0;
    }
    strcat(path, ".prefs");
    if ((fh = Open((STRPTR)path, MODE_OLDFILE))) {
        n = Read(fh, buf, sizeof(buf));
        Close(fh);
    }
    for (i = 12; i + 8 + 16 + 30 <= n; i++)
        if (!memcmp(buf + i, "PTXT", 4)) {
            memcpy(pname, buf + i + 8 + 16, 30);
            pname[30] = 0;
            break;
        }
    if (u) {
        char t[8];
        strcpy(t, " (Unit ");
        strcat(pname, t);
        t[0] = '0' + u;
        t[1] = ')';
        t[2] = 0;
        strcat(pname, t);
    }
    return pname;
}

/* Palette: 0..15 Grau (17er-Stufen), 16..231 Farbwuerfel 6x6x6 */
static UBYTE map(ULONG v)
{
    LONG r = (v >> 16) & 255, g = (v >> 8) & 255, b = v & 255;
    LONG mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    LONG mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    if (mx - mn < 24)
        return (UBYTE)(((r * 3 + g * 6 + b) / 10 + 8) / 17);
    return (UBYTE)(16 + ((r + 25) / 51) * 36 + ((g + 25) / 51) * 6 + (b + 25) / 51);
}

/* ARGB-Streifen -> 8 Bitebenen (CPU) */
static void c2p(const ULONG *src, LONG w, LONG h, struct BitMap *bm)
{
    LONG y, x, k;
    for (y = 0; y < h; y++) {
        const ULONG *s = src + y * w;
        LONG off = y * bm->BytesPerRow;
        for (x = 0; x < w; x += 8) {
            UBYTE pl[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
            LONG n = w - x < 8 ? w - x : 8;
            ULONG last = 0;
            UBYTE c = map(0);
            for (k = 0; k < n; k++) {
                UBYTE bit = 0x80 >> k;
                if (s[x + k] != last) {
                    last = s[x + k];
                    c = map(last);
                }
                if (c & 1) pl[0] |= bit;
                if (c & 2) pl[1] |= bit;
                if (c & 4) pl[2] |= bit;
                if (c & 8) pl[3] |= bit;
                if (c & 16) pl[4] |= bit;
                if (c & 32) pl[5] |= bit;
                if (c & 64) pl[6] |= bit;
                if (c & 128) pl[7] |= bit;
            }
            for (k = 0; k < 8; k++)
                bm->Planes[k][off + (x >> 3)] = pl[k];
        }
    }
}

/* Esc im Fenster? Andere Nachrichten werden verworfen (die Anzeige ist modal). */
static BOOL esc_pressed(void)
{
    struct IntuiMessage *m;
    BOOL esc = FALSE;
    while ((m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
        if ((m->Class == IDCMP_RAWKEY && m->Code == 0x45) || (m->Class == IDCMP_VANILLAKEY && m->Code == 27))
            esc = TRUE;
        ReplyMsg((struct Message *)m);
    }
    return esc;
}

/* ---- ab printer.device V44: ganze Seite, Pixel per Hook ---- */
static UBYTE *pagebuf;                  /* Seite als Palettenindex, pbw*pbh */
static LONG pbw, pbh;
static ULONG pal[256];

static ULONG src_hook(struct Hook *h, APTR o, struct DRPSourceMsg *m)
{
    LONG r, x;
    (void)h; (void)o;
    for (r = 0; r < m->height; r++) {
        ULONG *d = m->buf + r * m->width;
        LONG y = m->y + r;
        const UBYTE *s = y >= 0 && y < pbh ? pagebuf + y * pbw : NULL;
        for (x = 0; x < m->width; x++) {
            LONG xx = m->x + x;
            d[x] = s && xx >= 0 && xx < pbw ? pal[s[xx]] : 0x00FFFFFF;
        }
    }
    return 0;
}

static void quantize(const ULONG *src, LONG w, LONG h, UBYTE *dst)
{
    LONG i, n = w * h;
    ULONG last = 0;                     /* Cache muss zum Startwert passen */
    UBYTE c = map(0);
    for (i = 0; i < n; i++) {
        if (src[i] != last) {
            last = src[i];
            c = map(last);
        }
        dst[i] = c;
    }
}

LONG print_doc(LONG copies, void (*progress)(LONG page, LONG pages))
{
    struct BitMap bm;
    struct RastPort rp;
    struct ColorMap *cm = NULL;
    struct Hook hook;
    struct TagItem tags[4];
    ULONG *band = NULL;
    LONG pw, ph, bw, pages = 0, pg, y0, i, err = PR_OK, cp, done = 0;
    BOOL first = TRUE, v44;
    struct Process *me = (struct Process *)FindTask(NULL);
    APTR owin = me->pr_WindowPtr;

    memset(&bm, 0, sizeof(bm));
    if (copies < 1)
        copies = 1;
    if (!prt_open())
        return PR_NODEVICE;
    v44 = pio->io_Device->dd_Library.lib_Version >= 44;
    me->pr_WindowPtr = win;             /* Druckerfehler-Requester auf unserem Schirm */

    for (i = 0; i < 16; i++)
        pal[i] = (ULONG)(i * 17) * 0x010101UL;
    for (i = 0; i < 216; i++)
        pal[16 + i] = ((ULONG)(i / 36 * 51) << 16) | ((ULONG)((i / 6) % 6 * 51) << 8) | (ULONG)(i % 6 * 51);

    bw = pw = D->pg_w * DPI / 1440;     /* wie view_tw() */
    pbw = bw;
    pbh = D->pg_h * DPI / 1440;
    if (!(band = AllocVec(bw * BH * 4, MEMF_ANY))) {
        err = PR_NOMEM;
        goto out;
    }
    if (v44) {
        if (!(pagebuf = AllocVec(pbw * pbh, MEMF_ANY))) {
            err = PR_NOMEM;
            goto out;
        }
        hook.h_Entry = (HOOKFUNC)HookEntry;
        hook.h_SubEntry = (HOOKFUNC)src_hook;
        hook.h_Data = NULL;
        tags[0].ti_Tag = DRPA_SourceHook; tags[0].ti_Data = (ULONG)&hook;
        tags[1].ti_Tag = DRPA_AspectX;    tags[1].ti_Data = 1;
        tags[2].ti_Tag = DRPA_AspectY;    tags[2].ti_Data = 1;
        tags[3].ti_Tag = TAG_END;         tags[3].ti_Data = 0;
    } else {
        InitBitMap(&bm, 8, bw, BH);
        for (i = 0; i < 8; i++)
            if (!(bm.Planes[i] = (PLANEPTR)AllocRaster(bw, BH))) {
                err = PR_NOMEM;
                goto out;
            }
        if (!(cm = GetColorMap(256))) {
            err = PR_NOMEM;
            goto out;
        }
        for (i = 0; i < 232; i++)
            SetRGB32CM(cm, i, ((pal[i] >> 16) & 255) * 0x01010101UL, ((pal[i] >> 8) & 255) * 0x01010101UL,
                       (pal[i] & 255) * 0x01010101UL);
        InitRastPort(&rp);
        rp.BitMap = &bm;
    }

    gfx_target(band, bw, BH);           /* ab hier Glyphen im RTG-Format */
    pages = view_print_begin(DPI, &pw, &ph);
    if (ph > pbh)
        ph = pbh;
    for (cp = 0; cp < copies && err == PR_OK; cp++)
        for (pg = 0; pg < pages && err == PR_OK; pg++) {
            if (progress) {
                gfx_target(NULL, 0, 0);
                progress(++done, pages * copies);
                gfx_target(band, bw, BH);
            }
            for (y0 = 0; y0 < ph && err == PR_OK; y0 += BH) {
                LONG h = ph - y0 < BH ? ph - y0 : BH;
                gfx_target(band, pw, h);
                view_print_band(pg, y0, h);
                if (v44) {
                    quantize(band, pw, h, pagebuf + y0 * pbw);
                    continue;
                }
                c2p(band, pw, h, &bm);
                pio->io_Command = PRD_DUMPRPORT;
                pio->io_RastPort = &rp;
                pio->io_ColorMap = cm;
                pio->io_Modes = 0;
                pio->io_SrcX = 0;
                pio->io_SrcY = 0;
                pio->io_SrcWidth = pw;
                pio->io_SrcHeight = h;
                pio->io_DestCols = pw * 1000 / DPI;
                pio->io_DestRows = h * 1000 / DPI;
                pio->io_Special = SPECIAL_MILCOLS | SPECIAL_MILROWS |
                                  (first ? 0 : SPECIAL_TRUSTME) |
                                  (y0 + h < ph ? SPECIAL_NOFORMFEED : 0);
                first = FALSE;
                if (DoIO((struct IORequest *)pio))
                    err = pio->io_Error == PDERR_CANCEL ? PR_CANCEL : PR_FAILED;
                else if (esc_pressed())
                    err = PR_CANCEL;
            }
            if (v44 && err == PR_OK) {
                struct IODRPTagsReq *t = (struct IODRPTagsReq *)pio;
                t->io_Command = PRD_DUMPRPORTTAGS;
                t->io_RastPort = NULL;
                t->io_ColorMap = NULL;
                t->io_Modes = 0;
                t->io_SrcX = 0;
                t->io_SrcY = 0;
                t->io_SrcWidth = pw;
                t->io_SrcHeight = ph;
                t->io_DestCols = pw * 1000 / DPI;
                t->io_DestRows = ph * 1000 / DPI;
                t->io_Special = SPECIAL_MILCOLS | SPECIAL_MILROWS | (first ? 0 : SPECIAL_TRUSTME);
                t->io_TagList = tags;
                first = FALSE;
                if (DoIO((struct IORequest *)t))
                    err = t->io_Error == PDERR_CANCEL ? PR_CANCEL : PR_FAILED;
                else if (esc_pressed())
                    err = PR_CANCEL;
            }
        }
    gfx_target(NULL, 0, 0);
    view_print_end();
out:
    me->pr_WindowPtr = owin;
    if (cm)
        FreeColorMap(cm);
    for (i = 0; i < 8; i++)
        if (bm.Planes[i])
            FreeRaster(bm.Planes[i], bw, BH);
    FreeVec(band);
    FreeVec(pagebuf);
    pagebuf = NULL;
    prt_close();
    return err;
}
