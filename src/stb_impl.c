/*
 * stb_impl.c - Implementierung von stb_truetype
 *
 * 040-Build (-m68881): Mathe inline ueber fmath.h, weil die libnix-Funktionen
 * die Amiga-Mathe-Libraries rufen und dabei fp2-fp7 zerstoeren.
 * 030-Build ohne FPU: Soft-Float aus libgcc, Mathe aus libnix (unkritisch).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef __HAVE_68881__
#include "fmath.h"
#define STBTT_ifloor(x)   ((int)apx_floorf((float)(x)))
#define STBTT_iceil(x)    ((int)apx_ceilf((float)(x)))
#define STBTT_sqrt(x)     apx_sqrtf((float)(x))
#define STBTT_pow(x, y)   apx_powf((float)(x), (float)(y))
#define STBTT_cos(x)      apx_cosf((float)(x))
#define STBTT_acos(x)     apx_acosf((float)(x))
#define STBTT_fabs(x)     apx_fabsf((float)(x))
#else
static inline int awc_floor(float x) { int i = (int)x; return x < (float)i ? i - 1 : i; }
static inline int awc_ceil(float x)  { int i = (int)x; return x > (float)i ? i + 1 : i; }
#define STBTT_ifloor(x)   awc_floor((float)(x))
#define STBTT_iceil(x)    awc_ceil((float)(x))
#endif
#define STBTT_fmod(x, y)  ((x) - (float)(long)((x) / (y)) * (y))

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

/* Bilder in Dokumenten: nur PNG, JPEG, GIF, BMP; ganzzahlig (kein FPU-Code im 030-Build) */
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
