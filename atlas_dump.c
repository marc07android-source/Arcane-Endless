/* Desktop-only: dumps the generated atlas to a PPM (checkerboard behind transparency) so the art can be inspected. */
#include "sprites.h"
#include <stdio.h>
int main(int argc, char **argv) {
    static unsigned char out[ATLAS_W * ATLAS_H * 3];
    int x, y; const unsigned *a; FILE *f;
    (void)argc;
    sprites_init();
    printf("status=%d sprites=%d\n", sprites_status(), SPR_COUNT);
    a = sprites_atlas();
    for (y = 0; y < ATLAS_H; y++) for (x = 0; x < ATLAS_W; x++) {
        unsigned c = a[y * ATLAS_W + x]; int al = c >> 24, bg = (((x >> 3) + (y >> 3)) & 1) ? 90 : 120;
        out[(y * ATLAS_W + x) * 3 + 0] = (unsigned char)(((c & 255) * al + bg * (255 - al)) / 255);
        out[(y * ATLAS_W + x) * 3 + 1] = (unsigned char)((((c >> 8) & 255) * al + bg * (255 - al)) / 255);
        out[(y * ATLAS_W + x) * 3 + 2] = (unsigned char)((((c >> 16) & 255) * al + bg * (255 - al)) / 255);
    }
    f = fopen(argv[1], "wb"); fprintf(f, "P6\n%d %d\n255\n", ATLAS_W, ATLAS_H); fwrite(out, 1, sizeof out, f); fclose(f);
    return 0;
}
