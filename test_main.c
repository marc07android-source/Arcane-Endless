/* Desktop-only headless test: plays the game with a simple bot and reports stats. */
#include "game.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static long rects = 0, max_rects = 0;
void dbg_log(const char *m) { (void)m; }
void gfx_sprite(int x, int y, int w, int h, int u, int v, int uw, int vh, unsigned c, int fl) { (void)x; (void)y; (void)w; (void)h; (void)u; (void)v; (void)uw; (void)vh; (void)c; (void)fl; rects++; }
void gfx_rect(int x, int y, int w, int h, unsigned c) { (void)x; (void)y; (void)w; (void)h; (void)c; rects++; }

void gfx_blend(int m) { (void)m; }
void gfx_smooth(int m) { (void)m; }

int main(int argc, char **argv) {
    int ch = argc > 1 ? atoi(argv[1]) : 0;
    int stage = argc > 2 ? atoi(argv[2]) : 0;
    float minutes = argc > 3 ? (float)atof(argv[3]) : 30.0f;
    unsigned seed = argc > 4 ? (unsigned)atoi(argv[4]) : 1234u;
    int maxout = argc > 5 ? atoi(argv[5]) : 0;
    long frames = (long)(minutes * 60.0f * 60.0f), f;
    double upd_ms = 0, drw_ms = 0, worst_upd = 0;
    int last_report = -1, mx_en = 0;

    game_init(seed);
    game_test_start(ch, stage);
    if (maxout > 0) game_test_maxout(maxout);
    for (f = 0; f < frames; f++) {
        Input in; float t, hp; int lvl, en, st;
        clock_t a, b, c;
        game_bot(&in);
        if (maxout > 0) game_test_heal();
        a = clock();
        game_update(&in, 1.0f / 60.0f);
        b = clock();
        rects = 0;
        game_draw();
        c = clock();
        if (rects > max_rects) max_rects = rects;
        upd_ms += 1000.0 * (b - a) / CLOCKS_PER_SEC;
        drw_ms += 1000.0 * (c - b) / CLOCKS_PER_SEC;
        if (1000.0 * (b - a) / CLOCKS_PER_SEC > worst_upd) worst_upd = 1000.0 * (b - a) / CLOCKS_PER_SEC;
        game_test_stats(&t, &lvl, &en, &st, &hp);
        if (en > mx_en) mx_en = en;
        if ((int)(t / 120) != last_report || (getenv("VERBOSE") && f % 600 == 0)) {
            last_report = (int)(t / 120);
            printf("t=%5.0fs lvl=%3d enemies=%3d hp=%.0f maxrects=%ld\n", t, lvl, en, hp, max_rects);
        }
        if (st == 4) { printf("DIED at %.0fs (%02d:%02d) level %d\n", t, (int)t / 60, (int)t % 60, lvl); break; }
    }
    printf("frames=%ld avg update %.4f ms, avg draw %.4f ms, worst update %.3f ms, max enemies %d, max rects/frame %ld\n",
           f, upd_ms / (f ? f : 1), drw_ms / (f ? f : 1), worst_upd, mx_en, max_rects);
    return 0;
}
