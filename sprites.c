/* Procedural pixel-art atlas. All art is generated from a few drawing primitives, then outlined and shaded. */
#include "sprites.h"
#include <math.h>
#include <string.h>

#define COL(r,g,b) (0xFF000000u|((unsigned)(b)<<16)|((unsigned)(g)<<8)|(unsigned)(r))
#define COLA(r,g,b,a) (((unsigned)(a)<<24)|((unsigned)(b)<<16)|((unsigned)(g)<<8)|(unsigned)(r))

typedef struct { short x, y, w, h; unsigned avg; } Rec;
static unsigned atlas[ATLAS_W * ATLAS_H] __attribute__((aligned(16)));
static Rec tab[SPR_COUNT];
static int nspr, ccx, ccy, rowh, ox, oy, cw, ch, status_;

const unsigned *sprites_atlas(void) { return atlas; }
int sprites_status(void) { return status_; }
void spr_uv(int id, int *u, int *v, int *w, int *h) { *u = tab[id].x; *v = tab[id].y; *w = tab[id].w; *h = tab[id].h; }
unsigned spr_avg(int id) { return tab[id].avg; }

/* ---------------- primitives ---------------- */
static void begin(int id, int pw, int ph) {
    int wc = (pw + 15) / 16, hc = (ph + 15) / 16;
    if (id != nspr) status_ |= 2;
    if (ccx + wc > ATLAS_W / 16) { ccx = 0; ccy += rowh; rowh = 0; }
    if (ccy + hc > ATLAS_H / 16) { status_ |= 1; ccy = 0; }
    ox = ccx * 16; oy = ccy * 16; cw = wc * 16; ch = hc * 16;
    ccx += wc; if (hc > rowh) rowh = hc;
    tab[id].x = (short)ox; tab[id].y = (short)oy; tab[id].w = (short)cw; tab[id].h = (short)ch;
    nspr = id + 1;
}
static void finish(void) {
    int x, y, n = 0; unsigned r = 0, g = 0, b = 0;
    Rec *t = &tab[nspr - 1];
    for (y = 0; y < ch; y++) for (x = 0; x < cw; x++) {
        unsigned c = atlas[(oy + y) * ATLAS_W + ox + x];
        if ((c >> 24) > 128) { r += c & 255; g += (c >> 8) & 255; b += (c >> 16) & 255; n++; }
    }
    t->avg = n ? COL(r / n, g / n, b / n) : COL(128, 128, 128);
}
static void px(int x, int y, unsigned c) { if ((unsigned)x < (unsigned)cw && (unsigned)y < (unsigned)ch) atlas[(oy + y) * ATLAS_W + ox + x] = c; }
static unsigned gp(int x, int y) { if ((unsigned)x < (unsigned)cw && (unsigned)y < (unsigned)ch) return atlas[(oy + y) * ATLAS_W + ox + x]; return 0; }
static void rect(int x, int y, int w, int h, unsigned c) { int i, j; for (j = 0; j < h; j++) for (i = 0; i < w; i++) px(x + i, y + j, c); }
static void circ(int cx, int cy, int r, unsigned c) { int x, y; for (y = -r; y <= r; y++) for (x = -r; x <= r; x++) if (x * x + y * y <= r * r + r) px(cx + x, cy + y, c); }
static void ell(int cx, int cy, int rx, int ry, unsigned c) {
    int x, y;
    for (y = -ry; y <= ry; y++) for (x = -rx; x <= rx; x++)
        if (x * x * ry * ry + y * y * rx * rx <= rx * rx * ry * ry + rx * ry) px(cx + x, cy + y, c);
}
static void line(int x0, int y0, int x1, int y1, int t, unsigned c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0, sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy, e2;
    for (;;) {
        rect(x0, y0, t, t, c);
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
static void tri(int x0, int y0, int x1, int y1, int x2, int y2, unsigned c) {
    int minx = x0, maxx = x0, miny = y0, maxy = y0, x, y;
    if (x1 < minx) minx = x1; if (x2 < minx) minx = x2; if (x1 > maxx) maxx = x1; if (x2 > maxx) maxx = x2;
    if (y1 < miny) miny = y1; if (y2 < miny) miny = y2; if (y1 > maxy) maxy = y1; if (y2 > maxy) maxy = y2;
    for (y = miny; y <= maxy; y++) for (x = minx; x <= maxx; x++) {
        int e0 = (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0), e1 = (x2 - x1) * (y - y1) - (y2 - y1) * (x - x1), e2 = (x0 - x2) * (y - y2) - (y0 - y2) * (x - x2);
        if ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0)) px(x, y, c);
    }
}
static unsigned mul(unsigned c, float f) {
    int r = (int)((c & 255) * f), g = (int)(((c >> 8) & 255) * f), b = (int)(((c >> 16) & 255) * f);
    if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
    return (c & 0xFF000000u) | ((unsigned)b << 16) | ((unsigned)g << 8) | (unsigned)r;
}
static unsigned hash(int x, int y, int s) {
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + (unsigned)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16);
}
/* light from the top, shadow at the bottom, then a dark outline: instantly gives volume */
static void shade(float top, float bot) {
    int x, y, y0 = ch, y1 = 0;
    for (y = 0; y < ch; y++) for (x = 0; x < cw; x++) if (gp(x, y) >> 24) { if (y < y0) y0 = y; if (y > y1) y1 = y; }
    if (y1 <= y0) return;
    for (y = y0; y <= y1; y++) for (x = 0; x < cw; x++) {
        unsigned c = gp(x, y);
        if (c >> 24) px(x, y, mul(c, top + (bot - top) * (float)(y - y0) / (float)(y1 - y0)));
    }
}
static void outline(unsigned oc) {
    static unsigned tmp[32 * 64];
    int x, y;
    for (y = 0; y < ch; y++) for (x = 0; x < cw; x++) tmp[y * cw + x] = gp(x, y);
    for (y = 0; y < ch; y++) for (x = 0; x < cw; x++) {
        if (tmp[y * cw + x] >> 24) continue;
        if ((x > 0 && (tmp[y * cw + x - 1] >> 24)) || (x < cw - 1 && (tmp[y * cw + x + 1] >> 24)) ||
            (y > 0 && (tmp[(y - 1) * cw + x] >> 24)) || (y < ch - 1 && (tmp[(y + 1) * cw + x] >> 24))) px(x, y, oc);
    }
}
#define OUTC COL(26, 16, 34)

/* ---------------- effect sprites (white + alpha, tinted at draw time) ---------------- */
static void gen_effects(void) {
    int x, y;
    begin(SPR_WHITE, 16, 16); rect(0, 0, 16, 16, COL(255, 255, 255)); finish();
    begin(SPR_DISC, 64, 64);
    for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
        float d = sqrtf((x - 31.5f) * (x - 31.5f) + (y - 31.5f) * (y - 31.5f)), a = 32.0f - d;
        if (a > 1) a = 1; if (a < 0) a = 0;
        px(x, y, COLA(255, 255, 255, (int)(a * 255)));
    }
    finish();
    begin(SPR_GLOW, 64, 64);
    for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
        float d = sqrtf((x - 31.5f) * (x - 31.5f) + (y - 31.5f) * (y - 31.5f)) / 32.0f, a = 1.0f - d;
        if (a < 0) a = 0;
        a = a * a;
        px(x, y, COLA(255, 255, 255, (int)(a * 255)));
    }
    finish();
    begin(SPR_RING, 64, 64);
    for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
        float d = sqrtf((x - 31.5f) * (x - 31.5f) + (y - 31.5f) * (y - 31.5f)), a = 1.0f - fabsf(d - 28.0f) / 3.0f;
        if (a < 0) a = 0;
        px(x, y, COLA(255, 255, 255, (int)(a * 255)));
    }
    finish();
    begin(SPR_SPARK, 16, 16);
    for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) {
        float dx = fabsf(x - 7.5f), dy = fabsf(y - 7.5f);
        float a1 = (1.0f - dy / 1.6f) * (1.0f - dx / 8.0f), a2 = (1.0f - dx / 1.6f) * (1.0f - dy / 8.0f), a = a1 > a2 ? a1 : a2;
        if (a < 0) a = 0;
        px(x, y, COLA(255, 255, 255, (int)(a * 255)));
    }
    finish();
    begin(SPR_SHADOW, 16, 16);
    for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) {
        float dx = (x - 7.5f) / 7.5f, dy = (y - 7.5f) / 3.2f, d = sqrtf(dx * dx + dy * dy), a = 1.0f - d;
        if (a < 0) a = 0; if (a > 1) a = 1;
        px(x, y, COLA(255, 255, 255, (int)(a * 255)));
    }
    finish();
    { int k;                                         /* screen-edge vignettes (black, fading inwards) */
      for (k = 0; k < 4; k++) {
        begin(SPR_VIG_T + k, 16, 16);
        for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) {
            float t = (k == 0) ? y : (k == 1) ? 15 - y : (k == 2) ? x : 15 - x, a = 1.0f - t / 15.0f;
            a = a * a * 0.85f;
            px(x, y, COLA(0, 0, 0, (int)(a * 255)));
        }
        finish();
      } }
}

/* lamp light mask: a clear centre fading to a dark rim. Drawn stretched and smoothed over the whole screen. */
static float sstep(float a, float b, float x) { float t = (x - a) / (b - a); if (t < 0) t = 0; if (t > 1) t = 1; return t * t * (3.0f - 2.0f * t); }
static void gen_light(void) {
    int x, y;
    begin(SPR_LIGHT, 64, 64);
    for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
        float d = sqrtf((x - 31.5f) * (x - 31.5f) + (y - 31.5f) * (y - 31.5f)) / 32.0f;
        float a = 0.90f * sstep(0.20f, 0.98f, d);
        px(x, y, COLA(255, 255, 255, (int)(a * 255)));
    }
    finish();
}

/* magic circle layers: white + alpha, tinted and rotated (by frame cross-fading) at draw time */
static float segd(float x, float y, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0, t = ((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy), ex, ey;
    if (t < 0) t = 0; if (t > 1) t = 1;
    ex = x0 + dx * t - x; ey = y0 + dy * t - y;
    return sqrtf(ex * ex + ey * ey);
}
static float amax(float a, float b) { return a > b ? a : b; }
static float lineA(float d, float w) { float a = 1.0f - d / w; return a < 0 ? 0 : a > 1 ? 1 : a; }
static void gen_circles(void) {
    int x, y, f, k;
    begin(SPR_CIRC_RING, 48, 48);
    for (y = 0; y < 48; y++) for (x = 0; x < 48; x++) {
        float dx = x - 23.5f, dy = y - 23.5f, r = sqrtf(dx * dx + dy * dy), th = atan2f(dy, dx), a = 0;
        float tk = fabsf(fmodf(th + 6.2832f * 2, 0.5236f)); if (tk > 0.2618f) tk = 0.5236f - tk;
        a = amax(a, lineA(fabsf(r - 22.0f), 1.3f));
        a = amax(a, 0.55f * lineA(fabsf(r - 18.2f), 1.0f));
        if (r > 18.5f && r < 21.0f && tk * r < 0.9f) a = amax(a, 0.9f);
        { float t2 = fabsf(fmodf(th + 6.2832f * 2 + 0.2618f, 0.5236f)); if (t2 > 0.2618f) t2 = 0.5236f - t2; if (r > 19.2f && r < 20.4f && t2 * r < 0.8f) a = amax(a, 0.6f); }
        px(x, y, COLA(255, 255, 255, (int)(a * 255)));
    }
    finish();
    for (f = 0; f < 4; f++) {                                 /* hexagram, 60 degree period */
        float rot = f * 0.2618f;
        begin(SPR_CIRC_HEX + f, 48, 48);
        for (y = 0; y < 48; y++) for (x = 0; x < 48; x++) {
            float dx = x - 23.5f, dy = y - 23.5f, r = sqrtf(dx * dx + dy * dy), a = 0.55f * lineA(fabsf(r - 15.5f), 0.9f);
            for (k = 0; k < 6; k++) {
                float a0 = rot - 1.5708f + k * 1.0472f, a1 = rot - 1.5708f + (k + 2) * 1.0472f;
                a = amax(a, lineA(segd(dx, dy, cosf(a0) * 16.0f, sinf(a0) * 16.0f, cosf(a1) * 16.0f, sinf(a1) * 16.0f), 1.1f));
            }
            a = amax(a, 0.8f * lineA(fabsf(r - 3.2f), 0.9f));
            px(x, y, COLA(255, 255, 255, (int)(a * 255)));
        }
        finish();
    }
    for (f = 0; f < 4; f++) {                                 /* glyph ring, 60 degree period (two glyph shapes alternate) */
        float rot = f * 0.2618f;
        begin(SPR_CIRC_RUNE + f, 48, 48);
        for (y = 0; y < 48; y++) for (x = 0; x < 48; x++) {
            float dx = x - 23.5f, dy = y - 23.5f, r = sqrtf(dx * dx + dy * dy), a = 0.35f * lineA(fabsf(r - 11.0f), 0.8f);
            a = amax(a, 0.35f * lineA(fabsf(r - 17.0f), 0.8f));
            for (k = 0; k < 12; k++) {
                float ang = rot + k * 0.5236f, c = cosf(ang), s2 = sinf(ang), ux = dx * c + dy * s2, vy = -dx * s2 + dy * c;   /* ux radial, vy tangential */
                if (k & 1) {                                    /* glyph B: radial stroke with cross bar */
                    a = amax(a, lineA(segd(ux, vy, 11.5f, 0, 16.5f, 0), 0.9f));
                    a = amax(a, lineA(segd(ux, vy, 14.0f, -2.0f, 14.0f, 2.0f), 0.9f));
                } else {                                         /* glyph A: small diamond */
                    a = amax(a, lineA(segd(ux, vy, 12.0f, 0, 14.0f, 2.0f), 0.9f)); a = amax(a, lineA(segd(ux, vy, 14.0f, 2.0f, 16.0f, 0), 0.9f));
                    a = amax(a, lineA(segd(ux, vy, 16.0f, 0, 14.0f, -2.0f), 0.9f)); a = amax(a, lineA(segd(ux, vy, 14.0f, -2.0f, 12.0f, 0), 0.9f));
                }
            }
            px(x, y, COLA(255, 255, 255, (int)(a * 255)));
        }
        finish();
    }
    for (f = 0; f < 4; f++) {                                 /* octagram {8/3}, 45 degree period */
        float rot = f * 0.19635f;
        begin(SPR_CIRC_OCT + f, 48, 48);
        for (y = 0; y < 48; y++) for (x = 0; x < 48; x++) {
            float dx = x - 23.5f, dy = y - 23.5f, a = 0;
            for (k = 0; k < 8; k++) {
                float a0 = rot - 1.5708f + k * 0.7854f, a1 = rot - 1.5708f + (k + 3) * 0.7854f;
                a = amax(a, lineA(segd(dx, dy, cosf(a0) * 21.0f, sinf(a0) * 21.0f, cosf(a1) * 21.0f, sinf(a1) * 21.0f), 1.0f));
            }
            px(x, y, COLA(255, 255, 255, (int)(a * 255)));
        }
        finish();
    }
}

static void gen_gems(void) {
    begin(SPR_GEM, 16, 16);                          /* small: pale soul wisp */
    tri(8, 3, 5, 9, 11, 9, COL(150, 225, 205)); circ(8, 10, 3, COL(120, 205, 190)); px(7, 9, COL(255, 255, 255));
    outline(COL(10, 40, 40)); finish();
    begin(SPR_GEM + 1, 16, 16);                      /* medium: violet soul */
    tri(8, 1, 4, 8, 12, 8, COL(190, 150, 255)); circ(8, 10, 4, COL(140, 100, 225)); rect(7, 7, 2, 2, COL(240, 225, 255));
    outline(COL(30, 14, 60)); finish();
    begin(SPR_GEM + 2, 16, 16);                      /* big: blood-gold soul */
    tri(8, 0, 3, 8, 13, 8, COL(255, 215, 120)); circ(8, 10, 5, COL(220, 90, 70)); circ(8, 10, 2, COL(255, 235, 170));
    outline(COL(70, 14, 14)); finish();
}

/* ---------------- characters (art 12x14 inside a 16x16 cell, drawn at 2x) ---------------- */
typedef struct { unsigned robe, trim, hat, skin, orb; int style; } CD;
static const CD CHD[6] = {
    {COL( 38, 46,108), COL(190,190,214), COL( 26, 32, 80), COL(206,196,204), COL(110,170,255), 0},  /* Elara  */
    {COL( 96, 20, 30), COL(205,120, 50), COL(214, 70, 22), COL(212,186,172), COL(255,110, 30), 1},  /* Kael   */
    {COL( 34, 66, 84), COL(170,200,214), COL( 52, 92,112), COL(200,206,218), COL(130,225,240), 2},  /* Mira   */
    {COL( 54, 36, 84), COL(214,194, 90), COL(204,192, 84), COL(206,192,188), COL(235,235,120), 3},  /* Zeph   */
    {COL( 28, 26, 36), COL(204,164, 60), COL(204,204,220), COL(216,198,188), COL(240,200, 90), 4},  /* Solene */
    {COL( 72, 24, 72), COL(196, 70,112), COL( 98, 30,112), COL(206,188,198), COL(235, 90,165), 5}   /* Oryn   */
};
static void wiz(int c, int f) {
    const CD *d = &CHD[c];
    static const int rw[8] = {6, 6, 7, 7, 8, 8, 9, 9};
    int r, bx = 2, by = 2 - f, bob;
    unsigned dark = COL(30, 20, 40);
    bob = f;
    rect(bx + 10, by + 4 + bob, 1, 10, COL(125, 85, 45));                         /* staff */
    rect(bx + 9, by + 2 + bob, 3, 3, d->orb);
    for (r = 0; r < 8; r++) rect(bx + 6 - rw[r] / 2, by + 6 + r, rw[r], 1, d->robe);   /* robe */
    rect(bx + 6 - rw[2] / 2, by + 9, rw[2], 1, d->trim);                          /* belt */
    px(bx + (f ? 5 : 4), by + 14, dark); px(bx + (f ? 7 : 8), by + 14, dark);   /* feet */
    circ(bx + 6, by + 5, 2, d->skin);                                            /* head */
    switch (d->style) {
    case 0: case 5:                                                               /* pointy hat */
        rect(bx + 5, by + 0, 2, 1, d->hat); rect(bx + 4, by + 1, 4, 1, d->hat); rect(bx + 3, by + 2, 6, 1, d->hat);
        rect(bx + 1, by + 3, 10, 1, mul(d->hat, 1.2f));
        if (d->style == 5) { px(bx + 6, by + 1, d->trim); px(bx + 5, by + 2, d->trim); px(bx + 7, by + 2, d->trim); }
        break;
    case 1:                                                                       /* flame hair */
        px(bx + 3, by + 1, d->hat); px(bx + 6, by + 0, d->hat); px(bx + 9, by + 1, d->hat);
        rect(bx + 3, by + 2, 7, 1, d->hat); rect(bx + 3, by + 3, 7, 1, mul(d->hat, 1.2f)); px(bx + 6, by + 1, d->trim);
        break;
    case 2:                                                                       /* hood */
        circ(bx + 6, by + 3, 4, d->hat); rect(bx + 4, by + 4, 5, 4, d->skin); px(bx + 6, by - 1, d->hat);
        break;
    case 3:                                                                       /* spiky hair + bolt on robe */
        px(bx + 2, by + 0, d->hat); px(bx + 5, by + 0, d->hat); px(bx + 8, by + 0, d->hat);
        rect(bx + 2, by + 1, 8, 2, d->hat); rect(bx + 3, by + 3, 6, 1, d->hat);
        px(bx + 6, by + 10, d->trim); px(bx + 5, by + 11, d->trim); px(bx + 6, by + 12, d->trim);
        break;
    case 4:                                                                       /* halo + white hair */
        rect(bx + 3, by + 2, 6, 1, d->hat); rect(bx + 4, by + 1, 4, 1, d->hat);
        rect(bx + 4, by - 1, 4, 1, d->trim); px(bx + 3, by + 0, d->trim); px(bx + 8, by + 0, d->trim);
        break;
    }
    px(bx + 5, by + 5, d->orb); px(bx + 7, by + 5, d->orb);                       /* glowing eyes */
    shade(1.15f, 0.82f); outline(OUTC);
}
static void gen_chars(void) {
    int c, f;
    for (c = 0; c < 6; c++) for (f = 0; f < 2; f++) { begin(SPR_CHAR + c * 2 + f, 16, 16); wiz(c, f); finish(); }
}

/* ---------------- monsters: small, simple, dark silhouettes drawn 1:1 (eyes/cores are lit separately by game.c) ---------------- */
static void mob(int t, int f) {
    unsigned dk = COL(8, 5, 12), bone = COL(124, 118, 104);
    switch (t) {
    case 0:   /* blood bat */
        ell(8, 8, 2, 2, COL(54, 20, 50));
        if (!f) { tri(7, 8, 1, 3, 3, 9, COL(38, 14, 40)); tri(9, 8, 15, 3, 13, 9, COL(38, 14, 40)); }
        else    { tri(7, 7, 1, 10, 4, 13, COL(38, 14, 40)); tri(9, 7, 15, 10, 12, 13, COL(38, 14, 40)); }
        px(7, 5, COL(54, 20, 50)); px(9, 5, COL(54, 20, 50));
        shade(1.25f, 0.8f); break;
    case 1:   /* ghoul */
        rect(5, 7, 6, 5, COL(40, 52, 44)); circ(8, 5, 3, COL(54, 68, 58));
        line(5, 8, 2, 11 + f, 1, COL(48, 62, 52)); line(11, 8, 14, 10 - f, 1, COL(48, 62, 52));
        rect(5, 12, 2, 2 - f, COL(30, 34, 32)); rect(9, 12, 2, 1 + f, COL(30, 34, 32));
        shade(1.25f, 0.75f); break;
    case 2:   /* skeleton */
        circ(8, 5, 3, bone); rect(7, 8, 2, 4, COL(96, 92, 82)); rect(5, 9, 6, 1, COL(96, 92, 82)); rect(6, 11, 4, 1, COL(96, 92, 82));
        line(5, 9, 3, 12 + f, 1, COL(96, 92, 82)); line(11, 9, 13, 10 - f, 1, COL(96, 92, 82)); line(14, 4, 14, 12, 1, COL(86, 80, 90));
        line(7, 12, 6 - f, 14, 1, COL(96, 92, 82)); line(9, 12, 10 + f, 14, 1, COL(96, 92, 82));
        shade(1.2f, 0.75f); break;
    case 3: { /* wisp: a pale flame, drawn glowing */
        tri(8 + f, 1, 4, 10, 12, 10, COL(150, 205, 225)); circ(8, 10, 4, COL(200, 238, 250)); circ(8, 10, 2, COL(255, 255, 255));
        break; }
    case 4:   /* brute */
        ell(8, 10, 6, 5, COL(70, 28, 30)); circ(8, 4, 3, COL(92, 46, 44));
        circ(2, 9 + f, 2, COL(92, 46, 44)); circ(14, 10 - f, 2, COL(92, 46, 44));
        rect(5, 14, 2, 2, dk); rect(9, 14, 2, 2, dk); rect(5, 12, 6, 1, COL(44, 18, 20));
        shade(1.25f, 0.72f); break;
    case 5:   /* plague blob */
        ell(8, 9, 5, 4, COL(58, 62, 26)); circ(5, 8, 1, COL(86, 92, 40)); circ(11, 11, 1, COL(86, 92, 40));
        ell(8, 12, 3, 1 + f, COL(30, 14, 22)); circ(8, 5, 2, COL(70, 76, 32));
        shade(1.25f, 0.75f); break;
    case 6: { /* wraith */
        int x;
        tri(8, 1, 2, 13, 14, 13, COL(26, 24, 44));
        for (x = 2; x <= 14; x++) rect(x, 14, 1, 1 + ((x + f) & 1), COL(20, 18, 36));
        circ(8, 5, 3, COL(4, 3, 8));
        shade(1.2f, 0.7f); break; }
    case 7:   /* gargoyle golem */
        rect(3, 5, 10, 8, COL(52, 54, 66)); rect(5, 2, 6, 3, COL(66, 68, 80)); tri(5, 2, 4, 0, 7, 2, COL(44, 46, 58)); tri(11, 2, 12, 0, 9, 2, COL(44, 46, 58));
        rect(0, 6 + f, 3, 6, COL(44, 46, 58)); rect(13, 6 + (1 - f), 3, 6, COL(44, 46, 58));
        rect(4, 13, 3, 3, COL(40, 42, 52)); rect(9, 13, 3, 3, COL(40, 42, 52)); rect(7, 8, 2, 2, COL(30, 12, 14));
        shade(1.2f, 0.72f); break;
    }
    if (t != 3) outline(COL(6, 4, 10));
}
static void gen_mobs(void) {
    int t, f;
    for (t = 0; t < 8; t++) for (f = 0; f < 2; f++) { begin(SPR_MOB + t * 2 + f, 16, 16); mob(t, f); finish(); }
}

/* ---------------- bosses (art up to 28x28 in a 32x32 cell, drawn at 2x) ---------------- */
static void boss(int b) {
    unsigned dk = COL(14, 8, 18);
    switch (b) {
    case 0:   /* Lich King */
        tri(16, 10, 4, 30, 28, 30, COL(52, 24, 72)); rect(10, 22, 12, 2, COL(92, 48, 120));
        circ(16, 10, 6, COL(206, 200, 184)); rect(12, 9, 3, 3, COL(80, 255, 120)); rect(17, 9, 3, 3, COL(80, 255, 120)); rect(14, 14, 4, 2, dk);
        rect(9, 2, 14, 3, COL(150, 120, 44)); tri(9, 2, 11, -1, 13, 2, COL(150, 120, 44)); tri(15, 2, 16, -1, 17, 2, COL(150, 120, 44)); tri(19, 2, 21, -1, 23, 2, COL(150, 120, 44));
        rect(26, 6, 2, 22, COL(90, 66, 44)); circ(27, 5, 3, COL(80, 235, 120));
        shade(1.15f, 0.7f); break;
    case 1:   /* Bone Colossus */
        circ(16, 7, 6, COL(206, 200, 184)); rect(12, 6, 3, 3, dk); rect(17, 6, 3, 3, dk); px(13, 7, COL(255, 40, 40)); px(18, 7, COL(255, 40, 40)); rect(13, 11, 6, 2, COL(176, 170, 152));
        rect(4, 14, 24, 4, COL(198, 192, 174)); rect(15, 14, 2, 14, COL(184, 178, 160));
        { int i; for (i = 0; i < 4; i++) rect(8, 18 + i * 3, 16, 2, COL(198, 192, 174)); }
        rect(1, 14, 5, 14, COL(184, 178, 160)); rect(26, 14, 5, 14, COL(184, 178, 160)); circ(3, 29, 3, COL(206, 200, 184)); circ(29, 29, 3, COL(206, 200, 184));
        rect(8, 20, 3, 2, COL(120, 70, 50)); rect(21, 24, 3, 2, COL(120, 70, 50));
        shade(1.1f, 0.68f); break;
    case 2:   /* Inferno Drake */
        ell(14, 16, 11, 8, COL(112, 26, 24)); tri(20, 8, 29, 14, 20, 20, COL(132, 34, 28));
        tri(8, 8, 4, 0, 12, 8, COL(196, 186, 164)); tri(14, 7, 12, 0, 19, 8, COL(196, 186, 164));
        circ(14, 13, 2, COL(255, 200, 40)); px(14, 13, dk);
        rect(21, 17, 8, 2, COL(60, 12, 14)); tri(29, 15, 31, 18, 29, 21, COL(235, 120, 30)); tri(27, 17, 31, 20, 27, 23, COL(255, 190, 70));
        rect(8, 22, 14, 3, COL(84, 18, 18)); { int i; for (i = 0; i < 5; i++) px(7 + i * 3, 10, COL(170, 70, 40)); }
        shade(1.2f, 0.68f); break;
    case 3:   /* Frost Queen */
        tri(16, 10, 5, 31, 27, 31, COL(70, 96, 128)); rect(11, 22, 10, 2, COL(170, 196, 214));
        circ(16, 9, 5, COL(194, 198, 210)); rect(12, 9, 2, 2, COL(90, 190, 255)); rect(18, 9, 2, 2, COL(90, 190, 255));
        rect(10, 3, 12, 2, COL(160, 196, 220)); tri(10, 3, 11, -1, 12, 3, COL(160, 196, 220)); tri(15, 3, 16, -3, 17, 3, COL(160, 196, 220)); tri(20, 3, 21, -1, 22, 3, COL(160, 196, 220));
        rect(8, 8, 3, 14, COL(150, 170, 190)); rect(21, 8, 3, 14, COL(150, 170, 190));
        tri(27, 12, 30, 20, 24, 20, COL(130, 190, 230));
        shade(1.18f, 0.7f); break;
    case 4:   /* Void Eater */
        circ(16, 16, 11, COL(38, 12, 58)); circ(16, 16, 8, COL(54, 18, 84));
        ell(16, 15, 6, 4, COL(232, 226, 236)); circ(16, 15, 2, COL(220, 20, 50)); px(16, 15, dk);
        { int i; for (i = 0; i < 6; i++) { tri(5 + i * 4, 26, 7 + i * 4, 31, 9 + i * 4, 26, COL(30, 10, 48)); }
          rect(9, 23, 14, 2, COL(220, 218, 226)); for (i = 0; i < 5; i++) px(10 + i * 3, 24, dk); }
        line(3, 8, 0, 3, 2, COL(30, 10, 48)); line(29, 8, 31, 3, 2, COL(30, 10, 48));
        shade(1.25f, 0.7f); break;
    }
    outline(COL(10, 6, 14));
}
static void gen_bosses(void) { int b; for (b = 0; b < 5; b++) { begin(SPR_BOSS + b, 32, 32); boss(b); finish(); } }

/* ---------------- icons (16x16, dark framed) ---------------- */
static void frame_(unsigned bg, unsigned edge) {
    rect(0, 0, 16, 16, bg); rect(0, 0, 16, 1, edge); rect(0, 15, 16, 1, edge); rect(0, 0, 1, 16, edge); rect(15, 0, 1, 16, edge);
    px(0, 0, 0); px(15, 0, 0); px(0, 15, 0); px(15, 15, 0);
}
static void bolt_(int x, int y, unsigned c) { line(x + 3, y, x, y + 4, 1, c); line(x, y + 4, x + 3, y + 5, 1, c); line(x + 3, y + 5, x, y + 10, 1, c); }

static void icon(int s) {
    unsigned W = COL(255, 255, 255);
    switch (s) {
    case 0:  frame_(COL(16, 28, 52), COL(70, 130, 210)); line(3, 12, 11, 4, 2, COL(120, 200, 255)); circ(12, 3, 2, W); px(2, 13, COL(60, 120, 200)); px(4, 14, COL(60, 120, 200)); break;
    case 1:  frame_(COL(52, 22, 12), COL(220, 110, 40)); tri(3, 3, 6, 8, 9, 6, COL(255, 90, 30)); circ(9, 9, 4, COL(255, 150, 40)); circ(9, 9, 2, COL(255, 235, 120)); break;
    case 2:  frame_(COL(14, 34, 52), COL(120, 210, 240)); circ(8, 8, 6, COL(80, 170, 220)); circ(8, 8, 4, COL(14, 34, 52)); circ(8, 8, 2, COL(190, 240, 255)); break;
    case 3:  frame_(COL(40, 36, 10), COL(230, 210, 70)); bolt_(5, 2, COL(255, 245, 110)); bolt_(8, 3, COL(255, 255, 190)); break;
    case 4:  frame_(COL(34, 20, 52), COL(170, 110, 230)); circ(8, 8, 2, W); circ(4, 5, 2, COL(200, 130, 255)); circ(12, 5, 2, COL(200, 130, 255)); circ(8, 12, 2, COL(200, 130, 255)); break;
    case 5:  frame_(COL(40, 18, 14), COL(230, 90, 50)); line(3, 3, 9, 9, 2, COL(255, 150, 50)); line(5, 2, 10, 7, 1, COL(255, 220, 90)); circ(10, 10, 3, COL(190, 80, 50)); px(9, 9, COL(255, 200, 120)); break;
    case 6:  frame_(COL(46, 40, 20), COL(240, 220, 130)); circ(8, 8, 6, COL(240, 220, 130)); circ(8, 8, 4, COL(46, 40, 20)); rect(7, 5, 2, 6, COL(255, 245, 190)); rect(5, 7, 6, 2, COL(255, 245, 190)); break;
    case 7:  frame_(COL(16, 44, 30), COL(120, 230, 160)); line(2, 5, 12, 5, 1, COL(170, 255, 190)); line(4, 8, 13, 8, 1, COL(170, 255, 190)); line(2, 11, 10, 11, 1, COL(170, 255, 190)); px(13, 6, COL(170, 255, 190)); px(11, 12, COL(170, 255, 190)); break;
    case 8:  frame_(COL(14, 30, 54), COL(130, 200, 255)); tri(13, 2, 9, 5, 11, 7, W); line(3, 13, 11, 4, 2, COL(150, 215, 255)); tri(2, 14, 4, 11, 5, 14, COL(100, 170, 240)); break;
    case 9:  frame_(COL(20, 40, 14), COL(130, 220, 70)); circ(6, 8, 3, COL(110, 200, 60)); circ(10, 8, 3, COL(110, 200, 60)); circ(8, 6, 3, COL(140, 225, 80)); circ(8, 10, 3, COL(100, 185, 55)); px(6, 6, COL(230, 255, 190)); px(10, 11, COL(230, 255, 190)); break;
    case 10: frame_(COL(20, 10, 34), COL(160, 80, 230)); circ(8, 8, 6, COL(150, 80, 220)); circ(8, 8, 4, COL(8, 2, 16)); line(3, 5, 6, 3, 1, COL(220, 170, 255)); line(13, 11, 10, 13, 1, COL(220, 170, 255)); break;
    case 11: frame_(COL(40, 14, 40), COL(230, 110, 230)); rect(1, 6, 14, 4, COL(255, 120, 255)); rect(1, 7, 14, 2, W); circ(2, 8, 2, COL(255, 180, 255)); break;
    case 12: frame_(COL(36, 28, 16), COL(205, 165, 95)); tri(2, 14, 5, 5, 8, 14, COL(205, 165, 95)); tri(7, 14, 10, 3, 13, 14, COL(225, 185, 110)); px(10, 5, W); break;
    case 13: frame_(COL(44, 20, 10), COL(255, 130, 40)); tri(3, 5, 5, 2, 6, 7, COL(255, 120, 30)); tri(7, 8, 9, 5, 10, 10, COL(255, 160, 50)); tri(11, 11, 13, 8, 14, 13, COL(255, 210, 80)); break;
    case 14: frame_(COL(34, 28, 18), COL(255, 210, 130)); tri(8, 3, 3, 12, 13, 12, COL(235, 235, 255)); tri(8, 6, 6, 11, 10, 11, COL(120, 120, 180)); line(0, 8, 4, 10, 1, COL(255, 80, 80)); line(11, 9, 15, 6, 1, COL(80, 255, 120)); break;
    case 15: frame_(COL(14, 40, 40), COL(150, 255, 230)); circ(8, 6, 4, COL(190, 255, 240)); rect(4, 6, 9, 6, COL(190, 255, 240)); px(4, 12, 0); px(8, 12, 0); px(12, 12, 0); px(6, 6, COL(20, 60, 60)); px(10, 6, COL(20, 60, 60)); break;
    case 16: frame_(COL(46, 32, 12), COL(255, 190, 70)); line(3, 3, 12, 12, 3, COL(255, 190, 70)); line(3, 3, 3, 12, 2, COL(255, 210, 100)); line(3, 12, 12, 12, 2, COL(255, 210, 100)); break;
    case 17: frame_(COL(16, 30, 46), COL(200, 230, 255)); circ(8, 8, 6, COL(190, 225, 255)); circ(8, 8, 5, COL(16, 30, 46)); circ(8, 8, 3, COL(190, 225, 255)); circ(8, 8, 2, COL(16, 30, 46)); rect(8, 2, 6, 1, COL(16, 30, 46)); break;
    case 18: frame_(COL(40, 28, 18), COL(205, 150, 90)); line(2, 9, 14, 9, 1, COL(235, 190, 120)); line(5, 5, 8, 9, 1, COL(235, 190, 120)); line(11, 4, 9, 9, 1, COL(235, 190, 120)); rect(3, 11, 3, 3, COL(160, 110, 70)); rect(10, 11, 3, 3, COL(160, 110, 70)); break;
    case 19: frame_(COL(40, 16, 40), COL(230, 120, 220)); circ(8, 9, 4, COL(190, 70, 160)); tri(4, 6, 3, 2, 6, 5, COL(230, 120, 220)); tri(12, 6, 13, 2, 10, 5, COL(230, 120, 220)); px(6, 9, COL(255, 240, 90)); px(10, 9, COL(255, 240, 90)); break;
    case 20: frame_(COL(24, 28, 40), COL(210, 215, 230)); line(11, 2, 5, 14, 1, COL(150, 100, 60)); line(11, 2, 4, 3, 2, COL(225, 230, 245)); line(4, 3, 2, 8, 1, COL(225, 230, 245)); break;
    case 21: frame_(COL(14, 40, 44), COL(150, 240, 255)); circ(4, 4, 2, COL(150, 240, 255)); circ(12, 12, 2, COL(150, 240, 255)); line(4, 5, 8, 8, 1, COL(255, 255, 140)); line(8, 8, 9, 6, 1, COL(255, 255, 140)); line(9, 6, 12, 11, 1, COL(255, 255, 140)); break;
    case 22: frame_(COL(14, 38, 34), COL(120, 220, 200)); circ(8, 8, 6, COL(120, 220, 200)); circ(8, 8, 5, COL(14, 38, 34)); line(8, 8, 8, 4, 1, COL(255, 225, 120)); line(8, 8, 11, 9, 1, COL(255, 225, 120)); break;
    case 23: frame_(COL(46, 12, 20), COL(255, 90, 110)); circ(6, 6, 3, COL(240, 70, 90)); circ(10, 6, 3, COL(240, 70, 90)); tri(3, 8, 13, 8, 8, 14, COL(240, 70, 90)); px(5, 5, COL(255, 190, 200)); break;
    case 33: frame_(COL(44, 20, 10), COL(255, 120, 50)); tri(3, 12, 8, 2, 11, 12, COL(255, 110, 30)); line(2, 13, 13, 4, 2, COL(170, 255, 190)); circ(8, 9, 2, COL(255, 230, 110)); break;
    case 34: frame_(COL(14, 30, 52), COL(170, 225, 255)); line(8, 1, 8, 14, 1, COL(190, 235, 255)); line(2, 4, 13, 11, 1, COL(190, 235, 255)); line(2, 11, 13, 4, 1, COL(190, 235, 255)); circ(8, 8, 2, W); break;
    case 35: frame_(COL(40, 36, 12), COL(255, 255, 150)); bolt_(8, 2, COL(255, 245, 110)); circ(5, 11, 3, COL(255, 255, 190)); circ(5, 11, 1, W); break;
    case 36: frame_(COL(24, 40, 12), COL(150, 220, 60)); tri(8, 1, 3, 13, 13, 13, COL(120, 210, 50)); tri(8, 6, 5, 13, 11, 13, COL(230, 255, 120)); break;
    case 37: frame_(COL(30, 22, 52), COL(190, 150, 255)); circ(8, 8, 6, COL(190, 150, 255)); circ(8, 8, 5, COL(30, 22, 52)); circ(8, 8, 3, COL(190, 150, 255)); circ(8, 8, 2, COL(30, 22, 52)); px(2, 3, W); px(13, 12, W); break;
    case 38: frame_(COL(44, 16, 12), COL(255, 100, 40)); circ(9, 9, 5, COL(190, 70, 40)); circ(9, 9, 3, COL(255, 140, 60)); line(1, 1, 6, 6, 2, COL(255, 200, 80)); line(3, 11, 6, 9, 1, COL(255, 120, 40)); break;
    case 39: frame_(COL(18, 8, 32), COL(150, 80, 230)); circ(8, 8, 4, COL(4, 0, 10)); circ(8, 8, 6, COL(150, 80, 230)); circ(8, 8, 4, COL(4, 0, 10)); rect(0, 7, 16, 2, COL(255, 180, 255)); break;
    case 40: frame_(COL(46, 40, 16), COL(255, 230, 120)); circ(8, 8, 3, COL(255, 235, 130)); { int i; for (i = 0; i < 8; i++) { float a = i * 0.7854f; line(8 + (int)(cosf(a) * 4), 8 + (int)(sinf(a) * 4), 8 + (int)(cosf(a) * 7), 8 + (int)(sinf(a) * 7), 1, COL(255, 245, 170)); } } break;
    /* new base spells */
    case 24: frame_(COL(12, 8, 34), COL(120, 90, 255)); circ(8, 8, 6, COL(70, 50, 190)); circ(8, 8, 4, COL(12, 8, 34)); circ(8, 8, 2, COL(170, 150, 255)); px(8, 8, W); line(1, 2, 4, 5, 1, COL(200, 190, 255)); line(14, 13, 11, 10, 1, COL(200, 190, 255)); line(14, 2, 11, 5, 1, COL(200, 190, 255)); line(1, 13, 4, 10, 1, COL(200, 190, 255)); break;
    case 25: frame_(COL(42, 38, 14), COL(255, 235, 150)); line(3, 1, 7, 12, 1, COL(255, 250, 210)); tri(7, 14, 5, 10, 9, 10, W); line(8, 1, 11, 9, 1, COL(255, 240, 170)); tri(11, 12, 9, 8, 13, 8, COL(255, 250, 220)); line(12, 1, 13, 5, 1, COL(255, 235, 150)); break;
    case 26: frame_(COL(10, 6, 22), COL(130, 60, 210)); line(3, 1, 7, 12, 3, COL(150, 80, 230)); line(3, 1, 7, 12, 1, COL(4, 2, 10)); tri(7, 15, 4, 10, 10, 10, COL(150, 80, 230)); tri(7, 13, 5, 10, 9, 10, COL(4, 2, 10)); line(11, 1, 13, 7, 2, COL(150, 80, 230)); line(11, 1, 13, 7, 1, COL(4, 2, 10)); break;
    case 27: frame_(COL(40, 6, 12), COL(220, 40, 70)); line(2, 13, 5, 9, 2, COL(230, 40, 70)); line(5, 9, 9, 10, 2, COL(230, 40, 70)); line(9, 10, 11, 5, 2, COL(230, 40, 70)); tri(11, 2, 9, 6, 14, 6, COL(255, 150, 160)); px(6, 7, COL(255, 120, 130)); break;
    case 28: frame_(COL(36, 4, 10), COL(200, 20, 50)); { int i; for (i = 0; i < 5; i++) { float a1 = -1.5708f + i * 2.5133f, a2 = -1.5708f + (i + 2) % 5 * 1.2566f * 2; line(8 + (int)(cosf(a1) * 5.5f), 8 + (int)(sinf(a1) * 5.5f), 8 + (int)(cosf(a2) * 5.5f), 8 + (int)(sinf(a2) * 5.5f), 1, COL(255, 70, 90)); } } circ(8, 8, 7, 0); circ(8, 8, 1, COL(255, 200, 210)); break;
    case 29: frame_(COL(20, 24, 38), COL(200, 215, 240)); line(12, 14, 6, 3, 1, COL(150, 100, 60)); { float t; for (t = 0.0f; t < 3.0f; t += 0.2f) rect(3 + (int)(sinf(t * 0.52f) * 9), 2 + (int)((1.0f - cosf(t * 0.52f)) * 4.0f), 2, 2, COL(235, 242, 255)); } px(2, 8, COL(255, 255, 255)); break;
    case 30: frame_(COL(18, 26, 44), COL(170, 200, 255)); line(8, 1, 8, 10, 2, COL(225, 238, 255)); tri(8, 0, 6, 3, 10, 3, W); rect(5, 11, 7, 1, COL(255, 210, 110)); rect(8, 12, 1, 2, COL(160, 110, 60)); line(2, 12, 6, 6, 1, COL(150, 185, 255)); line(14, 12, 10, 6, 1, COL(150, 185, 255)); break;
    case 31: frame_(COL(44, 38, 16), COL(255, 245, 200)); rect(1, 11, 14, 1, COL(255, 240, 190)); { int i; circ(8, 11, 4, COL(255, 240, 160)); circ(8, 11, 2, W); for (i = 0; i < 5; i++) { float a = -3.1416f + i * 0.7854f; line(8 + (int)(cosf(a) * 5), 11 + (int)(sinf(a) * 5), 8 + (int)(cosf(a) * 7), 11 + (int)(sinf(a) * 7), 1, COL(255, 250, 210)); } } rect(0, 12, 16, 4, COL(44, 38, 16)); break;
    case 32: frame_(COL(14, 6, 24), COL(130, 50, 190)); rect(5, 11, 6, 4, COL(40, 14, 70)); line(5, 11, 4, 4, 1, COL(150, 80, 230)); line(7, 11, 7, 2, 1, COL(150, 80, 230)); line(9, 11, 10, 3, 1, COL(150, 80, 230)); line(11, 11, 13, 5, 1, COL(150, 80, 230)); px(4, 3, COL(255, 140, 255)); px(7, 1, COL(255, 140, 255)); px(10, 2, COL(255, 140, 255)); break;
    /* new combination spells */
    case 41: frame_(COL(28, 22, 40), COL(210, 170, 255)); line(3, 14, 8, 1, 2, COL(255, 240, 170)); line(13, 14, 8, 1, 2, COL(120, 60, 200)); tri(8, 0, 6, 4, 10, 4, W); circ(8, 9, 2, COL(40, 20, 70)); break;
    case 42: frame_(COL(40, 8, 14), COL(255, 60, 80)); line(12, 14, 6, 3, 1, COL(150, 100, 60)); { float t; for (t = 0.0f; t < 3.0f; t += 0.2f) rect(3 + (int)(sinf(t * 0.52f) * 9), 2 + (int)((1.0f - cosf(t * 0.52f)) * 4.0f), 2, 2, COL(255, 90, 100)); } circ(4, 12, 2, COL(230, 20, 50)); tri(4, 8, 2, 11, 6, 11, COL(230, 20, 50)); break;
    case 43: frame_(COL(16, 12, 40), COL(150, 150, 255)); circ(8, 8, 6, COL(60, 50, 170)); circ(8, 8, 4, COL(16, 12, 40)); line(8, 2, 8, 9, 1, COL(235, 240, 255)); tri(8, 1, 7, 3, 9, 3, W); line(3, 11, 7, 8, 1, COL(190, 200, 255)); line(13, 11, 9, 8, 1, COL(190, 200, 255)); circ(8, 9, 1, W); break;
    /* passives */
    case 44: frame_(COL(46, 16, 16), COL(240, 80, 70)); rect(4, 7, 8, 6, COL(240, 100, 80)); rect(5, 4, 2, 4, COL(240, 100, 80)); rect(8, 4, 2, 4, COL(240, 100, 80)); rect(11, 6, 2, 3, COL(240, 100, 80)); break;
    case 45: frame_(COL(40, 36, 12), COL(255, 230, 90)); tri(3, 3, 8, 8, 3, 13, COL(255, 235, 110)); tri(8, 3, 13, 8, 8, 13, COL(255, 235, 110)); break;
    case 46: frame_(COL(16, 40, 30), COL(120, 240, 180)); tri(2, 12, 6, 3, 8, 12, COL(160, 255, 210)); tri(6, 12, 11, 3, 14, 12, COL(120, 230, 170)); break;
    case 47: frame_(COL(18, 30, 48), COL(130, 190, 255)); line(2, 8, 13, 8, 1, COL(170, 215, 255)); tri(1, 8, 4, 5, 4, 11, COL(170, 215, 255)); tri(14, 8, 11, 5, 11, 11, COL(170, 215, 255)); line(8, 2, 8, 13, 1, COL(170, 215, 255)); break;
    case 48: frame_(COL(46, 14, 22), COL(255, 90, 120)); circ(6, 6, 3, COL(240, 70, 100)); circ(10, 6, 3, COL(240, 70, 100)); tri(3, 8, 13, 8, 8, 14, COL(240, 70, 100)); px(5, 5, COL(255, 190, 200)); break;
    case 49: frame_(COL(30, 24, 40), COL(200, 200, 230)); rect(3, 3, 3, 9, COL(235, 70, 70)); rect(10, 3, 3, 9, COL(235, 70, 70)); rect(3, 10, 10, 3, COL(210, 210, 230)); rect(3, 3, 3, 2, COL(240, 240, 255)); rect(10, 3, 3, 2, COL(240, 240, 255)); break;
    case 50: frame_(COL(18, 30, 48), COL(130, 190, 255)); tri(3, 3, 13, 3, 8, 14, COL(120, 170, 235)); tri(5, 4, 11, 4, 8, 11, COL(190, 220, 255)); break;
    case 51: frame_(COL(16, 40, 24), COL(120, 230, 140)); rect(6, 3, 4, 10, COL(140, 240, 160)); rect(3, 6, 10, 4, COL(140, 240, 160)); break;
    /* relics */
    case 52: frame_(COL(46, 14, 14), COL(220, 70, 70)); line(8, 1, 8, 5, 1, COL(240, 200, 100)); circ(8, 9, 4, COL(200, 40, 50)); px(7, 8, COL(255, 180, 180)); break;
    case 53: frame_(COL(14, 40, 28), COL(90, 210, 130)); circ(8, 8, 6, COL(70, 190, 120)); circ(8, 8, 3, COL(14, 40, 28)); circ(8, 8, 1, COL(70, 190, 120)); break;
    case 54: frame_(COL(18, 22, 46), COL(150, 170, 255)); circ(8, 8, 5, COL(220, 230, 255)); circ(11, 7, 4, COL(18, 22, 46)); break;
    case 55: frame_(COL(18, 36, 40), COL(150, 230, 230)); line(3, 13, 12, 3, 2, COL(190, 245, 245)); line(5, 11, 9, 11, 1, COL(150, 230, 230)); line(7, 8, 11, 8, 1, COL(150, 230, 230)); line(9, 5, 12, 5, 1, COL(150, 230, 230)); break;
    case 56: frame_(COL(34, 28, 20), COL(240, 220, 130)); ell(8, 8, 6, 3, W); circ(8, 8, 2, COL(60, 170, 200)); px(8, 8, COL(10, 10, 20)); break;
    case 57: frame_(COL(26, 14, 40), COL(170, 90, 240)); tri(8, 1, 4, 10, 12, 10, COL(170, 100, 240)); tri(4, 10, 12, 10, 8, 15, COL(110, 50, 180)); px(7, 5, COL(240, 200, 255)); break;
    case 58: frame_(COL(44, 20, 10), COL(255, 150, 50)); tri(8, 1, 4, 13, 12, 13, COL(255, 120, 30)); tri(8, 6, 6, 13, 10, 13, COL(255, 220, 90)); break;
    case 59: frame_(COL(40, 32, 10), COL(240, 200, 70)); ell(8, 9, 4, 5, COL(240, 200, 70)); circ(8, 4, 2, COL(250, 220, 100)); line(8, 5, 8, 14, 1, COL(170, 130, 30)); line(2, 6, 5, 8, 1, COL(240, 200, 70)); line(14, 6, 11, 8, 1, COL(240, 200, 70)); break;
    }
}
static void gen_icons(void) { int s; for (s = 0; s < 60; s++) { begin(SPR_ICON + s, 16, 16); icon(s); finish(); } }

/* mutation badges: tiny symbols for the 18 upgrade modifiers */
static void badge(int m) {
    unsigned W = COL(255, 255, 255);
    frame_(COL(24, 20, 36), COL(150, 130, 190));
    switch (m) {
    case 0:  line(2, 8, 13, 8, 1, COL(220, 230, 255)); tri(13, 5, 14, 8, 13, 11, W); rect(7, 4, 2, 8, COL(150, 130, 190)); break;                    /* pierce */
    case 1:  line(8, 13, 8, 8, 1, W); line(8, 8, 3, 3, 1, W); line(8, 8, 13, 3, 1, W); px(3, 3, COL(255, 220, 120)); px(13, 3, COL(255, 220, 120)); break;   /* split */
    case 2:  circ(5, 8, 3, COL(180, 240, 255)); circ(11, 8, 3, COL(180, 240, 255)); circ(5, 8, 1, COL(24, 20, 36)); circ(11, 8, 1, COL(24, 20, 36)); rect(6, 8, 4, 1, COL(180, 240, 255)); break; /* chain */
    case 3:  tri(8, 2, 4, 13, 12, 13, COL(255, 120, 40)); tri(8, 7, 6, 13, 10, 13, COL(255, 220, 90)); break;                                             /* burn */
    case 4:  line(8, 2, 8, 13, 1, COL(190, 235, 255)); line(3, 5, 13, 10, 1, COL(190, 235, 255)); line(3, 10, 13, 5, 1, COL(190, 235, 255)); break;     /* freeze */
    case 5:  bolt_(6, 2, COL(255, 245, 110)); break;                                                                                                       /* shock */
    case 6:  { int i; for (i = 0; i < 8; i++) { float a = i * 0.7854f; line(8, 8, 8 + (int)(cosf(a) * 6), 8 + (int)(sinf(a) * 6), 1, COL(255, 170, 60)); } circ(8, 8, 2, W); } break; /* explode */
    case 7:  circ(8, 8, 5, COL(24, 20, 36)); circ(8, 8, 5, COL(255, 110, 110)); circ(8, 8, 3, COL(24, 20, 36)); rect(7, 1, 2, 14, COL(255, 110, 110)); rect(1, 7, 14, 2, COL(255, 110, 110)); circ(8, 8, 1, W); break; /* seek */
    case 8:  rect(3, 5, 10, 8, COL(150, 150, 170)); rect(5, 3, 6, 3, COL(150, 150, 170)); rect(6, 4, 4, 1, COL(24, 20, 36)); break;                        /* heavy */
    case 9:  tri(2, 3, 7, 8, 2, 13, COL(255, 235, 110)); tri(8, 3, 13, 8, 8, 13, COL(255, 235, 110)); break;                                              /* swift */
    case 10: circ(8, 8, 6, COL(150, 190, 255)); circ(8, 8, 5, COL(24, 20, 36)); circ(8, 8, 3, COL(150, 190, 255)); circ(8, 8, 2, COL(24, 20, 36)); break;/* echo */
    case 11: circ(8, 10, 4, COL(240, 60, 90)); tri(8, 2, 4, 9, 12, 9, COL(240, 60, 90)); px(7, 9, COL(255, 190, 200)); break;                             /* vampiric */
    case 12: ell(8, 11, 6, 3, COL(120, 220, 80)); ell(8, 10, 4, 2, COL(170, 255, 120)); px(5, 6, COL(170, 255, 120)); px(10, 5, COL(170, 255, 120)); break; /* linger */
    case 13: circ(8, 8, 6, COL(170, 90, 240)); circ(8, 8, 4, COL(24, 20, 36)); circ(8, 8, 2, COL(170, 90, 240)); break;                                   /* gravity */
    case 14: circ(4, 8, 2, W); circ(8, 5, 2, W); circ(8, 11, 2, W); circ(12, 8, 2, W); break;                                                             /* multishot */
    case 15: { int i; for (i = 0; i < 4; i++) { float a = i * 1.5708f; tri(8, 8, 8 + (int)(cosf(a) * 7), 8 + (int)(sinf(a) * 7), 8 + (int)(cosf(a + 0.5f) * 3), 8 + (int)(sinf(a + 0.5f) * 3), COL(255, 215, 80)); } } break; /* crit */
    case 16: line(2, 8, 11, 8, 2, COL(255, 150, 90)); tri(14, 8, 10, 4, 10, 12, COL(255, 150, 90)); break;                                               /* knockback */
    case 17: line(2, 8, 14, 8, 1, COL(150, 230, 255)); tri(1, 8, 4, 5, 4, 11, COL(150, 230, 255)); tri(14, 8, 11, 5, 11, 11, COL(150, 230, 255)); break; /* wide */
    case 18: circ(8, 7, 4, COL(215, 210, 195)); rect(6, 6, 2, 2, COL(14, 8, 18)); rect(9, 6, 2, 2, COL(14, 8, 18)); rect(6, 11, 5, 3, COL(215, 210, 195)); px(7, 12, COL(14, 8, 18)); px(9, 12, COL(14, 8, 18)); break;   /* execute */
    case 19: circ(8, 8, 3, COL(255, 150, 50)); { int i; for (i = 0; i < 8; i++) { float a = i * 0.7854f; px(8 + (int)(cosf(a) * 6), 8 + (int)(sinf(a) * 6), COL(255, 210, 90)); } } circ(8, 8, 1, COL(255, 255, 220)); break;      /* death blast */
    case 20: ell(8, 8, 6, 4, COL(190, 120, 240)); circ(8, 8, 2, COL(24, 20, 36)); px(8, 8, COL(255, 80, 120)); line(2, 8, 4, 8, 1, COL(190, 120, 240)); break;      /* curse */
    case 21: tri(8, 2, 4, 10, 12, 10, COL(140, 235, 200)); circ(8, 10, 4, COL(110, 215, 185)); px(7, 9, COL(255, 255, 255)); break;                                   /* souls */
    }
}
static void gen_badges(void) { int m; for (m = 0; m < 22; m++) { begin(SPR_BADGE + m, 16, 16); badge(m); finish(); } }

/* ---------------- ground tiles (16x16, drawn at 2x) ---------------- */
static void tile(int st, int v) {
    static const unsigned base[5] = {COL(30, 36, 30), COL(44, 42, 54), COL(50, 42, 40), COL(58, 72, 88), COL(24, 14, 34)};
    static const unsigned alt[5]  = {COL(46, 36, 30), COL(24, 18, 30), COL(72, 26, 20), COL(38, 52, 70), COL(74, 20, 46)};
    unsigned b = (v == 4) ? alt[st] : base[st];
    int x, y, i, seed = st * 7 + v;
    for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) px(x, y, mul(b, 0.88f + (float)(hash(x, y, seed) & 15) / 70.0f));
    switch (st) {
    case 0:   /* cursed hollow */
        if (v == 1) for (i = 0; i < 5; i++) { unsigned h = hash(i, 3, 11); int tx = 2 + (int)(h & 11), ty = 4 + (int)((h >> 8) & 9); unsigned c = COL(62, 74, 46); line(tx, ty, tx + 1, ty - 3, 1, c); px(tx - 1, ty - 2, c); }
        if (v == 2) for (i = 0; i < 3; i++) { unsigned h = hash(i, 5, 12); int tx = 2 + (int)(h & 11), ty = 2 + (int)((h >> 8) & 11); line(tx, ty, tx + 2, ty + 1, 1, COL(190, 180, 158)); px(tx + 3, ty + 1, COL(190, 180, 158)); }
        if (v == 3) { ell(8, 8, 5, 3, COL(14, 20, 28)); ell(7, 7, 2, 1, COL(30, 42, 56)); }
        if (v == 4) for (i = 0; i < 6; i++) { unsigned h = hash(i, 4, 14); px((int)(h & 15), (int)((h >> 8) & 15), COL(96, 84, 70)); }
        break;
    case 1:   /* sunken crypt */
        rect(0, 0, 16, 1, COL(26, 24, 34)); rect(0, 0, 1, 16, COL(26, 24, 34)); rect(8, 8, 8, 1, COL(32, 30, 42)); rect(8, 0, 1, 8, COL(32, 30, 42));
        if (v == 1) { line(3, 3, 8, 7, 1, COL(18, 16, 26)); line(8, 7, 7, 13, 1, COL(18, 16, 26)); line(8, 7, 12, 8, 1, COL(18, 16, 26)); }
        if (v == 2) { ell(7, 8, 4, 3, COL(74, 14, 20)); ell(10, 10, 2, 1, COL(96, 20, 26)); px(5, 6, COL(60, 10, 16)); }
        if (v == 3) { rect(7, 4, 2, 8, COL(120, 30, 44)); rect(4, 7, 8, 2, COL(120, 30, 44)); circ(8, 8, 1, COL(190, 60, 70)); }
        break;
    case 2:   /* ashen battlefield */
        if (v == 1) { line(2, 3, 8, 8, 1, COL(210, 84, 24)); line(8, 8, 13, 6, 1, COL(230, 120, 30)); line(8, 8, 7, 14, 1, COL(170, 60, 20)); }
        if (v == 2) for (i = 0; i < 4; i++) { unsigned h = hash(i, 6, 31); circ(2 + (int)(h & 11), 2 + (int)((h >> 8) & 11), 1, COL(80, 70, 66)); }
        if (v == 3) for (i = 0; i < 3; i++) { unsigned h = hash(i, 9, 33); line(1 + (int)(h & 7), 2 + (int)((h >> 8) & 11), 6 + (int)(h & 7), 3 + (int)((h >> 8) & 11), 1, COL(150, 140, 134)); }
        if (v == 4) for (i = 0; i < 6; i++) { unsigned h = hash(i, 7, 32); px((int)(h & 15), (int)((h >> 8) & 15), COL(255, 150, 40)); }
        break;
    case 3:   /* frozen sepulcher */
        if (v == 1) for (i = 0; i < 5; i++) { unsigned h = hash(i, 8, 41); px((int)(h & 15), (int)((h >> 8) & 15), COL(190, 210, 230)); }
        if (v == 2) { line(2, 12, 7, 6, 1, COL(160, 186, 208)); line(7, 6, 13, 4, 1, COL(160, 186, 208)); line(7, 6, 9, 12, 1, COL(50, 66, 86)); }
        if (v == 3) { int xx, yy; for (yy = 0; yy < 16; yy++) for (xx = 0; xx < 16; xx++) px(xx, yy, mul(gp(xx, yy), 0.84f)); }
        if (v == 4) { line(2, 4, 8, 4, 1, COL(70, 96, 124)); line(5, 10, 13, 10, 1, COL(70, 96, 124)); }
        break;
    case 4:   /* abyssal rift */
        for (i = 0; i < 3; i++) { unsigned h = hash(i, 1, 51); px((int)(h & 15), (int)((h >> 8) & 15), COL(170, 140, 220)); }
        if (v == 1) { circ(8, 8, 5, COL(52, 14, 40)); circ(8, 8, 4, COL(24, 14, 34)); line(2, 8, 14, 8, 1, COL(170, 30, 70)); line(8, 2, 8, 14, 1, COL(170, 30, 70)); circ(8, 8, 1, COL(235, 90, 120)); }
        if (v == 2) { line(2, 14, 7, 7, 1, COL(120, 60, 200)); line(7, 7, 13, 3, 1, COL(120, 60, 200)); }
        if (v == 4) for (i = 0; i < 4; i++) { unsigned h = hash(i, 5, 52); tri(2 + (int)(h & 9), 12, 4 + (int)(h & 9), 5, 6 + (int)(h & 9), 12, COL(170, 40, 90)); }
        break;
    }
}
static void gen_tiles(void) { int s, v; for (s = 0; s < 5; s++) for (v = 0; v < 5; v++) { begin(SPR_TILE + s * 5 + v, 16, 16); tile(s, v); finish(); } }

/* ---------------- props (16x32 cells, art anchored at the bottom, 2 animation frames) ---------------- */
static void prop(int st, int k, int f) {
    int sw = f;
    unsigned stone = COL(96, 98, 108), dstone = COL(62, 64, 76), bone = COL(198, 190, 170), dk = COL(14, 8, 18);
    switch (st * 5 + k) {
    case 0:  rect(7, 12, 3, 18, COL(44, 32, 30)); line(8, 18, 3 + sw, 9, 1, COL(44, 32, 30)); line(8, 15, 13 - sw, 6, 1, COL(44, 32, 30)); line(8, 21, 12, 15, 1, COL(44, 32, 30)); line(3 + sw, 9, 2 + sw, 6, 1, COL(44, 32, 30)); line(13 - sw, 6, 14 - sw, 3, 1, COL(44, 32, 30)); line(5, 12, 4, 10, 1, COL(44, 32, 30)); break;
    case 1:  rect(5, 16, 6, 14, stone); rect(6, 14, 4, 2, stone); rect(7, 18, 2, 6, dk); rect(5, 20, 6, 2, dk); px(6, 28, COL(60, 84, 52)); px(10, 27, COL(60, 84, 52)); break;
    case 2:  circ(5, 27, 3, bone); circ(11, 28, 3, bone); circ(8, 24, 3, bone); px(4, 27, dk); px(6, 27, dk); px(10, 28, dk); px(12, 28, dk); px(7, 24, dk); px(9, 24, dk); line(2, 30, 14, 30, 1, COL(170, 162, 142)); break;
    case 3:  ell(8, 26, 6, 4, COL(24, 34, 26)); { int i; for (i = 0; i < 5; i++) { line(3 + i * 2, 28, 3 + i * 2 + (f ? 1 : 0), 22 + (i & 1), 1, COL(150, 30, 40)); } } ell(8, 26, 4, 2, COL(36, 50, 34)); break;
    case 4:  rect(7, 12, 2, 18, COL(40, 40, 48)); rect(4, 6, 8, 7, COL(30, 30, 38)); rect(5, 7, 6, 5, f ? COL(150, 255, 170) : COL(90, 210, 120)); rect(7, 8, 2, 3, COL(230, 255, 230)); rect(5, 5, 6, 1, COL(40, 40, 48)); break;
    case 5:  rect(5, 12, 6, 18, COL(110, 108, 124)); tri(5, 12, 8, 6, 11, 12, COL(110, 108, 124)); rect(4, 28, 8, 2, COL(80, 78, 94)); line(7, 14, 8, 22, 1, COL(48, 46, 60)); break;
    case 6:  rect(2, 21, 12, 9, COL(96, 94, 112)); rect(1, 19, 14, 3, COL(120, 118, 136)); circ(8, 25, 2, bone); px(7, 25, dk); px(9, 25, dk); rect(7, 27, 2, 1, dk); break;
    case 7:  ell(5, 28, 3, 1, bone); ell(11, 27, 3, 1, bone); circ(8, 25, 3, bone); px(7, 25, dk); px(9, 25, dk); line(3, 24, 6, 22, 1, bone); line(12, 25, 14, 22, 1, bone); break;
    case 8:  rect(7, 14, 2, 16, COL(90, 76, 56)); rect(3, 12, 10, 2, COL(90, 76, 56)); rect(3, 8 + f, 2, 4 - f, f ? COL(255, 200, 80) : COL(255, 120, 30)); rect(7, 7 + f, 2, 5 - f, f ? COL(255, 220, 110) : COL(255, 150, 40)); rect(11, 8 + f, 2, 4 - f, f ? COL(255, 200, 80) : COL(255, 120, 30)); break;
    case 9:  ell(8, 25, 5, 5, dstone); tri(3, 22, 1, 15, 6, 20, dstone); tri(13, 22, 15, 15, 10, 20, dstone); circ(8, 18, 3, stone); px(7, 18, COL(255, 40, 40)); px(9, 18, COL(255, 40, 40)); tri(6, 16, 5, 12, 8, 15, dstone); tri(10, 16, 11, 12, 8, 15, dstone); break;
    case 10: rect(7, 14, 2, 16, COL(30, 24, 24)); line(8, 18, 3, 12, 1, COL(30, 24, 24)); line(8, 16, 13, 10, 1, COL(30, 24, 24)); line(8, 22, 12, 19, 1, COL(30, 24, 24)); px(3, 11 + f, COL(255, 110, 40)); px(13, 9 + f, COL(255, 150, 50)); px(8, 13, COL(255, 90, 30)); break;
    case 11: rect(5, 22, 6, 2, COL(70, 62, 62)); rect(7, 24, 2, 6, COL(70, 62, 62)); rect(4, 21, 8, 1, COL(110, 100, 96)); tri(5, 21, 8, 12 - f, 11, 21, f ? COL(255, 200, 70) : COL(255, 120, 30)); tri(6, 21, 8, 16, 10, 21, COL(255, 230, 130)); break;
    case 12: rect(7, 6, 2, 24, COL(96, 76, 56)); tri(9, 6, 15 - f, 9, 9, 15 + f, COL(112, 20, 28)); line(9, 15 + f, 13 - f, 17, 1, COL(112, 20, 28)); tri(6, 6, 8, 2, 10, 6, COL(190, 190, 202)); break;
    case 13: rect(7, 12, 2, 18, COL(96, 76, 56)); circ(8, 10, 3, bone); px(7, 10, dk); px(9, 10, dk); rect(7, 12, 2, 1, dk); ell(8, 29, 4, 1, COL(80, 70, 62)); break;
    case 14: ell(8, 27, 7, 3, COL(80, 70, 66)); ell(6, 26, 3, 1, bone); line(10, 24, 13, 27, 1, bone); circ(11, 26, 2, COL(110, 112, 124)); px(11, 26, COL(60, 60, 70)); break;
    case 15: rect(7, 10, 3, 20, COL(64, 66, 76)); line(8, 16, 3, 9, 1, COL(64, 66, 76)); line(8, 14, 13, 8, 1, COL(64, 66, 76)); line(8, 20, 13, 16, 1, COL(64, 66, 76)); px(3, 8, COL(190, 215, 235)); px(13, 7, COL(190, 215, 235)); if (f) px(8, 9, COL(255, 255, 255)); break;
    case 16: rect(3, 8, 10, 22, COL(86, 124, 156)); rect(4, 9, 8, 20, COL(40, 54, 74)); circ(8, 14, 2, COL(30, 30, 40)); rect(7, 16, 2, 8, COL(30, 30, 40)); rect(5, 18, 6, 1, COL(30, 30, 40)); rect(3, 8, 10, 1, COL(170, 204, 230)); if (f) px(5, 12, COL(255, 255, 255)); break;
    case 17: tri(4, 29, 6, 14 - f, 9, 29, COL(84, 120, 156)); tri(8, 29, 11, 10, 13, 29, COL(110, 150, 186)); tri(2, 29, 3, 21, 5, 29, COL(66, 100, 134)); if (f) px(10, 12, COL(255, 255, 255)); break;
    case 18: ell(8, 27, 7, 3, COL(150, 170, 190)); ell(8, 25, 5, 2, COL(176, 194, 210)); break;
    case 19: rect(5, 16, 6, 14, COL(120, 150, 176)); rect(6, 14, 4, 2, COL(120, 150, 176)); rect(7, 18, 2, 6, COL(40, 54, 74)); rect(5, 20, 6, 2, COL(40, 54, 74)); px(6, 17, COL(200, 220, 240)); break;
    case 20: tri(8, 6 + 2 * f, 4, 15 + 2 * f, 12, 15 + 2 * f, COL(170, 30, 70)); tri(4, 15 + 2 * f, 12, 15 + 2 * f, 8, 25 + 2 * f, COL(100, 14, 50)); px(7, 12 + 2 * f, COL(255, 150, 170)); break;
    case 21: line(8, 30, 8, 18, 1, COL(60, 24, 70)); line(8, 24, 4, 20, 1, COL(60, 24, 70)); ell(8, 14, 5, f ? 1 : 4, COL(236, 230, 238)); if (!f) { circ(8, 14, 2, COL(210, 20, 50)); px(8, 14, dk); } break;
    case 22: rect(4, 14, 8, 16, COL(52, 44, 64)); rect(5, 15, 6, 14, COL(36, 30, 46)); rect(7, 18, 2, 1, f ? COL(255, 120, 150) : COL(190, 40, 80)); rect(6, 21, 4, 1, f ? COL(255, 120, 150) : COL(190, 40, 80)); rect(7, 24, 2, 1, COL(190, 40, 80)); circ(8, 16, 1, COL(190, 40, 80)); break;
    case 23: line(8, 30, 6, 24, 1, COL(60, 24, 70)); line(6, 24, 10, 18, 1, COL(60, 24, 70)); line(10, 18, 7 + f, 12, 1, COL(86, 30, 96)); line(4, 29, 2, 22, 1, COL(60, 24, 70)); line(12, 29, 14, 22, 1, COL(60, 24, 70)); circ(7 + f, 11, 1, COL(210, 90, 140)); break;
    case 24: rect(2, 24, 12, 6, COL(70, 64, 80)); rect(3, 22, 10, 2, COL(96, 90, 108)); circ(8, 20, 3, bone); px(7, 20, dk); px(9, 20, dk); tri(4, 20, 5, 14 - f, 7, 20, f ? COL(220, 100, 255) : COL(160, 50, 220)); tri(9, 20, 11, 15 + f, 12, 20, COL(160, 50, 220)); break;
    }
    shade(1.1f, 0.78f); outline(COL(10, 6, 14));
}
static void gen_props(void) { int i, f; for (i = 0; i < 25; i++) for (f = 0; f < 2; f++) { begin(SPR_PROP + i * 2 + f, 16, 32); prop(i / 5, i % 5, f); finish(); } }

/* ---------------- directional shots, boomerang, familiar, ghost ---------------- */
static void dirspr(int kind, int d) {
    float a = d * 0.7853982f, cx = cosf(a), cy = sinf(a);
    int i;
    unsigned W = COL(255, 255, 255), L = COL(215, 235, 255);
    if (kind == 0) {                                          /* lance */
        for (i = -6; i <= 5; i++) rect(8 + (int)(cx * i), 8 + (int)(cy * i), 2, 2, i > 2 ? W : L);
        tri(8 + (int)(cx * 8), 8 + (int)(cy * 8), 8 + (int)(cx * 4 - cy * 3), 8 + (int)(cy * 4 + cx * 3), 8 + (int)(cx * 4 + cy * 3), 8 + (int)(cy * 4 - cx * 3), W);
        for (i = -7; i <= -4; i++) px(8 + (int)(cx * i) + 1, 8 + (int)(cy * i) + 1, COL(150, 190, 235));
    } else {                                                  /* crescent blade (kind 1) / scythe (kind 2) */
        float c0x = 8 - cx * 3, c0y = 8 - cy * 3, t;
        for (t = -1.2f; t <= 1.2f; t += 0.12f) rect((int)(c0x + cosf(a + t) * 7), (int)(c0y + sinf(a + t) * 7), 2, 2, W);
        for (t = -0.9f; t <= 0.9f; t += 0.18f) px((int)(c0x + cosf(a + t) * 5.5f) + 1, (int)(c0y + sinf(a + t) * 5.5f) + 1, L);
        if (kind == 2) line(8, 8, 8 - (int)(cx * 7), 8 - (int)(cy * 7), 1, COL(180, 130, 80));
    }
}
static void gen_dirs(void) { int k, d; for (k = 0; k < 3; k++) for (d = 0; d < 8; d++) { begin(SPR_DIR + k * 8 + d, 16, 16); dirspr(k, d); finish(); } }
static void gen_misc(void) {
    int k;
    for (k = 0; k < 4; k++) {                                 /* boomerang */
        float a = k * 0.3927f;
        begin(SPR_BOOM + k, 16, 16);
        line(8, 8, 8 + (int)(cosf(a) * 6), 8 + (int)(sinf(a) * 6), 2, COL(255, 255, 255));
        line(8, 8, 8 + (int)(cosf(a + 1.9f) * 6), 8 + (int)(sinf(a + 1.9f) * 6), 2, COL(255, 255, 255));
        circ(8, 8, 1, COL(255, 235, 170)); finish();
    }
    for (k = 0; k < 2; k++) {                                 /* familiar imp */
        begin(SPR_IMP + k, 16, 16);
        if (!k) { tri(6, 8, 0, 3, 5, 10, COL(160, 60, 150)); tri(10, 8, 15, 3, 11, 10, COL(160, 60, 150)); }
        else { tri(6, 8, 0, 10, 5, 12, COL(160, 60, 150)); tri(10, 8, 15, 10, 11, 12, COL(160, 60, 150)); }
        circ(8, 8, 3, COL(210, 90, 190)); tri(5, 6, 4, 2, 7, 5, COL(240, 150, 230)); tri(11, 6, 12, 2, 9, 5, COL(240, 150, 230));
        px(7, 8, COL(255, 240, 90)); px(9, 8, COL(255, 240, 90)); line(8, 11, 11, 13 + k, 1, COL(210, 90, 190));
        shade(1.15f, 0.85f); outline(OUTC); finish();
    }
    for (k = 0; k < 2; k++) {                                 /* spirit guardian ghost */
        int x;
        begin(SPR_GHOST + k, 16, 16);
        circ(8, 6, 4, COL(255, 255, 255)); rect(4, 6, 9, 7, COL(255, 255, 255));
        for (x = 4; x <= 12; x++) rect(x, 13, 1, 1 + (((x + k) & 1) ? 1 : 0), COL(255, 255, 255));
        px(6, 6, COL(40, 70, 80)); px(10, 6, COL(40, 70, 80)); rect(7, 9, 3, 1, COL(40, 70, 80));
        shade(1.1f, 0.85f); outline(COL(40, 90, 100)); finish();
    }
}


static void gen_swords(void) {                                /* spectral sword, 8 directions, 32x32 cells, white + alpha */
    int d, x, y;
    for (d = 0; d < 8; d++) {
        float a = d * 0.7853982f, c = cosf(a), sn = sinf(a);
        begin(SPR_SWORD + d, 32, 32);
        for (y = 0; y < 32; y++) for (x = 0; x < 32; x++) {
            float dx = x - 15.5f, dy = y - 15.5f, u = dx * c + dy * sn, v = -dx * sn + dy * c, av = fabsf(v), al = 0, shade_ = 1.0f;
            if (u >= -6.0f && u <= 14.0f) {                                  /* blade, tapering to the tip */
                float hw = 2.4f * (1.0f - (u + 6.0f) / 20.0f * 0.85f);
                if (av < hw) { al = 1.0f; shade_ = av < 0.6f ? 1.0f : 0.78f; }
            }
            if (u > 12.0f && u < 16.0f && av < (16.0f - u) * 0.7f) al = 1.0f;   /* point */
            if (u >= -8.0f && u < -6.0f && av < 5.5f) { al = 1.0f; shade_ = 0.7f; } /* guard */
            if (u >= -14.0f && u < -8.0f && av < 1.1f) { al = 1.0f; shade_ = 0.6f; } /* grip */
            if ((u + 15.0f) * (u + 15.0f) + v * v < 2.6f) { al = 1.0f; shade_ = 0.7f; } /* pommel */
            { int g = (int)(255 * shade_); px(x, y, COLA(g, g, g, (int)(al * 255))); }
        }
        finish();
    }
}
static void gen_lamp(void) {
    begin(SPR_LAMP, 16, 16);
    line(5, 3, 8, 0, 1, COL(150, 110, 50)); line(8, 0, 11, 3, 1, COL(150, 110, 50));      /* handle */
    rect(4, 3, 8, 2, COL(176, 128, 56)); rect(5, 5, 6, 7, COL(255, 196, 96)); rect(7, 6, 2, 4, COL(255, 248, 210));
    rect(4, 12, 8, 2, COL(150, 104, 46)); rect(5, 5, 1, 7, COL(120, 84, 40)); rect(10, 5, 1, 7, COL(120, 84, 40));
    outline(COL(30, 16, 8)); finish();
}

void sprites_init(void) {
    memset(atlas, 0, sizeof atlas);
    nspr = 0; ccx = 0; ccy = 0; rowh = 0; status_ = 0;
    gen_effects(); gen_light(); gen_circles(); gen_gems(); gen_chars(); gen_mobs(); gen_bosses();
    gen_icons(); gen_badges(); gen_tiles(); gen_props(); gen_dirs(); gen_swords(); gen_misc(); gen_lamp();
    if (nspr != SPR_COUNT) status_ |= 4;
}
