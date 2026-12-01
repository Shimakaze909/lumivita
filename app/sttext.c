/* anti-aliased TrueType text (Poppins) rendered straight into the
   debugScreen framebuffer. glyphs are rasterized once and cached. */

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/types.h>
#include <psp2/display.h>

void *psvDebugScreenGetFB(void);   /* implemented in debugScreen.c */

#include "sttext.h"

extern const unsigned char _binary_poppins_ttf_start[];
extern const unsigned char _binary_poppins_ttf_end[];

#define FONT_PX 24

static stbtt_fontinfo fc;
static float xs, ys;
static int base_off;   /* baseline distance below line top */

typedef struct {
    short w, h;
    short x0, y0;      /* bitmap top-left offset from pen/baseline */
    float xadv;
    unsigned char *px; /* w*h coverage alpha, NULL = not rasterized */
    signed char state; /* 0 unknown, 1 ok, 2 empty/failed */
} Glyph;

static Glyph gc[128];

static void rasterize(int c)
{
    Glyph *g = &gc[c];
    int x0, y0, x1, y1;
    stbtt_GetCodepointBitmapBox(&fc, c, xs, ys, &x0, &y0, &x1, &y1);
    g->x0 = (short)x0; g->y0 = (short)y0;
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(&fc, c, &adv, &lsb);
    g->xadv = adv * xs;
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0 || w > 64 || h > 64) { g->state = 2; return; }
    g->px = (unsigned char *)malloc((size_t)w * h);
    if (!g->px) { g->state = 2; return; }
    memset(g->px, 0, (size_t)w * h);
    stbtt_MakeCodepointBitmap(&fc, g->px, w, h, w, xs, ys, c);
    g->w = (short)w; g->h = (short)h;
    g->state = 1;
}

static inline Glyph *glyph_for(int c)
{
    if (c < 32 || c > 126) c = '?';
    Glyph *g = &gc[c];
    if (!g->state) rasterize(c);
    return g;
}

static inline uint32_t blend(uint32_t d, uint32_t s, int a)
{
    int r = (d & 0xFF) + (((int)(s & 0xFF) - (int)(d & 0xFF)) * a) / 255;
    int g = ((d >> 8) & 0xFF) + (((int)((s >> 8) & 0xFF) - (int)((d >> 8) & 0xFF)) * a) / 255;
    int b = ((d >> 16) & 0xFF) + (((int)((s >> 16) & 0xFF) - (int)((d >> 16) & 0xFF)) * a) / 255;
    return 0xFF000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

void st_init(void)
{
    memset(gc, 0, sizeof(gc));
    if (!stbtt_InitFont(&fc, _binary_poppins_ttf_start, 0)) return;
    ys = stbtt_ScaleForPixelHeight(&fc, FONT_PX);
    xs = ys;
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&fc, &asc, &desc, &gap);
    base_off = (int)(asc * ys + 0.5f);
}

void st_text(int x, int y, const char *s, uint32_t col)
{
    uint32_t *fb = (uint32_t *)psvDebugScreenGetFB();
    if (!fb || !s || !s[0]) return;
    int base = y + base_off;
    float pen = (float)x;
    for (; *s; s++) {
        Glyph *g = glyph_for((unsigned char)*s);
        if (g->state == 1) {
            int gx = (int)(pen + 0.5f) + g->x0;
            int gy = base + g->y0;
            for (int r = 0; r < g->h; r++) {
                int sy = gy + r;
                if ((unsigned)sy >= 544u) continue;
                const unsigned char *row = g->px + (size_t)r * g->w;
                for (int q = 0; q < g->w; q++) {
                    int a = row[q];
                    int dx = gx + q;
                    if (!a || (unsigned)dx >= 960u) continue;
                    size_t off = (size_t)sy * 960 + (unsigned)dx;
                    fb[off] = blend(fb[off], col, a);
                }
            }
        }
        pen += g->xadv;
    }
}

int st_text_w(const char *s)
{
    if (!s) return 0;
    float pen = 0.f;
    for (; *s; s++) pen += glyph_for((unsigned char)*s)->xadv;
    return (int)(pen + 0.5f);
}

void st_text_r(int x, int y, const char *s, uint32_t col)
{
    st_text(x - st_text_w(s), y, s, col);
}
