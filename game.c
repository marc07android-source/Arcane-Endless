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
#define MAX_P   120
#define MAX_G   140
#define MAX_B   40
#define MAX_FX  72
#define NSP     16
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

#define RN 64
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
enum { SP_MISSILE, SP_FIREBALL, SP_NOVA, SP_LIGHTNING, SP_ORBS, SP_METEOR, SP_AURA,
       SP_WIND, SP_ICELANCE, SP_POISON, SP_VOID, SP_BEAM, SP_SPIKES, SP_TRAIL, SP_PRISM, SP_SPIRITS };
typedef struct { const char *name, *desc; float dmg, cd; int cap; unsigned col; } SpellDef;
static const SpellDef SP[NSP] = {
    {"MAGIC MISSILE", "HOMING ARCANE BOLTS",   8.0f, 0.60f, 5, RGB(120,200,255)},
    {"FIREBALL",      "EXPLODING FLAMES",     18.0f, 1.30f, 3, RGB(255,140, 40)},
    {"FROST NOVA",    "SLOWING ICE RING",     11.0f, 1.80f, 2, RGB(150,230,255)},
    {"LIGHTNING",     "STRIKES FAR FOES",     13.0f, 1.00f, 8, RGB(255,255,120)},
    {"ARCANE ORBS",   "ORBITING SPHERES",      7.0f, 0.00f, 6, RGB(200,120,255)},
    {"METEOR RAIN",   "FALLING STARS",        30.0f, 2.20f, 4, RGB(255, 90, 60)},
    {"HOLY GROUND",   "DAMAGING AURA",         6.0f, 0.50f, 1, RGB(255,240,170)},
    {"WIND BLADES",   "PIERCING GALE FAN",     7.0f, 0.80f, 6, RGB(170,255,190)},
    {"ICE LANCE",     "PIERCING FROST SPEAR", 16.0f, 1.50f, 3, RGB(140,210,255)},
    {"POISON CLOUD",  "LINGERING TOXIC GAS",   5.0f, 2.40f, 3, RGB(130,230, 70)},
    {"VOID SINGULARITY","PULLS AND CRUSHES",   8.0f, 6.00f, 1, RGB(170, 80,240)},
    {"ARCANE BEAM",   "LINE OF PURE MANA",    12.0f, 1.40f, 4, RGB(255,120,255)},
    {"EARTH SPIKES",  "SPIKES ERUPT",         11.0f, 1.10f, 7, RGB(205,165, 95)},
    {"INFERNO TRAIL", "FIRE BEHIND YOU",       4.0f, 0.45f, 3, RGB(255,130, 40)},
    {"PRISM BURST",   "SHARDS IN ALL DIRECTIONS",6.0f,1.70f,12, RGB(255,210,130)},
    {"SPIRIT GUARDIANS","GHOSTS ORBIT WIDE",   9.0f, 0.00f, 4, RGB(150,255,230)}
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
    float x, y, hp, maxhp, spd, dmg, r, slow, orbcd, orbcd2, flash, t1, t2, t3, gem;
    int type, novaid;
    unsigned char alive, boss, elite, pad;
    unsigned col;
} Enemy;
typedef struct { float x, y, vx, vy, dmg, r, aoe, life; int type, tgt, pierce, spell, tier, hn; int hist[4]; unsigned char alive; } Proj;
typedef struct { float x, y, vx, vy, dmg, life; unsigned char alive; } Bullet;
typedef struct { float x, y, v; unsigned char alive, mag; } Gem;
enum { FX_EXPL, FX_NOVA, FX_METEOR, FX_BOLT, FX_REVIVE, FX_CLOUD, FX_HOLE, FX_SPIKE, FX_SPIKEOUT, FX_BEAM };
typedef struct { float x, y, x2, y2, t, dur, r, dmg, tick; int type, id, spell, tier; unsigned char alive; unsigned col; } Fx;

static Enemy  E[MAX_E];
static Proj   PJ[MAX_P];
static Bullet BL[MAX_B];
static Gem    GM[MAX_G];
static Fx     FX[MAX_FX];

static struct {
    float x, y, hp, maxhp, xp, xpneed, inv, t, orbang, fx_, fy_, regen, flash;
    int lvl, kills, revives;
    int sp[NSP], pa[NPA];
    float cdt[NSP], auracd, trailcd;
} P;

typedef struct { float dmg, cd, size; int n, raw, tier; } SpellCalc;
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
static int tier_for(int L) { return L >= 40 ? 4 : L >= 25 ? 3 : L >= 12 ? 2 : L >= 5 ? 1 : 0; }
static int passive_spell(int s) { return s == SP_ORBS || s == SP_AURA || s == SP_SPIRITS || s == SP_TRAIL; }
static int raw_count(int s, int L) {
    switch (s) {
    case SP_MISSILE:   return 1 + (L - 1) / 2;
    case SP_FIREBALL:  return 1 + (L - 1) / 3;
    case SP_NOVA:      return 1 + (L - 1) / 4;
    case SP_LIGHTNING: return 1 + (L - 1) / 2;
    case SP_ORBS:      return 1 + (L - 1) / 2;
    case SP_METEOR:    return 1 + (L - 1) / 3;
    case SP_WIND:      return 1 + (L - 1) / 2;
    case SP_ICELANCE:  return 1 + (L - 1) / 3;
    case SP_POISON:    return 1 + (L - 1) / 3;
    case SP_VOID:      return 1 + (L - 1) / 6;
    case SP_BEAM:      return 1 + (L - 1) / 3;
    case SP_SPIKES:    return 2 + (L - 1) / 2;
    case SP_TRAIL:     return 1 + (L - 1) / 4;
    case SP_PRISM:     return 6 + (L - 1);
    case SP_SPIRITS:   return 1 + (L - 1) / 3;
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
        if (s != SP_ORBS && s != SP_SPIRITS && cd < 0.30f) { boost = 0.30f / cd; cd = 0.30f; }
        Cs[s].dmg = SP[s].dmg * spell_pm(L) * S.dmg * f * boost;
        Cs[s].cd = cd; Cs[s].size = size; Cs[s].n = n; Cs[s].tier = tier_for(L);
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

static void add_proj(int type, int spell, float x, float y, float vx, float vy, float dmg, float r, float aoe, float life, int pierce) {
    int i, k, h;
    for (i = 0; i < MAX_P; i++) if (!PJ[i].alive) {
        Proj *p = &PJ[i];
        p->alive = 1; p->type = type; p->spell = spell; p->tier = Cs[spell].tier; p->x = x; p->y = y; p->vx = vx; p->vy = vy;
        p->dmg = dmg; p->r = r; p->aoe = aoe; p->life = life; p->pierce = pierce; p->tgt = -1; p->hn = 0;
        for (h = 0; h < 4; h++) p->hist[h] = -1;
        return;
    }
    for (k = 0; k < 12; k++) {              /* pool full: merge into an existing bolt, damage is conserved */
        int j = ri(MAX_P);
        if (PJ[j].alive && PJ[j].type == type && PJ[j].spell == spell) {
            PJ[j].dmg += dmg;
            if (PJ[j].r < 9.0f) PJ[j].r += 0.25f;
            if (PJ[j].aoe > 0 && PJ[j].aoe < 90.0f) PJ[j].aoe += 1.0f;
            return;
        }
    }
}

static void fx_spell(int k, int spell) { if (k >= 0) { FX[k].spell = spell; FX[k].tier = Cs[spell].tier; } }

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
        if (e->orbcd2 > 0) e->orbcd2 -= step;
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
/* unit direction to a target; falls back to the way the mage is facing */
static void aim_dir(int i, float *ux, float *uy) {
    Enemy *t = (i == 0) ? nearest(P.x, P.y, 320.0f) : rand_target(P.x, P.y, 300.0f);
    if (!t) t = nearest(P.x, P.y, 320.0f);
    if (t) {
        float dx = t->x - P.x, dy = t->y - P.y, d = sqrtf(dx * dx + dy * dy) + 0.001f;
        *ux = dx / d; *uy = dy / d;
    } else { *ux = P.fx_; *uy = P.fy_; }
}
static void spot(float range, float *x, float *y) {         /* a place near some enemy, else near the mage */
    Enemy *t = rand_target(P.x, P.y, range);
    if (t) { *x = t->x + rr(-10, 10); *y = t->y + rr(-10, 10); }
    else { *x = P.x + rr(-110, 110); *y = P.y + rr(-80, 80); }
}

/* effect radii are capped for readability and speed; whatever is cut off becomes extra damage */
static float capr(float r, float mx, float *dmg) {
    if (r > mx) { *dmg *= r / mx; return mx; }
    return r;
}

static void beam_hit(float ux, float uy, float len, float w, float dmg, int s) {
    int j, k;
    for (j = 0; j < MAX_E; j++) {
        Enemy *e = &E[j]; float rx, ry, t, perp;
        if (!e->alive) continue;
        rx = e->x - P.x; ry = e->y - P.y;
        t = rx * ux + ry * uy;
        if (t < -e->r || t > len) continue;
        perp = rx * uy - ry * ux; if (perp < 0) perp = -perp;
        if (perp < w * 1.5f + e->r) hurt(e, dmg, 0);
    }
    k = add_fx(FX_BEAM, P.x, P.y, 0.22f, w, 0, SP[s].col);
    if (k >= 0) { FX[k].x2 = P.x + ux * len; FX[k].y2 = P.y + uy * len; fx_spell(k, s); }
}

static void cast(int s) {
    const SpellCalc *c = &Cs[s];
    int i, n = c->n, extra = c->raw > SP[s].cap ? c->raw - SP[s].cap : 0, k;
    float vx, vy, ux, uy, x, y; Enemy *t;
    switch (s) {
    case SP_MISSILE:
        for (i = 0; i < n; i++) {
            aim(P.x, P.y, 230.0f, i, &vx, &vy, &t);
            vx += rr(-14, 14); vy += rr(-14, 14);
            add_proj(0, s, P.x, P.y, vx, vy, c->dmg, 3.0f * c->size, 0, 2.2f, 2 + extra / 2);
        }
        break;
    case SP_FIREBALL:
        for (i = 0; i < n; i++) {
            aim(P.x, P.y, 160.0f, i, &vx, &vy, &t);
            float d = c->dmg, ar = capr(36.0f * S.area * c->size, 60.0f, &d);
            add_proj(1, s, P.x, P.y, vx, vy, d, 4.5f * c->size, ar, 2.0f, 1);
        }
        break;
    case SP_NOVA:
        for (i = 0; i < n; i++) {
            float d = c->dmg, r = capr(fminf2(70.0f + 5.0f * (float)P.sp[s], 160.0f) * S.area * c->size, 180.0f, &d);
            k = add_fx(FX_NOVA, P.x, P.y, 0.55f, r, d, SP[s].col);
            if (k >= 0) { FX[k].t = -0.25f * (float)i; fx_spell(k, s); }
        }
        break;
    case SP_LIGHTNING:
        for (i = 0; i < n; i++) {
            t = (i == 0) ? nearest(P.x, P.y, 210.0f * S.area) : rand_target(P.x, P.y, 210.0f * S.area);
            if (!t) break;
            k = add_fx(FX_BOLT, t->x, t->y, 0.16f, 0, 0, SP[s].col);
            fx_spell(k, s);
            hurt(t, c->dmg, 0);
        }
        break;
    case SP_METEOR:
        for (i = 0; i < n; i++) {
            float d = c->dmg, r;
            spot(230.0f, &x, &y);
            r = capr(34.0f * S.area * c->size, 55.0f, &d);
            k = add_fx(FX_METEOR, x, y, 0.85f, r, d, SP[s].col);
            fx_spell(k, s);
        }
        break;
    case SP_WIND:
        aim_dir(0, &ux, &uy);
        for (i = 0; i < n; i++) {
            float a = ((float)i - (float)(n - 1) * 0.5f) * 0.20f, cs = cosf(a), sn = sinf(a);
            add_proj(2, s, P.x, P.y, (ux * cs - uy * sn) * 270.0f, (ux * sn + uy * cs) * 270.0f,
                     c->dmg, 4.0f * c->size, 0, 1.2f, 4 + extra);
        }
        break;
    case SP_ICELANCE:
        for (i = 0; i < n; i++) {
            aim_dir(i, &ux, &uy);
            add_proj(2, s, P.x, P.y, ux * 320.0f, uy * 320.0f, c->dmg, 5.0f * c->size, 0, 1.4f, 6 + extra);
        }
        break;
    case SP_PRISM: {
        float a0 = rr(0, 6.28f);
        for (i = 0; i < n; i++) {
            float a = a0 + 6.2832f * (float)i / (float)n;
            add_proj(2, s, P.x, P.y, cosf(a) * 190.0f, sinf(a) * 190.0f, c->dmg, 2.6f * c->size, 0, 0.95f, 2 + extra);
        }
    } break;
    case SP_POISON:
        for (i = 0; i < n; i++) {
            float d = c->dmg, r;
            spot(240.0f, &x, &y);
            r = capr(38.0f * S.area * c->size, 62.0f, &d);
            k = add_fx(FX_CLOUD, x, y, 3.5f, r, d, SP[s].col);
            fx_spell(k, s); if (k >= 0) FX[k].tick = 0.1f;
        }
        break;
    case SP_VOID:
        {
            float d = c->dmg, r;
            spot(200.0f, &x, &y);
            r = capr(70.0f * S.area * c->size, 95.0f, &d);
            k = add_fx(FX_HOLE, x, y, 3.0f, r, d, SP[s].col);
        }
        fx_spell(k, s); if (k >= 0) FX[k].tick = 0.3f;
        break;
    case SP_BEAM:
        for (i = 0; i < n; i++) {
            aim_dir(i, &ux, &uy);
            beam_hit(ux, uy, 250.0f * fminf2(S.area, 1.6f), (4.0f + 0.8f * (float)c->tier) * c->size, c->dmg, s);
        }
        break;
    case SP_SPIKES:
        for (i = 0; i < n; i++) {
            float d = c->dmg, r;
            spot(220.0f, &x, &y);
            r = capr(18.0f * S.area * c->size, 30.0f, &d);
            k = add_fx(FX_SPIKE, x, y, 0.4f, r, d, SP[s].col);
            fx_spell(k, s);
        }
        break;
    default: break;
    }
}

static void explode(Proj *p) {
    int k;
    aoe(p->x, p->y, p->aoe, p->dmg, 0);
    k = add_fx(FX_EXPL, p->x, p->y, 0.25f + 0.04f * (float)p->tier, p->aoe, 0, SP[SP_FIREBALL].col);
    if (k >= 0) FX[k].tier = p->tier;
}

static float aura_raw(void) {
    return fminf2(48.0f + 1.5f * fminf2((float)P.sp[SP_AURA], 30.0f), 120.0f) * S.area * Cs[SP_AURA].size;
}
static float aura_radius(void) { float r = aura_raw(); return r > 110.0f ? 110.0f : r; }

/* position of orbiter i of spell s (Arcane Orbs hug the mage, Spirit Guardians roam wide the other way) */
static void orbit_geom(int s, int i, float da, float *ox, float *oy, float *orr) {
    const SpellCalc *c = &Cs[s];
    float R, a;
    if (s == SP_ORBS) {
        R = 46.0f * S.area * (1.0f + 0.5f * (c->size - 1.0f));
        a = P.orbang + 6.2832f * (float)i / (float)c->n - da;
        *orr = 4.5f * c->size;
    } else {
        R = 82.0f * S.area * (1.0f + 0.4f * (c->size - 1.0f));
        a = -P.orbang * 0.7f + 6.2832f * (float)i / (float)c->n + da;
        *orr = 6.5f * c->size;
    }
    *ox = P.x + cosf(a) * R; *oy = P.y + sinf(a) * R;
}

static void update_spells(float dt) {
    int s, i, j, k;
    for (s = 0; s < NSP; s++) {
        if (!P.sp[s] || passive_spell(s)) continue;
        P.cdt[s] -= dt;
        if (P.cdt[s] <= 0) { cast(s); P.cdt[s] += Cs[s].cd; if (P.cdt[s] < 0) P.cdt[s] = 0; }
    }
    if (P.sp[SP_ORBS] || P.sp[SP_SPIRITS]) P.orbang += dt * 2.8f;
    for (k = 0; k < 2; k++) {                                  /* orbiters: no entities, pure math */
        int s2 = k ? SP_SPIRITS : SP_ORBS;
        const SpellCalc *c = &Cs[s2];
        if (!P.sp[s2]) continue;
        for (i = 0; i < c->n; i++) {
            float ox, oy, orr;
            orbit_geom(s2, i, 0, &ox, &oy, &orr);
            for (j = 0; j < MAX_E; j++) {
                Enemy *e = &E[j]; float dx, dy, rr2, *cd = k ? &e->orbcd2 : &e->orbcd;
                if (!e->alive || *cd > 0) continue;
                dx = e->x - ox; dy = e->y - oy; rr2 = orr + e->r;
                if (dx * dx + dy * dy < rr2 * rr2) { *cd = 0.45f; hurt(e, c->dmg, 0); }
            }
        }
    }
    if (P.sp[SP_AURA]) {
        const SpellCalc *c = &Cs[SP_AURA];
        P.auracd -= dt;
        if (P.auracd <= 0) {
            P.auracd += c->cd; if (P.auracd < 0) P.auracd = 0;
            { float d = c->dmg, r = aura_raw(); if (r > 110.0f) d *= r / 110.0f; aoe(P.x, P.y, aura_radius(), d, 0); }
        }
    }
    if (P.sp[SP_TRAIL]) {                                      /* flame patches dropped behind the mage */
        const SpellCalc *c = &Cs[SP_TRAIL];
        P.trailcd -= dt;
        if (P.trailcd <= 0) {
            int f; float d = c->dmg, r;
            P.trailcd += c->cd; if (P.trailcd < 0) P.trailcd = 0;
            r = capr((14.0f + 7.0f * (float)(c->n - 1)) * S.area * c->size, 38.0f, &d);
            f = add_fx(FX_CLOUD, P.x, P.y, 2.4f, r, d, SP[SP_TRAIL].col);
            fx_spell(f, SP_TRAIL); if (f >= 0) FX[f].tick = 0.2f;
        }
    }
}

static void update_proj(float dt) {
    int i, j;
    for (i = 0; i < MAX_P; i++) {
        Proj *p = &PJ[i];
        float slow;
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
        slow = (p->spell == SP_ICELANCE) ? 1.3f : 0.0f;
        for (j = 0; j < MAX_E; j++) {
            Enemy *e = &E[j]; float dx, dy, rr2; int h, seen = 0;
            if (!e->alive) continue;
            dx = e->x - p->x; dy = e->y - p->y; rr2 = p->r + e->r;
            if (dx > rr2 || dx < -rr2 || dy > rr2 || dy < -rr2) continue;
            for (h = 0; h < 4; h++) if (p->hist[h] == j) seen = 1;
            if (seen) continue;
            if (dx * dx + dy * dy < rr2 * rr2) {
                if (p->type == 1) { explode(p); p->alive = 0; break; }
                hurt(e, p->dmg, slow); p->hist[p->hn++ & 3] = j;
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
            int k;
            aoe(f->x, f->y, f->r, f->dmg, 0);
            k = add_fx(FX_EXPL, f->x, f->y, 0.3f + 0.04f * (float)f->tier, f->r, 0, f->col);
            if (k >= 0) FX[k].tier = f->tier;
            f->alive = 0; continue;
        } else if (f->type == FX_SPIKE && f->t >= f->dur) {
            aoe(f->x, f->y, f->r, f->dmg, 0);
            f->type = FX_SPIKEOUT; f->t = 0; f->dur = 0.35f; continue;
        } else if (f->type == FX_CLOUD) {
            f->tick -= dt;
            if (f->tick <= 0) { aoe(f->x, f->y, f->r, f->dmg, 0); f->tick += 0.5f; }
        } else if (f->type == FX_HOLE) {
            float pr = f->r * 1.4f;
            for (j = 0; j < MAX_E; j++) {
                Enemy *e = &E[j]; float dx = f->x - e->x, dy = f->y - e->y, d2;
                if (!e->alive) continue;
                d2 = dx * dx + dy * dy;
                if (d2 < pr * pr && d2 > 16.0f) {
                    float d = sqrtf(d2), pull = (e->boss ? 30.0f : 110.0f) * dt;
                    e->x += dx / d * pull; e->y += dy / d * pull;
                }
            }
            f->tick -= dt;
            if (f->tick <= 0) { aoe(f->x, f->y, f->r * 0.75f, f->dmg, 0); f->tick += 0.4f; }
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
/* Render governor: rects drawn last frame pick this frame's level of detail (0 full, 1 lean, 2 minimal),
   and a hard cap keeps the PSP draw list from ever overflowing. */
#define WORLD_RECT_CAP 2800
static int wcount = 0, lod = 0;
static void wrect(float x, float y, float w, float h, unsigned c) {
    int sx = (int)(x - camx + SCR_W / 2), sy = (int)(y - camy + SCR_H / 2);
    if (sx > SCR_W || sy > SCR_H || sx + (int)w < 0 || sy + (int)h < 0) return;
    if (wcount >= WORLD_RECT_CAP) return;
    wcount++;
    gfx_rect(sx, sy, (int)w < 1 ? 1 : (int)w, (int)h < 1 ? 1 : (int)h, c);
}
static void dot(float x, float y, float r, unsigned c) {
    if (r < 5.0f) { wrect(x - r, y - r, r * 2, r * 2, c); return; }
    {   /* big dots are drawn as stacked strips so they read as round discs */
        int n = (int)(r / 3.0f) + 2, i;
        if (n > 10) n = 10;
        if (lod >= 2 && n > 4) n = 4;
        for (i = 0; i < n; i++) {
            float yc = ((float)i + 0.5f) / (float)n * 2.0f - 1.0f, half = sqrtf(1.0f - yc * yc) * r;
            wrect(x - half, y + yc * r - r / (float)n, half * 2.0f, r * 2.0f / (float)n + 0.5f, c);
        }
    }
}
static void ringd(float x, float y, float r, unsigned c, float d) {
    int i, step = (r < 40.0f ? 4 : (r < 90.0f ? 2 : 1)) << lod;
    if (step > 16) step = 16;
    float sz = d + r * 0.018f;                         /* bigger rings get slightly chunkier beads */
    for (i = 0; i < RN; i += step) dot(x + ctab[i] * r, y + stab[i] * r, sz, c);
}
static unsigned lighten(unsigned c, int add) {
    int r = (int)(c & 255) + add, g = (int)((c >> 8) & 255) + add, b = (int)((c >> 16) & 255) + add;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (b < 0) b = 0;
    return RGB(r, g, b);
}
static unsigned with_alpha(unsigned c, int a) { return (c & 0x00FFFFFFu) | ((unsigned)a << 24); }

static void draw_bar(int x, int y, int w, int h, float f, unsigned fg, unsigned bg) {
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    gfx_rect(x, y, w, h, bg);
    gfx_rect(x, y, (int)(w * f), h, fg);
}

/* ---- spell visuals: every spell has 5 tiers (0..4) that add glow, trails, sparks as it levels ---- */
static int deco_left;                                   /* per-frame budget for decorative extras */
static void halo(float x, float y, float r, unsigned col, int a) {
    if (deco_left <= 0) return;
    deco_left--;
    dot(x, y, r, with_alpha(col, a));
}
static unsigned wht(void) { return RGB(255, 255, 255); }

static void draw_proj(const Proj *p) {
    int t = p->tier, k;
    unsigned col = SP[p->spell].col;
    float r = p->r, x = p->x, y = p->y, sx = -p->vx * 0.022f, sy = -p->vy * 0.022f;
    switch (p->spell) {
    case SP_MISSILE:
        if (t >= 1) halo(x, y, r * (1.8f + 0.25f * (float)t), col, 55 + 10 * t);
        for (k = 1; k <= 1 + t; k++) dot(x + sx * (float)k * 1.6f, y + sy * (float)k * 1.6f, r * (1.0f - 0.12f * (float)k), with_alpha(col, 175 - 25 * k));
        dot(x, y, r, lighten(col, 25 * t));
        if (t >= 3) dot(x, y, r * 0.5f, wht());
        if (t >= 4) { int a = (int)((frame * 3u + (unsigned)(p->tgt + 1) * 5u) & (RN - 1)); dot(x + ctab[a] * r * 3.0f, y + stab[a] * r * 3.0f, 1.2f, wht()); }
        break;
    case SP_FIREBALL:
        if (t >= 1) halo(x, y, r * (1.9f + 0.2f * (float)t), RGB(255, 70, 20), 60 + 12 * t);
        for (k = 1; k <= 2 + t; k++) dot(x + sx * (float)k * 1.8f, y + sy * (float)k * 1.8f, r * (0.95f - 0.1f * (float)k), (k & 1) ? RGBA(255, 110, 20, 170) : RGBA(255, 200, 60, 170));
        dot(x, y, r, RGB(255, 170, 50));
        dot(x, y, r * 0.6f, RGB(255, 235, 150));
        if (t >= 3) dot(x, y, r * 0.3f, wht());
        break;
    case SP_WIND: {
        float l = sqrtf(p->vx * p->vx + p->vy * p->vy) + 0.01f, px = -p->vy / l, py = p->vx / l;
        for (k = 1; k <= 2 + t; k++) dot(x + sx * (float)k * 1.5f, y + sy * (float)k * 1.5f, r * (0.9f - 0.1f * (float)k), with_alpha(col, 160 - 20 * k));
        dot(x + px * r * 1.3f + sx * 0.6f, y + py * r * 1.3f + sy * 0.6f, r * 0.7f, col);
        dot(x - px * r * 1.3f + sx * 0.6f, y - py * r * 1.3f + sy * 0.6f, r * 0.7f, col);
        dot(x, y, r * 0.9f, lighten(col, 30 + 15 * t));
        if (t >= 3) halo(x, y, r * 2.4f, col, 70);
    } break;
    case SP_ICELANCE:
        for (k = 0; k < 3 + t * 2; k++) {
            float f = (float)k;
            dot(x + sx * f * 1.2f, y + sy * f * 1.2f, r * (1.0f - 0.07f * f), k ? with_alpha(col, 225 - 12 * k) : RGB(235, 250, 255));
        }
        if (t >= 2) halo(x, y, r * 2.2f, col, 60);
        if (t >= 4) halo(x, y, r * 3.2f, wht(), 40);
        break;
    default:                                           /* prism shards */
        if (t >= 2) halo(x, y, r * 2.2f, col, 70);
        dot(x + sx, y + sy, r * 0.8f, with_alpha(col, 150));
        dot(x, y, r, lighten(col, 30 * t));
        break;
    }
}

static void draw_orbiters(int s) {
    const SpellCalc *c = &Cs[s];
    int i, t = c->tier, k;
    unsigned col = SP[s].col;
    for (i = 0; i < c->n; i++) {
        float ox, oy, orr;
        orbit_geom(s, i, 0, &ox, &oy, &orr);
        if (s == SP_ORBS) {
            if (t >= 1) halo(ox, oy, orr * (1.8f + 0.2f * (float)t), col, 60);
            if (t >= 2) for (k = 1; k <= 2 + (t >= 4); k++) {
                float tx, ty, tr;
                orbit_geom(s, i, 0.16f * (float)k, &tx, &ty, &tr);
                dot(tx, ty, orr * (1.0f - 0.2f * (float)k), with_alpha(col, 150 - 30 * k));
            }
            dot(ox, oy, orr, lighten(col, 20 * t));
            if (t >= 3) dot(ox, oy, orr * 0.5f, wht());
        } else {                                        /* ghosts: body, wavy tail, eyes */
            if (t >= 1) halo(ox, oy, orr * 2.0f, col, 45 + 8 * t);
            for (k = 1; k <= 2 + (t >= 3); k++) {
                float tx, ty, tr;
                orbit_geom(s, i, 0.18f * (float)k, &tx, &ty, &tr);
                dot(tx, ty, orr * (0.85f - 0.2f * (float)k), with_alpha(col, 140 - 35 * k));
            }
            dot(ox, oy, orr, with_alpha(lighten(col, 20 * t), 230));
            wrect(ox - orr * 0.5f, oy - orr * 0.3f, 2, 2, RGB(20, 40, 50));
            wrect(ox + orr * 0.2f, oy - orr * 0.3f, 2, 2, RGB(20, 40, 50));
            if (t >= 3) halo(ox, oy - orr - 2, 2.5f, wht(), 220);
        }
    }
}

static void draw_aura(void) {
    int t = Cs[SP_AURA].tier, k;
    float r = aura_radius();
    if (t >= 1) dot(P.x, P.y, r, RGBA(255, 240, 170, 20 + 4 * t));
    ringd(P.x, P.y, r, RGBA(255, 240, 170, 110 + 10 * t), 1.0f + 0.6f * (float)t);
    if (t >= 2) ringd(P.x, P.y, r * 0.7f, RGBA(255, 255, 200, 90), 1.0f);
    if (t >= 3) for (k = 0; k < 6; k++) {
        int a = (k * 10 + (int)(frame >> 1)) & (RN - 1);
        dot(P.x + ctab[a] * r * 0.85f, P.y + stab[a] * r * 0.85f, 2.5f, wht());
    }
}

static void draw_ground_fx(const Fx *f) {              /* drawn under monsters */
    int t = f->tier, b;
    unsigned col = f->col;
    float r = f->r;
    if (f->type == FX_METEOR) {
        float k = f->t / f->dur;
        ringd(f->x, f->y, r, RGBA(255, 80, 60, 150), 1.0f);
        dot(f->x, f->y, r * k, RGBA(255, 60, 30, 70));
    } else if (f->type == FX_SPIKE) {
        float k = f->t / f->dur;
        ringd(f->x, f->y, r, RGBA(220, 180, 100, 160), 1.0f);
        dot(f->x, f->y, r * k, RGBA(200, 150, 80, 70));
    } else if (f->type == FX_CLOUD) {
        int nb = 3 + t - lod * 2, fire = (f->spell == SP_TRAIL);
        if (nb < 1) nb = 1;
        float fa = fminf2(1.0f, (f->dur - f->t) / 0.6f);
        dot(f->x, f->y, r, with_alpha(col, (int)(26.0f * fa)));
        for (b = 0; b < nb; b++) {
            int a = (b * 13 + (int)(frame >> 4)) & (RN - 1);
            float rad = r * 0.55f * (0.4f + 0.1f * (float)((b * 7) % 6)), bx = f->x + ctab[a] * rad, by = f->y + stab[a] * rad;
            dot(bx, by, r * 0.38f, with_alpha(col, (int)(48.0f * fa)));
            if (fire) {
                float rise = (float)((frame * 2u + (unsigned)b * 11u) % 24u);
                dot(bx, by - rise * 0.6f, 2.0f + 0.3f * (float)t, RGBA(255, (int)(220.0f - rise * 5.0f), 60, (int)(200.0f * fa)));
            } else dot(bx, by - (float)((frame + (unsigned)b * 9u) % 26u) * 0.5f, 1.5f, RGBA(220, 255, 160, (int)(170.0f * fa)));
        }
        if (t >= 1) ringd(f->x, f->y, r, with_alpha(col, (int)(110.0f * fa)), 1.5f);
    } else if (f->type == FX_HOLE) {
        int m = 10 + 2 * t - lod * 4, j;
        if (m < 5) m = 5;
        float fa = fminf2(1.0f, fminf2(f->t / 0.3f, (f->dur - f->t) / 0.4f));
        dot(f->x, f->y, r * 0.3f, RGBA(10, 0, 20, (int)(230.0f * fa)));
        for (j = 0; j < m; j++) {
            float u = ((float)j + (float)(frame & 31u) / 32.0f) / (float)m, rad = r * (0.25f + 0.75f * u);
            int a = ((int)(u * 40.0f) + (int)(frame >> 2)) & (RN - 1);
            dot(f->x + ctab[a] * rad, f->y + stab[a] * rad, 1.5f + (1.0f - u) * 2.0f, RGBA(190, 110, 255, (int)(190.0f * fa)));
        }
        ringd(f->x, f->y, r * 0.5f, RGBA(120, 40, 200, (int)(120.0f * fa)), 1.5f);
        if (t >= 2) ringd(f->x, f->y, r, RGBA(170, 80, 240, (int)(90.0f * fa)), 1.5f);
    }
}

static void draw_top_fx(const Fx *f) {                  /* drawn above everything */
    int t = f->tier, k;
    float k0 = f->t / f->dur;
    unsigned col = f->col;
    switch (f->type) {
    case FX_NOVA: {
        float rad = f->r * fminf2(k0, 1.0f), fade = 1.0f - k0 * 0.5f;
        if (t >= 1) dot(f->x, f->y, rad, RGBA(150, 230, 255, (int)(26.0f * fade)));
        ringd(f->x, f->y, rad, with_alpha(col, (int)(220.0f * fade)), 2.0f + 0.7f * (float)t);
        if (t >= 2) ringd(f->x, f->y, rad * 0.82f, with_alpha(lighten(col, 40), (int)(150.0f * fade)), 1.5f + 0.5f * (float)t);
        if (t >= 3) ringd(f->x, f->y, rad * 1.08f, RGBA(255, 255, 255, (int)(120.0f * fade)), 1.5f);
        if (t >= 4) for (k = 0; k < RN; k += 4) dot(f->x + ctab[k] * rad * 1.2f, f->y + stab[k] * rad * 1.2f, 2.5f, wht());
    } break;
    case FX_EXPL: {
        float fade = 1.0f - k0, rr_ = f->r * (0.55f + 0.45f * k0);
        if (fade < 0) fade = 0;
        dot(f->x, f->y, rr_, with_alpha(col, (int)(120.0f * fade)));
        dot(f->x, f->y, rr_ * 0.6f, RGBA(255, 230, 140, (int)(190.0f * fade)));
        if (t >= 1) ringd(f->x, f->y, f->r * (0.4f + 0.8f * k0), RGBA(255, 255, 255, (int)(150.0f * fade)), 1.5f);
        if (t >= 3) for (k = 0; k < 8; k++) {
            int a = k * (RN / 8);
            float d = f->r * (0.5f + 1.0f * k0);
            dot(f->x + ctab[a] * d, f->y + stab[a] * d, 2.0f + 0.5f * (float)t, RGBA(255, 200, 80, (int)(220.0f * fade)));
        }
    } break;
    case FX_REVIVE: ringd(f->x, f->y, f->r * k0, RGBA(255, 200, 80, 220), 3.0f); break;
    case FX_BOLT: {
        static const int off[4] = {0, -5, 4, -3};
        int seg, w = 3 + t;
        for (seg = 0; seg < 4; seg++) {
            float bx = f->x + (seg == 3 ? 0.0f : (float)off[seg]), by = f->y - 72.0f + (float)seg * 18.0f;
            wrect(bx - (float)w / 2, by, (float)w, 19, col);
            if (t >= 2) wrect(bx + 5, by + 4, 2, 15, with_alpha(col, 150));
            wrect(bx - 1, by, 2, 19, wht());
        }
        if (t >= 3) { wrect(f->x + 4, f->y - 40, 14, 2, col); wrect(f->x - 16, f->y - 28, 12, 2, col); wrect(f->x + 3, f->y - 16, 9, 2, col); }
        dot(f->x, f->y, 6.0f + 3.0f * (float)t, RGBA(255, 255, 140, 150));
        if (t >= 4) ringd(f->x, f->y, 14.0f + 20.0f * k0, RGBA(255, 255, 200, 160), 1.5f);
    } break;
    case FX_METEOR: {
        float k1 = fminf2(f->t / f->dur, 1.0f), rx = f->x + (1.0f - k1) * 90.0f, ry = f->y - (1.0f - k1) * 200.0f, sz = 4.0f + 1.2f * (float)t;
        for (k = 1; k <= 3 + t; k++) dot(rx + 0.41f * 7.0f * (float)k, ry - 0.91f * 7.0f * (float)k, sz * (1.0f - 0.12f * (float)k), RGBA(255, 120, 30, 160 - 18 * k));
        halo(rx, ry, sz * 2.2f, RGB(255, 80, 20), 90);
        dot(rx, ry, sz, RGB(255, 170, 60));
        dot(rx, ry, sz * 0.6f, RGB(255, 240, 180));
    } break;
    case FX_SPIKEOUT: {
        int N = 5 + t, b;
        float hmax = (f->r * 1.1f + 4.0f * (float)t) * fminf2(k0 * 5.0f, 1.0f), sc = 1.0f + 0.15f * (float)t;
        unsigned c2 = lighten(col, 20 + 10 * t);
        for (b = 0; b < N; b++) {
            float x = f->x + (b ? ctab[(b * 11) & (RN - 1)] * f->r * 0.7f : 0.0f), y = f->y + (b ? stab[(b * 11) & (RN - 1)] * f->r * 0.7f : 0.0f);
            wrect(x - 4 * sc, y - hmax * 0.35f, 8 * sc, hmax * 0.35f, c2);
            wrect(x - 3 * sc, y - hmax * 0.70f, 6 * sc, hmax * 0.35f, c2);
            wrect(x - 1.5f * sc, y - hmax, 3 * sc, hmax * 0.30f, lighten(col, 90));
        }
    } break;
    case FX_BEAM: {
        float dx = f->x2 - f->x, dy = f->y2 - f->y, len = sqrtf(dx * dx + dy * dy) + 0.01f, ux = dx / len, uy = dy / len;
        float w = f->r * (1.0f - 0.7f * k0), stp = w * 1.5f * (float)(1 + lod);
        int n, j;
        if (stp < 7.0f * (float)(1 + lod)) stp = 7.0f * (float)(1 + lod);
        n = (int)(len / stp);
        for (j = 0; j <= n; j++) {
            float px = f->x + ux * stp * (float)j, py = f->y + uy * stp * (float)j;
            if (t >= 1) halo(px, py, w * 1.9f, col, 50);
            dot(px, py, w, with_alpha(col, 200));
            dot(px, py, w * 0.45f, wht());
        }
        if (t >= 3) dot(f->x2, f->y2, w * 2.0f, with_alpha(col, 120));
    } break;
    default: break;
    }
}

static void draw_world(void) {
    int tx, ty, i;
    const StageDef *st = &STG[sel_stage];
    int x0 = (int)floorf((camx - SCR_W / 2) / 40.0f), y0 = (int)floorf((camy - SCR_H / 2) / 40.0f);
    deco_left = lod == 0 ? 600 : (lod == 1 ? 120 : 0);
    wcount = 0;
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
    for (i = 0; i < MAX_FX; i++) if (FX[i].alive) draw_ground_fx(&FX[i]);
    if (P.sp[SP_AURA]) draw_aura();
    for (i = 0; i < MAX_G; i++) {
        Gem *g = &GM[i];
        if (!g->alive) continue;
        { float sz = g->v > 40 ? 5.0f : (g->v > 8 ? 4.0f : 3.0f);
          wrect(g->x - sz / 2, g->y - sz / 2, sz, sz, g->v > 40 ? RGB(255,200,80) : RGB(90,230,255)); }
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
    if (P.sp[SP_ORBS]) draw_orbiters(SP_ORBS);
    if (P.sp[SP_SPIRITS]) draw_orbiters(SP_SPIRITS);
    for (i = 0; i < MAX_P; i++) if (PJ[i].alive) draw_proj(&PJ[i]);
    for (i = 0; i < MAX_FX; i++) {
        const Fx *f = &FX[i];
        if (!f->alive || f->t < 0) continue;
        draw_top_fx(f);
    }
    /* player, drawn last so effects never hide it */
    wcount = 0 + wcount;
    if (!(P.inv > 0 && (frame & 4))) {
        unsigned c = CH[sel_char].col;
        wrect(P.x - 4, P.y - 3, 8, 9, P.flash > 0 ? RGB(255,255,255) : c);
        wrect(P.x - 5, P.y - 5, 10, 3, lighten(c, -40));
        wrect(P.x - 2, P.y - 9, 4, 4, lighten(c, -40));
        wrect(P.x - 2, P.y - 1, 1, 1, RGB(0,0,0)); wrect(P.x + 1, P.y - 1, 1, 1, RGB(0,0,0));
    }
    lod = wcount > 2300 ? 2 : (wcount > 1500 ? 1 : 0);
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
    {
        int ry = SCR_H - 19;
        for (i = 0; i < NSP; i++) {
            int wdt;
            if (!P.sp[i]) continue;
            snprintf(b, sizeof b, "%d%s", P.sp[i], Cs[i].raw > SP[i].cap ? "+" : "");
            wdt = 14 + text_w(b, 1) + 4;
            if (x + wdt > SCR_W - 6) { x = 6; ry -= 12; }
            gfx_rect(x, ry, 10, 10, SP[i].col);
            text_s(x + 12, ry + 1, b, 1, RGB(255,255,255));
            x += wdt;
        }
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
                snprintf(b, sizeof b, "LV %d > %d%s%s", L, L + 1, raw > SP[id].cap ? "  FUSES" : "", tier_for(L + 1) > tier_for(L) ? "  EVOLVES" : "");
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
    int i, y = 36, y2 = 36;
    char b[72];
    shade_screen(170);
    text_c(SCR_W / 2, 12, "PAUSED", 3, RGB(255,255,255));
    for (i = 0; i < NSP; i++) {
        char d[24];
        if (!P.sp[i]) continue;
        gfx_rect(12, y, 8, 8, SP[i].col);
        fmtnum(Cs[i].dmg, d, sizeof d);
        snprintf(b, sizeof b, "%s LV %d T%d  DMG %s%s", SP[i].name, P.sp[i], Cs[i].tier + 1, d, Cs[i].raw > SP[i].cap ? " FUSED" : "");
        text(24, y + 1, b, 1, RGB(255,255,255));
        y += 12;
    }
    for (i = 0; i < NPA; i++) {
        if (!P.pa[i]) continue;
        snprintf(b, sizeof b, "%s LV %d", PN[i], P.pa[i]);
        text(360, y2, b, 1, RGB(140,255,160)); y2 += 10;
    }
    text_c(SCR_W / 2, 258, "START RESUME   TRIANGLE GIVE UP", 1, RGB(200,200,200));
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
void game_test_maxout(int L) {
    int i;
    for (i = 0; i < NSP; i++) { P.sp[i] = L; P.cdt[i] = 0.1f; }
    for (i = 0; i < NPA; i++) P.pa[i] = L / 2;
    P.lvl = L; recompute(); P.hp = P.maxhp;
}
void game_test_heal(void) { P.hp = P.maxhp; }
void game_test_only(unsigned mask) {
    int i;
    for (i = 0; i < NSP; i++) if (!(mask & (1u << i))) P.sp[i] = 0;
    recompute();
}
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
