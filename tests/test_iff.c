/* test_iff.c - IFF ILBM -> PNG: kuenstliche Faelle pixelgenau, echte Dateien auf Lesbarkeit
 *   test_iff_host [datei.iff [ref.png]]... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "iff.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"

static int fails, checks;

static uint8_t *put32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
    return p + 4;
}

/* ILBM bauen: chunky Indizes (oder 24-Bit-Werte) -> Ebenen, optional ByteRun1 (nur woertlich) */
static uint8_t *mk_ilbm(int w, int h, int planes, int mask, int comp, int tcol, int pagew, int pageh,
                        const uint8_t *cmap, int ncol, uint32_t camg, const uint32_t *idx,
                        const uint8_t *mbits, int *outlen)
{
    int rb = ((w + 15) >> 4) << 1, np = planes + (mask == 1), x, y, p;
    uint8_t *d = calloc(1, 4096 + (size_t)rb * np * h * 2), *o = d, *form, *body;
    memcpy(o, "FORM", 4); form = o + 4; o += 8; memcpy(o, "ILBM", 4); o += 4;
    memcpy(o, "BMHD", 4); o = put32(o + 4, 20);
    *o++ = w >> 8; *o++ = w; *o++ = h >> 8; *o++ = h; o = put32(o, 0);
    *o++ = planes; *o++ = mask; *o++ = comp; *o++ = 0; *o++ = tcol >> 8; *o++ = tcol;
    *o++ = 10; *o++ = 11; *o++ = pagew >> 8; *o++ = pagew; *o++ = pageh >> 8; *o++ = pageh;
    if (ncol) {
        memcpy(o, "CMAP", 4); o = put32(o + 4, ncol * 3);
        memcpy(o, cmap, ncol * 3); o += ncol * 3;
        if (ncol * 3 & 1) *o++ = 0;
    }
    if (camg) { memcpy(o, "CAMG", 4); o = put32(o + 4, 4); o = put32(o, camg); }
    memcpy(o, "BODY", 4); body = o + 4; o += 8;
    {
        uint8_t *start = o, *row = calloc(1, rb);
        for (y = 0; y < h; y++)
            for (p = 0; p < np; p++) {
                memset(row, 0, rb);
                for (x = 0; x < w; x++) {
                    int bit = p < planes ? (idx[y * w + x] >> p) & 1 : mbits[y * w + x];
                    if (bit) row[x >> 3] |= 0x80 >> (x & 7);
                }
                if (comp) {     /* ByteRun1: abwechselnd Lauf und woertlich, deckt beide Wege ab */
                    int i = 0;
                    while (i < rb) {
                        if (i + 1 < rb && row[i] == row[i + 1]) {
                            int n = 2;
                            while (i + n < rb && n < 128 && row[i + n] == row[i]) n++;
                            *o++ = (uint8_t)(257 - n); *o++ = row[i]; i += n;
                        } else { *o++ = 0; *o++ = row[i]; i++; }
                    }
                } else { memcpy(o, row, rb); o += rb; }
            }
        put32(body, o - start);
        if ((o - start) & 1) *o++ = 0;
        free(row);
    }
    put32(form, o - d - 8);
    *outlen = o - d;
    return d;
}

static void expect(const char *name, uint8_t *ilbm, int len, int w, int h, const uint32_t *argb)
{
    int32_t pl = 0;
    int iw, ih, n, i, bad = 0;
    uint8_t *png = iff_to_png(ilbm, len, &pl), *px;
    checks++;
    if (!png || !(px = stbi_load_from_memory(png, pl, &iw, &ih, &n, 4)) || iw != w || ih != h) {
        printf("FAIL %s: nicht dekodiert\n", name);
        fails++;
        free(png); free(ilbm);
        return;
    }
    for (i = 0; i < w * h && !bad; i++) {
        uint32_t a = argb[i] >> 24, v = ((uint32_t)px[i * 4 + 3] << 24) | ((uint32_t)px[i * 4] << 16) |
                                       ((uint32_t)px[i * 4 + 1] << 8) | px[i * 4 + 2];
        if (a == 0 ? px[i * 4 + 3] != 0 : v != argb[i]) {
            printf("FAIL %s: Pixel %d = %08x, erwartet %08x\n", name, i, v, argb[i]);
            bad = 1;
        }
    }
    fails += bad;
    stbi_image_free(px);
    free(png);
    free(ilbm);
}

int main(int argc, char **argv)
{
    enum { W = 21, H = 5 };     /* ungerade Breite: Zeilen werden aufgefuellt */
    static const uint8_t cmap4[] = { 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255 };
    static const uint8_t cmap4old[] = { 0x00, 0x00, 0x00, 0xF0, 0x00, 0x00, 0x00, 0xF0, 0x00, 0x00, 0x00, 0xA0 };
    uint32_t idx[W * H], exp[W * H];
    uint8_t mb[W * H];
    int i, len;
    for (i = 0; i < W * H; i++) {
        idx[i] = (i * 7 + i / W) & 3;
        mb[i] = (i % 3) != 0;
    }
    /* 2 Ebenen, unkomprimiert und ByteRun1 */
    for (i = 0; i < W * H; i++)
        exp[i] = 0xFF000000 | (cmap4[idx[i] * 3] << 16) | (cmap4[idx[i] * 3 + 1] << 8) | cmap4[idx[i] * 3 + 2];
    expect("2 Ebenen", mk_ilbm(W, H, 2, 0, 0, 0, W, H, cmap4, 4, 0, idx, mb, &len), len, W, H, exp);
    expect("2 Ebenen ByteRun1", mk_ilbm(W, H, 2, 0, 1, 0, W, H, cmap4, 4, 0, idx, mb, &len), len, W, H, exp);
    /* alte 4-Bit-Palette wird gestreckt */
    for (i = 0; i < W * H; i++) {
        uint32_t r = cmap4old[idx[i] * 3], g = cmap4old[idx[i] * 3 + 1], b = cmap4old[idx[i] * 3 + 2];
        exp[i] = 0xFF000000 | ((r | r >> 4) << 16) | ((g | g >> 4) << 8) | (b | b >> 4);
    }
    expect("4-Bit-Palette", mk_ilbm(W, H, 2, 0, 1, 0, W, H, cmap4old, 4, 0, idx, mb, &len), len, W, H, exp);
    /* Maskenebene */
    for (i = 0; i < W * H; i++)
        exp[i] = mb[i] ? 0xFF000000 | (cmap4[idx[i] * 3] << 16) | (cmap4[idx[i] * 3 + 1] << 8) | cmap4[idx[i] * 3 + 2] : 0;
    expect("Maskenebene", mk_ilbm(W, H, 2, 1, 1, 0, W, H, cmap4, 4, 0, idx, mb, &len), len, W, H, exp);
    /* Brush mit transparenter Farbe 2; ganzes Bild (Seite = Bild) bleibt deckend */
    for (i = 0; i < W * H; i++)
        exp[i] = idx[i] == 2 ? 0 : 0xFF000000 | (cmap4[idx[i] * 3] << 16) | (cmap4[idx[i] * 3 + 1] << 8) | cmap4[idx[i] * 3 + 2];
    expect("Brush transparent", mk_ilbm(W, H, 2, 2, 0, 2, 320, 200, cmap4, 4, 0, idx, mb, &len), len, W, H, exp);
    for (i = 0; i < W * H; i++)
        exp[i] = 0xFF000000 | (cmap4[idx[i] * 3] << 16) | (cmap4[idx[i] * 3 + 1] << 8) | cmap4[idx[i] * 3 + 2];
    expect("ganzes Bild mit tcol", mk_ilbm(W, H, 2, 2, 0, 2, W, H, cmap4, 4, 0, idx, mb, &len), len, W, H, exp);
    /* EHB: Farben 32-63 = halbe Helligkeit von 0-31 */
    {
        uint8_t cm[32 * 3];
        for (i = 0; i < 32 * 3; i++) cm[i] = (uint8_t)(i * 8 + 6);
        for (i = 0; i < W * H; i++) {
            uint32_t c = (i * 5) & 63, b = c & 31, r = cm[b * 3], g = cm[b * 3 + 1], bl = cm[b * 3 + 2];
            idx[i] = c;
            if (c >= 32) { r >>= 1; g >>= 1; bl >>= 1; }
            exp[i] = 0xFF000000 | (r << 16) | (g << 8) | bl;
        }
        expect("EHB", mk_ilbm(W, H, 6, 0, 1, 0, W, H, cm, 32, 0x80, idx, mb, &len), len, W, H, exp);
    }
    /* HAM6: 0x10 setzt Blau, 0x20 Rot, 0x30 Gruen aus dem Vorgaenger */
    {
        static const uint32_t hv[W] = { 0x01, 0x1F, 0x2A, 0x35, 0x00, 0x2F, 0x3F, 0x1F, 0x02, 0x11, 0x21, 0x31,
                                        0x03, 0x10, 0x20, 0x30, 0x01, 0x18, 0x28, 0x38, 0x00 };
        uint8_t cm[16 * 3];
        int x, y;
        for (i = 0; i < 16 * 3; i++) cm[i] = (uint8_t)((i * 37) & 0xF0) | (((i * 37) & 0xF0) >> 4);
        for (y = 0; y < H; y++) {
            uint32_t r = cm[0], g = cm[1], b = cm[2];
            for (x = 0; x < W; x++) {
                uint32_t v = hv[(x + y) % W], ctl = v >> 4, val = v & 15;
                idx[y * W + x] = v;
                if (ctl == 0) { r = cm[val * 3]; g = cm[val * 3 + 1]; b = cm[val * 3 + 2]; }
                else if (ctl == 1) b = val * 17;
                else if (ctl == 2) r = val * 17;
                else g = val * 17;
                exp[y * W + x] = 0xFF000000 | (r << 16) | (g << 8) | b;
            }
        }
        expect("HAM6", mk_ilbm(W, H, 6, 0, 1, 0, W, H, cm, 16, 0x800, idx, mb, &len), len, W, H, exp);
    }
    /* 24 Bit */
    for (i = 0; i < W * H; i++) {
        uint32_t r = (i * 11) & 255, g = (i * 29) & 255, b = (i * 53) & 255;
        idx[i] = r | (g << 8) | (b << 16);
        exp[i] = 0xFF000000 | (r << 16) | (g << 8) | b;
    }
    expect("24 Bit", mk_ilbm(W, H, 24, 0, 1, 0, W, H, NULL, 0, 0, idx, mb, &len), len, W, H, exp);
    /* kein ILBM / kaputt */
    {
        static const uint8_t junk[] = "FORM\0\0\0\x10ILBMBMHD\0\0\0\x02xx";
        int32_t pl;
        checks++;
        if (iff_to_png(junk, sizeof(junk), &pl) || iff_is_ilbm((const uint8_t *)"\x89PNG\r\n\x1a\n....", 12)) {
            printf("FAIL kaputte Datei angenommen\n");
            fails++;
        }
    }
    /* echte Dateien: datei.iff [ref.png] */
    for (i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        uint8_t *d, *png, *px, *rp = NULL;
        int32_t pl;
        long n;
        int w, h, c, rw, rh, j, bad = 0;
        if (!f) continue;
        fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        d = malloc(n);
        fread(d, 1, n, f);
        fclose(f);
        checks++;
        png = iff_to_png(d, n, &pl);
        px = png ? stbi_load_from_memory(png, pl, &w, &h, &c, 4) : NULL;
        if (!px) { printf("FAIL %s\n", argv[i]); fails++; free(d); free(png); continue; }
        if (i + 1 < argc && strstr(argv[i + 1], ".png") && (rp = stbi_load(argv[i + 1], &rw, &rh, &c, 4))) {
            if (rw != w || rh != h) bad = 1;
            for (j = 0; !bad && j < w * h * 4; j++)
                if (px[j] != rp[j] && px[j | 3] != 0) bad = 1;
            printf("%s %s: %dx%d %s %s\n", bad ? "FAIL" : "ok", argv[i], w, h, bad ? "weicht ab von" : "= ", argv[i + 1]);
            fails += bad;
            stbi_image_free(rp);
            i++;
        } else
            printf("ok %s: %dx%d, PNG %ld Bytes\n", argv[i], w, h, (long)pl);
        stbi_image_free(px);
        free(png);
        free(d);
    }
    printf("iff: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
