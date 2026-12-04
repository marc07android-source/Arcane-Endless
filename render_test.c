/* Desktop-only: renders one frame to a PPM with a tiny software sprite rasterizer so visuals can be eyeballed. */
#include "game.h"
#include "sprites.h"
#include <stdio.h>
#include <stdlib.h>
static unsigned char fb[SCR_W * SCR_H * 3];
static const unsigned *atlas;
void dbg_log(const char *m) { (void)m; }
static void blend(int x, int y, unsigned c) {
    int a = (c >> 24) & 255;
    unsigned char *p;
    if (x < 0 || y < 0 || x >= SCR_W || y >= SCR_H || a == 0) return;
    p = &fb[(y * SCR_W + x) * 3];
    p[0] = (unsigned char)(((c & 255) * a + p[0] * (255 - a)) / 255);
    p[1] = (unsigned char)((((c >> 8) & 255) * a + p[1] * (255 - a)) / 255);
    p[2] = (unsigned char)((((c >> 16) & 255) * a + p[2] * (255 - a)) / 255);
}
void gfx_rect(int x, int y, int w, int h, unsigned c) { int i, j; for (j = 0; j < h; j++) for (i = 0; i < w; i++) blend(x + i, y + j, c); }
void gfx_sprite(int x, int y, int w, int h, int u, int v, int uw, int vh, unsigned c, int flip) {
    int i, j;
    if (w <= 0 || h <= 0) return;
    for (j = 0; j < h; j++) for (i = 0; i < w; i++) {
        int sx = (i * uw) / w, sy = (j * vh) / h;
        unsigned t, o; int a, r, g, b;
        if (flip) sx = uw - 1 - sx;
        t = atlas[(v + sy) * ATLAS_W + u + sx];
        a = (int)(((t >> 24) * (c >> 24)) / 255);
        r = (int)(((t & 255) * (c & 255)) / 255); g = (int)((((t >> 8) & 255) * ((c >> 8) & 255)) / 255); b = (int)((((t >> 16) & 255) * ((c >> 16) & 255)) / 255);
        o = ((unsigned)a << 24) | ((unsigned)b << 16) | ((unsigned)g << 8) | (unsigned)r;
        blend(x + i, y + j, o);
    }
}
int main(int argc, char **argv) {
    int L = atoi(argv[1]), frames = atoi(argv[2]), stage = atoi(argv[3]), f;
    const char *out = argv[4];
    int ch = argc > 6 ? atoi(argv[6]) : 0;
    FILE *fp;
    game_init(7);
    atlas = sprites_atlas();
    if (frames >= 0) game_test_start(ch, stage);
    if (frames >= 0 && L > 0) game_test_maxout(L);
    if (argc > 5) game_test_only(strtoull(argv[5], 0, 0));
    for (f = 0; f < frames; f++) {
        Input in; float t, hp; int lv, en, st;
        game_bot(&in); game_test_heal();
        game_update(&in, 1.0f / 60.0f);
        game_test_stats(&t, &lv, &en, &st, &hp);
        if (getenv("STOPLV") && st == 2 && f > frames - 600) break;   /* stop on a level-up screen */
    }
    if (getenv("PAUSE")) {                     /* open the pause screen (spell web) */
        Input in; int k; for (k = 0; k < 2; k++) { in.buttons = k == 0 ? BTN_START : 0; in.ax = in.ay = 0; game_update(&in, 0.016f); }
        for (k = 0; k < atoi(getenv("PAUSE")); k++) { in.buttons = (k & 1) ? 0 : BTN_R; game_update(&in, 0.016f); }
    }
    game_draw();
    fp = fopen(out, "wb");
    fprintf(fp, "P6\n%d %d\n255\n", SCR_W, SCR_H);
    fwrite(fb, 1, sizeof fb, fp); fclose(fp);
    return 0;
}
