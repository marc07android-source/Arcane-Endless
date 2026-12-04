#ifndef SPRITES_H
#define SPRITES_H
/* Procedurally generated texture atlas (512x512 RGBA8888). Built once at start-up, no image files needed. */
#define ATLAS_W 512
#define ATLAS_H 512

enum {
    SPR_WHITE = 0, SPR_DISC, SPR_GLOW, SPR_RING, SPR_SPARK, SPR_SHADOW,
    SPR_VIG_T, SPR_VIG_B, SPR_VIG_L, SPR_VIG_R,
    SPR_LAMP,                     /* darkness mask with a lit hole (the mage's lamp) */
    SPR_CIRCLE,                   /* rune circle, 4 rotation frames (96x96)    */
    SPR_LANTERN = SPR_CIRCLE + 4, /* held lantern, 2 flicker frames            */
    SPR_GEM = SPR_LANTERN + 2,    /* 3 sizes                                  */
    SPR_CHAR = SPR_GEM + 3,       /* 6 characters x 2 frames                  */
    SPR_MOB = SPR_CHAR + 12,      /* 8 monsters x 2 frames                    */
    SPR_BOSS = SPR_MOB + 16,      /* 5 bosses (32x32 cells)                   */
    SPR_ICON = SPR_BOSS + 5,      /* 46 spells, 8 passives, 8 relics          */
    SPR_BADGE = SPR_ICON + 62,    /* 22 upgrade badges                        */
    SPR_TILE = SPR_BADGE + 22,    /* 5 stages x (4 variants + 1 patch tile)   */
    SPR_PROP = SPR_TILE + 25,     /* 5 stages x 5 props x 2 animation frames  */
    SPR_DIR = SPR_PROP + 50,      /* lance / blade / scythe / sword x 8 dirs  */
    SPR_BOOM = SPR_DIR + 32,      /* boomerang spin, 4 frames                 */
    SPR_IMP = SPR_BOOM + 4,       /* familiar, 2 frames                       */
    SPR_GHOST = SPR_IMP + 2,      /* spirit guardian, 2 frames                */
    SPR_COUNT = SPR_GHOST + 2
};
#define ICON_PASSIVE 46
#define ICON_RELIC 54

void sprites_init(void);
const unsigned *sprites_atlas(void);
void spr_uv(int id, int *u, int *v, int *w, int *h);
unsigned spr_avg(int id);
int sprites_status(void);   /* 0 = ok */
#endif
