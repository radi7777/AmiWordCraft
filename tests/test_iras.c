/* test_iras.c - ganzzahliger Rasterer gegen stb_truetype (float)
 *   test_iras_host font.ttf...   Box gleich, ECS-Stufen fast gleich */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include "iras.h"

static int level(int a) { return a >= 150 ? 2 : a >= 60 ? 1 : 0; }

int main(int argc, char **argv)
{
    static const int all[] = { 9, 12, 14, 17, 19, 24, 32, 48, 72, 120, 250, 400 }, quick[] = { 19, 33 };
    const int *sizes = all;
    int nsz = sizeof(all) / sizeof(all[0]), q = argc > 1 && !strcmp(argv[1], "-q");
    static const int extra[] = { 0xE4, 0xF6, 0xFC, 0xDF, 0xC4, 0xD6, 0xDC, 0xE9, 0x20AC, 0x2026, 0 };
    int fails = 0, a, si;
    long pix = 0, diff = 0, big = 0, boxes = 0, glyphs = 0;
    if (q) {                        /* Amiga: stb ist dort langsam */
        sizes = quick;
        nsz = 2;
    }
    for (a = 1 + q; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        unsigned char *data;
        long n;
        stbtt_fontinfo fi;
        if (!f) { printf("FAIL %s fehlt\n", argv[a]); fails++; continue; }
        fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        data = malloc(n);
        fread(data, 1, n, f);
        fclose(f);
        stbtt_InitFont(&fi, data, stbtt_GetFontOffsetForIndex(data, 0));
        for (si = 0; si < nsz; si++) {
            float sc = stbtt_ScaleForMappingEmToPixels(&fi, (float)sizes[si]);
            long s16 = (long)(sc * 65536.0f);
            int c, e;
            sc = (float)s16 / 65536.0f;     /* wie font.c: Skalierung aus 16.16 */
            for (c = 33, e = 0; c < 127 || extra[e]; c = c < 126 ? c + 1 : extra[e++]) {
                int w1, h1, x1, y1, w2 = 0, h2 = 0, x2 = 0, y2 = 0, i;
                unsigned char *b1 = stbtt_GetCodepointBitmap(&fi, 0, sc, c, &w1, &h1, &x1, &y1);
                unsigned char *b2 = iras_glyph(&fi, c, s16, &w2, &h2, &x2, &y2);
                if (c == 126 && !extra[e]) c = 0x7FFFFFFF;
                if (q && c > 126) break;
                if (!b1 || w1 <= 0 || h1 <= 0) { free(b2); stbtt_FreeBitmap(b1, NULL); continue; }
                glyphs++;
                if (!b2 || w1 != w2 || h1 != h2 || x1 != x2 || y1 != y2) {
                    if (boxes++ < 5)
                        printf("Box %s %dpx U+%04X: stb %dx%d@%d,%d iras %dx%d@%d,%d\n", argv[a], sizes[si], c,
                               w1, h1, x1, y1, w2, h2, x2, y2);
                    free(b2);
                    stbtt_FreeBitmap(b1, NULL);
                    continue;
                }
                for (i = 0; i < w1 * h1; i++) {
                    int l1 = level(b1[i]), l2 = level(b2[i]);
                    pix++;
                    if (l1 != l2) diff++;
                    if (abs(l1 - l2) > 1) big++;
                }
                free(b2);
                stbtt_FreeBitmap(b1, NULL);
                if (c == 0x7FFFFFFF) break;
            }
        }
        free(data);
    }
    printf("iras: %ld Glyphen, %ld Boxen anders, %ld Pixel, Stufe anders %.2f %%, um 2 Stufen %ld\n",
           glyphs, boxes, pix, pix ? 100.0 * diff / pix : 0.0, big);
    /* Box gleich; hoechstens 3 % der Pixel eine Stufe, 0,01 % zwei Stufen daneben (4x4 statt Flaeche) */
    if (boxes || big * 10000 > pix || diff * 100 > pix * 3)
        fails++;
    printf("iras: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
