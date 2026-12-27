/*
 * sys.c - Dateien, ASL-Dateiauswahl, Rueckfragen, Zwischenablage
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/io.h>
#include <dos/dos.h>
#include <intuition/intuition.h>
#include <libraries/asl.h>
#include <devices/clipboard.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/asl.h>
#include <inline/macros.h>
#include <stdlib.h>
#include <string.h>
#include "awc.h"
#include "ui.h"

/* openurl.library (V1+): URL_OpenA(url, tags) bei -30, ohne eigene Header */
static struct Library *OpenURLBase;
#define URL_OpenA(url, tags) \
    LP2(0x1e, ULONG, URL_OpenA, STRPTR, url, a0, struct TagItem *, tags, a1, , OpenURLBase)

BOOL sys_open_url(const char *url)
{
    char u[400];
    ULONG ok;
    LONG n = 0;
    while (*url && n < (LONG)sizeof(u) - 1)       /* UTF-8 bleibt ASCII-sicher; Leerzeichen als %20 */
        if (*url == ' ' && n < (LONG)sizeof(u) - 4)
            u[n++] = '%', u[n++] = '2', u[n++] = '0', url++;
        else
            u[n++] = *url++;
    u[n] = 0;
    if (!(OpenURLBase = OpenLibrary((STRPTR)"openurl.library", 1)))
        return FALSE;
    ok = URL_OpenA((STRPTR)u, NULL);
    CloseLibrary(OpenURLBase);
    OpenURLBase = NULL;
    return ok != 0;
}

/* UTF-8 -> Latin-1 fuer Intuition/ASL */
static void l1(char *o, const char *s, LONG max)
{
    LONG n = 0;
    while (*s && n < max - 1) {
        UWORD c = utf8_next(&s);
        o[n++] = c < 256 ? c : '?';
    }
    o[n] = 0;
}

LONG sys_ask(const char *body, const char *b1, const char *b2, const char *b3)
{
    char tb[1024], gb[160], t1[60], t2[60], t3[60];
    struct EasyStruct es;
    l1(tb, body, sizeof(tb));
    l1(t1, b1, sizeof(t1));
    strcpy(gb, t1);
    if (b2) { l1(t2, b2, sizeof(t2)); strcat(gb, "|"); strcat(gb, t2); }
    if (b3) { l1(t3, b3, sizeof(t3)); strcat(gb, "|"); strcat(gb, t3); }
    es.es_StructSize = sizeof(es);
    es.es_Flags = 0;
    es.es_Title = (UBYTE *)"AmiWordCraft";
    es.es_TextFormat = (UBYTE *)"%s";
    es.es_GadgetFormat = (UBYTE *)gb;
    return EasyRequest(win, &es, NULL, (ULONG)tb);
}

BOOL sys_file_req(const char *title, const char *cur, char *out, BOOL save)
{
    struct Library *AslBase = OpenLibrary("asl.library", 39);
    struct FileRequester *fr;
    char dir[256], file[108], tt[80];
    BOOL ok = FALSE;
    if (!AslBase)
        return FALSE;
    dir[0] = file[0] = 0;
    if (cur && cur[0]) {
        strncpy(dir, cur, sizeof(dir) - 1);
        dir[sizeof(dir) - 1] = 0;
        *(char *)PathPart((STRPTR)dir) = 0;
        strncpy(file, (const char *)FilePart((STRPTR)cur), sizeof(file) - 1);
        file[sizeof(file) - 1] = 0;
    }
    l1(tt, title, sizeof(tt));
    fr = AllocAslRequestTags(ASL_FileRequest,
        ASLFR_Window, (ULONG)win, ASLFR_SleepWindow, TRUE,
        ASLFR_TitleText, (ULONG)tt,
        ASLFR_DoSaveMode, save,
        ASLFR_InitialDrawer, (ULONG)(dir[0] ? dir : "Work:"),
        ASLFR_InitialFile, (ULONG)file,
        ASLFR_RejectIcons, TRUE,
        TAG_DONE);
    if (fr) {
        if (AslRequest(fr, NULL) && fr->fr_File[0]) {
            strncpy(out, (const char *)fr->fr_Drawer, 255);
            out[255] = 0;
            AddPart((STRPTR)out, fr->fr_File, 256);
            ok = TRUE;
        }
        FreeAslRequest(fr);
    }
    CloseLibrary(AslBase);
    return ok;
}

UBYTE *sys_load(const char *path, LONG *len)
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    UBYTE *d = NULL;
    LONG n;
    if (!fh)
        return NULL;
    Seek(fh, 0, OFFSET_END);
    n = Seek(fh, 0, OFFSET_BEGINNING);
    if (n >= 0 && (d = malloc(n + 1))) {
        if (Read(fh, d, n) != n) {
            free(d);
            d = NULL;
        } else {
            d[n] = 0;
            *len = n;
        }
    }
    Close(fh);
    return d;
}

/* Erst in eine Hilfsdatei schreiben, dann austauschen: ein Schreibfehler
   (Platte voll, Diskette raus) laesst die alte Datei unversehrt */
static BOOL put(const char *path, const UBYTE *s, LONG len)
{
    BPTR fh = Open((STRPTR)path, MODE_NEWFILE);
    BOOL ok;
    if (!fh)
        return FALSE;
    ok = Write(fh, (APTR)s, len) == len;
    return Close(fh) && ok;
}

BOOL sys_save(const char *path, const UBYTE *s, LONG len)
{
    char tmp[300];
    BPTR l;
    LONG i;
    if (strlen(path) > sizeof(tmp) - 8)
        return FALSE;
    if (!strncmp(path, "ENV", 3)) {
        /* Einstellungen direkt schreiben: eine in ENV: geloeschte Datei kann sofort
           aus ENVARC: wiederkommen, Umbenennen scheitert dann (203); ENVARC: ist dabei
           manchmal kurz belegt (202) */
        for (i = 0; i < 5; i++) {
            if (put(path, s, len))
                return TRUE;
            if (IoErr() != ERROR_OBJECT_IN_USE)
                break;
            Delay(5);
        }
        return FALSE;
    }
    strcpy(tmp, path);
    strcat(tmp, ".awctmp");
    if (!(l = Open((STRPTR)tmp, MODE_NEWFILE)))
        return put(path, s, len);       /* z. B. Name zu lang fuer das Dateisystem */
    Close(l);
    if (!put(tmp, s, len)) {
        DeleteFile((STRPTR)tmp);
        return FALSE;
    }
    if ((l = Lock((STRPTR)path, ACCESS_READ))) {
        UnLock(l);
        if (!DeleteFile((STRPTR)path)) {
            DeleteFile((STRPTR)tmp);    /* das alte Dokument ist noch da */
            return FALSE;
        }
    }
    if (Rename((STRPTR)tmp, (STRPTR)path))
        return TRUE;
    /* das alte ist schon geloescht: direkt schreiben, sonst die neue Kopie stehen lassen */
    if (!put(path, s, len))
        return FALSE;
    DeleteFile((STRPTR)tmp);
    return TRUE;
}

/* ---- clipboard.device, IFF FTXT/CHRS ---- */
static struct IOClipReq *clip_open(struct MsgPort **mp)
{
    struct IOClipReq *io;
    if (!(*mp = CreateMsgPort()))
        return NULL;
    if (!(io = (struct IOClipReq *)CreateIORequest(*mp, sizeof(struct IOClipReq)))) {
        DeleteMsgPort(*mp);
        return NULL;
    }
    if (OpenDevice("clipboard.device", PRIMARY_CLIP, (struct IORequest *)io, 0)) {
        DeleteIORequest((struct IORequest *)io);
        DeleteMsgPort(*mp);
        return NULL;
    }
    return io;
}

static void clip_close(struct IOClipReq *io, struct MsgPort *mp)
{
    CloseDevice((struct IORequest *)io);
    DeleteIORequest((struct IORequest *)io);
    DeleteMsgPort(mp);
}

void clip_write(const UBYTE *s, LONG len)
{
    struct MsgPort *mp;
    struct IOClipReq *io = clip_open(&mp);
    LONG pad = len & 1, total = 12 + len + pad;
    UBYTE *b;
    if (!io)
        return;
    if ((b = malloc(total + 8))) {
        memcpy(b, "FORM", 4);
        *(ULONG *)(b + 4) = total;
        memcpy(b + 8, "FTXTCHRS", 8);
        *(ULONG *)(b + 16) = len;
        memcpy(b + 20, s, len);
        if (pad)
            b[20 + len] = 0;
        io->io_Offset = 0;
        io->io_Error = 0;
        io->io_ClipID = 0;
        io->io_Command = CMD_WRITE;
        io->io_Data = (STRPTR)b;
        io->io_Length = total + 8;
        DoIO((struct IORequest *)io);
        io->io_Command = CMD_UPDATE;
        DoIO((struct IORequest *)io);
        free(b);
    }
    clip_close(io, mp);
}

UBYTE *clip_read(LONG *len)
{
    struct MsgPort *mp;
    struct IOClipReq *io = clip_open(&mp);
    UBYTE *all = NULL, *res = NULL, tmp[256];
    LONG n = 0, cap = 0, i;
    if (!io)
        return NULL;
    io->io_Offset = 0;
    io->io_ClipID = 0;
    for (;;) {                       /* ganz lesen, bis io_Actual == 0 */
        io->io_Command = CMD_READ;
        io->io_Data = (STRPTR)tmp;
        io->io_Length = sizeof(tmp);
        DoIO((struct IORequest *)io);
        if (io->io_Error || !io->io_Actual)
            break;
        if (n + (LONG)io->io_Actual > cap) {
            UBYTE *nb = realloc(all, (cap = (n + io->io_Actual) * 2));
            if (!nb) break;
            all = nb;
        }
        memcpy(all + n, tmp, io->io_Actual);
        n += io->io_Actual;
    }
    clip_close(io, mp);
    if (all && n >= 12 && !memcmp(all, "FORM", 4) && !memcmp(all + 8, "FTXT", 4)) {
        LONG out = 0;
        res = malloc(n + 1);
        for (i = 12; res && i + 8 <= n; ) {          /* alle CHRS-Bloecke sammeln */
            LONG cl = *(LONG *)(all + i + 4);
            if (cl < 0 || cl > n - i - 8)
                break;
            if (!memcmp(all + i, "CHRS", 4)) {
                memcpy(res + out, all + i + 8, cl);
                out += cl;
            }
            i += 8 + cl + (cl & 1);
        }
        if (res) {
            res[out] = 0;
            *len = out;
            if (!out) { free(res); res = NULL; }
        }
    }
    free(all);
    return res;
}

void sys_busy(BOOL on)
{
    if (win)
        SetWindowPointer(win, WA_BusyPointer, on, WA_PointerDelay, TRUE, TAG_DONE);
}

BOOL sys_esc(void)
{
    struct IntuiMessage *m;
    BOOL esc = FALSE;
    while (win && (m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
        if ((m->Class == IDCMP_RAWKEY && m->Code == 0x45) || (m->Class == IDCMP_VANILLAKEY && m->Code == 27))
            esc = TRUE;
        ReplyMsg((struct Message *)m);
    }
    return esc;
}
