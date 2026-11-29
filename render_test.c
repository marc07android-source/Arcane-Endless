/* Desktop-only: renders a frame to a PPM with simple alpha blending so visuals can be eyeballed. */
#include "game.h"
#include <stdio.h>
#include <stdlib.h>
static unsigned char fb[SCR_W * SCR_H * 3];
void gfx_rect(int x, int y, int w, int h, unsigned c) {
    int a = (c >> 24) & 255, r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255, i, j;
    for (j = y < 0 ? 0 : y; j < y + h && j < SCR_H; j++)
        for (i = x < 0 ? 0 : x; i < x + w && i < SCR_W; i++) {
            unsigned char *p = &fb[(j * SCR_W + i) * 3];
            p[0] = (unsigned char)((r * a + p[0] * (255 - a)) / 255);
            p[1] = (unsigned char)((g * a + p[1] * (255 - a)) / 255);
            p[2] = (unsigned char)((b * a + p[2] * (255 - a)) / 255);
        }
}
int main(int argc, char **argv) {
    int hold = 1;
    (void)hold;
    int L = atoi(argv[1]), frames = atoi(argv[2]), stage = atoi(argv[3]), f;
    const char *out = argv[4];
    FILE *fp;
    game_init(7);
    game_test_start(0, stage);
    game_test_maxout(L);
    if (argc > 5) game_test_only((unsigned)strtoul(argv[5], 0, 0));
    for (f = 0; f < frames; f++) {
        Input in; game_bot(&in); game_test_heal();
        game_update(&in, 1.0f / 60.0f);
    }
    game_draw();
    fp = fopen(out, "wb");
    fprintf(fp, "P6\n%d %d\n255\n", SCR_W, SCR_H);
    fwrite(fb, 1, sizeof fb, fp); fclose(fp);
    return 0;
}
