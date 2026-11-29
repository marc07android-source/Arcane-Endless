/*
 * ARCANE ENDLESS - an endless magic-survival game for the PSP (32 MB, slow CPU)
 *
 * Design rules that keep it fast:
 *   - zero heap allocation, every entity lives in a fixed-size pool
 *   - pools are small; when one is full, new things MERGE into existing
 *     ones (damage is conserved) instead of being dropped or allocated
 *   - spells have an entity cap; levels past the cap "FUSE": fewer, bigger,
 *     stronger entities (more total damage, less work for the CPU)
 *   - cooldown / area / speed bonuses past a sane limit turn into damage
 *   - far-away enemies are only updated every other frame
 */
#include "game.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define RGBA(r,g,b,a) (((unsigned)(a)<<24)|((unsigned)(b)<<16)|((unsigned)(g)<<8)|(unsigned)(r))
#define RGB(r,g,b) RGBA(r,g,b,255)

#define MAX_E   200
#define MAX_P   80
#define MAX_G   140
#define MAX_B   40
#define MAX_FX  40
#define NSP     7
#define NPA     8
#define NREL    8
#define NCHAR   6
#define NSTAGE  5
#define NET     8
#define PLR_R   5.0f
#define PLR_SPEED 88.0f
#define SAVE_MAGIC 0xA2CA0E02u

/* ------------------------------------------------------------------ */
/* tiny helpers                                                        */
/* ------------------------------------------------------------------ */
static unsigned rs = 2463534242u;
static unsigned rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static float rf(void) { return (float)(rnd() & 0xFFFF) / 65536.0f; }
static float rr(float a, float b) { return a + (b - a) * rf(); }
static int ri(int n) { return (int)(rnd() % (unsigned)n); }
static float fminf2(float a, float b) { return a < b ? a : b; }

#define RN 20
static float ctab[RN], stab[RN];

/* ------------------------------------------------------------------ */
/* 3x5 bitmap font, drawn with run-length merged rectangles            */
/* ------------------------------------------------------------------ */
static const char FONT_CH[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:+-./%><!* ";
static const unsigned char FONT[][5] = {
    {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
    {7,4,7,1,7},{7,4,7,5,7},{7,1,2,2,2},{7,5,7,5,7},{7,5,7,1,7},
    {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},
    {7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},
    {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{6,5,5,5,5},{2,5,5,5,2},
    {6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
    {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},
    {7,1,2,4,7},
    {0,2,0,2,0},{0,2,7,2,0},{0,0,7,0,0},{0,0,0,0,2},{1,1,2,4,4},
    {5,1,2,4,5},{4,2,1,2,4},{1,2,4,2,1},{2,2,2,0,2},{5,2,7,2,5},
    {0,0,0,0,0}
};

static void draw_char(int x, int y, char c, int s, unsigned col) {
    int i = 0;
    const char *p;
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    for (p = FONT_CH; *p; p++, i++) if (*p == c) break;
    if (!*p) return;
    for (int row = 0; row < 5; row++) {
        unsigned bits = FONT[i][row];
        int cx = 0;
        while (cx < 3) {
            if (bits & (4u >> cx)) {
                int run = 1;
                while (cx + run < 3 && (bits & (4u >> (cx + run)))) run++;
                gfx_rect(x + cx * s, y + row * s, run * s, s, col);
                cx += run;
            } else cx++;
        }
    }
}
static int text_w(const char *t, int s) { int n = 0; while (*t++) n++; return n * 4 * s; }
static void text(int x, int y, const char *t, int s, unsigned col) {
    for (; *t; t++, x += 4 * s) draw_char(x, y, *t, s, col);
}
static void text_c(int cx, int y, const char *t, int s, unsigned col) { text(cx - text_w(t, s) / 2, y, t, s, col); }
/* shadowed text for readability over the playfield */
static void text_s(int x, int y, const char *t, int s, unsigned col) { text(x + s, y + s, t, s, RGB(0,0,0)); text(x, y, t, s, col); }

static void fmtnum(float v, char *b, int n) {
    static const char suf[] = "KMBTQ";
    int i = -1;
    if (v < 1000.0f) { snprintf(b, n, "%d", (int)v); return; }
    while (v >= 1000.0f && i < 4) { v /= 1000.0f; i++; }
    if (v < 10.0f) snprintf(b, n, "%.1f%c", v, suf[i]);
    else snprintf(b, n, "%d%c", (int)v, suf[i]);
}
static void fmttime(float t, char *b, int n) {
    int s = (int)t;
    snprintf(b, n, "%02d:%02d", s / 60, s % 60);
}

/* ------------------------------------------------------------------ */
/* static game data                                                    */
/* ------------------------------------------------------------------ */
enum { SP_MISSILE, SP_FIREBALL, SP_NOVA, SP_LIGHTNING, SP_ORBS, SP_METEOR, SP_AURA };
typedef struct { const char *name, *desc; float dmg, cd; int cap; unsigned col; } SpellDef;
static const SpellDef SP[NSP] = {
    {"MAGIC MISSILE", "HOMING ARCANE BOLTS",   8.0f, 0.60f, 5, RGB(120,200,255)},
    {"FIREBALL",      "EXPLODING FLAMES",     18.0f, 1.30f, 3, RGB(255,140, 40)},
    {"FROST NOVA",    "SLOWING ICE RING",     11.0f, 1.80f, 2, RGB(150,230,255)},
    {"LIGHTNING",     "STRIKES FAR FOES",     13.0f, 1.00f, 8, RGB(255,255,120)},
    {"ARCANE ORBS",   "ORBITING SPHERES",      7.0f, 0.00f, 6, RGB(200,120,255)},
    {"METEOR RAIN",   "FALLING STARS",        30.0f, 2.20f, 4, RGB(255, 90, 60)},
    {"HOLY GROUND",   "DAMAGING AURA",         6.0f, 0.50f, 1, RGB(255,240,170)}
};
static const char *PN[NPA] = {"POWER","HASTE","SWIFTNESS","REACH","VITALITY","MAGNET","WARD","REGEN"};
static const char *PD[NPA] = {"+12% DAMAGE","-7% COOLDOWN","+4% MOVE SPEED","+8% AREA",
                              "+15% MAX LIFE","+25% PICKUP RANGE","TAKE LESS DAMAGE","HEAL OVER TIME"};

static const char *RELN[NREL] = {"CRIMSON TALISMAN","JADE CHARM","MOON PENDANT","GALE FEATHER",
                                 "SAGE EYE","VOID SHARD","PHOENIX ASH","GOLDEN SCARAB"};
static const char *RELD[NREL] = {"+20% DAMAGE PER LV","+25% MAX LIFE PER LV","+10% FASTER CASTING PER LV",
                                 "+6% SPEED PER LV","+20% XP PER LV","+10% AREA PER LV",
                                 "1 REVIVE PER 2 LV","+30% PICKUP RANGE PER LV"};

typedef struct {
    const char *name, *desc;
    int start;
    float dmg, cd, spd, area, hp, xp, armor;
    int unlock_min;
    unsigned col;
} CharDef;
static const CharDef CH[NCHAR] = {
    {"ELARA",   "ARCANIST: START MISSILE, -10% COOLDOWN", SP_MISSILE,   1.00f,0.90f,1.00f,1.00f,1.00f,1.00f,0.0f, 0, RGB( 90,150,255)},
    {"KAEL",    "PYROMANCER: START FIREBALL, +20% AREA",  SP_FIREBALL,  1.10f,1.00f,1.00f,1.20f,0.90f,1.00f,0.0f, 4, RGB(255,110, 50)},
    {"MIRA",    "FROSTWEAVER: START NOVA, +25% LIFE",     SP_NOVA,      1.00f,1.00f,1.00f,1.10f,1.25f,1.00f,0.1f, 7, RGB(130,220,255)},
    {"ZEPH",    "STORMCALLER: START BOLT, FAST, +15% XP", SP_LIGHTNING, 1.00f,0.95f,1.15f,1.00f,0.95f,1.15f,0.0f,10, RGB(240,240, 90)},
    {"SOLENE",  "WARDEN: ORBS + HOLY GROUND, TOUGH",       SP_ORBS,      1.00f,1.00f,0.95f,1.00f,1.15f,1.00f,0.3f,14, RGB(230,200,255)},
    {"ORYN",    "STARCALLER: METEOR + MISSILE, +30% DMG",       SP_METEOR,    1.30f,1.10f,0.95f,1.15f,0.90f,1.10f,0.0f,20, RGB(255,160,200)}
};

typedef struct { const char *name; int min; int lvl; unsigned bg, dot; } StageDef;
static const StageDef STG[NSTAGE] = {
    {"WHISPERING WOODS",  0,  0, RGB(18, 34, 22), RGB(30, 56, 34)},
    {"SUNKEN CRYPT",      6, 10, RGB(26, 22, 40), RGB(44, 38, 66)},
    {"ASH PLAINS",       12, 22, RGB(44, 24, 20), RGB(70, 40, 32)},
    {"FROZEN ABYSS",     20, 36, RGB(20, 36, 52), RGB(40, 64, 88)},
    {"VOID RIFT",        30, 52, RGB(14, 10, 24), RGB(60, 24, 90)}
};

typedef struct { float hp, spd, dmg, r, mins; int w; unsigned col; } ET;
static const ET ETY[NET] = {
    {  6, 70,  5,  5.0f,  0, 10, RGB(160, 90,210)},  /* bat      */
    { 14, 34,  8,  7.0f,  0, 10, RGB( 90,170, 80)},  /* zombie   */
    { 10, 50,  7,  6.0f,  1,  8, RGB(225,225,205)},  /* skeleton */
    {  8, 95,  6,  4.0f,  3,  6, RGB(110,255,230)},  /* wisp     */
    { 90, 28, 20, 11.0f,  5,  3, RGB(170, 70, 50)},  /* brute    */
    { 20, 30,  6,  7.0f,  6,  3, RGB(235,205, 60)},  /* spitter  */
    { 40, 62, 14,  8.0f,  9,  4, RGB(110,110,215)},  /* wraith   */
    {400, 22, 35, 15.0f, 14,  1, RGB(130,130,140)}   /* golem    */
};
static const char *BOSSN[5] = {"LICH KING","BONE COLOSSUS","INFERNO DRAKE","FROST QUEEN","VOID EATER"};
static const unsigned BOSSC[5] = {RGB(120,255,120), RGB(235,235,215), RGB(255,100,40), RGB(150,220,255), RGB(190,60,255)};

/* ------------------------------------------------------------------ */
/* save data                                                           */
/* ------------------------------------------------------------------ */
typedef struct {
    unsigned magic;
    float best;               /* best effective survival time (s) */
    int rel[NREL];            /* relic levels                     */
    int equip[3];             /* equipped relic slots (-1 = none) */
    int selc, sels;
    unsigned total_kills;
} Save;
static Save sv;

static void save_write(void) {
    FILE *f = fopen("arcane.sav", "wb");
    if (f) { fwrite(&sv, sizeof sv, 1, f); fclose(f); }
}
static void save_load(void) {
    FILE *f = fopen("arcane.sav", "rb");
    Save t;
    int ok = 0;
    if (f) { ok = (fread(&t, sizeof t, 1, f) == 1 && t.magic == SAVE_MAGIC); if (ok) sv = t; fclose(f); }
    if (!ok) {
        memset(&sv, 0, sizeof sv);
        sv.magic = SAVE_MAGIC;
        sv.equip[0] = sv.equip[1] = sv.equip[2] = -1;
    }
}
static int char_unlocked(int i)  { return sv.best >= CH[i].unlock_min * 60.0f; }
static int stage_unlocked(int i) { return sv.best >= STG[i].min * 60.0f; }

/* ------------------------------------------------------------------ */
/* world state (all static, no malloc)                                  */
/* ------------------------------------------------------------------ */
enum { S_SETUP, S_PLAY, S_LEVELUP, S_PAUSE, S_DEAD };

typedef struct {
    float x, y, hp, maxhp, spd, dmg, r, slow, orbcd, flash, t1, t2, t3, gem;
    int type, novaid;
    unsigned char alive, boss, elite, pad;
    unsigned col;
} Enemy;
typedef struct { float x, y, vx, vy, dmg, r, aoe, life; int type, tgt, pierce, last; unsigned char alive; } Proj;
typedef struct { float x, y, vx, vy, dmg, life; unsigned char alive; } Bullet;
typedef struct { float x, y, v; unsigned char alive, mag; } Gem;
enum { FX_EXPL, FX_NOVA, FX_METEOR, FX_BOLT, FX_REVIVE };
typedef struct { float x, y, t, dur, r, dmg; int type, id; unsigned char alive; unsigned col; } Fx;

static Enemy  E[MAX_E];
static Proj   PJ[MAX_P];
static Bullet BL[MAX_B];
static Gem    GM[MAX_G];
static Fx     FX[MAX_FX];

static struct {
    float x, y, hp, maxhp, xp, xpneed, inv, t, orbang, fx_, fy_, regen, flash;
    int lvl, kills, revives;
    int sp[NSP], pa[NPA];
    float cdt[NSP], auracd;
} P;

typedef struct { float dmg, cd, size; int n, raw; } SpellCalc;
static SpellCalc Cs[NSP];
static struct { float dmg, cd, spd, area, maxhp, xp, mag, taken, regen; } S;

static int state = S_SETUP, row = 0, quit_flag = 0;
static int sel_char = 0, sel_stage = 0;
static unsigned prevbtn = 0, pressed = 0, frame = 0;
static float stage_off = 0;                 /* stage start offset (seconds) */
static float next_boss, next_swarm, spawn_acc;
static int boss_count, nova_id, ecount, boss_alive;
static float banner_t; static char banner[48];
static int opt[3];
static float death_time; static int death_newbest, death_unlock;
static int new_relic = -1;
static float camx, camy;

static void say(const char *s) { snprintf(banner, sizeof banner, "%s", s); banner_t = 3.0f; }

static float clampf(float v) { return v > 1e30f ? 1e30f : v; }
static float hpm(float m)  { return clampf((1.0f + 0.45f * m) * powf(1.075f, m)); }
static float dmgm(float m) { return 1.0f + 0.12f * m; }
static float spell_pm(int L) { return clampf((1.0f + 0.30f * (float)(L - 1)) * powf(1.06f, (float)(L - 1))); }
static float need_xp(int lvl) { return 6.0f + 5.0f * lvl + 0.15f * lvl * lvl; }

/* ------------------------------------------------------------------ */
/* stats, with "overflow converts to damage" rules                      */
/* ------------------------------------------------------------------ */
static int raw_count(int s, int L) {
    switch (s) {
    case SP_MISSILE:   return 1 + (L - 1) / 2;
    case SP_FIREBALL:  return 1 + (L - 1) / 3;
    case SP_NOVA:      return 1 + (L - 1) / 4;
    case SP_LIGHTNING: return 1 + (L - 1) / 2;
    case SP_ORBS:      return 1 + (L - 1) / 2;
    case SP_METEOR:    return 1 + (L - 1) / 3;
    default:           return 1 + (L - 1) / 4;
    }
}

static void recompute(void) {
    const CharDef *c = &CH[sel_char];
    float rl[NREL];
    int i, s;
    float dmg, cdm, spd, area, hp, speed_x;
    for (i = 0; i < NREL; i++) rl[i] = 0;
    for (i = 0; i < 3; i++) if (sv.equip[i] >= 0) rl[sv.equip[i]] = (float)sv.rel[sv.equip[i]];

    dmg = c->dmg * (1.0f + 0.20f * rl[0]) * powf(1.12f, (float)P.pa[0]);
    cdm = c->cd / ((1.0f + 0.10f * rl[2]) * powf(1.07f, (float)P.pa[1]));
    if (cdm < 0.25f) { dmg *= 0.25f / cdm; cdm = 0.25f; }          /* surplus haste -> damage */

    speed_x = c->spd * (1.0f + 0.06f * rl[3]) * (1.0f + 0.04f * (float)P.pa[2]);
    spd = speed_x;
    if (spd > 1.9f) { dmg *= 1.0f + (spd - 1.9f) * 0.6f; spd = 1.9f; } /* surplus speed -> damage */

    area = c->area * (1.0f + 0.10f * rl[5]) * powf(1.08f, (float)P.pa[3]);
    if (area > 2.5f) { dmg *= area / 2.5f; area = 2.5f; }           /* surplus area -> damage  */

    hp = 100.0f * c->hp * (1.0f + 0.25f * rl[1]) * (1.0f + 0.15f * (float)P.pa[4]) * (1.0f + 0.08f * (float)P.lvl);
    {
        float old = P.maxhp;
        P.maxhp = hp;
        if (old <= 0) P.hp = hp;
        else if (hp > old) P.hp += hp - old;                     /* gaining max life also heals */
        if (P.hp > P.maxhp) P.hp = P.maxhp;
    }
    S.dmg = dmg; S.cd = cdm; S.spd = spd; S.area = area; S.maxhp = hp;
    S.xp = c->xp * (1.0f + 0.20f * rl[4]);
    S.mag = fminf2(70.0f * (1.0f + 0.30f * rl[7]) * (1.0f + 0.25f * (float)P.pa[5]), 700.0f);
    S.taken = 1.0f / ((1.0f + 0.12f * (float)P.pa[6]) * (1.0f + c->armor) * (1.0f + 0.012f * (float)P.lvl));
    S.regen = 0.004f * (float)P.pa[7] * hp;

    for (s = 0; s < NSP; s++) {
        int L = P.sp[s], n, cap = SP[s].cap;
        float f = 1.0f, size = 1.0f, cd, boost = 1.0f;
        if (!L) continue;
        n = raw_count(s, L);
        Cs[s].raw = n;
        if (n > cap) {                       /* FUSION: fewer, bigger, stronger */
            f = (float)n / (float)cap * 1.25f;
            size = 1.0f + 0.05f * (float)(n - cap);
            if (size > 2.0f) { f *= size / 2.0f; size = 2.0f; }
            n = cap;
        }
        cd = SP[s].cd * S.cd / (1.0f + 0.025f * (float)(L - 1));
        if (s != SP_ORBS && cd < 0.30f) { boost = 0.30f / cd; cd = 0.30f; }
        Cs[s].dmg = SP[s].dmg * spell_pm(L) * S.dmg * f * boost;
        Cs[s].cd = cd; Cs[s].size = size; Cs[s].n = n;
    }
    P.revives = (int)((rl[6] + 1.0f) / 2.0f);
}

/* ------------------------------------------------------------------ */
/* entity helpers                                                      */
/* ------------------------------------------------------------------ */
static void ring_pos(float *x, float *y, float dmin, float dmax) {
    int k = ri(RN);
    float a = rr(-0.15f, 0.15f), d = rr(dmin, dmax);
    float c = ctab[k] * cosf(a) - stab[k] * sinf(a), s = stab[k] * cosf(a) + ctab[k] * sinf(a);
    *x = P.x + c * d * 1.0f; *y = P.y + s * d * 0.75f;
}

static void drop_gem(float x, float y, float v) {
    int i;
    for (i = 0; i < MAX_G; i++) if (!GM[i].alive) {
        GM[i].alive = 1; GM[i].mag = 0; GM[i].x = x; GM[i].y = y; GM[i].v = v; return;
    }
    GM[ri(MAX_G)].v += v;                  /* pool full: merge value into another gem */
}

static int add_fx(int type, float x, float y, float dur, float r, float dmg, unsigned col) {
    int i;
    for (i = 0; i < MAX_FX; i++) if (!FX[i].alive) {
        FX[i].alive = 1; FX[i].type = type; FX[i].x = x; FX[i].y = y; FX[i].t = 0;
        FX[i].dur = dur; FX[i].r = r; FX[i].dmg = dmg; FX[i].col = col; FX[i].id = ++nova_id; return i;
    }
    return -1;
}

static void add_bullet(float x, float y, float vx, float vy, float dmg) {
    int i;
    for (i = 0; i < MAX_B; i++) if (!BL[i].alive) {
        BL[i].alive = 1; BL[i].x = x; BL[i].y = y; BL[i].vx = vx; BL[i].vy = vy; BL[i].dmg = dmg; BL[i].life = 6.0f; return;
    }
}

static void add_proj(int type, float x, float y, float vx, float vy, float dmg, float r, float aoe, float life, int pierce) {
    int i, k;
    for (i = 0; i < MAX_P; i++) if (!PJ[i].alive) {
        Proj *p = &PJ[i];
        p->alive = 1; p->type = type; p->x = x; p->y = y; p->vx = vx; p->vy = vy; p->dmg = dmg; p->r = r;
        p->aoe = aoe; p->life = life; p->pierce = pierce; p->tgt = -1; p->last = -1; return;
    }
    for (k = 0; k < 12; k++) {              /* pool full: merge into an existing bolt */
        int j = ri(MAX_P);
        if (PJ[j].alive && PJ[j].type == type) {
            PJ[j].dmg += dmg;
            if (PJ[j].r < 9.0f) PJ[j].r += 0.25f;
            if (PJ[j].aoe > 0 && PJ[j].aoe < 90.0f) PJ[j].aoe += 1.0f;
            return;
        }
    }
}

static void player_down(void);

static void kill_enemy(Enemy *e);
static void hurt(Enemy *e, float d, float slowt) {
    if (!e->alive) return;
    e->hp -= d; e->flash = 0.08f;
    if (slowt > e->slow) e->slow = slowt;
    if (e->hp <= 0) kill_enemy(e);
}
static void aoe(float x, float y, float r, float d, float slowt) {
    int i;
    for (i = 0; i < MAX_E; i++) {
        Enemy *e = &E[i];
        float dx, dy, rr2;
        if (!e->alive) continue;
        dx = e->x - x; dy = e->y - y; rr2 = r + e->r;
        if (dx * dx + dy * dy < rr2 * rr2) hurt(e, d, slowt);
    }
}

static Enemy *nearest(float x, float y, float maxr) {
    Enemy *best = 0; float bd = maxr * maxr; int i;
    for (i = 0; i < MAX_E; i++) {
        Enemy *e = &E[i]; float dx, dy, d;
        if (!e->alive) continue;
        dx = e->x - x; dy = e->y - y; d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = e; }
    }
    return best;
}
static Enemy *rand_target(float x, float y, float maxr) {
    int k;
    for (k = 0; k < 10; k++) {
        Enemy *e = &E[ri(MAX_E)]; float dx, dy;
        if (!e->alive) continue;
        dx = e->x - x; dy = e->y - y;
        if (dx * dx + dy * dy < maxr * maxr) return e;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* enemies                                                             */
/* ------------------------------------------------------------------ */
static void init_enemy(Enemy *e, int type, float x, float y, float m, float hpscale) {
    const ET *t = &ETY[type];
    memset(e, 0, sizeof *e);
    e->alive = 1; e->type = type; e->x = x; e->y = y;
    e->maxhp = e->hp = t->hp * hpm(m) * hpscale;
    e->spd = t->spd * fminf2(1.0f + 0.012f * m, 1.5f);
    e->dmg = t->dmg * dmgm(m);
    e->r = t->r; e->col = t->col;
    e->t1 = rr(0.5f, 2.0f);
    e->gem = (1.0f + sqrtf(t->hp) * 0.45f) * (1.0f + 0.22f * m);
}

static void spawn_one(float m) {
    int type, i, wsum = 0, pick;
    float x, y;
    for (i = 0; i < NET; i++) if (ETY[i].mins <= m) wsum += ETY[i].w;
    pick = ri(wsum); type = 0;
    for (i = 0; i < NET; i++) if (ETY[i].mins <= m) { if (pick < ETY[i].w) { type = i; break; } pick -= ETY[i].w; }
    ring_pos(&x, &y, 270.0f, 320.0f);
    for (i = 0; i < MAX_E; i++) if (!E[i].alive) { init_enemy(&E[i], type, x, y, m, 1.0f); return; }
    /* pool full: the new arrival MERGES into an existing monster (elite) */
    for (i = 0; i < 8; i++) {
        Enemy *e = &E[ri(MAX_E)];
        if (e->alive && !e->boss) {
            float add = ETY[type].hp * hpm(m);
            e->hp += add; e->maxhp += add; e->gem += 0.6f * (1.0f + 0.22f * m);
            e->dmg *= 1.01f; e->elite = 1;
            if (e->r < 20.0f) e->r += 0.15f;
            return;
        }
    }
}

static void spawn_boss(float m) {
    int i, bi = boss_count % 5;
    float x, y;
    ring_pos(&x, &y, 260.0f, 300.0f);
    for (i = 0; i < MAX_E; i++) if (!E[i].alive) break;
    if (i == MAX_E) { i = ri(MAX_E); }
    init_enemy(&E[i], 7, x, y, m, 1.0f);
    {
        Enemy *e = &E[i];
        e->boss = 1; e->r = 22.0f; e->col = BOSSC[bi];
        e->maxhp = e->hp = 900.0f * hpm(m) * (1.0f + 0.25f * (float)boss_count);
        e->spd = 38.0f; e->dmg = 28.0f * dmgm(m);
        e->t1 = 2.0f; e->t2 = 5.0f; e->gem = 60.0f * (1.0f + 0.3f * m);
        e->type = 100 + bi;
    }
    { char b[48]; snprintf(b, sizeof b, "BOSS: %s", BOSSN[bi]); say(b); }
    boss_count++;
}

static void boss_down(Enemy *e) {
    int i, r = ri(NREL);
    for (i = 0; i < 14; i++) drop_gem(e->x + rr(-30, 30), e->y + rr(-30, 30), e->gem / 14.0f);
    P.hp = fminf2(P.maxhp, P.hp + P.maxhp * 0.25f);
    if (sv.rel[r] < 99) sv.rel[r]++;
    new_relic = r;
    { char b[48]; snprintf(b, sizeof b, "RELIC: %s LV%d", RELN[r], sv.rel[r]); say(b); }
    save_write();
    recompute();
}

static void kill_enemy(Enemy *e) {
    if (!e->alive) return;
    e->alive = 0; P.kills++;
    if (e->boss) boss_down(e);
    else drop_gem(e->x, e->y, e->gem);
}

static void boss_ring(Enemy *e) {
    int n = 10 + boss_count * 2, i;
    float a0 = rr(0, 6.28f);
    if (n > 26) n = 26;
    for (i = 0; i < n; i++) {
        float a = a0 + 6.2832f * (float)i / (float)n;
        add_bullet(e->x, e->y, cosf(a) * 85.0f, sinf(a) * 85.0f, e->dmg * 0.45f);
    }
}

static void update_enemies(float dt) {
    int i;
    ecount = 0; boss_alive = -1;
    for (i = 0; i < MAX_E; i++) {
        Enemy *e = &E[i];
        float dx, dy, d2, d, ux, uy, step = dt, sp, side;
        if (!e->alive) continue;
        ecount++;
        dx = P.x - e->x; dy = P.y - e->y; d2 = dx * dx + dy * dy;
        if (!e->boss) {
            if (d2 > 260.0f * 260.0f) {              /* cheap LOD: update far monsters every other frame */
                if ((i + frame) & 1) continue;
                step = dt * 2.0f;
                if (d2 > 560.0f * 560.0f) { ring_pos(&e->x, &e->y, 270.0f, 320.0f); continue; }
            }
        } else boss_alive = i;
        d = sqrtf(d2) + 0.001f; ux = dx / d; uy = dy / d;
        if (e->slow > 0) e->slow -= step;
        if (e->orbcd > 0) e->orbcd -= step;
        if (e->flash > 0) e->flash -= step;
        sp = e->spd * (e->slow > 0 ? 0.55f : 1.0f);
        if (e->boss) {
            e->t1 -= step; if (e->t1 <= 0) { boss_ring(e); e->t1 = 2.6f; }
            if (e->t3 > 0) { e->t3 -= step; sp *= 4.5f; }
            else { e->t2 -= step; if (e->t2 <= 0) { e->t3 = 0.8f; e->t2 = 6.0f; } }
        } else if (e->type == 5) {
            if (d < 120.0f) sp = -sp * 0.5f;
            e->t1 -= step;
            if (e->t1 <= 0 && d < 260.0f) { add_bullet(e->x, e->y, ux * 110.0f, uy * 110.0f, e->dmg); e->t1 = 2.2f; }
        }
        side = (i & 1) ? 0.35f : -0.35f; if (d < 40.0f) side = 0;   /* spread streams out cheaply */
        e->x += (ux - uy * side) * sp * step;
        e->y += (uy + ux * side) * sp * step;
        if (d < e->r + PLR_R && P.inv <= 0) {
            P.hp -= e->dmg * S.taken; P.inv = 0.45f; P.flash = 0.2f;
            if (P.hp <= 0) { player_down(); if (state == S_DEAD) return; }
        }
    }
}

/* ------------------------------------------------------------------ */
/* spells                                                              */
/* ------------------------------------------------------------------ */
static void aim(float x, float y, float sp, int i, float *vx, float *vy, Enemy **out) {
    Enemy *t = (i == 0) ? nearest(x, y, 320.0f) : rand_target(x, y, 300.0f);
    if (!t) t = nearest(x, y, 320.0f);
    *out = t;
    if (t) {
        float dx = t->x - x, dy = t->y - y, d = sqrtf(dx * dx + dy * dy) + 0.001f;
        *vx = dx / d * sp; *vy = dy / d * sp;
    } else {
        float a = rr(0, 6.28f); *vx = cosf(a) * sp; *vy = sinf(a) * sp;
    }
}

static void cast(int s) {
    const SpellCalc *c = &Cs[s];
    int i, n = c->n;
    float vx, vy; Enemy *t;
    switch (s) {
    case SP_MISSILE: {
        int pierce = 2 + (c->raw > SP[s].cap ? (c->raw - SP[s].cap) / 2 : 0);
        for (i = 0; i < n; i++) {
            aim(P.x, P.y, 230.0f, i, &vx, &vy, &t);
            vx += rr(-14, 14); vy += rr(-14, 14);
            add_proj(0, P.x, P.y, vx, vy, c->dmg, 3.0f * c->size, 0, 2.2f, pierce);
        }
    } break;
    case SP_FIREBALL:
        for (i = 0; i < n; i++) {
            aim(P.x, P.y, 160.0f, i, &vx, &vy, &t);
            add_proj(1, P.x, P.y, vx, vy, c->dmg, 4.5f * c->size, 36.0f * S.area * c->size, 2.0f, 1);
        }
        break;
    case SP_NOVA:
        for (i = 0; i < n; i++) {
            float r = fminf2(70.0f + 5.0f * (float)P.sp[s], 160.0f) * S.area * c->size;
            int k = add_fx(FX_NOVA, P.x, P.y, 0.55f, r, c->dmg, SP[s].col);
            if (k >= 0) FX[k].t = -0.25f * (float)i;          /* extra rings follow a beat later */
        }
        break;
    case SP_LIGHTNING:
        for (i = 0; i < n; i++) {
            t = (i == 0) ? nearest(P.x, P.y, 210.0f * S.area) : rand_target(P.x, P.y, 210.0f * S.area);
            if (!t) break;
            add_fx(FX_BOLT, t->x, t->y, 0.14f, 0, 0, SP[s].col);
            hurt(t, c->dmg, 0);
        }
        break;
    case SP_METEOR:
        for (i = 0; i < n; i++) {
            float x, y;
            t = rand_target(P.x, P.y, 230.0f);
            if (t) { x = t->x + rr(-12, 12); y = t->y + rr(-12, 12); }
            else { x = P.x + rr(-120, 120); y = P.y + rr(-90, 90); }
            add_fx(FX_METEOR, x, y, 0.85f, 34.0f * S.area * c->size, c->dmg, SP[s].col);
        }
        break;
    default: break;
    }
}

static void explode(Proj *p) {
    aoe(p->x, p->y, p->aoe, p->dmg, 0);
    add_fx(FX_EXPL, p->x, p->y, 0.25f, p->aoe, 0, SP[SP_FIREBALL].col);
}

static void update_spells(float dt) {
    int s, i, j;
    for (s = 0; s < NSP; s++) {
        if (!P.sp[s] || s == SP_ORBS || s == SP_AURA) continue;
        P.cdt[s] -= dt;
        if (P.cdt[s] <= 0) { cast(s); P.cdt[s] += Cs[s].cd; if (P.cdt[s] < 0) P.cdt[s] = 0; }
    }
    if (P.sp[SP_ORBS]) {                                      /* orbiting orbs: no entities, pure math */
        const SpellCalc *c = &Cs[SP_ORBS];
        float R = 46.0f * S.area * (1.0f + 0.5f * (c->size - 1.0f)), orr = 4.5f * c->size;
        P.orbang += dt * (2.6f + 0.05f * (float)c->n);
        for (i = 0; i < c->n; i++) {
            float a = P.orbang + 6.2832f * (float)i / (float)c->n;
            float ox = P.x + cosf(a) * R, oy = P.y + sinf(a) * R;
            for (j = 0; j < MAX_E; j++) {
                Enemy *e = &E[j]; float dx, dy, rr2;
                if (!e->alive || e->orbcd > 0) continue;
                dx = e->x - ox; dy = e->y - oy; rr2 = orr + e->r;
                if (dx * dx + dy * dy < rr2 * rr2) { e->orbcd = 0.45f; hurt(e, c->dmg, 0); }
            }
        }
    }
    if (P.sp[SP_AURA]) {
        const SpellCalc *c = &Cs[SP_AURA];
        P.auracd -= dt;
        if (P.auracd <= 0) {
            float r = fminf2(48.0f + 1.5f * (float)fminf2((float)P.sp[SP_AURA], 30.0f), 120.0f) * S.area * c->size;
            P.auracd += c->cd; if (P.auracd < 0) P.auracd = 0;
            aoe(P.x, P.y, r, c->dmg, 0);
        }
    }
}

static void update_proj(float dt) {
    int i, j;
    for (i = 0; i < MAX_P; i++) {
        Proj *p = &PJ[i];
        if (!p->alive) continue;
        p->life -= dt;
        if (p->life <= 0) { if (p->type == 1) explode(p); p->alive = 0; continue; }
        if (p->type == 0) {                                          /* gentle homing, rescanned rarely */
            if (p->tgt < 0 || !E[p->tgt].alive || ((i + frame) & 15) == 0) {
                Enemy *t = nearest(p->x, p->y, 260.0f);
                p->tgt = t ? (int)(t - E) : -1;
            }
            if (p->tgt >= 0) {
                Enemy *t = &E[p->tgt];
                float dx = t->x - p->x, dy = t->y - p->y, d = sqrtf(dx * dx + dy * dy) + 0.001f, k = fminf2(1.0f, 5.0f * dt);
                p->vx += (dx / d * 230.0f - p->vx) * k; p->vy += (dy / d * 230.0f - p->vy) * k;
            }
        }
        p->x += p->vx * dt; p->y += p->vy * dt;
        for (j = 0; j < MAX_E; j++) {
            Enemy *e = &E[j]; float dx, dy, rr2;
            if (!e->alive || j == p->last) continue;
            dx = e->x - p->x; dy = e->y - p->y; rr2 = p->r + e->r;
            if (dx > rr2 || dx < -rr2 || dy > rr2 || dy < -rr2) continue;
            if (dx * dx + dy * dy < rr2 * rr2) {
                if (p->type == 1) { explode(p); p->alive = 0; break; }
                hurt(e, p->dmg, 0); p->last = j;
                if (--p->pierce <= 0) { p->alive = 0; break; }
            }
        }
    }
}

static void update_fx(float dt) {
    int i, j;
    for (i = 0; i < MAX_FX; i++) {
        Fx *f = &FX[i];
        if (!f->alive) continue;
        f->t += dt;
        if (f->type == FX_NOVA) {
            if (f->t >= 0) {
                float rad = f->r * fminf2(f->t / f->dur, 1.0f);
                f->x = P.x; f->y = P.y;
                for (j = 0; j < MAX_E; j++) {
                    Enemy *e = &E[j]; float dx, dy, rr2;
                    if (!e->alive || e->novaid == f->id) continue;
                    dx = e->x - f->x; dy = e->y - f->y; rr2 = rad + e->r;
                    if (dx * dx + dy * dy < rr2 * rr2) { e->novaid = f->id; hurt(e, f->dmg, 1.6f); }
                }
            }
        } else if (f->type == FX_METEOR && f->t >= f->dur) {
            aoe(f->x, f->y, f->r, f->dmg, 0);
            add_fx(FX_EXPL, f->x, f->y, 0.3f, f->r, 0, f->col);
            f->alive = 0; continue;
        }
        if (f->t >= f->dur) f->alive = 0;
    }
}

static void update_bullets(float dt) {
    int i;
    for (i = 0; i < MAX_B; i++) {
        Bullet *b = &BL[i]; float dx, dy;
        if (!b->alive) continue;
        b->life -= dt; if (b->life <= 0) { b->alive = 0; continue; }
        b->x += b->vx * dt; b->y += b->vy * dt;
        dx = b->x - P.x; dy = b->y - P.y;
        if (dx * dx + dy * dy < 7.0f * 7.0f) {
            b->alive = 0;
            if (P.inv <= 0) {
                P.hp -= b->dmg * S.taken; P.inv = 0.3f; P.flash = 0.2f;
                if (P.hp <= 0) { player_down(); if (state == S_DEAD) return; }
            }
        }
    }
}

static void update_gems(float dt) {
    int i;
    for (i = 0; i < MAX_G; i++) {
        Gem *g = &GM[i]; float dx, dy, d2;
        if (!g->alive) continue;
        dx = P.x - g->x; dy = P.y - g->y; d2 = dx * dx + dy * dy;
        if (!g->mag && d2 < S.mag * S.mag) g->mag = 1;
        if (g->mag) {
            float d = sqrtf(d2) + 0.001f, sp = 190.0f + 0.5f * d;
            if (d < 8.0f) { P.xp += g->v * S.xp; g->alive = 0; continue; }
            g->x += dx / d * sp * dt; g->y += dy / d * sp * dt;
        }
    }
}

/* ------------------------------------------------------------------ */
/* level ups                                                           */
/* ------------------------------------------------------------------ */
static void gen_options(void) {
    int n = 0, tries = 0;
    while (n < 3 && tries++ < 60) {
        int id, k, dup = 0;
        float w;
        id = ri(NSP + NPA);
        w = (id < NSP) ? (P.sp[id] ? 1.0f : 0.8f) : 0.7f;
        if (rf() > w) continue;
        for (k = 0; k < n; k++) if (opt[k] == id) dup = 1;
        if (!dup) opt[n++] = id;
    }
    while (n < 3) { opt[n] = n % (NSP + NPA); n++; }
}
static void apply_choice(int id) {
    if (id < NSP) { if (!P.sp[id]) P.cdt[id] = 0.2f; P.sp[id]++; }
    else P.pa[id - NSP]++;
    recompute();
}

static void check_levelup(void) {
    if (P.xp >= P.xpneed) {
        P.xp -= P.xpneed; P.lvl++; P.xpneed = need_xp(P.lvl);
        gen_options();
        recompute();
        P.hp = fminf2(P.maxhp, P.hp + P.maxhp * 0.10f);
        state = S_LEVELUP;
        row = 0;
    }
}

/* ------------------------------------------------------------------ */
/* run lifecycle                                                       */
/* ------------------------------------------------------------------ */
static void start_run(void) {
    int i;
    memset(E, 0, sizeof E); memset(PJ, 0, sizeof PJ); memset(BL, 0, sizeof BL);
    memset(GM, 0, sizeof GM); memset(FX, 0, sizeof FX); memset(&P, 0, sizeof P);
    memset(Cs, 0, sizeof Cs);
    P.fx_ = 1; P.lvl = 1; P.xpneed = need_xp(1);
    P.sp[CH[sel_char].start] = 1;
    if (sel_char == 4) P.sp[SP_AURA] = 1;        /* Solene also starts with Holy Ground */
    if (sel_char == 5) P.sp[SP_MISSILE] = 1;     /* Oryn also starts with Magic Missile */
    stage_off = STG[sel_stage].min * 60.0f;
    recompute();
    for (i = 0; i < STG[sel_stage].lvl; i++) {       /* later stages start with a stronger mage */
        P.lvl++;
        gen_options();
        {   /* auto-pick for the catch-up levels: favour things the mage already owns */
            int k, pick = opt[ri(3)];
            for (k = 0; k < 3; k++) if (opt[k] < NSP && P.sp[opt[k]] && rf() < 0.7f) { pick = opt[k]; break; }
            apply_choice(pick);
        }
    }
    P.xpneed = need_xp(P.lvl);
    P.hp = P.maxhp;
    next_boss = (floorf(stage_off / 180.0f) + 1.0f) * 180.0f;
    next_swarm = stage_off + 40.0f;
    spawn_acc = 0; boss_count = (int)(stage_off / 180.0f); nova_id = 0;
    banner_t = 0; new_relic = -1;
    sv.selc = sel_char; sv.sels = sel_stage;
    save_write();
    state = S_PLAY;
}

static void finish_run(void) {
    float eff = stage_off + P.t;
    int i, before_c = 0, before_s = 0, after_c = 0, after_s = 0;
    for (i = 0; i < NCHAR; i++) before_c += char_unlocked(i);
    for (i = 0; i < NSTAGE; i++) before_s += stage_unlocked(i);
    death_time = eff; death_newbest = 0;
    if (eff > sv.best) { sv.best = eff; death_newbest = 1; }
    sv.total_kills += (unsigned)P.kills;
    for (i = 0; i < NCHAR; i++) after_c += char_unlocked(i);
    for (i = 0; i < NSTAGE; i++) after_s += stage_unlocked(i);
    death_unlock = (after_c - before_c) + (after_s - before_s);
    save_write();
    state = S_DEAD;
}

static void player_down(void) {
    if (P.revives > 0) {                              /* Phoenix Ash */
        int i;
        P.revives--;
        P.hp = P.maxhp * 0.6f; P.inv = 3.0f;
        add_fx(FX_REVIVE, P.x, P.y, 0.7f, 280.0f, 0, RGB(255,180,60));
        for (i = 0; i < MAX_E; i++) {
            Enemy *e = &E[i]; float dx, dy;
            if (!e->alive) continue;
            dx = e->x - P.x; dy = e->y - P.y;
            if (dx * dx + dy * dy < 280.0f * 280.0f) { if (e->boss) e->hp -= e->maxhp * 0.1f; else kill_enemy(e); }
        }
        for (i = 0; i < MAX_B; i++) BL[i].alive = 0;
        say("PHOENIX REVIVE!");
    } else finish_run();
}

/* ------------------------------------------------------------------ */
/* per-state updates                                                   */
/* ------------------------------------------------------------------ */
static void update_play(const Input *in, float dt) {
    float eff, m, mx, my, ml;
    int n;
    P.t += dt; eff = stage_off + P.t; m = eff / 60.0f;
    mx = (float)((in->buttons & BTN_RIGHT) ? 1 : 0) - (float)((in->buttons & BTN_LEFT) ? 1 : 0) + (float)in->ax / 127.0f;
    my = (float)((in->buttons & BTN_DOWN) ? 1 : 0) - (float)((in->buttons & BTN_UP) ? 1 : 0) + (float)in->ay / 127.0f;
    ml = mx * mx + my * my;
    if (ml > 1.0f) { ml = sqrtf(ml); mx /= ml; my /= ml; }
    if (ml > 0.01f) { float l = sqrtf(mx * mx + my * my); P.fx_ = mx / l; P.fy_ = my / l; }
    P.x += mx * PLR_SPEED * S.spd * dt; P.y += my * PLR_SPEED * S.spd * dt;
    if (P.inv > 0) P.inv -= dt;
    if (P.flash > 0) P.flash -= dt;
    if (banner_t > 0) banner_t -= dt;
    P.hp = fminf2(P.maxhp, P.hp + S.regen * dt);

    /* director: spawn pressure, swarms and bosses */
    spawn_acc += fminf2(1.3f + 0.85f * m, 40.0f) * dt;
    if (spawn_acc > 6.0f) spawn_acc = 6.0f;
    while (spawn_acc >= 1.0f) { spawn_acc -= 1.0f; spawn_one(m); }
    if (eff >= next_swarm) {
        int cnt = (int)fminf2(24.0f + 1.5f * m, 70.0f), i, t = (m > 3) ? 3 : 0;
        for (i = 0; i < cnt; i++) {
            int k;
            float a = 6.2832f * (float)i / (float)cnt;
            for (k = 0; k < MAX_E; k++) if (!E[k].alive) {
                init_enemy(&E[k], (i & 1) ? t : 0, P.x + cosf(a) * 290.0f, P.y + sinf(a) * 215.0f, m, 0.7f);
                break;
            }
        }
        next_swarm += 45.0f;
    }
    if (eff >= next_boss) { spawn_boss(m); next_boss += 180.0f; }

    update_spells(dt);
    update_enemies(dt);
    if (state != S_PLAY) return;
    update_proj(dt);
    update_bullets(dt);
    if (state != S_PLAY) return;
    update_fx(dt);
    update_gems(dt);
    n = 0; (void)n;
    check_levelup();
}

static void setup_update(const Input *in) {
    int dir = ((pressed & BTN_RIGHT) ? 1 : 0) - ((pressed & BTN_LEFT) ? 1 : 0), i;
    if (pressed & BTN_UP) row = (row + 5) % 6;
    if (pressed & BTN_DOWN) row = (row + 1) % 6;
    if ((in->buttons & BTN_L) && (in->buttons & BTN_R) && (pressed & BTN_SQUARE)) { sv.best = 36000.0f; save_write(); }
    if (dir) {
        if (row == 0) sel_char = (sel_char + dir + NCHAR) % NCHAR;
        else if (row == 1) sel_stage = (sel_stage + dir + NSTAGE) % NSTAGE;
        else if (row >= 2 && row <= 4) {
            int slot = row - 2, cur = sv.equip[slot], tries;
            for (tries = 0; tries <= NREL + 1; tries++) {
                int ok = 1;
                cur += dir;
                if (cur < -1) cur = NREL - 1;
                if (cur >= NREL) cur = -1;
                if (cur >= 0) {
                    if (sv.rel[cur] <= 0) ok = 0;
                    for (i = 0; i < 3; i++) if (i != slot && sv.equip[i] == cur) ok = 0;
                }
                if (ok) break;
            }
            sv.equip[slot] = cur;
        }
    }
    if (((pressed & BTN_CROSS) && row == 5) || (pressed & BTN_START)) {
        if (char_unlocked(sel_char) && stage_unlocked(sel_stage)) start_run();
    }
}

void game_update(const Input *in, float dt) {
    pressed = in->buttons & ~prevbtn; prevbtn = in->buttons;
    if (dt > 0.05f) dt = 0.05f;
    frame++;
    switch (state) {
    case S_SETUP: setup_update(in); break;
    case S_PLAY:
        if (pressed & BTN_START) { state = S_PAUSE; break; }
        update_play(in, dt);
        break;
    case S_LEVELUP:
        if (pressed & BTN_UP) row = (row + 2) % 3;
        if (pressed & BTN_DOWN) row = (row + 1) % 3;
        if (pressed & (BTN_CROSS | BTN_CIRCLE)) { apply_choice(opt[row]); state = S_PLAY; }
        break;
    case S_PAUSE:
        if (pressed & BTN_START) state = S_PLAY;
        if (pressed & BTN_TRI) { finish_run(); }
        break;
    case S_DEAD:
        if (pressed & (BTN_CROSS | BTN_START)) { row = 5; state = S_SETUP; }
        break;
    }
}

int game_wants_quit(void) { return quit_flag; }

void game_init(unsigned seed) {
    int i;
    rs = seed ? seed : 2463534242u;
    for (i = 0; i < RN; i++) { ctab[i] = cosf(6.2831853f * (float)i / RN); stab[i] = sinf(6.2831853f * (float)i / RN); }
    save_load();
    sel_char = sv.selc; sel_stage = sv.sels;
    if (sel_char < 0 || sel_char >= NCHAR || !char_unlocked(sel_char)) sel_char = 0;
    if (sel_stage < 0 || sel_stage >= NSTAGE || !stage_unlocked(sel_stage)) sel_stage = 0;
    state = S_SETUP; row = 5;
}

/* ------------------------------------------------------------------ */
/* drawing                                                             */
/* ------------------------------------------------------------------ */
static void wrect(float x, float y, float w, float h, unsigned c) {
    int sx = (int)(x - camx + SCR_W / 2), sy = (int)(y - camy + SCR_H / 2);
    if (sx > SCR_W || sy > SCR_H || sx + (int)w < 0 || sy + (int)h < 0) return;
    gfx_rect(sx, sy, (int)w < 1 ? 1 : (int)w, (int)h < 1 ? 1 : (int)h, c);
}
static void dot(float x, float y, float r, unsigned c) { wrect(x - r, y - r, r * 2, r * 2, c); }
static void ringd(float x, float y, float r, unsigned c, float d) {
    int i;
    for (i = 0; i < RN; i++) dot(x + ctab[i] * r, y + stab[i] * r, d, c);
}
static unsigned lighten(unsigned c, int add) {
    int r = (int)(c & 255) + add, g = (int)((c >> 8) & 255) + add, b = (int)((c >> 16) & 255) + add;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return RGB(r, g, b);
}
static unsigned with_alpha(unsigned c, int a) { return (c & 0x00FFFFFFu) | ((unsigned)a << 24); }

static void draw_bar(int x, int y, int w, int h, float f, unsigned fg, unsigned bg) {
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    gfx_rect(x, y, w, h, bg);
    gfx_rect(x, y, (int)(w * f), h, fg);
}

static void draw_world(void) {
    int tx, ty, i;
    const StageDef *st = &STG[sel_stage];
    int x0 = (int)floorf((camx - SCR_W / 2) / 40.0f), y0 = (int)floorf((camy - SCR_H / 2) / 40.0f);
    gfx_rect(0, 0, SCR_W, SCR_H, st->bg);
    for (ty = y0; ty <= y0 + 7; ty++)
        for (tx = x0; tx <= x0 + 12; tx++) {
            unsigned h = ((unsigned)tx * 73856093u) ^ ((unsigned)ty * 19349663u);
            h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
            if ((h & 7) < 3) {
                int px = tx * 40 + (int)(h >> 8) % 36, py = ty * 40 + (int)(h >> 16) % 36;
                int big = (h >> 5) & 1;
                wrect((float)px, (float)py, big ? 4.0f : 2.0f, big ? 3.0f : 2.0f, st->dot);
            }
        }
    for (i = 0; i < MAX_G; i++) {
        Gem *g = &GM[i];
        if (!g->alive) continue;
        { float sz = g->v > 40 ? 5.0f : (g->v > 8 ? 4.0f : 3.0f);
          wrect(g->x - sz / 2, g->y - sz / 2, sz, sz, g->v > 40 ? RGB(255,200,80) : RGB(90,230,255)); }
    }
    /* telegraphs under everything */
    for (i = 0; i < MAX_FX; i++) {
        Fx *f = &FX[i];
        if (f->alive && f->type == FX_METEOR) {
            float k = f->t / f->dur;
            ringd(f->x, f->y, f->r, RGBA(255, 80, 60, 150), 1.0f);
            dot(f->x, f->y, f->r * k, RGBA(255, 60, 30, 70));
        }
    }
    for (i = 0; i < MAX_E; i++) {
        Enemy *e = &E[i]; unsigned c;
        if (!e->alive) continue;
        c = e->flash > 0 ? RGB(255,255,255) : (e->slow > 0 ? RGB(120,200,255) : e->col);
        if (e->boss) {
            wrect(e->x - e->r, e->y - e->r, e->r * 2, e->r * 2, c);
            wrect(e->x - e->r + 4, e->y - 6, 5, 5, RGB(255,0,0));
            wrect(e->x + e->r - 9, e->y - 6, 5, 5, RGB(255,0,0));
            wrect(e->x - e->r - 2, e->y - e->r - 2, e->r * 2 + 4, 3, lighten(c, 60));
        } else {
            if (e->elite) wrect(e->x - e->r - 1, e->y - e->r - 1, e->r * 2 + 2, e->r * 2 + 2, RGB(255,220,60));
            wrect(e->x - e->r, e->y - e->r, e->r * 2, e->r * 2, c);
            if (e->r >= 5) { wrect(e->x - e->r * 0.5f, e->y - e->r * 0.3f, 2, 2, RGB(255,40,40)); wrect(e->x + e->r * 0.2f, e->y - e->r * 0.3f, 2, 2, RGB(255,40,40)); }
        }
    }
    for (i = 0; i < MAX_B; i++)
        if (BL[i].alive) dot(BL[i].x, BL[i].y, 3.0f, RGB(255, 70, 140));
    for (i = 0; i < MAX_P; i++) {
        Proj *p = &PJ[i];
        if (!p->alive) continue;
        if (p->type == 0) { dot(p->x, p->y, p->r, RGB(150,220,255)); dot(p->x - p->vx * 0.03f, p->y - p->vy * 0.03f, p->r * 0.7f, RGBA(90,160,255,150)); }
        else { dot(p->x, p->y, p->r, RGB(255,200,60)); dot(p->x - p->vx * 0.04f, p->y - p->vy * 0.04f, p->r * 0.8f, RGBA(255,100,20,160)); }
    }
    /* orbs + aura */
    if (P.sp[SP_ORBS]) {
        const SpellCalc *c = &Cs[SP_ORBS];
        float R = 46.0f * S.area * (1.0f + 0.5f * (c->size - 1.0f));
        for (i = 0; i < c->n; i++) {
            float a = P.orbang + 6.2832f * (float)i / (float)c->n;
            dot(P.x + cosf(a) * R, P.y + sinf(a) * R, 4.5f * c->size, RGB(210,130,255));
        }
    }
    if (P.sp[SP_AURA]) {
        float r = fminf2(48.0f + 1.5f * fminf2((float)P.sp[SP_AURA], 30.0f), 120.0f) * S.area * Cs[SP_AURA].size;
        ringd(P.x, P.y, r, RGBA(255,240,170,110), 1.0f);
    }
    /* player */
    if (!(P.inv > 0 && (frame & 4))) {
        unsigned c = CH[sel_char].col;
        wrect(P.x - 4, P.y - 3, 8, 9, P.flash > 0 ? RGB(255,255,255) : c);
        wrect(P.x - 5, P.y - 5, 10, 3, lighten(c, -40));
        wrect(P.x - 2, P.y - 9, 4, 4, lighten(c, -40));
        wrect(P.x - 2, P.y - 1, 1, 1, RGB(0,0,0)); wrect(P.x + 1, P.y - 1, 1, 1, RGB(0,0,0));
    }
    /* effects on top */
    for (i = 0; i < MAX_FX; i++) {
        Fx *f = &FX[i];
        if (!f->alive || f->t < 0) continue;
        switch (f->type) {
        case FX_NOVA: { float rad = f->r * fminf2(f->t / f->dur, 1.0f); ringd(f->x, f->y, rad, with_alpha(f->col, 200), 2.0f); } break;
        case FX_EXPL: { float k = f->t / f->dur; dot(f->x, f->y, f->r * (0.5f + 0.5f * k), RGBA(255, 170, 50, (int)(160 * (1.0f - k)))); } break;
        case FX_REVIVE: { float k = f->t / f->dur; ringd(f->x, f->y, f->r * k, RGBA(255, 200, 80, 220), 3.0f); } break;
        case FX_BOLT:
            wrect(f->x - 1, f->y - 70, 3, 22, f->col);
            wrect(f->x - 3, f->y - 48, 3, 22, f->col);
            wrect(f->x - 1, f->y - 26, 3, 24, RGB(255,255,255));
            dot(f->x, f->y, 6, RGBA(255,255,140,160));
            break;
        default: break;
        }
    }
}

static void draw_hud(void) {
    char b[40], a[24];
    int i, x;
    draw_bar(6, 6, 110, 9, P.hp / P.maxhp, RGB(220,50,60), RGB(50,10,14));
    fmtnum(P.hp, a, sizeof a); fmtnum(P.maxhp, b, sizeof b);
    { char t[72]; snprintf(t, sizeof t, "%s/%s", a, b); text_s(10, 7, t, 1, RGB(255,255,255)); }
    snprintf(b, sizeof b, "LV %d", P.lvl); text_s(6, 19, b, 2, RGB(255,255,255));
    fmttime(stage_off + P.t, a, sizeof a); text_s(SCR_W - 6 - text_w(a, 2), 6, a, 2, RGB(255,255,255));
    snprintf(b, sizeof b, "KILLS %d", P.kills); text_s(SCR_W - 6 - text_w(b, 1), 24, b, 1, RGB(220,220,220));
    draw_bar(0, SCR_H - 5, SCR_W, 5, P.xp / P.xpneed, RGB(90,230,255), RGB(10,30,40));
    if (boss_alive >= 0) {
        Enemy *e = &E[boss_alive];
        draw_bar(SCR_W / 2 - 100, 6, 200, 8, e->hp / e->maxhp, RGB(190,50,200), RGB(30,10,40));
        text_c(SCR_W / 2, 16, BOSSN[e->type - 100], 1, RGB(255,255,255));
    }
    x = 6;
    for (i = 0; i < NSP; i++) {
        if (!P.sp[i]) continue;
        gfx_rect(x, SCR_H - 19, 10, 10, SP[i].col);
        snprintf(b, sizeof b, "%d%s", P.sp[i], Cs[i].raw > SP[i].cap ? "+" : "");
        text_s(x + 12, SCR_H - 18, b, 1, RGB(255,255,255));
        x += 14 + text_w(b, 1) + 4;
    }
    if (banner_t > 0) text_c(SCR_W / 2, 44, banner, 2, banner_t > 2.5f || ((int)(banner_t * 6) & 1) ? RGB(255,230,120) : RGB(255,255,255));
}

static void shade_screen(int a) { gfx_rect(0, 0, SCR_W, SCR_H, RGBA(0, 0, 0, a)); }

static void draw_levelup(void) {
    int i;
    shade_screen(170);
    text_c(SCR_W / 2, 18, "LEVEL UP!", 3, RGB(255,230,120));
    for (i = 0; i < 3; i++) {
        int id = opt[i], y = 62 + i * 60, sel = (i == row);
        const char *nm, *ds; unsigned col; char b[48];
        if (id < NSP) {
            int L = P.sp[id];
            nm = SP[id].name; ds = SP[id].desc; col = SP[id].col;
            if (L) {
                int raw = raw_count(id, L + 1);
                snprintf(b, sizeof b, "LV %d > %d%s", L, L + 1, raw > SP[id].cap ? "  FUSES" : "");
            } else snprintf(b, sizeof b, "NEW SPELL");
        } else {
            nm = PN[id - NSP]; ds = PD[id - NSP]; col = RGB(140,255,160);
            snprintf(b, sizeof b, "LV %d > %d", P.pa[id - NSP], P.pa[id - NSP] + 1);
        }
        gfx_rect(40, y, 400, 52, sel ? RGB(70,60,120) : RGB(30,26,50));
        if (sel) { gfx_rect(40, y, 400, 2, RGB(255,230,120)); gfx_rect(40, y + 50, 400, 2, RGB(255,230,120)); }
        gfx_rect(50, y + 10, 32, 32, col);
        text(94, y + 8, nm, 2, RGB(255,255,255));
        text(94, y + 26, ds, 1, RGB(200,200,220));
        text(94, y + 38, b, 1, RGB(255,230,120));
    }
    text_c(SCR_W / 2, 250, "UP/DOWN + X", 1, RGB(200,200,200));
}

static void draw_pause(void) {
    int i, y = 40;
    char b[64];
    shade_screen(170);
    text_c(SCR_W / 2, 14, "PAUSED", 3, RGB(255,255,255));
    for (i = 0; i < NSP; i++) {
        if (!P.sp[i]) continue;
        gfx_rect(60, y, 8, 8, SP[i].col);
        snprintf(b, sizeof b, "%s LV %d  DMG %s", SP[i].name, P.sp[i], "");
        { char d[24]; fmtnum(Cs[i].dmg, d, sizeof d);
          snprintf(b, sizeof b, "%s LV %d  DMG %s  X%d%s", SP[i].name, P.sp[i], d, Cs[i].n, Cs[i].raw > SP[i].cap ? " FUSED" : ""); }
        text(74, y, b, 1, RGB(255,255,255));
        y += 12;
    }
    y += 6;
    for (i = 0; i < NPA; i++) {
        if (!P.pa[i]) continue;
        snprintf(b, sizeof b, "%s LV %d", PN[i], P.pa[i]);
        text(60, y, b, 1, RGB(140,255,160)); y += 10;
    }
    text_c(SCR_W / 2, 246, "START RESUME   TRIANGLE GIVE UP", 1, RGB(200,200,200));
}

static void draw_dead(void) {
    char b[64], a[24];
    shade_screen(200);
    text_c(SCR_W / 2, 30, "YOU HAVE FALLEN", 3, RGB(255,90,90));
    fmttime(death_time, a, sizeof a);
    snprintf(b, sizeof b, "SURVIVED %s", a); text_c(SCR_W / 2, 80, b, 2, RGB(255,255,255));
    snprintf(b, sizeof b, "LEVEL %d   KILLS %d", P.lvl, P.kills); text_c(SCR_W / 2, 106, b, 2, RGB(255,255,255));
    if (death_newbest) text_c(SCR_W / 2, 140, "NEW BEST!", 2, RGB(255,230,120));
    if (death_unlock) text_c(SCR_W / 2, 166, "NEW CHARACTER OR STAGE UNLOCKED!", 1, RGB(140,255,160));
    if (new_relic >= 0) text_c(SCR_W / 2, 186, "RELICS KEPT FOR NEXT RUN", 1, RGB(200,200,255));
    text_c(SCR_W / 2, 240, "PRESS X", 1, RGB(200,200,200));
}

static void draw_setup(void) {
    int i, y = 52;
    char b[80], a[24];
    gfx_rect(0, 0, SCR_W, SCR_H, RGB(14, 10, 28));
    for (i = 0; i < 40; i++) gfx_rect((i * 97 + 13) % SCR_W, (i * 53 + 7) % SCR_H, 2, 2, RGB(70, 60, 110));
    text_c(SCR_W / 2, 8, "ARCANE ENDLESS", 4, RGB(190,150,255));
    fmttime(sv.best, a, sizeof a);
    snprintf(b, sizeof b, "BEST %s", a);
    text_c(SCR_W / 2, 36, b, 1, RGB(255,230,120));

    /* row 0: character */
    gfx_rect(30, y - 4, 420, 44, row == 0 ? RGB(60,50,100) : RGB(28,22,50));
    text(40, y, "CHARACTER", 1, RGB(200,200,220));
    snprintf(b, sizeof b, "< %s >", CH[sel_char].name);
    text(140, y - 1, b, 2, char_unlocked(sel_char) ? CH[sel_char].col : RGB(120,120,120));
    text(40, y + 14, CH[sel_char].desc, 1, RGB(190,190,210));
    if (!char_unlocked(sel_char)) { snprintf(b, sizeof b, "LOCKED: SURVIVE %d MIN", CH[sel_char].unlock_min); text(40, y + 26, b, 1, RGB(255,120,120)); }
    gfx_rect(400, y + 2, 30, 30, CH[sel_char].col);
    y += 50;

    /* row 1: stage */
    gfx_rect(30, y - 4, 420, 44, row == 1 ? RGB(60,50,100) : RGB(28,22,50));
    text(40, y, "STAGE", 1, RGB(200,200,220));
    snprintf(b, sizeof b, "< %s >", STG[sel_stage].name);
    text(140, y - 1, b, 2, stage_unlocked(sel_stage) ? RGB(255,255,255) : RGB(120,120,120));
    snprintf(b, sizeof b, "START AT %d MIN WITH LV %d MAGE", STG[sel_stage].min, STG[sel_stage].lvl + 1);
    text(40, y + 14, b, 1, RGB(190,190,210));
    if (!stage_unlocked(sel_stage)) { snprintf(b, sizeof b, "LOCKED: SURVIVE %d MIN", STG[sel_stage].min); text(40, y + 26, b, 1, RGB(255,120,120)); }
    gfx_rect(400, y + 2, 30, 30, STG[sel_stage].bg);
    gfx_rect(406, y + 8, 6, 6, STG[sel_stage].dot);
    y += 50;

    /* rows 2-4: relics */
    for (i = 0; i < 3; i++) {
        int r = sv.equip[i];
        gfx_rect(30, y - 3, 420, 22, row == 2 + i ? RGB(60,50,100) : RGB(28,22,50));
        snprintf(b, sizeof b, "RELIC %d", i + 1);
        text(40, y + 2, b, 1, RGB(200,200,220));
        if (r >= 0) {
            snprintf(b, sizeof b, "< %s LV %d >", RELN[r], sv.rel[r]);
            text(110, y, b, 1, RGB(255,230,120));
            text(110, y + 9, RELD[r], 1, RGB(170,170,200));
        } else text(110, y + 5, "< EMPTY >", 1, RGB(150,150,170));
        y += 25;
    }
    gfx_rect(160, y, 160, 22, row == 5 ? RGB(110,80,200) : RGB(50,40,90));
    text_c(SCR_W / 2, y + 5, "START RUN", 2, RGB(255,255,255));
    text_c(SCR_W / 2, 258, "UP/DOWN ROW  LEFT/RIGHT CHANGE  X OR START BEGIN", 1, RGB(140,140,170));
}

void game_draw(void) {
    if (state == S_SETUP) { draw_setup(); return; }
    camx = P.x; camy = P.y;
    draw_world();
    draw_hud();
    if (state == S_LEVELUP) draw_levelup();
    else if (state == S_PAUSE) draw_pause();
    else if (state == S_DEAD) draw_dead();
}

/* ------------------------------------------------------------------ */
/* headless test helpers (desktop only, never compiled for the PSP)     */
/* ------------------------------------------------------------------ */
#ifdef GAME_TEST
void game_test_start(int ch, int stage) { sel_char = ch; sel_stage = stage; start_run(); }
void game_test_stats(float *t, int *lvl, int *enemies, int *st, float *hp) {
    *t = stage_off + P.t; *lvl = P.lvl; *enemies = ecount; *st = state; *hp = P.hp;
}
void game_bot(Input *in) {
    int i;
    float fx = 0, fy = 0, gx = 0, gy = 0, bd = 1e9f;
    memset(in, 0, sizeof *in);
    if (state == S_LEVELUP) { in->buttons = (frame & 1) ? BTN_CROSS : 0; return; }
    if (state == S_DEAD) return;
    for (i = 0; i < MAX_E; i++) {
        Enemy *e = &E[i]; float dx, dy, d2;
        if (!e->alive) continue;
        dx = P.x - e->x; dy = P.y - e->y; d2 = dx * dx + dy * dy + 1.0f;
        if (d2 < 140.0f * 140.0f) { fx += dx / d2 * 140.0f; fy += dy / d2 * 140.0f; }
    }
    for (i = 0; i < MAX_G; i++) if (GM[i].alive) {
        float dx = GM[i].x - P.x, dy = GM[i].y - P.y, d2 = dx * dx + dy * dy;
        if (d2 < bd) { bd = d2; gx = dx; gy = dy; }
    }
    if (bd < 1e8f) { float d = sqrtf(bd) + 1.0f; fx += gx / d * 0.9f; fy += gy / d * 0.9f; }
    in->ax = (int)(fx * 127.0f); in->ay = (int)(fy * 127.0f);
    if (in->ax > 127) in->ax = 127;
    if (in->ax < -127) in->ax = -127;
    if (in->ay > 127) in->ay = 127;
    if (in->ay < -127) in->ay = -127;
}
#endif
