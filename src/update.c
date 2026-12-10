/*
 * update.c - Update ueber GitHub-Releases (nach dem Muster von AmiPixelShop)
 *
 * Beim Start (abschaltbar: ENV:AmiWordCraft/noupdcheck) und ueber
 * Hilfe > Nach Updates suchen fragt ein Hintergrundprozess das neueste
 * Release ab. Ist es neuer, wird nachgefragt, das Paket AmiWordCraft.upd
 * geladen, die Signatur geprueft (Ed25519), entpackt (CRC), ins
 * Programmverzeichnis geschrieben und das laufende Programm neu gestartet.
 * Ohne Netz (bsdsocket/AmiSSL) passiert beim automatischen Pruefen nichts.
 * Pakete ohne gueltige Signatur werden abgelehnt.
 *
 * Paketformat (tools/mkupd.py, signiert mit tools/updsign.c):
 *   "AWCUPD1\n", je Datei "F <name> <laenge> <zlib-laenge> <crc32 hex>\n" + zlib-Daten,
 *   dann "END\n", dann "SIG <128 Hex>\n" (Signatur ueber alles davor).
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <dos/var.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "awc.h"
#include "doc.h"
#include "ui.h"
#include "net.h"
#include "version.h"
#include "update.h"
#include "zlib.h"
#include "tweetnacl.h"

#define UPD_HOST  "api.github.com"
#define UPD_PATH  "/repos/radi7777/AmiWordCraft/releases/latest"
#define UPD_ASSET "AmiWordCraft.upd"
#define UPD_MAXF  32
#define UPD_SIGLEN 133          /* "SIG " + 128 Hex + "\n" */

/* oeffentlicher Schluessel; der geheime liegt nur beim Autor (~/.amiwordcraft) */
static const unsigned char upd_pk[32] = {
#include "upd_pk.h"
};

/* TweetNaCl will das fuer die Schluesselerzeugung; die nutzen wir nicht */
void randombytes(unsigned char *x, unsigned long long n)
{
    memset(x, 0, (size_t)n);
}

typedef struct UpdJob {
    struct Task *parent;
    NetCtl ctl;
    volatile LONG done;
    LONG stage;                 /* 0 = Release abfragen, 1 = Paket laden */
    BOOL manual;                /* ueber das Menue: auch "aktuell" und Fehler melden */
    BOOL ok;
    char err[128];
    char tag[32];               /* z. B. "v0.5-beta" */
    char url[1024];             /* Paket, leer = Release ohne Paket */
    UBYTE *data;
    LONG len;
} UpdJob;

static char upd_skip[32];       /* uebersprungene Version */
BOOL upd_restart;               /* nach dem Beenden neu starten */

static UpdJob *ujob;
static LONG upd_sigbit = -1;
static LONG last_kb = -1;

/* ---------- Hintergrundprozess: keine stdio, kein malloc ---------- */

/* "assets.<i>.<feld>" ohne sprintf */
static void asset_path(char *dst, LONG i, const char *field)
{
    strcpy(dst, "assets.");
    dst += 7;
    if (i >= 10)
        *dst++ = '0' + i / 10;
    *dst++ = '0' + i % 10;
    *dst++ = '.';
    strcpy(dst, field);
}

static void upd_worker(void)
{
    UpdJob *j = ujob;
    NetResp r;
    const char *v;
    LONG vl, i;
    char path[40], name[64];

    if (j->stage == 0) {
        if (!net_https(UPD_HOST, "GET", UPD_PATH, "Accept: application/vnd.github+json\r\n", NULL, 0, &r, &j->ctl)) {
            strcpy(j->err, r.err);
        } else {
            const char *js = (const char *)r.body;
            if (r.status != 200) {
                strcpy(j->err, r.status == 404 ? "No release found" : "Server error");
            } else if ((v = json_get(js, "tag_name", &vl)) && *v == '"') {
                json_str(v, vl, j->tag, sizeof(j->tag));
                for (i = 0; i < 20; i++) {
                    asset_path(path, i, "name");
                    if (!(v = json_get(js, path, &vl)))
                        break;
                    json_str(v, vl, name, sizeof(name));
                    if (strcmp(name, UPD_ASSET))
                        continue;
                    asset_path(path, i, "browser_download_url");
                    if ((v = json_get(js, path, &vl)))
                        json_str(v, vl, j->url, sizeof(j->url));
                    break;
                }
                j->ok = TRUE;
            } else
                strcpy(j->err, "Invalid answer from GitHub");
            net_free(&r);
        }
    } else {
        if (!net_get_url(j->url, NULL, &r, &j->ctl)) {
            strcpy(j->err, r.err);
        } else if (r.status != 200) {
            strcpy(j->err, "Download failed");
            net_free(&r);
        } else {
            j->data = r.body;
            j->len = r.len;
            j->ok = TRUE;
        }
    }
    Forbid();                   /* Prozess endet, bevor der Hauptprozess weiterlaeuft */
    j->done = 1;
    Signal(j->parent, 1UL << upd_sigbit);
}

/* ---------- Hauptprozess ---------- */

ULONG upd_sigmask(void)
{
    return upd_sigbit >= 0 ? 1UL << upd_sigbit : 0;
}

static void job_free(UpdJob *j)
{
    if (!j)
        return;
    net_freemem(j->data);
    FreeVec(j);
}

static BOOL launch(UpdJob *j)
{
    ujob = j;
    if (!CreateNewProcTags(NP_Entry, (ULONG)upd_worker, NP_Name, (ULONG)"AmiWordCraft Update",
                           NP_StackSize, 32768, NP_Priority, -1, NP_Output, 0, NP_Input, 0,
                           NP_CloseOutput, FALSE, NP_CloseInput, FALSE, TAG_DONE)) {
        ujob = NULL;
        job_free(j);
        return FALSE;
    }
    return TRUE;
}

void upd_check(BOOL manual)
{
    UpdJob *j;
    char b[8];
    if (ujob) {
        if (manual)
            ui_status_msg(T("An update check is already running"));
        return;
    }
    if (!manual && GetVar((STRPTR)"AmiWordCraft/noupdcheck", (STRPTR)b, sizeof(b), GVF_GLOBAL_ONLY) >= 0)
        return;
    if (!manual && GetVar((STRPTR)"AmiWordCraft/updskip", (STRPTR)upd_skip, sizeof(upd_skip), GVF_GLOBAL_ONLY) < 0)
        upd_skip[0] = 0;
    if (upd_sigbit < 0 && (upd_sigbit = AllocSignal(-1)) < 0)
        return;
    if (!(j = AllocVec(sizeof(UpdJob), MEMF_ANY | MEMF_CLEAR)))
        return;
    j->parent = FindTask(NULL);
    j->manual = manual;
    j->ctl.timeout = 20;
    if (launch(j) && manual)
        ui_status_msg(T("Checking for updates..."));
}

/* "v0.6-beta" / "0.5" -> Haupt << 16 | Neben << 8 | Patch */
static ULONG ver_num(const char *s)
{
    ULONG part[3] = { 0, 0, 0 };
    LONG k = 0;
    while (*s && (*s < '0' || *s > '9'))
        s++;
    while (*s && k < 3) {
        if (*s >= '0' && *s <= '9')
            part[k] = part[k] * 10 + (*s - '0');
        else if (*s == '.')
            k++;
        else
            break;
        s++;
    }
    return part[0] << 16 | part[1] << 8 | part[2];
}

/* Zeile ab *p lesen (bis \n), *p dahinter */
static BOOL get_line(const UBYTE **p, const UBYTE *end, char *dst, LONG max)
{
    LONG i = 0;
    while (*p < end && **p != '\n') {
        if (i < max - 1)
            dst[i++] = **p;
        (*p)++;
    }
    dst[i] = 0;
    if (*p >= end)
        return FALSE;
    (*p)++;
    return TRUE;
}

static BOOL safe_name(const char *n)
{
    LONG l = strlen(n);
    /* AmigaDOS: "//" und ein fuehrendes "/" fuehren ins Elternverzeichnis */
    if (!n[0] || n[0] == '/' || n[l - 1] == '/' || strchr(n, ':') || strstr(n, "..") || strstr(n, "//") || l > 100)
        return FALSE;
    return TRUE;
}

static LONG hexval(UBYTE c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
           c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Signatur am Paketende pruefen; TRUE = echt. *len wird auf den signierten Teil gekuerzt */
BOOL upd_verify(const UBYTE *data, LONG *len, char *err)
{
    const UBYTE *t;
    unsigned char *sm, *m;
    unsigned long long mlen;
    LONG n, i, ok;
    if (*len <= UPD_SIGLEN || memcmp(data + *len - UPD_SIGLEN, "SIG ", 4) || data[*len - 1] != '\n') {
        strcpy(err, T("The update package is not signed"));
        return FALSE;
    }
    n = *len - UPD_SIGLEN;
    t = data + n + 4;
    if (!(sm = malloc(n + 64)) || !(m = malloc(n + 64))) {
        free(sm);
        strcpy(err, T("not enough memory"));
        return FALSE;
    }
    for (i = 0; i < 64; i++) {
        LONG h = hexval(t[2 * i]), l = hexval(t[2 * i + 1]);
        sm[i] = (unsigned char)((h << 4) | l);
        if (h < 0 || l < 0)
            break;
    }
    memcpy(sm + 64, data, n);
    ok = i == 64 && crypto_sign_open(m, &mlen, sm, n + 64, upd_pk) == 0;
    free(m);
    free(sm);
    if (!ok) {
        strcpy(err, T("The update package has no valid signature"));
        return FALSE;
    }
    *len = n;
    return TRUE;
}

/* Programmdateien (beide Varianten) behalten eine Sicherung *.old */
static BOOL is_exe(const char *n)
{
    return !strncmp(n, "AmiWordCraft", 12) && !strchr(n, '.');
}

/* dir/name + Endung */
static void upd_path(char *out, const char *dir, const char *name, const char *ext)
{
    strcpy(out, dir);
    AddPart((STRPTR)out, (STRPTR)name, 400 - 8);
    strcat(out, ext);
}

/* Paket pruefen und einspielen; err bei FALSE */
static BOOL install(const UBYTE *data, LONG len, char *err, BOOL dry)
{
    static char names[UPD_MAXF][104];
    char dir[256], line[200], path[400], path2[400];
    const UBYTE *p = data, *end;
    LONG nf = 0, i;
    BPTR lock = GetProgramDir();

    if (!upd_verify(data, &len, err))
        return FALSE;
    end = data + len;
    if (!lock || !NameFromLock(lock, (STRPTR)dir, sizeof(dir))) {
        strcpy(err, T("Program directory not found"));
        return FALSE;
    }
    if (!get_line(&p, end, line, sizeof(line)) || strcmp(line, "AWCUPD1")) {
        strcpy(err, T("The update package is invalid"));
        return FALSE;
    }
    /* 1. alles entpacken, pruefen und als .new schreiben */
    for (;;) {
        char name[104];
        unsigned long usize, csize, crc;
        uLongf outlen;
        UBYTE *out;
        BPTR fh;
        if (!get_line(&p, end, line, sizeof(line))) {
            strcpy(err, T("The update package is invalid"));
            goto fail;
        }
        if (!strcmp(line, "END"))
            break;
        if (sscanf(line, "F %100s %lu %lu %lx", name, &usize, &csize, &crc) != 4 || !safe_name(name) ||
            nf >= UPD_MAXF || csize > (ULONG)(end - p) || usize > 64 * 1024 * 1024) {
            strcpy(err, T("The update package is invalid"));
            goto fail;
        }
        if (!(out = malloc(usize ? usize : 1))) {
            strcpy(err, T("not enough memory"));
            goto fail;
        }
        outlen = usize;
        if (uncompress(out, &outlen, p, csize) != Z_OK || outlen != usize ||
            crc32(0L, out, usize) != crc) {
            free(out);
            strcpy(err, T("The update package is damaged"));
            goto fail;
        }
        p += csize;
        if (dry) {                      /* nur pruefen */
            free(out);
            nf++;
            continue;
        }
        strcpy(path, dir);
        AddPart((STRPTR)path, (STRPTR)name, sizeof(path) - 8);
        if (strlen(name) > 5 && !stricmp(name + strlen(name) - 5, ".info")) {
            BPTR l = Lock((STRPTR)path, ACCESS_READ);
            if (l) {                    /* Icon schon da: Lage und Tooltypes des Nutzers behalten */
                UnLock(l);
                free(out);
                continue;
            }
        }
        {                               /* Unterverzeichnisse bei Bedarf anlegen, Ebene fuer Ebene */
            char *slash;
            for (slash = strchr(name, '/'); slash; slash = strchr(slash + 1, '/')) {
                BPTR l;
                strcpy(path2, dir);
                *slash = 0;
                AddPart((STRPTR)path2, (STRPTR)name, sizeof(path2));
                *slash = '/';
                if ((l = CreateDir((STRPTR)path2)))
                    UnLock(l);
            }
        }
        strcat(path, ".new");
        if (!(fh = Open((STRPTR)path, MODE_NEWFILE)) || Write(fh, out, usize) != (LONG)usize) {
            if (fh)
                Close(fh);
            free(out);
            strcpy(err, T("Cannot write to the program directory"));
            goto fail;
        }
        Close(fh);
        free(out);
        strcpy(names[nf++], name);
    }
    if (dry)
        return nf > 0;
    /* 2. austauschen, mit Rueckweg: erst alle alten zu .old, dann alle .new an ihren Platz */
    {
        static BOOL had[UPD_MAXF];
        LONG k;
        for (i = 0; i < nf; i++) {
            BPTR l;
            upd_path(path, dir, names[i], "");
            upd_path(path2, dir, names[i], ".old");
            had[i] = FALSE;
            if ((l = Lock((STRPTR)path, ACCESS_READ))) {
                UnLock(l);
                DeleteFile((STRPTR)path2);
                if (!Rename((STRPTR)path, (STRPTR)path2)) {
                    for (k = 0; k < i; k++)
                        if (had[k]) {
                            upd_path(path, dir, names[k], "");
                            upd_path(path2, dir, names[k], ".old");
                            Rename((STRPTR)path2, (STRPTR)path);
                        }
                    strcpy(err, T("Cannot replace the program files"));
                    goto fail;
                }
                had[i] = TRUE;
            }
        }
        for (i = 0; i < nf; i++) {
            upd_path(path, dir, names[i], "");
            upd_path(path2, dir, names[i], ".new");
            if (!Rename((STRPTR)path2, (STRPTR)path)) {
                for (k = 0; k < nf; k++) {          /* alles zurueck */
                    upd_path(path, dir, names[k], "");
                    if (k < i)
                        DeleteFile((STRPTR)path);
                    if (had[k]) {
                        upd_path(path2, dir, names[k], ".old");
                        Rename((STRPTR)path2, (STRPTR)path);
                    }
                }
                strcpy(err, T("Cannot replace the program files"));
                goto fail;
            }
            SetProtection((STRPTR)path, 0);     /* rwed */
        }
        for (i = 0; i < nf; i++)                /* Sicherung nur fuer die Programme */
            if (!is_exe(names[i])) {
                upd_path(path2, dir, names[i], ".old");
                DeleteFile((STRPTR)path2);
            }
    }
    return TRUE;

fail:
    for (i = 0; i < nf && !dry; i++) {
        strcpy(path, dir);
        AddPart((STRPTR)path, (STRPTR)names[i], sizeof(path) - 8);
        strcat(path, ".new");
        DeleteFile((STRPTR)path);
    }
    return FALSE;
}

/* "v0.6-beta" -> "0.6-beta" */
static const char *nice(const char *tag)
{
    return tag[0] == 'v' || tag[0] == 'V' ? tag + 1 : tag;
}

/* {version}/{current} in einer Vorlage ersetzen */
static void fill(char *out, const char *tpl, const char *ver)
{
    const char *s = tpl;
    char *o = out;
    while (*s && o - out < 280) {
        if (!strncmp(s, "{version}", 9)) {
            strcpy(o, ver);
            o += strlen(o);
            s += 9;
        } else if (!strncmp(s, "{current}", 9)) {
            strcpy(o, AWC_VER_STR);
            o += strlen(o);
            s += 9;
        } else if (!strncmp(s, "{error}", 7)) {
            strcpy(o, ver);
            o += strlen(o);
            s += 7;
        } else
            *o++ = *s++;
    }
    *o = 0;
}

static void found(UpdJob *j)
{
    char msg[300];
    UpdJob *k;
    LONG r;
    if (ver_num(j->tag) <= ver_num(AWC_VER_STR)) {
        if (j->manual) {
            fill(msg, T("You have the latest version ({current})."), "");
            sys_ask(msg, "OK", NULL, NULL);
        }
        return;
    }
    if (!j->manual && !strcmp(j->tag, upd_skip))
        return;
    if (!j->url[0]) {
        if (j->manual) {
            fill(msg, T("AmiWordCraft {version} is available.\nPlease download it from\ngithub.com/radi7777/AmiWordCraft"),
                 nice(j->tag));
            sys_ask(msg, "OK", NULL, NULL);
        }
        return;
    }
    fill(msg, T("AmiWordCraft {version} is available (you have {current}).\nDownload and install it now?\nAmiWordCraft restarts afterwards."),
         nice(j->tag));
    r = j->manual ? sys_ask(msg, T("Install"), T("Later"), NULL)
                  : sys_ask(msg, T("Install"), T("Later"), T("Skip This Version"));
    if (r == 0 && !j->manual) {     /* rechter Knopf liefert 0 */
        strncpy(upd_skip, j->tag, sizeof(upd_skip) - 1);
        SetVar((STRPTR)"AmiWordCraft/updskip", (STRPTR)upd_skip, -1, GVF_GLOBAL_ONLY | GVF_SAVE_VAR);
        return;
    }
    if (r != 1 || !ui_ask_save())   /* Dokument vorher speichern (oder verwerfen) */
        return;
    if (!(k = AllocVec(sizeof(UpdJob), MEMF_ANY | MEMF_CLEAR)))
        return;
    k->parent = FindTask(NULL);
    k->stage = 1;
    k->manual = TRUE;
    k->ctl.timeout = 60;
    strcpy(k->tag, j->tag);
    strcpy(k->url, j->url);
    last_kb = -1;
    if (launch(k))
        ui_status_msg(T("Downloading update..."));
}

void upd_poll(void)
{
    UpdJob *j = ujob;
    char msg[300];
    if (!j || !j->done)
        return;
    ujob = NULL;
    if (!j->ok) {
        ui_status_msg(NULL);
        if (j->manual) {
            /* Meldungen des Hintergrundprozesses (englisch) uebersetzen */
            static const char *const known[] = { N_("No release found"), N_("Server error"),
                                                 N_("Invalid answer from GitHub"), N_("Download failed") };
            (void)known;
            fill(msg, j->stage ? T("The update could not be downloaded:\n{error}")
                               : T("Could not check for updates:\n{error}"), T(j->err));
            sys_ask(msg, "OK", NULL, NULL);
        }
    } else if (j->stage == 0) {
        if (j->manual)
            ui_status_msg(NULL);
        found(j);
    } else {
        char err[160];
        ui_status_msg(T("Installing update..."));
        if (install(j->data, j->len, err, FALSE)) {
            fill(msg, T("AmiWordCraft {version} is installed.\nThe program restarts now."), nice(j->tag));
            sys_ask(msg, "OK", NULL, NULL);
            upd_restart = TRUE;
            ui_quit_req = TRUE;
        } else {
            fill(msg, T("The update could not be installed:\n{error}"), err);
            sys_ask(msg, "OK", NULL, NULL);
        }
        ui_status_msg(NULL);
    }
    job_free(j);
}

/* Fortschritt beim Laden in der Statusleiste */
void upd_tick(void)
{
    LONG kb;
    if (!ujob || ujob->stage != 1 || ujob->done)
        return;
    kb = ujob->ctl.recvd / 1024;
    if (kb != last_kb) {
        char msg[64];
        sprintf(msg, "%s %ld KB", T("Downloading update..."), (long)kb);
        ui_status_msg(msg);
        last_kb = kb;
    }
}

void upd_shutdown(void)
{
    if (ujob) {
        ujob->ctl.cancel = 1;
        while (!ujob->done)
            Wait(1UL << upd_sigbit);
        job_free(ujob);
        ujob = NULL;
    }
    if (upd_sigbit >= 0) {
        FreeSignal(upd_sigbit);
        upd_sigbit = -1;
    }
}

/* nach dem Beenden: die neue Fassung desselben Programms starten */
void upd_relaunch(const char *args)
{
    char cmd[800], prog[108];
    BPTR in, out;
    if (!upd_restart || !GetProgramDir())
        return;
    if (!GetProgramName((STRPTR)prog, sizeof(prog)) || !prog[0]) {
        /* vom Workbench-Icon gestartet: der Prozess traegt den Programmnamen */
        const char *n = FindTask(NULL)->tc_Node.ln_Name;
        strncpy(prog, n && n[0] ? n : "AmiWordCraft", sizeof(prog) - 1);
        prog[sizeof(prog) - 1] = 0;
    }
    strcpy(cmd, "\"");
    if (!NameFromLock(GetProgramDir(), (STRPTR)cmd + 1, sizeof(cmd) - 140))
        return;
    AddPart((STRPTR)cmd + 1, FilePart((STRPTR)prog), sizeof(cmd) - 30);
    strcat(cmd, "\"");
    if (args && args[0] && strlen(cmd) + strlen(args) + 2 < sizeof(cmd)) {
        strcat(cmd, " ");
        strcat(cmd, args);
    }
    in = Open((STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((STRPTR)"NIL:", MODE_NEWFILE);
    if (!in || !out || SystemTags((STRPTR)cmd, SYS_Input, in, SYS_Output, out, SYS_Asynch, TRUE, TAG_DONE) == -1) {
        if (in) Close(in);
        if (out) Close(out);
    }
}

/* Kommandozeile: AmiWordCraft UPDVERIFY <datei> - Signatur pruefen, Dauer messen;
   UPDINSTALL <datei> spielt das Paket ins Programmverzeichnis ein (Test des Updaters) */
void upd_verify_file(const char *path, BOOL doit)
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    LONG len;
    UBYTE *buf;
    char err[128];
    ULONG t;
    if (!fh) {
        PutStr((STRPTR)"Cannot open file\n");
        return;
    }
    Seek(fh, 0, OFFSET_END);
    len = Seek(fh, 0, OFFSET_BEGINNING);
    if (len <= 0 || !(buf = malloc(len)) || Read(fh, buf, len) != len) {
        Close(fh);
        PutStr((STRPTR)"Cannot read file\n");
        return;
    }
    Close(fh);
    t = tmr_us();
    if (install(buf, len, err, !doit))
        printf(doit ? "Installed (%lu ms)\n" : "Signature and contents OK (%lu ms)\n", (unsigned long)((tmr_us() - t) / 1000));
    else
        printf("FAILED: %s (%lu ms)\n", err, (unsigned long)((tmr_us() - t) / 1000));
    free(buf);
}
