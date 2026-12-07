/*
 * updsign.c - Schluessel erzeugen und Update-Pakete signieren (Host, TweetNaCl)
 *
 *   updsign keygen <keyfile> <pk.h>   geheimer Schluessel (64 Byte hex) + C-Initialisierer
 *   updsign sign <keyfile> <datei>    haengt "SIG <128 hex>\n" an
 *   updsign verify <pk.h> <datei>     Gegenprobe
 * Der geheime Schluessel gehoert nicht ins Repository.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tweetnacl.h"

void randombytes(unsigned char *x, unsigned long long n)
{
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(x, 1, (size_t)n, f) != (size_t)n) {
        fprintf(stderr, "no /dev/urandom\n");
        exit(1);
    }
    fclose(f);
}

static unsigned char *slurp(const char *p, long *n)
{
    FILE *f = fopen(p, "rb");
    unsigned char *b;
    if (!f) { perror(p); exit(1); }
    fseek(f, 0, SEEK_END);
    *n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(*n + 128);
    if (fread(b, 1, *n, f) != (size_t)*n) { perror(p); exit(1); }
    fclose(f);
    return b;
}

static void hex_in(const char *s, unsigned char *o, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        unsigned v;
        sscanf(s + 2 * i, "%2x", &v);
        o[i] = (unsigned char)v;
    }
}

static void read_pk(const char *p, unsigned char *pk)
{
    long n, i, k = 0;
    unsigned char *b = slurp(p, &n);
    for (i = 0; i + 3 < n && k < 32; i++)
        if (b[i] == '0' && b[i + 1] == 'x') {
            unsigned v;
            sscanf((char *)b + i + 2, "%2x", &v);
            pk[k++] = (unsigned char)v;
            i += 3;
        }
    if (k != 32) { fprintf(stderr, "bad pk file\n"); exit(1); }
}

int main(int argc, char **argv)
{
    unsigned char pk[32], sk[64];
    if (argc == 4 && !strcmp(argv[1], "keygen")) {
        FILE *f;
        int i;
        if ((f = fopen(argv[2], "r"))) { fprintf(stderr, "%s exists, not overwritten\n", argv[2]); return 1; }
        crypto_sign_keypair(pk, sk);
        if (!(f = fopen(argv[2], "w"))) { perror(argv[2]); return 1; }
        for (i = 0; i < 64; i++) fprintf(f, "%02x", sk[i]);
        fprintf(f, "\n");
        fclose(f);
        if (!(f = fopen(argv[3], "w"))) { perror(argv[3]); return 1; }
        fprintf(f, "/* oeffentlicher Ed25519-Schluessel fuer Update-Pakete (tools/updsign keygen) */\n");
        for (i = 0; i < 32; i++) fprintf(f, "0x%02x,%s", pk[i], i % 8 == 7 ? "\n" : " ");
        fclose(f);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "sign")) {
        long n, kn;
        unsigned char *m = slurp(argv[3], &n), *k = slurp(argv[2], &kn), *sm;
        unsigned long long smlen;
        FILE *f;
        int i;
        hex_in((char *)k, sk, 64);
        sm = malloc(n + 64);
        crypto_sign(sm, &smlen, m, n, sk);
        if (!(f = fopen(argv[3], "ab"))) { perror(argv[3]); return 1; }
        fprintf(f, "SIG ");
        for (i = 0; i < 64; i++) fprintf(f, "%02x", sm[i]);
        fprintf(f, "\n");
        fclose(f);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "verify")) {
        long n, i;
        unsigned char *d, *sm, *m;
        unsigned long long mlen;
        read_pk(argv[2], pk);
        d = slurp(argv[3], &n);
        if (n < 133 || memcmp(d + n - 133, "SIG ", 4)) { puts("not signed"); return 1; }
        sm = malloc(n + 64);
        m = malloc(n + 64);
        hex_in((char *)d + n - 129, sm, 64);
        memcpy(sm + 64, d, n - 133);
        i = crypto_sign_open(m, &mlen, sm, n - 133 + 64, pk);
        puts(i ? "BAD signature" : "signature OK");
        return i ? 1 : 0;
    }
    fprintf(stderr, "usage: updsign keygen <key> <pk.h> | sign <key> <file> | verify <pk.h> <file>\n");
    return 2;
}
