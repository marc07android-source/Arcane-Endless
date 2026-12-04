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
#include "sprites.h"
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
#define NBASE   38
#define NSP     46
#define NMOD    22
#define NCOMBO  8
#define NPA     8
#define NREL    8
#define NCHAR   6
#define NSTAGE  5
#define NET     8
#define PLR_R   5.0f
#define PLR_SPEED 88.0f
#define SAVE_MAGIC 0xA2CA0E02u

static char sav_path[300] = "arcane.sav";
static int safe_mode = 0;
int game_trace_frames = 0;                 /* >0: platform + game write step markers to log.txt */
static void trace(const char *m) { if (game_trace_frames > 0) dbg_log(m); }
void game_set_base_dir(const char *dir) { snprintf(sav_path, sizeof sav_path, "%sarcane.sav", dir); }
void game_set_safe(int on) { safe_mode = on; }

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
       SP_WIND, SP_ICELANCE, SP_POISON, SP_VOID, SP_BEAM, SP_SPIKES, SP_TRAIL, SP_PRISM, SP_SPIRITS,
       SP_BOOMERANG, SP_CYCLONE, SP_QUAKE, SP_FAMILIAR, SP_SCYTHES, SP_CHAIN, SP_CHRONO, SP_SIPHON,
       /* light, darkness, blood, gravity and sword magic */
       SP_LSPEARS, SP_RAYS, SP_SOLAR, SP_UMBRAL, SP_ECLIPSE, SP_TENDRILS, SP_BLOODRITE, SP_HEMO,
       SP_REAPER, SP_GRAVITY, SP_SWORDS, SP_SWORDRAIN, SP_FLYSWORD, SP_SANGUINE,
       /* combination spells: two parents fuse into one stronger, cheaper spell */
       SP_FIRESTORM, SP_GLACIER, SP_THUNDER, SP_PLAGUE, SP_ASTRAL, SP_CATACLYSM, SP_HORIZON, SP_SUNBURST };
typedef struct { const char *name, *desc; float dmg, cd; int cap; unsigned col; } SpellDef;
static const SpellDef SP[NSP] = {
    {"MAGIC MISSILE", "HOMING ARCANE BOLTS",    8.0f, 0.60f, 5, RGB(120,200,255)},
    {"FIREBALL",      "EXPLODING FLAMES",      18.0f, 1.30f, 3, RGB(255,140, 40)},
    {"FROST NOVA",    "SLOWING ICE RING",      11.0f, 1.80f, 2, RGB(150,230,255)},
    {"LIGHTNING",     "STRIKES FAR FOES",      13.0f, 1.00f, 8, RGB(255,255,120)},
    {"ARCANE ORBS",   "ORBITING SPHERES",       7.0f, 0.00f, 6, RGB(200,120,255)},
    {"METEOR RAIN",   "FALLING STARS",         30.0f, 2.20f, 4, RGB(255, 90, 60)},
    {"HOLY GROUND",   "DAMAGING AURA",          6.0f, 0.50f, 1, RGB(255,240,170)},
    {"WIND BLADES",   "PIERCING GALE FAN",      7.0f, 0.80f, 6, RGB(170,255,190)},
    {"ICE LANCE",     "PIERCING FROST SPEAR",  16.0f, 1.50f, 3, RGB(140,210,255)},
    {"POISON CLOUD",  "LINGERING TOXIC GAS",    5.0f, 2.40f, 3, RGB(130,230, 70)},
    {"VOID SINGULARITY","PULLS AND CRUSHES",    8.0f, 6.00f, 1, RGB(170, 80,240)},
    {"ARCANE BEAM",   "LINE OF PURE MANA",     12.0f, 1.40f, 4, RGB(255,120,255)},
    {"EARTH SPIKES",  "SPIKES ERUPT",          11.0f, 1.10f, 7, RGB(205,165, 95)},
    {"INFERNO TRAIL", "FIRE BEHIND YOU",        4.0f, 0.45f, 3, RGB(255,130, 40)},
    {"PRISM BURST",   "SHARDS IN ALL DIRECTIONS",6.0f,1.70f,12, RGB(255,210,130)},
    {"SPIRIT GUARDIANS","GHOSTS ORBIT WIDE",    9.0f, 0.00f, 4, RGB(150,255,230)},
    {"BOOMERANG",     "RETURNING BLADE",        9.0f, 1.30f, 3, RGB(255,190, 70)},
    {"CYCLONE",       "DRIFTING TORNADO",       7.0f, 5.00f, 2, RGB(200,230,255)},
    {"EARTHQUAKE",    "SHOCKWAVE RING",        14.0f, 2.80f, 2, RGB(205,150, 90)},
    {"FAMILIAR",      "IMP SHOOTS FOES",        6.0f, 0.90f, 4, RGB(230,120,210)},
    {"DEATH SCYTHES", "SPINNING REAPERS",      12.0f, 0.00f, 4, RGB(210,215,235)},
    {"CHAIN LIGHTNING","JUMPS BETWEEN FOES",   11.0f, 1.40f, 4, RGB(150,240,255)},
    {"CHRONO FIELD",  "SLOWING TIME ZONE",      3.0f, 4.50f, 2, RGB(120,220,200)},
    {"SOUL SIPHON",   "DRAINS LIFE FROM FOES",  8.0f, 1.20f, 4, RGB(255, 90,110)},
    {"RADIANT SPEARS","SPEARS OF LIGHT FALL",  14.0f, 1.20f, 6, RGB(255,240,170)},
    {"DIVINE RAYS",   "ROTATING BEAMS OF LIGHT",6.0f, 0.00f, 8, RGB(255,235,160)},
    {"SOLAR ORB",     "A DRIFTING SUN BURNS",   9.0f, 5.00f, 2, RGB(255,190, 80)},
    {"UMBRAL LANCES", "DARK LANCES CURSE FOES",11.0f, 0.90f, 6, RGB(170, 90,250)},
    {"ECLIPSE",       "A BLACK SUN DEVOURS",   28.0f, 3.50f, 2, RGB(150, 70,220)},
    {"NIGHTMARE TENDRILS","DARK TENDRILS LASH",10.0f, 1.20f, 6, RGB(160, 80,220)},
    {"BLOOD RITE",    "PAY LIFE FOR A NOVA",   26.0f, 3.00f, 2, RGB(215, 26, 46)},
    {"HEMORRHAGE",    "CRIMSON POOLS DRAIN",    4.0f, 3.20f, 3, RGB(205, 28, 48)},
    {"REAPER SWEEP",  "SPECTRAL SCYTHES SWEEP",16.0f, 2.40f, 4, RGB(205,210,235)},
    {"GRAVITY CRUSH", "COLLAPSING RING CRUSHES",20.0f, 4.00f, 2, RGB(160,100,240)},
    {"SPECTRAL SWORDS","SWORDS THRUST AROUND YOU",10.0f,0.00f, 6, RGB(190,215,255)},
    {"SWORD RAIN",    "PHANTOM BLADES FALL",   13.0f, 1.40f, 6, RGB(180,205,255)},
    {"FLYING SWORDS", "SWORDS FLY OUT AND BACK",11.0f, 1.50f, 3, RGB(210,225,255)},
    {"SANGUINE LANCE","BLOOD SPEAR HEALS YOU", 13.0f, 1.40f, 3, RGB(228, 44, 74)},
    {"FIRESTORM",     "FLAMING BLADE FAN",     12.0f, 1.10f, 6, RGB(255,120, 50)},
    {"GLACIER BURST", "RING OF ICE LANCES",    14.0f, 1.80f,10, RGB(170,225,255)},
    {"THUNDERBOLT",   "HOMING STORM ORBS",     12.0f, 0.90f, 6, RGB(255,255,150)},
    {"PLAGUE FIRE",   "TOXIC FLAME TRAIL",      6.0f, 0.40f, 3, RGB(160,230, 70)},
    {"ASTRAL COURT",  "TWIN RINGS OF STARS",   10.0f, 0.00f, 6, RGB(190,150,255)},
    {"CATACLYSM",     "METEORS AND SPIKE RING",40.0f, 3.00f, 4, RGB(255,100, 40)},
    {"EVENT HORIZON", "BEAM OF BLACK HOLES",   18.0f, 3.20f, 3, RGB(160, 90,240)},
    {"SUNBURST",      "RADIANT NOVA AND RAYS", 14.0f, 1.60f,12, RGB(255,230,120)}
};

/* ---- the upgrade web: 22 modifiers, 8 themed branches; every spell has 3 branches x 3 tiers, plus hybrids ---- */
enum { M_PIERCE, M_SPLIT, M_CHAIN, M_BURN, M_FREEZE, M_SHOCK, M_EXPLODE, M_SEEK, M_HEAVY,
       M_SWIFT, M_ECHO, M_VAMP, M_LINGER, M_GRAV, M_MULTI, M_CRIT, M_KNOCK, M_WIDE,
       M_EXECUTE, M_DEATHBLAST, M_CURSE, M_SOULS };
#define B(m) (1u << (m))
static const char *MODN[NMOD] = {"PIERCING","SPLITTING","CHAINING","BURNING","FREEZING","SHOCKING","EXPLOSIVE","SEEKING","HEAVY",
                                 "SWIFT","ECHOING","VAMPIRIC","LINGERING","GRAVITY","MULTISHOT","CRITICAL","KNOCKBACK","WIDE",
                                 "EXECUTE","DEATH BLAST","CURSE","SOUL REAP"};
static const char *MODD[NMOD] = {"PIERCES MORE FOES","SPLITS INTO SHARDS","JUMPS TO NEARBY FOES","SETS FOES ABLAZE","SLOWS AND FREEZES FOES",
                                 "STUNS AND ARCS","BLASTS ON IMPACT","HOMES IN ON FOES","+60% DAMAGE AND SIZE","-30% COOLDOWN",
                                 "CASTS AGAIN SOON","HEALS YOU ON HIT","LEAVES TOXIC GAS","PULLS FOES TOGETHER","+2 PROJECTILES",
                                 "20% TRIPLE DAMAGE","SHOVES FOES BACK","+40% AREA",
                                 "2X DMG TO WOUNDED","KILLS EXPLODE","FOES TAKE +25% DAMAGE","KILLS HEAL AND GIVE XP"};
static const unsigned MODC[NMOD] = {RGB(200,220,255),RGB(255,220,120),RGB(150,240,255),RGB(255,130, 40),RGB(150,220,255),RGB(255,245,110),
                                    RGB(255,170, 60),RGB(255,120,120),RGB(190,190,210),RGB(255,235,120),RGB(160,190,255),RGB(240, 60, 90),
                                    RGB(130,225, 80),RGB(180,100,240),RGB(255,255,255),RGB(255,215, 80),RGB(255,160,100),RGB(150,230,255),
                                    RGB(220,220,200),RGB(255,150, 60),RGB(190,110,230),RGB(140,235,200)};
/* branch themes: three tiers each. A spell gets three of these as its A/B/C branches. */
enum { T_LEGION, T_HELL, T_FROST, T_STORM, T_BLOOD, T_HUNTER, T_TITAN, T_SWIFT, NTPL };
static const char *TPLN[NTPL]   = {"LEGION","HELLFIRE","FROST","TEMPEST","BLOOD","HUNTER","TITAN","SWIFT"};
static const char *TPLADJ[NTPL] = {"SWARMING","INFERNAL","FROZEN","TEMPEST","BLOOD","HUNTING","TITAN","SWIFT"};
static const unsigned TPLC[NTPL] = {RGB(190,190,255),RGB(255,110, 40),RGB(150,210,255),RGB(255,240,110),RGB(230, 50, 80),RGB(170,230,150),RGB(205,170,130),RGB(255,235,140)};
static const unsigned char TPL[NTPL][3] = {
    {M_MULTI, M_SPLIT, M_ECHO},       {M_BURN, M_EXPLODE, M_LINGER},   {M_FREEZE, M_WIDE, M_DEATHBLAST}, {M_SHOCK, M_CHAIN, M_CRIT},
    {M_VAMP, M_CURSE, M_SOULS},       {M_PIERCE, M_SEEK, M_EXECUTE},   {M_HEAVY, M_KNOCK, M_GRAV},       {M_SWIFT, M_ECHO, M_MULTI}
};
/* branches A, B, C of every spell */
static const unsigned char BR[NSP][3] = {
    {T_HUNTER,T_STORM,T_LEGION},
    {T_HELL,T_TITAN,T_LEGION},
    {T_FROST,T_TITAN,T_STORM},
    {T_STORM,T_HUNTER,T_SWIFT},
    {T_LEGION,T_BLOOD,T_STORM},
    {T_HELL,T_TITAN,T_FROST},
    {T_BLOOD,T_FROST,T_HELL},
    {T_HUNTER,T_SWIFT,T_TITAN},
    {T_FROST,T_HUNTER,T_STORM},
    {T_BLOOD,T_HELL,T_TITAN},
    {T_TITAN,T_BLOOD,T_FROST},
    {T_HUNTER,T_HELL,T_STORM},
    {T_TITAN,T_FROST,T_LEGION},
    {T_HELL,T_SWIFT,T_BLOOD},
    {T_LEGION,T_HUNTER,T_STORM},
    {T_BLOOD,T_LEGION,T_FROST},
    {T_HUNTER,T_LEGION,T_TITAN},
    {T_TITAN,T_STORM,T_FROST},
    {T_TITAN,T_FROST,T_SWIFT},
    {T_LEGION,T_BLOOD,T_HELL},
    {T_BLOOD,T_TITAN,T_SWIFT},
    {T_STORM,T_SWIFT,T_BLOOD},
    {T_FROST,T_SWIFT,T_BLOOD},
    {T_BLOOD,T_HUNTER,T_TITAN},
    {T_HUNTER,T_LEGION,T_TITAN},
    {T_STORM,T_HELL,T_HUNTER},
    {T_HELL,T_TITAN,T_BLOOD},
    {T_BLOOD,T_HUNTER,T_LEGION},
    {T_BLOOD,T_FROST,T_STORM},
    {T_BLOOD,T_TITAN,T_SWIFT},
    {T_BLOOD,T_TITAN,T_HELL},
    {T_BLOOD,T_HELL,T_FROST},
    {T_BLOOD,T_TITAN,T_SWIFT},
    {T_TITAN,T_FROST,T_BLOOD},
    {T_LEGION,T_HUNTER,T_TITAN},
    {T_HUNTER,T_LEGION,T_STORM},
    {T_HUNTER,T_STORM,T_TITAN},
    {T_BLOOD,T_HUNTER,T_TITAN},
    {T_HELL,T_LEGION,T_TITAN},
    {T_FROST,T_LEGION,T_HUNTER},
    {T_STORM,T_HUNTER,T_LEGION},
    {T_BLOOD,T_HELL,T_TITAN},
    {T_LEGION,T_BLOOD,T_STORM},
    {T_HELL,T_TITAN,T_FROST},
    {T_TITAN,T_HUNTER,T_STORM},
    {T_BLOOD,T_HELL,T_LEGION}
};
/* node ids per spell: 0-8 = branch*3+tier, 9-11 = hybrid of branches (A,B) (A,C) (B,C) */
static const unsigned char HYB[3][2] = {{0, 1}, {0, 2}, {1, 2}};
/* effects a spell always has, whatever you pick */
static const unsigned INTR[NSP] = {
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,                                   /* 0-15 */
    0, 0, B(M_KNOCK), 0, 0, 0, B(M_FREEZE), B(M_VAMP),                 /* boomerang .. siphon */
    0, 0, B(M_BURN), B(M_CURSE), B(M_CURSE) | B(M_KNOCK), B(M_CURSE), B(M_VAMP) | B(M_CURSE), B(M_VAMP) | B(M_BURN),
    B(M_EXECUTE), 0, 0, 0, 0, B(M_VAMP),                               /* light, dark, blood, gravity, swords */
    B(M_EXPLODE) | B(M_BURN), B(M_FREEZE) | B(M_PIERCE), B(M_CHAIN) | B(M_SHOCK) | B(M_SEEK), B(M_BURN),
    0, B(M_KNOCK) | B(M_EXPLODE), B(M_GRAV), B(M_VAMP)                 /* combinations */
};
/* combinations: both parents at level 6+ -> one stronger spell that inherits the parents' upgrades */
typedef struct { unsigned char a, b, r; } Combo;
static const Combo CMB[NCOMBO] = {
    {SP_FIREBALL, SP_WIND, SP_FIRESTORM}, {SP_NOVA, SP_ICELANCE, SP_GLACIER}, {SP_MISSILE, SP_LIGHTNING, SP_THUNDER},
    {SP_POISON, SP_TRAIL, SP_PLAGUE}, {SP_ORBS, SP_SPIRITS, SP_ASTRAL}, {SP_METEOR, SP_SPIKES, SP_CATACLYSM},
    {SP_VOID, SP_BEAM, SP_HORIZON}, {SP_AURA, SP_PRISM, SP_SUNBURST}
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
    {"CURSED HOLLOW",       0,  0, RGB(14, 18, 14), RGB(24, 30, 24)},
    {"SUNKEN CRYPT",        6, 10, RGB(16, 14, 22), RGB(30, 26, 40)},
    {"ASHEN BATTLEFIELD",  12, 22, RGB(26, 16, 14), RGB(44, 28, 24)},
    {"FROZEN SEPULCHER",   20, 36, RGB(16, 22, 30), RGB(30, 42, 56)},
    {"ABYSSAL RIFT",       30, 52, RGB( 8,  4, 14), RGB(40, 14, 40)}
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
static const unsigned BOSSC[5] = {RGB( 70,200,100), RGB(190,180,160), RGB(220, 70, 30), RGB(110,160,210), RGB(160, 30,110)};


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
    FILE *f = fopen(sav_path, "wb");
    if (f) { fwrite(&sv, sizeof sv, 1, f); fclose(f); }
}
static void save_load(void) {
    FILE *f = fopen(sav_path, "rb");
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
    float x, y, hp, maxhp, spd, dmg, r, slow, stun, burn, burnd, curse, oc[5], flash, t1, t2, t3, gem;
    int type, novaid;
    unsigned char alive, boss, elite, pad;
    unsigned col;
} Enemy;
typedef struct { float x, y, vx, vy, dmg, r, aoe, life; int type, tgt, pierce, spell, tier, hn, gen; unsigned mods; int hist[4]; unsigned char alive, homing; } Proj;
typedef struct { float x, y, vx, vy, dmg, life; unsigned char alive; } Bullet;
typedef struct { float x, y, v; unsigned char alive, mag; } Gem;
enum { FX_EXPL, FX_NOVA, FX_METEOR, FX_BOLT, FX_REVIVE, FX_CLOUD, FX_HOLE, FX_SPIKE, FX_SPIKEOUT, FX_BEAM,
       FX_FALL, FX_FALLOUT, FX_SOLAR, FX_REAP, FX_PULL };
typedef struct { float x, y, x2, y2, vx, vy, t, dur, r, dmg, tick; int type, id, spell, tier, n; unsigned char alive; unsigned col; } Fx;

static Enemy  E[MAX_E];
static Proj   PJ[MAX_P];
static Bullet BL[MAX_B];
static Gem    GM[MAX_G];
static Fx     FX[MAX_FX];

static struct {
    float x, y, hp, maxhp, xp, xpneed, inv, t, orbang, fx_, fy_, regen, flash;
    int lvl, kills, revives;
    int sp[NSP], pa[NPA];
    float cdt[NSP], echo[NSP], auracd, trailcd, famcd, raycd;
    unsigned short nodes[NSP];        /* upgrade-web nodes bought per spell (12 bits) */
    unsigned bmods[NSP];              /* upgrades inherited from combined parent spells */
} P;

typedef struct { float dmg, cd, size, areaM, pierceB; int n, raw, tier; unsigned mods, col; } SpellCalc;
static SpellCalc Cs[NSP];
static struct { float dmg, cd, spd, area, maxhp, xp, mag, taken, regen; } S;

static int state = S_SETUP, row = 0, quit_flag = 0;
static int sel_char = 0, sel_stage = 0;
static unsigned prevbtn = 0, pressed = 0, frame = 0;
static float stage_off = 0;                 /* stage start offset (seconds) */
static float next_boss, next_swarm, spawn_acc;
static int boss_count, nova_id, ecount, boss_alive;
static float banner_t; static char banner[48];
typedef struct { int kind, a, b; } Opt;       /* kind: 0 spell, 1 passive, 2 web node (a=spell, b=node id), 3 combination (a=index) */
enum { OK_SPELL, OK_PASSIVE, OK_NODE, OK_COMBO };
static int pz_spell, pz_cur;
static Opt opt[3];
static float shake, cast_scale = 1.0f;
static int bud_chain, bud_expl, bud_grav, bud_linger;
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
/* stats, upgrade tree and "overflow converts to damage" rules          */
/* ------------------------------------------------------------------ */
static int tier_for(int L) { return L >= 40 ? 4 : L >= 25 ? 3 : L >= 12 ? 2 : L >= 5 ? 1 : 0; }
static int passive_spell(int s) {
    return s == SP_ORBS || s == SP_AURA || s == SP_SPIRITS || s == SP_TRAIL || s == SP_FAMILIAR ||
           s == SP_SCYTHES || s == SP_PLAGUE || s == SP_ASTRAL || s == SP_SWORDS || s == SP_RAYS;
}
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
    case SP_BOOMERANG: return 1 + (L - 1) / 4;
    case SP_CYCLONE:   return 1 + (L - 1) / 5;
    case SP_QUAKE:     return 1 + (L - 1) / 5;
    case SP_FAMILIAR:  return 1 + (L - 1) / 3;
    case SP_SCYTHES:   return 2 + (L - 1) / 3;
    case SP_CHAIN:     return 1 + (L - 1) / 3;
    case SP_CHRONO:    return 1 + (L - 1) / 6;
    case SP_SIPHON:    return 1 + (L - 1) / 3;
    case SP_LSPEARS:   return 2 + (L - 1) / 2;
    case SP_RAYS:      return 2 + (L - 1) / 3;
    case SP_SOLAR:     return 1 + (L - 1) / 5;
    case SP_UMBRAL:    return 2 + (L - 1) / 2;
    case SP_ECLIPSE:   return 1 + (L - 1) / 5;
    case SP_TENDRILS:  return 2 + (L - 1) / 2;
    case SP_BLOODRITE: return 1 + (L - 1) / 5;
    case SP_HEMO:      return 1 + (L - 1) / 3;
    case SP_REAPER:    return 1 + (L - 1) / 3;
    case SP_GRAVITY:   return 1 + (L - 1) / 5;
    case SP_SWORDS:    return 2 + (L - 1) / 2;
    case SP_SWORDRAIN: return 2 + (L - 1) / 2;
    case SP_FLYSWORD:  return 1 + (L - 1) / 3;
    case SP_SANGUINE:  return 1 + (L - 1) / 3;
    case SP_FIRESTORM: return 3 + (L - 1) / 2;
    case SP_GLACIER:   return 6 + (L - 1);
    case SP_THUNDER:   return 1 + (L - 1) / 2;
    case SP_PLAGUE:    return 1 + (L - 1) / 4;
    case SP_ASTRAL:    return 2 + (L - 1) / 3;
    case SP_CATACLYSM: return 1 + (L - 1) / 3;
    case SP_HORIZON:   return 1 + (L - 1) / 4;
    case SP_SUNBURST:  return 6 + (L - 1);
    default:           return 1 + (L - 1) / 4;   /* aura */
    }
}
/* ---- upgrade web helpers ---- */
static int node_taken(int s, int idx) { return (P.nodes[s] >> idx) & 1; }
static int node_cost(int idx) { return idx < 9 ? 1 : 2; }
static int node_points(int s) {                               /* one point every 3 spell levels */
    int spent = 0, i;
    for (i = 0; i < 9; i++) spent += node_taken(s, i);
    for (i = 9; i < 12; i++) spent += 2 * node_taken(s, i);
    return P.sp[s] / 3 - spent;
}
static int node_open(int s, int idx) {                        /* prerequisites met and not owned yet */
    if (node_taken(s, idx)) return 0;
    if (idx < 9) return (idx % 3 == 0) || node_taken(s, idx - 1);
    return node_taken(s, HYB[idx - 9][0] * 3 + 1) && node_taken(s, HYB[idx - 9][1] * 3 + 1);   /* needs tier 2 in both branches */
}
static int node_buyable(int s, int idx) { return P.sp[s] > 0 && node_open(s, idx) && node_points(s) >= node_cost(idx); }
static void node_buy(int s, int idx) { if (node_buyable(s, idx)) P.nodes[s] |= (unsigned short)(1u << idx); }
static int branch_tier(int s, int b) { return node_taken(s, b * 3) + node_taken(s, b * 3 + 1) + node_taken(s, b * 3 + 2); }
static int hybrid_count(int s) { return node_taken(s, 9) + node_taken(s, 10) + node_taken(s, 11); }
/* every upgrade the spell has: inherited + intrinsic + bought nodes; a hybrid grants the tier-3 effect of both its branches */
static unsigned mods_of(int s) {
    unsigned m = P.bmods[s] | INTR[s];
    int i;
    for (i = 0; i < 9; i++) if (node_taken(s, i)) m |= B(TPL[BR[s][i / 3]][i % 3]);
    for (i = 0; i < 3; i++) if (node_taken(s, 9 + i)) m |= B(TPL[BR[s][HYB[i][0]]][2]) | B(TPL[BR[s][HYB[i][1]]][2]);
    return m;
}
static unsigned mixcol(unsigned a, unsigned b, float t) {
    int r = (int)((a & 255) * (1 - t) + (b & 255) * t), g = (int)(((a >> 8) & 255) * (1 - t) + ((b >> 8) & 255) * t), bl = (int)(((a >> 16) & 255) * (1 - t) + ((b >> 16) & 255) * t);
    return RGB(r, g, bl);
}
static void top_branches(int s, int *b1, int *b2) {           /* the two most-developed branches (-1 if none) */
    int b, t[3];
    *b1 = *b2 = -1;
    for (b = 0; b < 3; b++) t[b] = branch_tier(s, b);
    for (b = 0; b < 3; b++) if (t[b] > 0 && (*b1 < 0 || t[b] > t[*b1])) *b1 = b;
    for (b = 0; b < 3; b++) if (b != *b1 && t[b] > 0 && (*b2 < 0 || t[b] > t[*b2])) *b2 = b;
}
/* e.g. "BLOOD INFERNAL FIREBALL": the name follows the branches you grew */
static void form_name(int s, char *b, int n) {
    int b1, b2;
    const char *a1 = "", *a2 = "";
    top_branches(s, &b1, &b2);
    if (b1 >= 0) a1 = TPLADJ[BR[s][b1]];
    if (b2 >= 0) a2 = TPLADJ[BR[s][b2]];
    snprintf(b, n, "%s%s%s%s%s", a2, a2[0] ? " " : "", a1, a1[0] ? " " : "", SP[s].name);
}

static void recompute(void) {
    const CharDef *c = &CH[sel_char];
    float rl[NREL];
    int i, s;
    float dmg, cdm, spd, area, hp;
    for (i = 0; i < NREL; i++) rl[i] = 0;
    for (i = 0; i < 3; i++) if (sv.equip[i] >= 0) rl[sv.equip[i]] = (float)sv.rel[sv.equip[i]];

    dmg = c->dmg * (1.0f + 0.20f * rl[0]) * powf(1.12f, (float)P.pa[0]);
    cdm = c->cd / ((1.0f + 0.10f * rl[2]) * powf(1.07f, (float)P.pa[1]));
    if (cdm < 0.25f) { dmg *= 0.25f / cdm; cdm = 0.25f; }          /* surplus haste -> damage */

    spd = c->spd * (1.0f + 0.06f * rl[3]) * (1.0f + 0.04f * (float)P.pa[2]);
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
        unsigned m;
        float f = 1.0f, size = 1.0f, cd, boost = 1.0f, dm;
        if (!L) continue;
        m = mods_of(s);
        n = raw_count(s, L) + ((m & B(M_MULTI)) ? 2 : 0);
        Cs[s].raw = n;
        if (n > cap) {                       /* FUSION: fewer, bigger, stronger */
            f = (float)n / (float)cap * 1.25f;
            size = 1.0f + 0.05f * (float)(n - cap);
            if (size > 2.0f) { f *= size / 2.0f; size = 2.0f; }
            n = cap;
        }
        cd = SP[s].cd * S.cd / (1.0f + 0.025f * (float)(L - 1));
        dm = 1.0f;
        if (m & B(M_HEAVY)) { dm *= 1.6f; size *= 1.3f; cd *= 1.2f; }
        if (m & B(M_SWIFT)) cd *= 0.7f;
        if (SP[s].cd > 0 && cd < 0.30f) { boost = 0.30f / cd; cd = 0.30f; }
        Cs[s].dmg = SP[s].dmg * spell_pm(L) * S.dmg * f * boost * dm;
        Cs[s].cd = cd; Cs[s].size = size; Cs[s].n = n; Cs[s].tier = tier_for(L);
        Cs[s].mods = m;
        Cs[s].areaM = (m & B(M_WIDE)) ? 1.4f : 1.0f;
        Cs[s].pierceB = (m & B(M_PIERCE)) ? 4.0f : 0.0f;
        { int b1, b2;
          top_branches(s, &b1, &b2);
          Cs[s].col = (b1 >= 0) ? mixcol(SP[s].col, TPLC[BR[s][b1]], 0.25f + 0.1f * (float)branch_tier(s, b1)) : SP[s].col; }
        if (hybrid_count(s)) Cs[s].dmg *= powf(1.25f, (float)hybrid_count(s));
    }
    P.revives = (int)((rl[6] + 1.0f) / 2.0f);
}


/* ------------------------------------------------------------------ */
/* entity helpers                                                      */
/* ------------------------------------------------------------------ */
static float fmaxf2(float a, float b) { return a > b ? a : b; }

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
        memset(&FX[i], 0, sizeof FX[i]);
        FX[i].alive = 1; FX[i].type = type; FX[i].x = x; FX[i].y = y; FX[i].spell = -1;
        FX[i].dur = dur; FX[i].r = r; FX[i].dmg = dmg; FX[i].col = col; FX[i].id = ++nova_id; return i;
    }
    return -1;
}
static void fx_spell(int k, int spell) { if (k >= 0 && spell >= 0) { FX[k].spell = spell; FX[k].tier = Cs[spell].tier; } }
static void fx_beam(float x, float y, float x2, float y2, float w, unsigned col, int s, float dur) {
    int k = add_fx(FX_BEAM, x, y, dur, w, 0, col);
    if (k >= 0) { FX[k].x2 = x2; FX[k].y2 = y2; fx_spell(k, s); }
}

static void add_bullet(float x, float y, float vx, float vy, float dmg) {
    int i;
    for (i = 0; i < MAX_B; i++) if (!BL[i].alive) {
        BL[i].alive = 1; BL[i].x = x; BL[i].y = y; BL[i].vx = vx; BL[i].vy = vy; BL[i].dmg = dmg; BL[i].life = 6.0f; return;
    }
}

/* returns the new projectile, or NULL when it was merged into an existing one (pool full) */
static Proj *add_proj(int type, int spell, float x, float y, float vx, float vy, float dmg, float r, float aoe, float life, int pierce) {
    int i, k, h;
    for (i = 0; i < MAX_P; i++) if (!PJ[i].alive) {
        Proj *p = &PJ[i];
        memset(p, 0, sizeof *p);
        p->alive = 1; p->type = type; p->spell = spell; p->tier = Cs[spell].tier; p->x = x; p->y = y; p->vx = vx; p->vy = vy;
        p->dmg = dmg; p->r = r; p->aoe = aoe; p->life = life; p->pierce = pierce; p->tgt = -1;
        p->mods = Cs[spell].mods; p->homing = (Cs[spell].mods & B(M_SEEK)) ? 1 : 0;
        for (h = 0; h < 4; h++) p->hist[h] = -1;
        return p;
    }
    for (k = 0; k < 12; k++) {              /* pool full: merge into an existing bolt, damage is conserved */
        int j = ri(MAX_P);
        if (PJ[j].alive && PJ[j].type == type && PJ[j].spell == spell) {
            PJ[j].dmg += dmg;
            if (PJ[j].r < 9.0f) PJ[j].r += 0.25f;
            if (PJ[j].type == 1 && PJ[j].aoe < 90.0f) PJ[j].aoe += 1.0f;
            return 0;
        }
    }
    return 0;
}

static void player_down(void);
static void kill_enemy(Enemy *e);
static void hurt(Enemy *e, float d, float slowt) {
    if (!e->alive) return;
    if (e->curse > 0) d *= 1.25f;
    e->hp -= d; e->flash = 0.08f;
    if (slowt > e->slow) e->slow = slowt;
    if (e->hp <= 0) kill_enemy(e);
}
static void aoe_plain(float x, float y, float r, float d) {
    int i;
    for (i = 0; i < MAX_E; i++) {
        Enemy *e = &E[i];
        float dx, dy, rr2;
        if (!e->alive) continue;
        dx = e->x - x; dy = e->y - y; rr2 = r + e->r;
        if (dx * dx + dy * dy < rr2 * rr2) hurt(e, d, 0);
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
static Enemy *nearest_other(float x, float y, float maxr, Enemy **skip, int nskip) {
    Enemy *best = 0; float bd = maxr * maxr; int i, k;
    for (i = 0; i < MAX_E; i++) {
        Enemy *e = &E[i]; float dx, dy, d; int bad = 0;
        if (!e->alive) continue;
        for (k = 0; k < nskip; k++) if (skip[k] == e) bad = 1;
        if (bad) continue;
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

/* One place where every spell's damage lands, so the upgrade tree works the same for all 32 spells. */
static void deal(Enemy *e, float d, int s, float slowt) {
    unsigned m = (s >= 0) ? Cs[s].mods : 0;
    float ex = e->x, ey = e->y;
    if ((m & B(M_CRIT)) && rf() < 0.2f) d *= 3.0f;
    if ((m & B(M_EXECUTE)) && e->hp < e->maxhp * 0.3f) d *= 2.0f;
    if ((m & B(M_FREEZE)) && slowt < 1.5f) slowt = 1.5f;
    hurt(e, d, slowt);
    if (!m) return;
    if (!e->alive) {                                              /* things that happen when this hit kills */
        if ((m & B(M_DEATHBLAST)) && bud_expl > 0) { int k; bud_expl--; aoe_plain(ex, ey, 32.0f, d * 0.5f); k = add_fx(FX_EXPL, ex, ey, 0.2f, 32.0f, 0, MODC[M_DEATHBLAST]); (void)k; }
        if (m & B(M_SOULS)) { P.hp = fminf2(P.maxhp, P.hp + P.maxhp * 0.003f); P.xp += e->gem * 0.4f; }
    }
    if (e->alive && (m & B(M_CURSE))) e->curse = 3.0f;
    if (m & B(M_VAMP)) P.hp = fminf2(P.maxhp, P.hp + fminf2(d * 0.02f, P.maxhp * 0.004f));
    if (e->alive) {
        if (m & B(M_BURN)) { if (e->burn < 3.0f) e->burn = 3.0f; e->burnd = fmaxf2(e->burnd, d * 0.3f); }
        if ((m & B(M_FREEZE)) && rf() < 0.2f) e->stun = fmaxf2(e->stun, e->boss ? 0.2f : 0.7f);
        if (m & B(M_SHOCK)) e->stun = fmaxf2(e->stun, e->boss ? 0.1f : 0.35f);
        if (m & B(M_KNOCK)) {
            float dx = ex - P.x, dy = ey - P.y, l = sqrtf(dx * dx + dy * dy) + 0.01f, k = e->boss ? 3.0f : 16.0f;
            e->x += dx / l * k; e->y += dy / l * k;
        }
    }
    if ((m & B(M_SHOCK)) && bud_chain > 0) {                    /* small arc to a neighbour */
        Enemy *sk[1]; Enemy *n2;
        sk[0] = e; n2 = nearest_other(ex, ey, 55.0f, sk, 1);
        if (n2) { bud_chain--; fx_beam(ex, ey, n2->x, n2->y, 1.5f, MODC[M_SHOCK], SP_CHAIN, 0.12f); hurt(n2, d * 0.4f, 0); }
    }
    if ((m & B(M_CHAIN)) && bud_chain > 0) {                    /* jump up to 2 more targets at 55% */
        Enemy *seen[4]; Enemy *cur = e; int j, ns = 0;
        seen[ns++] = e;
        for (j = 0; j < 2 && bud_chain > 0; j++) {
            Enemy *n2 = nearest_other(cur->x, cur->y, 90.0f, seen, ns);
            if (!n2) break;
            bud_chain--; seen[ns++] = n2;
            fx_beam(cur->x, cur->y, n2->x, n2->y, 1.8f, MODC[M_CHAIN], SP_CHAIN, 0.14f);
            hurt(n2, d * 0.55f, 0);
            cur = n2;
        }
    }
    if ((m & B(M_EXPLODE)) && bud_expl > 0) {
        int k;
        bud_expl--; aoe_plain(ex, ey, 26.0f, d * 0.35f);
        k = add_fx(FX_EXPL, ex, ey, 0.18f, 26.0f, 0, MODC[M_EXPLODE]);
        (void)k;
    }
    if ((m & B(M_GRAV)) && bud_grav > 0) {
        int i;
        bud_grav--;
        for (i = 0; i < MAX_E; i++) {
            Enemy *o = &E[i]; float dx, dy, d2;
            if (!o->alive || o == e) continue;
            dx = ex - o->x; dy = ey - o->y; d2 = dx * dx + dy * dy;
            if (d2 < 70.0f * 70.0f && d2 > 9.0f) { float l = sqrtf(d2); o->x += dx / l * 12.0f; o->y += dy / l * 12.0f; }
        }
    }
    if ((m & B(M_LINGER)) && bud_linger > 0 && rf() < 0.25f) {
        int k;
        bud_linger--;
        k = add_fx(FX_CLOUD, ex, ey, 2.5f, 26.0f, d * 0.25f, MODC[M_LINGER]);
        fx_spell(k, s); if (k >= 0) FX[k].tick = 0.3f;
    }
}
static void aoe_s(float x, float y, float r, float d, int s, float slowt) {
    int i;
    for (i = 0; i < MAX_E; i++) {
        Enemy *e = &E[i];
        float dx, dy, rr2;
        if (!e->alive) continue;
        dx = e->x - x; dy = e->y - y; rr2 = r + e->r;
        if (dx * dx + dy * dy < rr2 * rr2) deal(e, d, s, slowt);
    }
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
    shake = 10.0f;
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
        { int q; for (q = 0; q < 5; q++) if (e->oc[q] > 0) e->oc[q] -= step; }
        if (e->curse > 0) e->curse -= step;
        if (e->burn > 0) { e->burn -= step; e->hp -= e->burnd * step; e->flash = 0.0f; if (e->hp <= 0) { kill_enemy(e); continue; } }
        if (e->flash > 0) e->flash -= step;
        sp = e->spd * (e->slow > 0 ? 0.55f : 1.0f);
        if (e->stun > 0) { e->stun -= step; sp = 0; }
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
static void aim_dir(int i, float *ux, float *uy) {            /* unit vector to a target, else the way the mage faces */
    Enemy *t = (i == 0) ? nearest(P.x, P.y, 320.0f) : rand_target(P.x, P.y, 300.0f);
    if (!t) t = nearest(P.x, P.y, 320.0f);
    if (t) {
        float dx = t->x - P.x, dy = t->y - P.y, d = sqrtf(dx * dx + dy * dy) + 0.001f;
        *ux = dx / d; *uy = dy / d;
    } else { *ux = P.fx_; *uy = P.fy_; }
}
static void spot(float range, float *x, float *y) {           /* a place near some enemy, else near the mage */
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
    int j;
    for (j = 0; j < MAX_E; j++) {
        Enemy *e = &E[j]; float rx, ry, t, perp;
        if (!e->alive) continue;
        rx = e->x - P.x; ry = e->y - P.y;
        t = rx * ux + ry * uy;
        if (t < -e->r || t > len) continue;
        perp = rx * uy - ry * ux; if (perp < 0) perp = -perp;
        if (perp < w * 1.5f + e->r) deal(e, dmg, s, 0);
    }
    fx_beam(P.x, P.y, P.x + ux * len, P.y + uy * len, w, Cs[s].col, s, 0.22f);
}

static void chain_cast(int i, float dm, int s) {
    Enemy *cur = (i == 0) ? nearest(P.x, P.y, 230.0f * S.area) : rand_target(P.x, P.y, 230.0f * S.area);
    Enemy *seen[10]; int ns = 0, j, jumps = 3 + Cs[s].n;
    float px = P.x, py = P.y;
    if (jumps > 8) jumps = 8;
    for (j = 0; j < jumps && cur; j++) {
        float x = cur->x, y = cur->y;
        fx_beam(px, py, x, y, 2.2f, Cs[s].col, s, 0.18f);
        seen[ns++] = cur;
        deal(cur, dm * (1.0f - 0.08f * (float)j), s, 0);
        px = x; py = y;
        cur = nearest_other(x, y, 100.0f, seen, ns);
    }
}

static void cast(int s) {
    const SpellCalc *c = &Cs[s];
    int i, k, n = c->n, extra = c->raw > SP[s].cap ? c->raw - SP[s].cap : 0, pb = (int)c->pierceB;
    float dm = c->dmg * cast_scale, ar = S.area * c->areaM * c->size;
    float vx, vy, ux, uy, x, y, d, r; Enemy *t;
    switch (s) {
    case SP_MISSILE: case SP_THUNDER:
        for (i = 0; i < n; i++) {
            aim(P.x, P.y, 230.0f, i, &vx, &vy, &t);
            vx += rr(-14, 14); vy += rr(-14, 14);
            add_proj(0, s, P.x, P.y, vx, vy, dm, 3.0f * c->size, 0, 2.2f, 2 + extra / 2 + pb);
        }
        break;
    case SP_FIREBALL:
        for (i = 0; i < n; i++) {
            d = dm; r = capr(36.0f * ar, 60.0f, &d);
            aim(P.x, P.y, 160.0f, i, &vx, &vy, &t);
            add_proj(1, s, P.x, P.y, vx, vy, d, 4.5f * c->size, r, 2.0f, 1);
        }
        break;
    case SP_NOVA: case SP_QUAKE:
        for (i = 0; i < n; i++) {
            float base = (s == SP_QUAKE) ? fminf2(80.0f + 4.0f * (float)P.sp[s], 140.0f) : fminf2(70.0f + 5.0f * (float)P.sp[s], 160.0f);
            d = dm; r = capr(base * ar, 180.0f, &d);
            k = add_fx(FX_NOVA, P.x, P.y, s == SP_QUAKE ? 0.45f : 0.55f, r, d, c->col);
            if (k >= 0) { FX[k].t = -0.25f * (float)i; fx_spell(k, s); }
        }
        if (s == SP_QUAKE) shake = fmaxf2(shake, 5.0f);
        break;
    case SP_LIGHTNING:
        for (i = 0; i < n; i++) {
            t = (i == 0) ? nearest(P.x, P.y, 210.0f * S.area * c->areaM) : rand_target(P.x, P.y, 210.0f * S.area * c->areaM);
            if (!t) break;
            k = add_fx(FX_BOLT, t->x, t->y, 0.16f, 0, 0, c->col);
            fx_spell(k, s);
            deal(t, dm, s, 0);
        }
        break;
    case SP_METEOR: case SP_CATACLYSM:
        for (i = 0; i < n; i++) {
            d = dm; spot(230.0f, &x, &y);
            r = capr((s == SP_CATACLYSM ? 44.0f : 34.0f) * ar, s == SP_CATACLYSM ? 70.0f : 55.0f, &d);
            k = add_fx(FX_METEOR, x, y, 0.85f, r, d, c->col);
            fx_spell(k, s);
        }
        break;
    case SP_WIND: case SP_FIRESTORM:
        aim_dir(0, &ux, &uy);
        for (i = 0; i < n; i++) {
            float a = ((float)i - (float)(n - 1) * 0.5f) * 0.20f, cs = cosf(a), sn = sinf(a);
            add_proj(2, s, P.x, P.y, (ux * cs - uy * sn) * 270.0f, (ux * sn + uy * cs) * 270.0f, dm, 4.0f * c->size, 0, 1.2f, 4 + extra + pb);
        }
        break;
    case SP_ICELANCE:
        for (i = 0; i < n; i++) {
            aim_dir(i, &ux, &uy);
            add_proj(2, s, P.x, P.y, ux * 320.0f, uy * 320.0f, dm, 5.0f * c->size, 0, 1.4f, 6 + extra + pb);
        }
        break;
    case SP_PRISM: case SP_GLACIER: {
        float a0 = rr(0, 6.28f), spd = (s == SP_GLACIER) ? 250.0f : 190.0f;
        for (i = 0; i < n; i++) {
            float a = a0 + 6.2832f * (float)i / (float)n;
            add_proj(2, s, P.x, P.y, cosf(a) * spd, sinf(a) * spd, dm, (s == SP_GLACIER ? 4.0f : 2.6f) * c->size, 0, s == SP_GLACIER ? 1.1f : 0.95f, 2 + extra + pb);
        }
    } break;
    case SP_POISON: case SP_CHRONO:
        for (i = 0; i < n; i++) {
            d = dm; spot(240.0f, &x, &y);
            r = capr((s == SP_CHRONO ? 55.0f : 38.0f) * ar, s == SP_CHRONO ? 95.0f : 62.0f, &d);
            k = add_fx(FX_CLOUD, x, y, s == SP_CHRONO ? 3.5f : 3.5f, r, d, c->col);
            fx_spell(k, s); if (k >= 0) FX[k].tick = 0.1f;
        }
        break;
    case SP_VOID:
        d = dm; spot(200.0f, &x, &y);
        r = capr(70.0f * ar, 95.0f, &d);
        k = add_fx(FX_HOLE, x, y, 3.0f, r, d, c->col);
        fx_spell(k, s); if (k >= 0) FX[k].tick = 0.3f;
        break;
    case SP_CYCLONE:
        for (i = 0; i < n; i++) {
            d = dm; aim_dir(i, &ux, &uy);
            r = capr(42.0f * ar, 70.0f, &d);
            k = add_fx(FX_HOLE, P.x, P.y, 3.5f, r, d, c->col);
            fx_spell(k, s); if (k >= 0) { FX[k].tick = 0.3f; FX[k].vx = ux * 55.0f; FX[k].vy = uy * 55.0f; }
        }
        break;
    case SP_BEAM: case SP_HORIZON:
        for (i = 0; i < n; i++) {
            float len = 250.0f * fminf2(S.area * c->areaM, 1.6f);
            aim_dir(i, &ux, &uy);
            beam_hit(ux, uy, len, (4.0f + 0.8f * (float)c->tier) * c->size, dm, s);
            if (s == SP_HORIZON) {
                d = dm * 0.6f; r = capr(50.0f * ar, 80.0f, &d);
                k = add_fx(FX_HOLE, P.x + ux * len, P.y + uy * len, 2.5f, r, d, c->col);
                fx_spell(k, s); if (k >= 0) FX[k].tick = 0.3f;
            }
        }
        break;
    case SP_SPIKES:
        for (i = 0; i < n; i++) {
            d = dm; spot(220.0f, &x, &y);
            r = capr(18.0f * ar, 30.0f, &d);
            k = add_fx(FX_SPIKE, x, y, 0.4f, r, d, c->col);
            fx_spell(k, s);
        }
        break;
    case SP_BOOMERANG:
        for (i = 0; i < n; i++) {
            aim_dir(i, &ux, &uy);
            add_proj(4, s, P.x, P.y, ux * 250.0f, uy * 250.0f, dm, 6.0f * c->size, 0.8f, 1.6f, 999);
        }
        break;
    case SP_CHAIN:
        for (i = 0; i < n; i++) chain_cast(i, dm, s);
        break;
    case SP_SIPHON: {
        float healed = 0;
        for (i = 0; i < n; i++) {
            t = (i == 0) ? nearest(P.x, P.y, 170.0f * S.area) : rand_target(P.x, P.y, 170.0f * S.area);
            if (!t) break;
            fx_beam(t->x, t->y, P.x, P.y, 1.8f, c->col, s, 0.2f);
            healed += dm * 0.08f;
            deal(t, dm, s, 0);
        }
        P.hp = fminf2(P.maxhp, P.hp + fminf2(healed, P.maxhp * 0.02f));
    } break;
    case SP_SUNBURST: {
        float a0 = rr(0, 6.28f);
        d = dm; r = capr(95.0f * ar, 170.0f, &d);
        k = add_fx(FX_NOVA, P.x, P.y, 0.4f, r, d, c->col);
        fx_spell(k, s);
        for (i = 0; i < n; i++) {
            float a = a0 + 6.2832f * (float)i / (float)n;
            add_proj(2, s, P.x, P.y, cosf(a) * 220.0f, sinf(a) * 220.0f, dm * 0.5f, 3.0f * c->size, 0, 0.9f, 2 + extra + pb);
        }
    } break;
    case SP_LSPEARS: case SP_SWORDRAIN:
        for (i = 0; i < n; i++) {
            d = dm; spot(230.0f, &x, &y);
            r = capr(17.0f * ar, 34.0f, &d);
            k = add_fx(FX_FALL, x, y, 0.4f, r, d, c->col);
            fx_spell(k, s);
        }
        break;
    case SP_SOLAR:
        for (i = 0; i < n; i++) {
            d = dm; aim_dir(i, &ux, &uy); r = capr(30.0f * ar, 44.0f, &d);
            k = add_fx(FX_SOLAR, P.x, P.y, 4.5f, r, d, c->col);
            fx_spell(k, s); if (k >= 0) { FX[k].vx = ux * 45.0f; FX[k].vy = uy * 45.0f; FX[k].tick = 0.2f; }
        }
        break;
    case SP_UMBRAL: case SP_SANGUINE:
        for (i = 0; i < n; i++) {
            float a, cs, sn;
            aim_dir(i, &ux, &uy);
            a = (s == SP_UMBRAL) ? rr(-0.12f, 0.12f) : 0.0f; cs = cosf(a); sn = sinf(a);
            add_proj(2, s, P.x, P.y, (ux * cs - uy * sn) * 300.0f, (ux * sn + uy * cs) * 300.0f, dm, 5.0f * c->size, 0, 1.5f, 6 + extra + pb);
        }
        break;
    case SP_ECLIPSE:
        d = dm; r = capr(100.0f * ar, 170.0f, &d);
        k = add_fx(FX_NOVA, P.x, P.y, 0.6f, r, d, c->col);
        fx_spell(k, s); shake = fmaxf2(shake, 3.0f);
        break;
    case SP_BLOODRITE:
        if (P.hp > P.maxhp * 0.2f) {                         /* blood magic: you pay in life */
            P.hp -= P.maxhp * 0.02f;
            d = dm; r = capr(110.0f * ar, 170.0f, &d);
            k = add_fx(FX_NOVA, P.x, P.y, 0.5f, r, d, c->col);
            fx_spell(k, s);
        }
        break;
    case SP_HEMO:
        for (i = 0; i < n; i++) {
            d = dm; spot(240.0f, &x, &y);
            r = capr(46.0f * ar, 70.0f, &d);
            k = add_fx(FX_CLOUD, x, y, 3.5f, r, d, c->col);
            fx_spell(k, s); if (k >= 0) FX[k].tick = 0.1f;
        }
        break;
    case SP_TENDRILS:
        for (i = 0; i < n; i++) {
            d = dm; spot(220.0f, &x, &y);
            r = capr(20.0f * ar, 34.0f, &d);
            k = add_fx(FX_SPIKE, x, y, 0.5f, r, d, c->col);
            fx_spell(k, s);
        }
        break;
    case SP_REAPER:
        d = dm; r = capr(80.0f * ar, 115.0f, &d);
        k = add_fx(FX_REAP, P.x, P.y, 0.5f, r, d, c->col);
        fx_spell(k, s); if (k >= 0) { FX[k].n = n; FX[k].x2 = rr(0, 6.28f); }
        break;
    case SP_GRAVITY:
        d = dm; r = capr(150.0f * ar, 190.0f, &d);
        k = add_fx(FX_PULL, P.x, P.y, 0.6f, r, d, c->col);
        fx_spell(k, s);
        break;
    case SP_FLYSWORD:
        for (i = 0; i < n; i++) {
            aim_dir(i, &ux, &uy);
            add_proj(4, s, P.x, P.y, ux * 260.0f, uy * 260.0f, dm, 6.0f * c->size, 0.7f, 1.5f, 999);
        }
        break;
    default: break;
    }
}

static void explode(Proj *p) {
    int k;
    aoe_s(p->x, p->y, p->aoe, p->dmg, p->spell, 0);
    k = add_fx(FX_EXPL, p->x, p->y, 0.25f + 0.04f * (float)p->tier, p->aoe, 0, Cs[p->spell].col);
    if (k >= 0) FX[k].tier = p->tier;
}

static float aura_raw(void) {
    return fminf2(48.0f + 1.5f * fminf2((float)P.sp[SP_AURA], 30.0f), 120.0f) * S.area * Cs[SP_AURA].areaM * Cs[SP_AURA].size;
}
static float aura_radius(void) { float r = aura_raw(); return r > 110.0f ? 110.0f : r; }

static int orbit_total(int s) { return s == SP_ASTRAL ? Cs[s].n * 2 : Cs[s].n; }
/* orbiting spells: Arcane Orbs hug the mage, Spirit Guardians roam wide the other way, Scythes are fast and big,
   Astral Court runs two rings at once */
static void orbit_geom(int s, int i, float da, float *ox, float *oy, float *orr) {
    const SpellCalc *c = &Cs[s];
    float R, a, am = S.area * c->areaM, n = (float)orbit_total(s);
    switch (s) {
    case SP_ORBS:    R = 46.0f * am * (1.0f + 0.5f * (c->size - 1.0f)); a = P.orbang + 6.2832f * (float)i / n - da; *orr = 4.5f * c->size; break;
    case SP_SPIRITS: R = 82.0f * am * (1.0f + 0.4f * (c->size - 1.0f)); a = -P.orbang * 0.7f + 6.2832f * (float)i / n + da; *orr = 6.5f * c->size; break;
    case SP_SWORDS:  R = (30.0f + 38.0f * (0.5f + 0.5f * sinf(P.orbang * 2.0f + (float)i * 1.7f))) * am; a = P.orbang * 0.9f + 6.2832f * (float)i / n - da; *orr = 7.0f * c->size; break;
    case SP_SCYTHES: R = 60.0f * am * (1.0f + 0.3f * (c->size - 1.0f)); a = P.orbang * 1.25f + 6.2832f * (float)i / n - da; *orr = 9.0f * c->size; break;
    default:
        if (i < c->n) { R = 40.0f * am; a = P.orbang * 1.1f + 6.2832f * (float)i / (float)c->n - da; *orr = 5.0f * c->size; }
        else { R = 80.0f * am; a = -P.orbang * 0.8f + 6.2832f * (float)(i - c->n) / (float)c->n + da; *orr = 6.0f * c->size; }
    }
    *ox = P.x + cosf(a) * R; *oy = P.y + sinf(a) * R;
}
static void fam_pos(int i, int n, float *x, float *y) {
    float a = P.orbang * 0.5f + 6.2832f * (float)i / (float)n;
    *x = P.x + cosf(a) * 28.0f; *y = P.y - 14.0f + sinf(a) * 14.0f + sinf(P.orbang * 3.0f + (float)i) * 3.0f;
}

static void drop_cloud(int s, float x, float y, float life, float rad, float dmg, float tick0) {
    int f; float d = dmg, r = capr(rad, 62.0f, &d);
    f = add_fx(FX_CLOUD, x, y, life, r, d, Cs[s].col);
    fx_spell(f, s); if (f >= 0) FX[f].tick = tick0;
}

static void update_spells(float dt) {
    int s, i, j, k;
    for (s = 0; s < NSP; s++) {
        if (!P.sp[s] || passive_spell(s)) continue;
        P.cdt[s] -= dt;
        if (P.cdt[s] <= 0) {
            cast(s); P.cdt[s] += Cs[s].cd; if (P.cdt[s] < 0) P.cdt[s] = 0;
            if ((Cs[s].mods & B(M_ECHO)) && P.echo[s] <= 0) P.echo[s] = 0.35f;
        }
        if (P.echo[s] > 0) {
            P.echo[s] -= dt;
            if (P.echo[s] <= 0) { cast_scale = 0.6f; cast(s); cast_scale = 1.0f; P.echo[s] = -1.0f; }
        } else if (P.echo[s] < 0 && P.cdt[s] > 0) P.echo[s] = 0;
    }
    if (P.sp[SP_ORBS] || P.sp[SP_SPIRITS] || P.sp[SP_SCYTHES] || P.sp[SP_ASTRAL] || P.sp[SP_SWORDS] || P.sp[SP_RAYS]) P.orbang += dt * 2.8f;
    for (k = 0; k < 5; k++) {                                  /* orbiters: no entities, pure math */
        static const int ids[5] = {SP_ORBS, SP_SPIRITS, SP_SCYTHES, SP_ASTRAL, SP_SWORDS};
        int s2 = ids[k], tot;
        const SpellCalc *c = &Cs[s2];
        if (!P.sp[s2]) continue;
        tot = orbit_total(s2);
        for (i = 0; i < tot; i++) {
            float ox, oy, orr;
            orbit_geom(s2, i, 0, &ox, &oy, &orr);
            for (j = 0; j < MAX_E; j++) {
                Enemy *e = &E[j]; float dx, dy, rr2;
                if (!e->alive || e->oc[k] > 0) continue;
                dx = e->x - ox; dy = e->y - oy; rr2 = orr + e->r;
                if (dx * dx + dy * dy < rr2 * rr2) { e->oc[k] = 0.45f; deal(e, c->dmg, s2, 0); }
            }
        }
    }
    if (P.sp[SP_RAYS]) {                                       /* rotating beams of light */
        const SpellCalc *c = &Cs[SP_RAYS];
        P.raycd -= dt;
        if (P.raycd <= 0) {
            float len = fminf2(190.0f * S.area * c->areaM * c->size, 270.0f), w = (5.0f + (float)c->tier) * c->size;
            P.raycd += 0.3f;
            for (i = 0; i < c->n; i++) {
                float ux = cosf(P.orbang * 0.45f + 6.2832f * (float)i / (float)c->n), uy = sinf(P.orbang * 0.45f + 6.2832f * (float)i / (float)c->n);
                for (j = 0; j < MAX_E; j++) {
                    Enemy *e = &E[j]; float rx, ry, t, perp;
                    if (!e->alive) continue;
                    rx = e->x - P.x; ry = e->y - P.y;
                    t = rx * ux + ry * uy;
                    if (t < 0 || t > len) continue;
                    perp = rx * uy - ry * ux; if (perp < 0) perp = -perp;
                    if (perp < w + e->r) deal(e, c->dmg, SP_RAYS, 0);
                }
            }
        }
    }
    if (P.sp[SP_AURA]) {
        const SpellCalc *c = &Cs[SP_AURA];
        P.auracd -= dt;
        if (P.auracd <= 0) {
            float d = c->dmg, r = aura_raw();
            P.auracd += c->cd; if (P.auracd < 0) P.auracd = 0;
            if (r > 110.0f) d *= r / 110.0f;
            aoe_s(P.x, P.y, aura_radius(), d, SP_AURA, 0);
        }
    }
    if (P.sp[SP_TRAIL]) {                                      /* flame patches dropped behind the mage */
        const SpellCalc *c = &Cs[SP_TRAIL];
        P.trailcd -= dt;
        if (P.trailcd <= 0) {
            P.trailcd += c->cd; if (P.trailcd < 0) P.trailcd = 0;
            drop_cloud(SP_TRAIL, P.x, P.y, 2.4f, (14.0f + 7.0f * (float)(c->n - 1)) * S.area * c->areaM * c->size, c->dmg, 0.2f);
        }
    }
    if (P.sp[SP_PLAGUE]) {                                     /* toxic flames: trail + clouds on foes */
        const SpellCalc *c = &Cs[SP_PLAGUE];
        P.trailcd -= dt;
        if (P.trailcd <= 0) {
            float x, y;
            P.trailcd += c->cd; if (P.trailcd < 0) P.trailcd = 0;
            drop_cloud(SP_PLAGUE, P.x, P.y, 2.6f, (18.0f + 6.0f * (float)(c->n - 1)) * S.area * c->areaM * c->size, c->dmg, 0.2f);
            if (c->n > 1 && rf() < 0.5f) { spot(220.0f, &x, &y); drop_cloud(SP_PLAGUE, x, y, 2.6f, 26.0f * S.area * c->areaM * c->size, c->dmg, 0.2f); }
        }
    }
    if (P.sp[SP_FAMILIAR]) {                                   /* imps hover around the mage and shoot */
        const SpellCalc *c = &Cs[SP_FAMILIAR];
        P.famcd -= dt;
        if (P.famcd <= 0) {
            P.famcd += c->cd; if (P.famcd < 0) P.famcd = 0;
            for (i = 0; i < c->n; i++) {
                float fx0, fy0; Enemy *t;
                fam_pos(i, c->n, &fx0, &fy0);
                t = nearest(fx0, fy0, 260.0f);
                if (t) {
                    float dx = t->x - fx0, dy = t->y - fy0, dd = sqrtf(dx * dx + dy * dy) + 0.001f;
                    add_proj(0, SP_FAMILIAR, fx0, fy0, dx / dd * 220.0f, dy / dd * 220.0f, c->dmg, 3.0f * c->size, 0, 2.0f, 1 + (int)c->pierceB);
                }
            }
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
        if (p->type == 0 || p->homing) {                              /* gentle homing, rescanned rarely */
            if (p->tgt < 0 || !E[p->tgt].alive || ((i + frame) & 15) == 0) {
                Enemy *t = nearest(p->x, p->y, 260.0f);
                p->tgt = t ? (int)(t - E) : -1;
            }
            if (p->tgt >= 0) {
                Enemy *t = &E[p->tgt];
                float dx = t->x - p->x, dy = t->y - p->y, d = sqrtf(dx * dx + dy * dy) + 0.001f, k = fminf2(1.0f, 5.0f * dt);
                float sp = sqrtf(p->vx * p->vx + p->vy * p->vy) + 0.001f;
                p->vx += (dx / d * sp - p->vx) * k; p->vy += (dy / d * sp - p->vy) * k;
            }
        } else if (p->type == 4 && p->life < p->aoe) {               /* boomerang: turn around and come home */
            float dx = P.x - p->x, dy = P.y - p->y, d = sqrtf(dx * dx + dy * dy) + 0.001f;
            if (d < 10.0f) { p->alive = 0; continue; }
            p->vx += (dx / d * 270.0f - p->vx) * fminf2(1.0f, 6.0f * dt); p->vy += (dy / d * 270.0f - p->vy) * fminf2(1.0f, 6.0f * dt);
        }
        p->x += p->vx * dt; p->y += p->vy * dt;
        slow = (p->spell == SP_ICELANCE || p->spell == SP_GLACIER) ? 1.3f : 0.0f;
        for (j = 0; j < MAX_E; j++) {
            Enemy *e = &E[j]; float dx, dy, rr2; int h, seen = 0;
            if (!e->alive) continue;
            dx = e->x - p->x; dy = e->y - p->y; rr2 = p->r + e->r;
            if (dx > rr2 || dx < -rr2 || dy > rr2 || dy < -rr2) continue;
            for (h = 0; h < 4; h++) if (p->hist[h] == j) seen = 1;
            if (seen) continue;
            if (dx * dx + dy * dy < rr2 * rr2) {
                if (p->type == 1) { explode(p); p->alive = 0; break; }
                deal(e, p->dmg, p->spell, slow); p->hist[p->hn++ & 3] = j;
                if ((p->mods & B(M_SPLIT)) && p->gen == 0) {            /* splits into three small shards */
                    int q;
                    for (q = 0; q < 3; q++) {
                        float a = rr(0, 6.28f);
                        Proj *sh = add_proj(2, p->spell, p->x, p->y, cosf(a) * 200.0f, sinf(a) * 200.0f, p->dmg * 0.35f, 2.5f, 0, 0.5f, 1);
                        if (sh) sh->gen = 1;
                    }
                    p->gen = 1;                                         /* a bolt only splits once */
                }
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
        if (f->vx != 0 || f->vy != 0) { f->x += f->vx * dt; f->y += f->vy * dt; }
        if (f->type == FX_NOVA) {
            if (f->t >= 0) {
                float rad = f->r * fminf2(f->t / f->dur, 1.0f), slow = (f->spell == SP_NOVA) ? 1.6f : 0.0f;
                f->x = P.x; f->y = P.y;
                for (j = 0; j < MAX_E; j++) {
                    Enemy *e = &E[j]; float dx, dy, rr2;
                    if (!e->alive || e->novaid == f->id) continue;
                    dx = e->x - f->x; dy = e->y - f->y; rr2 = rad + e->r;
                    if (dx * dx + dy * dy < rr2 * rr2) { e->novaid = f->id; deal(e, f->dmg, f->spell, slow); }
                }
            }
        } else if (f->type == FX_METEOR && f->t >= f->dur) {
            int k;
            aoe_s(f->x, f->y, f->r, f->dmg, f->spell, 0);
            k = add_fx(FX_EXPL, f->x, f->y, 0.3f + 0.04f * (float)f->tier, f->r, 0, f->col);
            if (k >= 0) FX[k].tier = f->tier;
            if (f->spell == SP_CATACLYSM) {                             /* meteor leaves a ring of spikes */
                int q;
                for (q = 0; q < 6; q++) {
                    int a = q * (RN / 6);
                    int sk = add_fx(FX_SPIKE, f->x + ctab[a] * f->r * 1.1f, f->y + stab[a] * f->r * 1.1f, 0.45f, 22.0f, f->dmg * 0.4f, f->col);
                    fx_spell(sk, f->spell);
                }
                shake = fmaxf2(shake, 6.0f);
            }
            f->alive = 0; continue;
        } else if (f->type == FX_FALL && f->t >= f->dur) {              /* spear / sword lands */
            aoe_s(f->x, f->y, f->r, f->dmg, f->spell, 0);
            f->type = FX_FALLOUT; f->t = 0; f->dur = 0.4f; continue;
        } else if (f->type == FX_SOLAR) {
            f->tick -= dt;
            if (f->tick <= 0) { aoe_s(f->x, f->y, f->r, f->dmg, f->spell, 0); f->tick += 0.35f; }
        } else if (f->type == FX_REAP) {                                /* scythes sweep a full circle */
            float prog = fminf2(f->t / f->dur, 1.0f), sect = 6.2832f / (float)(f->n > 0 ? f->n : 1);
            f->x = P.x; f->y = P.y;
            for (j = 0; j < MAX_E; j++) {
                Enemy *e = &E[j]; float dx, dy, rr2, ang, rel;
                if (!e->alive || e->novaid == f->id) continue;
                dx = e->x - f->x; dy = e->y - f->y; rr2 = f->r + e->r;
                if (dx * dx + dy * dy >= rr2 * rr2) continue;
                ang = atan2f(dy, dx) - f->x2;
                rel = fmodf(ang, sect); if (rel < 0) rel += sect;
                if (rel <= prog * sect) { e->novaid = f->id; deal(e, f->dmg, f->spell, 0); }
            }
        } else if (f->type == FX_PULL) {                                /* gravity collapses toward the mage */
            float k = fminf2(f->t / f->dur, 1.0f);
            f->x = P.x; f->y = P.y;
            for (j = 0; j < MAX_E; j++) {
                Enemy *e = &E[j]; float dx = P.x - e->x, dy = P.y - e->y, d2 = dx * dx + dy * dy;
                if (!e->alive || d2 > f->r * f->r || d2 < 25.0f) continue;
                { float d = sqrtf(d2), pull = (e->boss ? 0.3f : 1.0f) * (160.0f + 220.0f * k) * dt; e->x += dx / d * pull; e->y += dy / d * pull; }
            }
            if (f->t >= f->dur) {
                aoe_s(P.x, P.y, 70.0f, f->dmg, f->spell, 1.0f);
                shake = fmaxf2(shake, 4.0f);
                f->alive = 0; continue;
            }
        } else if (f->type == FX_SPIKE && f->t >= f->dur) {
            aoe_s(f->x, f->y, f->r, f->dmg, f->spell, 0);
            f->type = FX_SPIKEOUT; f->t = 0; f->dur = 0.35f; continue;
        } else if (f->type == FX_CLOUD) {
            f->tick -= dt;
            if (f->tick <= 0) { aoe_s(f->x, f->y, f->r, f->dmg, f->spell, f->spell == SP_CHRONO ? 1.2f : 0.0f); f->tick += 0.5f; }
        } else if (f->type == FX_HOLE) {
            float pr = f->r * 1.4f, pw = (f->spell == SP_CYCLONE ? 70.0f : 110.0f) * dt;
            for (j = 0; j < MAX_E; j++) {
                Enemy *e = &E[j]; float dx = f->x - e->x, dy = f->y - e->y, d2;
                if (!e->alive) continue;
                d2 = dx * dx + dy * dy;
                if (d2 < pr * pr && d2 > 16.0f) {
                    float d = sqrtf(d2), pull = e->boss ? pw * 0.3f : pw;
                    e->x += dx / d * pull; e->y += dy / d * pull;
                }
            }
            f->tick -= dt;
            if (f->tick <= 0) { aoe_s(f->x, f->y, f->r * 0.75f, f->dmg, f->spell, 0); f->tick += 0.4f; }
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
/* level ups: spells, passives, tree mutations and combinations          */
/* ------------------------------------------------------------------ */
static int combo_ok(int k) {
    return P.sp[CMB[k].a] >= 6 && P.sp[CMB[k].b] >= 6 && !P.sp[CMB[k].r];
}
static int opt_same(const Opt *a, const Opt *b) { return a->kind == b->kind && a->a == b->a && a->b == b->b; }

/* spend every spare point of a spell on random available nodes (used for the catch-up levels of later stages) */
static void auto_spend(int s) {
    int guard = 0;
    while (P.sp[s] && node_points(s) > 0 && guard++ < 20) {
        int idx, cand[12], n = 0;
        for (idx = 0; idx < 12; idx++) if (node_buyable(s, idx)) cand[n++] = idx;
        if (!n) break;
        node_buy(s, cand[ri(n)]);
    }
}

static void gen_options(void) {
    int n = 0, tries = 0, s, k, cl[NCOMBO], nc = 0, cs[NSP], ncs = 0;
    for (s = 0; s < NSP; s++) if (P.sp[s] && node_points(s) > 0) {            /* spells with spare web points */
        int idx, any = 0;
        for (idx = 0; idx < 12; idx++) if (node_buyable(s, idx)) any = 1;
        if (any) cs[ncs++] = s;
    }
    for (k = 0; k < NCOMBO; k++) if (combo_ok(k)) cl[nc++] = k;
    if (ncs && rf() < 0.8f) {                                                   /* up to two web nodes of one spell */
        int sp = cs[ri(ncs)], idx, cand[12], nb = 0, take, br_used = -1;
        for (idx = 0; idx < 12; idx++) if (node_buyable(sp, idx)) cand[nb++] = idx;
        take = nb < 2 ? nb : 2;
        while (take-- > 0) {
            int pick = ri(nb), id = cand[pick], t2 = 0;
            for (k = 0; k < n; k++) if (opt[k].b == id) t2 = 1;
            if (t2 || (id < 9 && id / 3 == br_used && nb > 2)) { if (take >= 0 && nb > 1) { take++; if (tries++ > 30) break; } continue; }
            br_used = id < 9 ? id / 3 : -1;
            opt[n].kind = OK_NODE; opt[n].a = sp; opt[n].b = id; n++;
        }
    }
    if (nc && n < 3 && rf() < 0.5f) { opt[n].kind = OK_COMBO; opt[n].a = cl[ri(nc)]; opt[n].b = 0; n++; }
    tries = 0;
    while (n < 3 && tries++ < 80) {
        Opt o; int dup = 0, id = ri(NBASE + NPA);
        float w;
        if (id < NBASE) { o.kind = OK_SPELL; o.a = id; w = P.sp[id] ? 1.0f : 0.75f; }
        else { o.kind = OK_PASSIVE; o.a = id - NBASE; w = 0.7f; }
        o.b = 0;
        if (o.kind == OK_SPELL && !P.sp[o.a]) {                       /* a base spell already merged into a combo is gone for good */
            for (k = 0; k < NCOMBO; k++) if ((CMB[k].a == o.a || CMB[k].b == o.a) && P.sp[CMB[k].r]) dup = 1;
        }
        if (rf() > w) continue;
        for (k = 0; k < n; k++) if (opt_same(&opt[k], &o)) dup = 1;
        if (!dup) opt[n++] = o;
    }
    while (n < 3) { opt[n].kind = OK_PASSIVE; opt[n].a = n % NPA; opt[n].b = 0; n++; }
}

static void apply_choice(const Opt *o) {
    switch (o->kind) {
    case OK_SPELL:
        if (!P.sp[o->a]) { P.cdt[o->a] = 0.2f; P.nodes[o->a] = 0; P.bmods[o->a] = 0; }
        P.sp[o->a]++;
        break;
    case OK_PASSIVE: P.pa[o->a]++; break;
    case OK_NODE: node_buy(o->a, o->b); break;
    case OK_COMBO: {
        const Combo *c = &CMB[o->a];
        int la = P.sp[c->a], lb = P.sp[c->b], hi = la > lb ? la : lb, lo = la > lb ? lb : la;
        P.bmods[c->r] = (mods_of(c->a) | mods_of(c->b)) & ~(INTR[c->a] | INTR[c->b]);   /* inherits every upgrade you took */
        P.sp[c->r] = hi + lo / 3; P.nodes[c->r] = 0; P.cdt[c->r] = 0.2f; P.echo[c->r] = 0;
        P.sp[c->a] = 0; P.sp[c->b] = 0; P.nodes[c->a] = P.nodes[c->b] = 0;
        P.bmods[c->a] = P.bmods[c->b] = 0;
        say("SPELLS COMBINED!");
    } break;
    }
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
    dbg_log("start_run: begin");
    memset(E, 0, sizeof E); memset(PJ, 0, sizeof PJ); memset(BL, 0, sizeof BL);
    memset(GM, 0, sizeof GM); memset(FX, 0, sizeof FX); memset(&P, 0, sizeof P);
    memset(Cs, 0, sizeof Cs);
    P.fx_ = 1; P.lvl = 1; P.xpneed = need_xp(1);
    shake = 0; cast_scale = 1.0f;
    dbg_log("start_run: arrays cleared");
    P.sp[CH[sel_char].start] = 1;
    if (sel_char == 4) P.sp[SP_AURA] = 1;        /* Solene also starts with Holy Ground */
    if (sel_char == 5) P.sp[SP_MISSILE] = 1;     /* Oryn also starts with Magic Missile */
    stage_off = STG[sel_stage].min * 60.0f;
    recompute();
    dbg_log("start_run: recompute done");
    for (i = 0; i < STG[sel_stage].lvl; i++) {       /* later stages start with a stronger mage */
        P.lvl++;
        gen_options();
        {   /* auto-pick for the catch-up levels: take tree choices, favour spells the mage already owns */
            int k, pick = ri(3);
            for (k = 0; k < 3; k++) if (opt[k].kind == OK_NODE) { pick = k; break; }
            if (opt[pick].kind != OK_NODE) for (k = 0; k < 3; k++) if (opt[k].kind == OK_COMBO || (opt[k].kind == OK_SPELL && P.sp[opt[k].a] && rf() < 0.7f)) { pick = k; break; }
            apply_choice(&opt[pick]);
        }
    }
    { int sp2; for (sp2 = 0; sp2 < NSP; sp2++) if (P.sp[sp2]) auto_spend(sp2); }
    recompute();
    P.xpneed = need_xp(P.lvl);
    P.hp = P.maxhp;
    next_boss = (floorf(stage_off / 180.0f) + 1.0f) * 180.0f;
    next_swarm = stage_off + 40.0f;
    spawn_acc = 0; boss_count = (int)(stage_off / 180.0f); nova_id = 0;
    banner_t = 0; new_relic = -1;
    sv.selc = sel_char; sv.sels = sel_stage;     /* (saved on death / boss relic, not here) */
    state = S_PLAY;
    game_trace_frames = 4;
    dbg_log("start_run: done, entering play");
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
    if (game_trace_frames > 0) game_trace_frames--;
    trace("u:begin");
    bud_chain = 8; bud_expl = 6; bud_grav = 3; bud_linger = 2;
    shake *= 0.9f; if (shake < 0.2f) shake = 0;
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

    trace("u:director done");
    update_spells(dt);
    trace("u:spells done");
    update_enemies(dt);
    trace("u:enemies done");
    if (state != S_PLAY) return;
    update_proj(dt);
    update_bullets(dt);
    trace("u:proj+bullets done");
    if (state != S_PLAY) return;
    update_fx(dt);
    update_gems(dt);
    trace("u:fx+gems done");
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
        if (pressed & BTN_START) { state = S_PAUSE; pz_cur = 0; if (!P.sp[pz_spell]) { int q; for (q = 0; q < NSP; q++) if (P.sp[q]) { pz_spell = q; break; } } break; }
        update_play(in, dt);
        break;
    case S_LEVELUP:
        if (pressed & BTN_UP) row = (row + 2) % 3;
        if (pressed & BTN_DOWN) row = (row + 1) % 3;
        if (pressed & (BTN_CROSS | BTN_CIRCLE)) { apply_choice(&opt[row]); state = S_PLAY; }
        break;
    case S_PAUSE:
        if (pressed & BTN_START) state = S_PLAY;
        if (pressed & BTN_TRI) { finish_run(); }
        if (pressed & (BTN_L | BTN_R)) {                         /* L/R: switch spell */
            int dir = (pressed & BTN_R) ? 1 : -1, q, sel = pz_spell;
            for (q = 0; q < NSP; q++) { sel = (sel + dir + NSP) % NSP; if (P.sp[sel]) { pz_spell = sel; pz_cur = 0; break; } }
        }
        {   /* D-pad moves over the web: columns = branches A/B/C, rows = tiers 1-3, then the hybrid row */
            int col = pz_cur < 9 ? pz_cur / 3 : pz_cur - 9, rw = pz_cur < 9 ? pz_cur % 3 : 3;
            if (pressed & BTN_UP) rw = rw > 0 ? rw - 1 : 0;
            if (pressed & BTN_DOWN) rw = rw < 3 ? rw + 1 : 3;
            if (pressed & BTN_LEFT) col = col > 0 ? col - 1 : 0;
            if (pressed & BTN_RIGHT) col = col < 2 ? col + 1 : 2;
            pz_cur = rw < 3 ? col * 3 + rw : 9 + col;
        }
        if ((pressed & BTN_CROSS) && P.sp[pz_spell]) { node_buy(pz_spell, pz_cur); recompute(); }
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
    sprites_init();
    dbg_log(sprites_status() ? "sprites_init: PROBLEM" : "sprites_init: ok");
    for (i = 0; i < RN; i++) { ctab[i] = cosf(6.2831853f * (float)i / RN); stab[i] = sinf(6.2831853f * (float)i / RN); }
    save_load();
    sel_char = sv.selc; sel_stage = sv.sels;
    if (sel_char < 0 || sel_char >= NCHAR || !char_unlocked(sel_char)) sel_char = 0;
    if (sel_stage < 0 || sel_stage >= NSTAGE || !stage_unlocked(sel_stage)) sel_stage = 0;
    state = S_SETUP; row = 5;
}


/* ------------------------------------------------------------------ */
/* drawing: everything is a textured sprite from the generated atlas   */
/* ------------------------------------------------------------------ */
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
static unsigned with_alpha(unsigned c, int a) { if (a < 0) a = 0; if (a > 255) a = 255; return (c & 0x00FFFFFFu) | ((unsigned)a << 24); }
#define WHITE RGB(255, 255, 255)
static unsigned thash(int x, int y, int s);

/* Render governor: sprites drawn last frame pick this frame's level of detail (0 full, 1 lean, 2 minimal),
   and a hard cap keeps the PSP draw list from ever overflowing. */
#define WORLD_SPR_CAP 2200
static int wcount = 0, lod = 0, deco_left = 0;

static void spr(int id, float x, float y, float w, float h, unsigned col, int flip) {
    int u, v, uw, vh;
    if (safe_mode) {                                   /* safe mode: no textures at all, flat coloured shapes */
        if (id == SPR_WHITE || id == SPR_DISC) gfx_rect((int)x, (int)y, (int)w, (int)h, col);
        else if (id >= SPR_GLOW && id <= SPR_VIG_R) { }
        else if (id >= SPR_TILE && id < SPR_PROP) gfx_rect((int)x, (int)y, (int)w, (int)h, (spr_avg(id) & 0x00FFFFFFu) | (col & 0xFF000000u));
        else gfx_rect((int)(x + w * 0.2f), (int)(y + h * 0.2f), (int)(w * 0.6f), (int)(h * 0.6f), (spr_avg(id) & 0x00FFFFFFu) | (col & 0xFF000000u));
        return;
    }
    spr_uv(id, &u, &v, &uw, &vh);
    gfx_sprite((int)x, (int)y, (int)w, (int)h, u, v, uw, vh, col, flip);
}
static void wspr(int id, float cx, float cy, float w, float h, unsigned col, int flip) {
    float sx = cx - camx + SCR_W / 2 - w / 2, sy = cy - camy + SCR_H / 2 - h / 2;
    if (sx > SCR_W || sy > SCR_H || sx + w < 0 || sy + h < 0) return;
    if (wcount >= WORLD_SPR_CAP) return;
    wcount++;
    spr(id, sx, sy, w, h, col, flip);
}
static void wrect(float x, float y, float w, float h, unsigned c) {
    int sx = (int)(x - camx + SCR_W / 2), sy = (int)(y - camy + SCR_H / 2);
    if (sx > SCR_W || sy > SCR_H || sx + (int)w < 0 || sy + (int)h < 0) return;
    if (wcount >= WORLD_SPR_CAP) return;
    wcount++;
    gfx_rect(sx, sy, (int)w < 1 ? 1 : (int)w, (int)h < 1 ? 1 : (int)h, c);
}
static void dot(float x, float y, float r, unsigned c) {
    if (r < 2.0f) { wrect(x - r, y - r, r * 2, r * 2, c); return; }
    wspr(SPR_DISC, x, y, r * 2, r * 2, c, 0);
}
static void halo(float x, float y, float r, unsigned col, int a) {      /* soft glow, limited by a per-frame budget */
    if (deco_left <= 0 || safe_mode) return;
    deco_left--;
    wspr(SPR_GLOW, x, y, r * 2.2f, r * 2.2f, with_alpha(col, a + a / 4), 0);
}
static void ringd(float x, float y, float r, unsigned c, float d) {     /* ring made of beads */
    int i, step = (r < 40.0f ? 4 : (r < 90.0f ? 2 : 1)) << lod;
    if (step > 16) step = 16;
    for (i = 0; i < RN; i += step) dot(x + ctab[i] * r, y + stab[i] * r, d + r * 0.012f, c);
}
static void ring_s(float x, float y, float r, unsigned c, float bead) { /* smooth ring sprite (beads in safe mode) */
    if (safe_mode || lod >= 2) ringd(x, y, r, c, bead);
    else wspr(SPR_RING, x, y, r * 2.286f, r * 2.286f, c, 0);
}
static int dir8(float vx, float vy) { return ((int)floorf(atan2f(vy, vx) * 1.2732395f + 0.5f)) & 7; }

static void draw_bar(int x, int y, int w, int h, float f, unsigned fg, unsigned bg) {
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    gfx_rect(x, y, w, h, bg);
    gfx_rect(x, y, (int)(w * f), h, fg);
}
static void shade_screen(int a) { gfx_rect(0, 0, SCR_W, SCR_H, RGBA(0, 0, 0, a)); }

/* ---- spell visuals: every spell has 5 tiers (0..4) that add glow, trails, sparks as it levels ---- */
static void draw_proj(const Proj *p) {
    int t = p->tier, k;
    unsigned col = Cs[p->spell].col;
    float r = p->r, x = p->x, y = p->y, sx = -p->vx * 0.022f, sy = -p->vy * 0.022f;
    if (p->gen == 1) { halo(x, y, r * 3.0f, col, 140); wspr(SPR_SPARK, x, y, r * 4.5f, r * 4.5f, lighten(col, 70), 0); return; }
    switch (p->type) {
    case 0:
        halo(x, y, r * (4.2f + 0.5f * (float)t), col, 100 + 10 * t);
        for (k = 1; k <= 2 + t; k++) halo(x + sx * (float)k * 1.6f, y + sy * (float)k * 1.6f, r * (3.2f - 0.3f * (float)k), col, 150 - 18 * k);
        dot(x, y, r * 1.1f, lighten(col, 25 * t));
        dot(x, y, r * 0.6f, WHITE);
        if (t >= 3) wspr(SPR_SPARK, x, y, r * 7.0f, r * 7.0f, with_alpha(WHITE, 160), 0);
        if (t >= 4) { int a = (int)((frame * 3u + (unsigned)(p->tgt + 1) * 5u) & (RN - 1)); wspr(SPR_SPARK, x + ctab[a] * r * 3.0f, y + stab[a] * r * 3.0f, 9, 9, WHITE, 0); }
        break;
    case 1:                                                   /* fireball: hot orange orb with an ember tail */
        halo(x, y, r * (5.0f + 0.4f * (float)t), RGB(255, 80, 20), 130 + 12 * t);
        halo(x, y, r * 3.0f, RGB(255, 160, 50), 150);
        for (k = 1; k <= 3 + t; k++) {
            unsigned h = thash((int)p->x + k, (int)p->y, k);
            dot(x + sx * (float)k * 1.9f + (float)(h & 3) - 1.5f, y + sy * (float)k * 1.9f + (float)((h >> 4) & 3) - 1.5f, r * (0.9f - 0.1f * (float)k), (k & 1) ? RGBA(255, 110, 20, 190) : RGBA(255, 200, 60, 190));
        }
        dot(x, y, r, lighten(col, 10));
        dot(x, y, r * 0.65f, RGB(255, 235, 150));
        if (t >= 3) dot(x, y, r * 0.3f, WHITE);
        break;
    case 4:
        halo(x, y, 18.0f + 2.0f * (float)t, col, 110);
        if (p->spell == SP_FLYSWORD) wspr(SPR_DIR + 24 + dir8(p->vx, p->vy), x, y, 34, 34, lighten(col, 30), 0);
        else wspr(SPR_BOOM + ((frame >> 2) & 3), x, y, 32, 32, lighten(col, 40), 0);
        break;
    default: {                                          /* lances, blades, shards */
        int kind = (p->spell == SP_ICELANCE || p->spell == SP_GLACIER || p->spell == SP_PRISM || p->spell == SP_UMBRAL || p->spell == SP_SANGUINE) ? 0 : 1;
        float sz = (p->spell == SP_PRISM ? 20.0f : 28.0f) + 3.0f * (float)t;
        if (p->spell == SP_UMBRAL) {                    /* darkness: a black core wrapped in violet light */
            halo(x, y, sz * 0.8f, col, 170);
            dot(x, y, sz * 0.32f, RGBA(0, 0, 0, 200));
            for (k = 1; k <= 2 + t; k++) dot(x + sx * (float)k * 2.0f, y + sy * (float)k * 2.0f, sz * 0.22f, RGBA(10, 0, 20, 170 - 25 * k));
            wspr(SPR_DIR + dir8(p->vx, p->vy), x, y, sz, sz, RGB(120, 60, 210), 0);
            break;
        }
        halo(x, y, sz * 0.75f, col, 110 + 10 * t);
        wspr(SPR_DIR + kind * 8 + dir8(p->vx, p->vy), x, y, sz, sz, lighten(col, 30 + 10 * t), 0);
        if (t >= 3) halo(x + sx * 2.0f, y + sy * 2.0f, sz * 0.5f, WHITE, 90);
    } break;
    }
}

static void draw_orbiters(int s) {
    const SpellCalc *c = &Cs[s];
    int i, t = c->tier, k, tot = orbit_total(s);
    unsigned col = c->col;
    for (i = 0; i < tot; i++) {
        float ox, oy, orr;
        orbit_geom(s, i, 0, &ox, &oy, &orr);
        switch (s) {
        case SP_ORBS:
            halo(ox, oy, orr * (3.0f + 0.4f * (float)t), col, 90);
            if (t >= 2) for (k = 1; k <= 2 + (t >= 4); k++) {
                float tx, ty, tr;
                orbit_geom(s, i, 0.16f * (float)k, &tx, &ty, &tr);
                dot(tx, ty, orr * (1.0f - 0.2f * (float)k), with_alpha(col, 150 - 30 * k));
            }
            dot(ox, oy, orr, lighten(col, 20 * t));
            if (t >= 3) dot(ox, oy, orr * 0.5f, WHITE);
            break;
        case SP_SPIRITS: {
            if (t >= 1) halo(ox, oy, orr * 2.8f, col, 60 + 8 * t);
            for (k = 1; k <= 2 + (t >= 3); k++) {
                float tx, ty, tr;
                orbit_geom(s, i, 0.18f * (float)k, &tx, &ty, &tr);
                wspr(SPR_GHOST + ((frame >> 3) & 1), tx, ty, 28, 28, with_alpha(col, 110 - 30 * k), 0);
            }
            wspr(SPR_GHOST + ((frame >> 3) & 1), ox, oy, 32, 32, with_alpha(lighten(col, 20 * t), 215), 0);
        } break;
        case SP_SCYTHES: {
            int d = dir8(oy - P.y, -(ox - P.x));
            halo(ox, oy, orr * 2.4f, col, 60 + 10 * t);
            wspr(SPR_DIR + 16 + d, ox, oy, 36 + 4 * t, 36 + 4 * t, lighten(col, 20 * t), 0);
        } break;
        case SP_SWORDS: {
            float sz = 30.0f + 3.0f * (float)t;
            halo(ox, oy, sz * 0.7f, col, 100 + 10 * t);
            wspr(SPR_DIR + 24 + dir8(ox - P.x, oy - P.y), ox, oy, sz, sz, lighten(col, 20 * t), 0);
        } break;
        default:
            halo(ox, oy, orr * 3.0f, col, 100);
            wspr(SPR_SPARK, ox, oy, orr * 5.0f, orr * 5.0f, lighten(col, 40), 0);
            dot(ox, oy, orr * 0.7f, WHITE);
            break;
        }
    }
}

static float aura_pulse(void) { return 1.0f + 0.03f * sinf((float)frame * 0.12f); }
static void draw_aura(void) {
    int t = Cs[SP_AURA].tier, k;
    float r = aura_radius() * aura_pulse();
    unsigned col = Cs[SP_AURA].col;
    dot(P.x, P.y, r, with_alpha(col, 18 + 4 * t));
    ring_s(P.x, P.y, r, with_alpha(col, 140 + 10 * t), 1.0f + 0.6f * (float)t);
    if (t >= 2) ring_s(P.x, P.y, r * 0.7f, with_alpha(lighten(col, 40), 90), 1.0f);
    if (t >= 3) for (k = 0; k < 6; k++) {
        int a = (k * 10 + (int)(frame >> 1)) & (RN - 1);
        wspr(SPR_SPARK, P.x + ctab[a] * r * 0.85f, P.y + stab[a] * r * 0.85f, 10, 10, WHITE, 0);
    }
}

static void draw_ground_fx(const Fx *f) {              /* drawn under monsters */
    int t = f->tier, b;
    unsigned col = f->col;
    float r = f->r;
    if (f->type == FX_METEOR) {
        float k = f->t / f->dur;
        ring_s(f->x, f->y, r, RGBA(255, 80, 60, 170), 1.0f);
        dot(f->x, f->y, r * k, RGBA(255, 60, 30, 70));
    } else if (f->type == FX_FALL) {
        float k = f->t / f->dur;
        ring_s(f->x, f->y, r, with_alpha(col, 190), 1.0f);
        dot(f->x, f->y, r * k, with_alpha(col, 70));
    } else if (f->type == FX_SPIKE) {
        float k = f->t / f->dur;
        ring_s(f->x, f->y, r, RGBA(220, 180, 100, 170), 1.0f);
        dot(f->x, f->y, r * k, RGBA(200, 150, 80, 70));
    } else if (f->type == FX_CLOUD) {
        int nb = 3 + t - lod * 2, fire = (f->spell == SP_TRAIL || f->spell == SP_PLAGUE);
        float fa = fminf2(1.0f, (f->dur - f->t) / 0.6f);
        if (nb < 1) nb = 1;
        dot(f->x, f->y, r, with_alpha(col, (int)(30.0f * fa)));
        for (b = 0; b < nb; b++) {
            int a = (b * 13 + (int)(frame >> 4)) & (RN - 1);
            float rad = r * 0.55f * (0.4f + 0.1f * (float)((b * 7) % 6)), bx = f->x + ctab[a] * rad, by = f->y + stab[a] * rad;
            dot(bx, by, r * 0.40f, with_alpha(col, (int)(55.0f * fa)));
            if (fire) {
                float rise = (float)((frame * 2u + (unsigned)b * 11u) % 24u);
                wspr(SPR_GLOW, bx, by - rise * 0.6f, 12.0f + 2.0f * (float)t, 12.0f + 2.0f * (float)t, RGBA(255, (int)(220.0f - rise * 5.0f), 60, (int)(210.0f * fa)), 0);
            } else dot(bx, by - (float)((frame + (unsigned)b * 9u) % 26u) * 0.5f, 1.5f, f->spell == SP_HEMO ? RGBA(255, 120, 130, (int)(190.0f * fa)) : RGBA(220, 255, 160, (int)(170.0f * fa)));
        }
        if (f->spell == SP_CHRONO) {                    /* a clock face on the ground */
            float a = f->t * 4.0f;
            ring_s(f->x, f->y, r, with_alpha(col, (int)(160.0f * fa)), 1.5f);
            dot(f->x + cosf(a) * r * 0.9f, f->y + sinf(a) * r * 0.9f, 3.0f, WHITE);
            for (b = 0; b < 12; b += 3) dot(f->x + ctab[b * 5 % RN] * r, f->y + stab[b * 5 % RN] * r, 2.0f, with_alpha(WHITE, 180));
        } else if (t >= 1) ring_s(f->x, f->y, r, with_alpha(col, (int)(120.0f * fa)), 1.5f);
    } else if (f->type == FX_HOLE) {
        int m = 10 + 2 * t - lod * 4, j;
        float fa = fminf2(1.0f, fminf2(f->t / 0.3f, (f->dur - f->t) / 0.4f));
        unsigned sw = (f->spell == SP_CYCLONE) ? RGB(220, 240, 255) : RGB(190, 110, 255);
        if (m < 5) m = 5;
        if (f->spell != SP_CYCLONE) dot(f->x, f->y, r * 0.3f, RGBA(10, 0, 20, (int)(230.0f * fa)));
        for (j = 0; j < m; j++) {
            float u = ((float)j + (float)(frame & 31u) / 32.0f) / (float)m, rad = r * (0.25f + 0.75f * u);
            int a = ((int)(u * 40.0f) + (int)(frame >> 2)) & (RN - 1);
            dot(f->x + ctab[a] * rad, f->y + stab[a] * rad, 1.5f + (1.0f - u) * 2.5f, with_alpha(sw, (int)(190.0f * fa)));
        }
        ring_s(f->x, f->y, r * 0.5f, with_alpha(col, (int)(120.0f * fa)), 1.5f);
        if (t >= 2) ring_s(f->x, f->y, r, with_alpha(col, (int)(90.0f * fa)), 1.5f);
    }
}

static void draw_top_fx(const Fx *f) {                  /* drawn above everything */
    int t = f->tier, k;
    float k0 = f->t / f->dur;
    unsigned col = f->col;
    switch (f->type) {
    case FX_NOVA: {
        float rad = f->r * fminf2(k0, 1.0f), fade = 1.0f - k0 * 0.5f;
        if (f->spell == SP_ECLIPSE) {                           /* black sun with a burning corona */
            dot(f->x, f->y, rad, RGBA(0, 0, 0, (int)(215.0f * fade)));
            halo(f->x, f->y, rad * 1.25f, col, (int)(150.0f * fade));
            ring_s(f->x, f->y, rad, RGBA(255, 230, 160, (int)(240.0f * fade)), 3.0f);
            ring_s(f->x, f->y, rad * 1.1f, with_alpha(col, (int)(180.0f * fade)), 2.0f + (float)t);
            if (t >= 2) for (k = 0; k < RN; k += 3) wspr(SPR_SPARK, f->x + ctab[k] * rad * 1.15f, f->y + stab[k] * rad * 1.15f, 14, 14, RGBA(255, 220, 150, (int)(200.0f * fade)), 0);
            break;
        }
        halo(f->x, f->y, rad * 1.1f, col, (int)(70.0f * fade));
        dot(f->x, f->y, rad, with_alpha(col, (int)((20.0f + 6.0f * (float)t) * fade)));
        ring_s(f->x, f->y, rad, with_alpha(col, (int)(240.0f * fade)), 2.0f + 0.7f * (float)t);
        if (t >= 1) ring_s(f->x, f->y, rad * 0.9f, with_alpha(lighten(col, 50), (int)(150.0f * fade)), 1.5f);
        if (t >= 2) ring_s(f->x, f->y, rad * 0.8f, with_alpha(lighten(col, 40), (int)(170.0f * fade)), 1.5f + 0.5f * (float)t);
        if (t >= 3) ring_s(f->x, f->y, rad * 1.08f, RGBA(255, 255, 255, (int)(140.0f * fade)), 1.5f);
        if (t >= 4) for (k = 0; k < RN; k += 4) wspr(SPR_SPARK, f->x + ctab[k] * rad * 1.2f, f->y + stab[k] * rad * 1.2f, 12, 12, WHITE, 0);
        if (f->spell == SP_BLOODRITE) for (k = 0; k < RN; k += 2) dot(f->x + ctab[k] * rad * 0.9f, f->y + stab[k] * rad * 0.9f + k * 0.3f * k0, 2.0f, RGBA(255, 40, 60, (int)(200.0f * fade)));
    } break;
    case FX_EXPL: {
        float fade = 1.0f - k0, rr_ = f->r * (0.55f + 0.45f * k0);
        if (fade < 0) fade = 0;
        halo(f->x, f->y, rr_ * 1.6f, col, (int)(150.0f * fade));
        dot(f->x, f->y, rr_, with_alpha(col, (int)(120.0f * fade)));
        dot(f->x, f->y, rr_ * 0.6f, RGBA(255, 230, 140, (int)(200.0f * fade)));
        if (t >= 1) ring_s(f->x, f->y, f->r * (0.4f + 0.8f * k0), RGBA(255, 255, 255, (int)(150.0f * fade)), 1.5f);
        if (t >= 3) for (k = 0; k < 8; k++) {
            int a = k * (RN / 8);
            float d = f->r * (0.5f + 1.0f * k0);
            wspr(SPR_SPARK, f->x + ctab[a] * d, f->y + stab[a] * d, 10.0f + (float)t, 10.0f + (float)t, RGBA(255, 210, 90, (int)(230.0f * fade)), 0);
        }
    } break;
    case FX_REVIVE: ring_s(f->x, f->y, f->r * k0, RGBA(255, 200, 80, 230), 3.0f); halo(f->x, f->y, f->r * k0, RGB(255, 200, 80), 60); break;
    case FX_BOLT: {                                     /* big forking lightning: more forks and glow as it levels */
        int seg, nseg = 8, fk;
        float w = 2.0f + 1.2f * (float)t, topy = f->y - 135.0f, px = f->x + (float)((int)(thash(f->id, 99, 1) & 15) - 8) * 1.5f, py = topy;
        for (seg = 0; seg < nseg; seg++) {
            float nx = (seg == nseg - 1) ? f->x : f->x + (float)((int)(thash(f->id, seg, 5) & 15) - 7) * (1.6f + 0.25f * (float)t);
            float ny = topy + (f->y - topy) * (float)(seg + 1) / (float)nseg, x0 = px < nx ? px : nx, ww = (px < nx ? nx - px : px - nx) + w;
            wrect(x0 - w - 1, py, ww + 2 * w + 2, ny - py + 1, RGBA(255, 255, 255, 40 + 14 * t));       /* wide glow */
            wrect(x0 - w * 0.5f, py, ww + w, ny - py + 1, with_alpha(col, 200));
            wrect(x0, py, ww, ny - py + 1, WHITE);
            if (t >= 1 && (seg == 2 || seg == 4 || (t >= 3 && (seg == 3 || seg == 5)))) {                 /* forks */
                float sgn = (seg & 1) ? 1.0f : -1.0f, fx0 = nx, fy0 = ny;
                for (fk = 0; fk < 3 + t; fk++) {
                    float fx1 = fx0 + sgn * (5.0f + (float)(thash(f->id, seg * 7 + fk, 9) & 5)), fy1 = fy0 + 7.0f;
                    wrect(fx0 < fx1 ? fx0 : fx1, fy0, (fx0 < fx1 ? fx1 - fx0 : fx0 - fx1) + 2, 8, fk < 2 ? WHITE : with_alpha(col, 220));
                    fx0 = fx1; fy0 = fy1;
                }
            }
            px = nx; py = ny;
        }
        halo(f->x, f->y, 16.0f + 7.0f * (float)t, col, 210);
        dot(f->x, f->y, 5.0f + 2.0f * (float)t, with_alpha(WHITE, 220));
        halo(f->x, topy + 30.0f, 22.0f + 6.0f * (float)t, col, 90);
        if (t >= 2) for (k = 0; k < 4 + t; k++) wspr(SPR_SPARK, f->x + (float)((int)(thash(f->id, k, 3) & 31) - 15), f->y - (float)(thash(f->id, k, 4) & 15), 8, 8, WHITE, 0);
        if (t >= 4) ring_s(f->x, f->y, 14.0f + 26.0f * k0, RGBA(255, 255, 220, 190), 1.5f);
        if (t >= 3 && k0 < 0.4f) gfx_rect(0, 0, SCR_W, SCR_H, RGBA(255, 255, 255, 16 + 6 * t));       /* brief flash */
    } break;
    case FX_METEOR: {
        float k1 = fminf2(f->t / f->dur, 1.0f), rx = f->x + (1.0f - k1) * 90.0f, ry = f->y - (1.0f - k1) * 200.0f, sz = 4.0f + 1.2f * (float)t;
        if (f->spell == SP_CATACLYSM) sz *= 1.5f;
        for (k = 1; k <= 3 + t; k++) halo(rx + 0.41f * 8.0f * (float)k, ry - 0.91f * 8.0f * (float)k, sz * (2.2f - 0.2f * (float)k), RGB(255, 120, 30), 170 - 18 * k);
        halo(rx, ry, sz * 3.0f, RGB(255, 80, 20), 140);
        dot(rx, ry, sz, RGB(255, 170, 60));
        dot(rx, ry, sz * 0.6f, RGB(255, 240, 180));
    } break;
    case FX_SPIKEOUT: if (f->spell == SP_TENDRILS) {            /* nightmare tendrils: curling dark vines with a violet rim */
        int b, j, N = 4 + t;
        float h = (f->r * 2.2f + 6.0f * (float)t) * fminf2(k0 * 4.0f, 1.0f);
        for (b = 0; b < N; b++) {
            float bx = f->x + (b ? ctab[(b * 13) & (RN - 1)] * f->r * 0.8f : 0.0f), by = f->y + (b ? stab[(b * 13) & (RN - 1)] * f->r * 0.5f : 0.0f);
            for (j = 0; j < 7; j++) {
                float u = (float)j / 6.0f, x = bx + sinf(u * 3.0f + (float)b + (float)frame * 0.15f) * 5.0f * u, y = by - u * h;
                dot(x, y, 3.4f - 2.2f * u, RGBA(150, 70, 230, 200));
                dot(x, y, 2.4f - 1.8f * u, RGBA(10, 4, 18, 255));
            }
            halo(bx, by - h, 10, col, 140);
        }
        break;
    } else {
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
        float w = f->r * (1.0f - 0.7f * k0), stp = w * 1.5f;
        int n, j, elec = (f->spell == SP_CHAIN || f->spell == SP_LIGHTNING || f->spell == SP_THUNDER || f->spell == SP_SIPHON);
        if (stp < 6.0f * (float)(1 + lod)) stp = 6.0f * (float)(1 + lod);
        n = (int)(len / stp);
        for (j = 0; j <= n; j++) {
            float jit = elec ? (((j & 1) ? 1.0f : -1.0f) * (j == 0 || j == n ? 0.0f : 2.5f)) : 0.0f;
            float px = f->x + ux * stp * (float)j - uy * jit, py = f->y + uy * stp * (float)j + ux * jit;
            if (t >= 1) halo(px, py, w * 2.0f + 2.0f, col, 60);
            dot(px, py, w, with_alpha(col, 215));
            dot(px, py, w * 0.5f, WHITE);
        }
        if (t >= 3) halo(f->x2, f->y2, w * 3.0f, col, 140);
    } break;
    case FX_FALL: {                                     /* spear of light / phantom sword plunging from the sky */
        float k = fminf2(f->t / f->dur, 1.0f), fy = f->y - (1.0f - k) * 150.0f;
        halo(f->x, fy, 20.0f + 4.0f * (float)t, col, 160);
        for (k = 1; k <= 4; k++) halo(f->x, fy - k * 9.0f, 14.0f - k, col, 100);
        wspr(f->spell == SP_SWORDRAIN ? SPR_DIR + 24 + 2 : SPR_DIR + 2, f->x, fy, 40.0f + 3.0f * (float)t, 40.0f + 3.0f * (float)t, lighten(col, 40), 0);
    } break;
    case FX_FALLOUT: {                                  /* impact column */
        float fade = 1.0f - k0, w = (7.0f + 2.0f * (float)t) * fade + 2.0f;
        wrect(f->x - w * 1.6f, f->y - 180.0f, w * 3.2f, 180.0f, with_alpha(col, (int)(60.0f * fade)));
        wrect(f->x - w * 0.5f, f->y - 180.0f, w, 180.0f, with_alpha(lighten(col, 60), (int)(200.0f * fade)));
        wrect(f->x - w * 0.2f, f->y - 180.0f, w * 0.4f + 1, 180.0f, with_alpha(WHITE, (int)(255.0f * fade)));
        halo(f->x, f->y, f->r * 2.2f, col, (int)(200.0f * fade));
        ring_s(f->x, f->y, f->r * (0.6f + k0), with_alpha(WHITE, (int)(200.0f * fade)), 1.5f);
        if (f->spell == SP_SWORDRAIN) wspr(SPR_DIR + 24 + 2, f->x, f->y - 14.0f, 34, 34, with_alpha(lighten(col, 30), (int)(255.0f * fade)), 0);
        if (t >= 2) for (k = 0; k < 6; k++) wspr(SPR_SPARK, f->x + ctab[k * 10] * f->r * (0.8f + k0), f->y + stab[k * 10] * f->r * 0.6f * (0.8f + k0), 10, 10, with_alpha(WHITE, (int)(220.0f * fade)), 0);
    } break;
    case FX_SOLAR: {                                    /* a small drifting sun */
        float pulse = 1.0f + 0.08f * sinf((float)frame * 0.2f);
        halo(f->x, f->y, f->r * 2.3f * pulse, col, 110);
        dot(f->x, f->y, f->r * 0.8f * pulse, RGB(255, 190, 80));
        dot(f->x, f->y, f->r * 0.55f * pulse, RGB(255, 245, 200));
        for (k = 0; k < 10; k++) { int a = (k * 6 + (int)(frame >> 1)) & (RN - 1); wspr(SPR_SPARK, f->x + ctab[a] * f->r * 1.25f, f->y + stab[a] * f->r * 1.25f, 12 + t * 2, 12 + t * 2, RGBA(255, 220, 140, 220), 0); }
        if (t >= 2) ring_s(f->x, f->y, f->r * 1.3f, RGBA(255, 220, 140, 160), 1.5f);
    } break;
    case FX_REAP: {                                     /* scythes sweeping in a circle, with fading afterimages */
        int b, n = f->n > 0 ? f->n : 1, j;
        float prog = fminf2(f->t / f->dur, 1.0f), sect = 6.2832f / (float)n;
        for (b = 0; b < n; b++) for (j = 0; j < 4; j++) {
            float a = f->x2 + (float)b * sect + (prog - 0.04f * (float)j) * sect * (n > 1 ? 1.0f : 1.0f);
            float px = P.x + cosf(a) * f->r * 0.78f, py = P.y + sinf(a) * f->r * 0.78f, sz = 40.0f + 4.0f * (float)t;
            if (j == 0) halo(px, py, sz * 0.8f, col, 130);
            wspr(SPR_DIR + 16 + dir8(-(py - P.y), px - P.x), px, py, sz, sz, with_alpha(lighten(col, 40 - 10 * j), 255 - 60 * j), 0);
        }
        ring_s(P.x, P.y, f->r * 0.78f, with_alpha(col, 70), 1.5f);
    } break;
    case FX_PULL: {                                     /* a dark ring collapsing into the mage */
        float rad = f->r * (1.0f - fminf2(k0, 1.0f)), fade = 0.4f + 0.6f * k0;
        dot(P.x, P.y, rad * 0.35f, RGBA(0, 0, 0, 170));
        ring_s(P.x, P.y, rad, with_alpha(col, (int)(230.0f * fade)), 2.5f);
        ring_s(P.x, P.y, rad * 0.7f, with_alpha(lighten(col, 50), (int)(150.0f * fade)), 1.5f);
        halo(P.x, P.y, rad * 0.8f + 10.0f, col, 80);
        for (k = 0; k < 12; k++) { float a = (float)k * 0.5236f + (float)frame * 0.05f; dot(P.x + cosf(a) * rad * 1.15f, P.y + sinf(a) * rad * 1.15f, 2.0f, with_alpha(WHITE, 190)); }
    } break;
    default: break;
    }
}


/* ---- the playfield: tiled ground with patches, props, ambient particles, vignette ---- */
static unsigned thash(int x, int y, int s) {
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + (unsigned)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16);
}
static void draw_ground(void) {
    int cx = (int)floorf(camx), cy = (int)floorf(camy), tx0 = (int)floorf((float)(cx - SCR_W / 2) / 32.0f), ty0 = (int)floorf((float)(cy - SCR_H / 2) / 32.0f), tx, ty;
    int st = sel_stage;
    for (ty = ty0; ty <= ty0 + 9; ty++)
        for (tx = tx0; tx <= tx0 + 15; tx++) {
            unsigned h = thash(tx, ty, st), hp = thash(tx >> 2, ty >> 2, st + 90);
            int v, r = (int)(h & 15);
            if ((hp % 7u) == 0 && ((h >> 5) % 5u) != 0) v = 4;                 /* a patch of the alternate ground */
            else v = r < 9 ? 0 : (r < 11 ? 1 : (r < 13 ? 2 : 3));
            spr(SPR_TILE + st * 5 + v, (float)(tx * 32 - cx + SCR_W / 2), (float)(ty * 32 - cy + SCR_H / 2), 32, 32, WHITE, 0);
        }
}
static void draw_props(void) {
    int cx = (int)floorf(camx), cy = (int)floorf(camy), px0 = (int)floorf((float)(cx - SCR_W / 2 - 32) / 64.0f), py0 = (int)floorf((float)(cy - SCR_H / 2 - 16) / 64.0f), px, py;
    int st = sel_stage;
    for (py = py0; py <= py0 + 6; py++)
        for (px = px0; px <= px0 + 9; px++) {
            unsigned h = thash(px, py, st + 300);
            int k, f;
            float wx, wy, sx, sy;
            if ((h % 100u) >= 36u) continue;
            k = (int)((h >> 8) % 5u);
            if (k == 4 && ((h >> 12) & 1u)) k = 0;                              /* favour the first prop type a bit */
            wx = (float)(px * 64 + (int)((h >> 16) % 48u) + 8); wy = (float)(py * 64 + (int)((h >> 22) % 40u) + 30);
            sx = wx - (float)cx + SCR_W / 2; sy = wy - (float)cy + SCR_H / 2;
            f = (int)(((frame >> 5) + (h >> 4)) & 1u);
            if (sx < -40 || sx > SCR_W + 40 || sy < -10 || sy > SCR_H + 70) continue;
            spr(SPR_SHADOW, sx - 18, sy - 8, 36, 14, RGBA(0, 0, 0, 80), 0);
            spr(SPR_PROP + (st * 5 + k) * 2 + f, sx - 16, sy - 60, 32, 64, WHITE, 0);
        }
}
static void draw_motes(void) {                          /* ghost wisps / dust / embers / ash / blood sparks */
    static const struct { float vx, vy; unsigned col; } M[5] = {
        {4, -3, RGB(120, 200, 140)}, {3, 2, RGB(150, 160, 200)}, {6, -26, RGB(255, 140, 50)}, {-9, 22, RGB(200, 215, 235)}, {5, -5, RGB(200, 60, 110)}
    };
    int i, n = lod == 0 ? 22 : (lod == 1 ? 10 : 0);
    float tm = (float)frame * 0.0167f;
    for (i = 0; i < n; i++) {
        float x = fmodf((float)((i * 97) % 480) + M[sel_stage].vx * tm - camx * 0.6f, 500.0f), y = fmodf((float)((i * 53) % 272) + M[sel_stage].vy * tm - camy * 0.6f, 300.0f);
        float sz = 6.0f + (float)(i % 4) * 2.0f, a = 70.0f + 70.0f * sinf(tm * 2.0f + (float)i);
        if (x < 0) x += 500.0f;
        if (y < 0) y += 300.0f;
        spr(SPR_GLOW, x - 10 - sz / 2, y - 14 - sz / 2, sz, sz, with_alpha(M[sel_stage].col, (int)a), 0);
    }
}
static void draw_atmosphere(void) {
    static const unsigned tint[5] = {RGBA(0, 20, 10, 40), RGBA(20, 20, 70, 44), RGBA(120, 24, 0, 40), RGBA(40, 90, 170, 40), RGBA(80, 0, 90, 50)};
    static const unsigned fogc[5] = {RGB(110, 140, 120), RGB(110, 110, 150), RGB(150, 100, 80), RGB(150, 180, 210), RGB(130, 60, 130)};
    int i, nf = lod == 0 ? 7 : (lod == 1 ? 3 : 0);
    float tm = (float)frame * 0.0167f;
    for (i = 0; i < nf; i++) {                                     /* slow drifting fog banks */
        float sz = 200.0f + (float)((i * 37) % 120), x = fmodf((float)(i * 190) + tm * (6.0f + (float)i * 2.0f) - camx * 0.35f, 760.0f) - 140.0f;
        float y = fmodf((float)(i * 83) + tm * 2.5f - camy * 0.35f, 420.0f) - 80.0f;
        if (x < -140.0f) x += 760.0f;
        spr(SPR_GLOW, x - sz / 2, y - sz / 2, sz, sz * 0.7f, with_alpha(fogc[sel_stage], 34), 0);
    }
    gfx_rect(0, 0, SCR_W, SCR_H, tint[sel_stage]);
    for (i = 0; i < 1; i++) {                                      /* vignette: the world closes in */
        spr(SPR_VIG_T, 0, 0, SCR_W, 70, WHITE, 0);
        spr(SPR_VIG_B, 0, SCR_H - 70, SCR_W, 70, WHITE, 0);
        spr(SPR_VIG_L, 0, 0, 90, SCR_H, WHITE, 0);
        spr(SPR_VIG_R, SCR_W - 90, 0, 90, SCR_H, WHITE, 0);
    }
}

static const float MSZ[8] = {18, 21, 21, 18, 27, 23, 23, 27};      /* small, simple monsters (bosses stay big) */
static const unsigned ETYE[8] = {RGB(255, 60, 60), RGB(190, 255, 80), RGB(255, 70, 70), RGB(120, 230, 255), RGB(255, 150, 40), RGB(130, 255, 90), RGB(200, 220, 255), RGB(255, 50, 40)};

static void draw_enemy(int idx, const Enemy *e) {
    unsigned c = WHITE;
    int fl = (e->x > P.x) ? 1 : 0, fr = (int)(((frame >> 4) + (unsigned)idx) & 1u);
    if (e->slow > 0) c = RGB(150, 200, 255);
    if (e->burn > 0) c = RGB(255, 150, 90);
    if (e->curse > 0) c = RGB(190, 120, 240);
    if (e->boss) {
        int bi = e->type - 100;
        float bob = sinf((float)frame * 0.08f) * 2.0f;
        wspr(SPR_SHADOW, e->x, e->y + 22, 60, 22, RGBA(0, 0, 0, 120), 0);
        wspr(SPR_BOSS + bi, e->x, e->y + bob, 64, 64, c, fl);
        return;
    }
    {
        float k = e->r / ETY[e->type].r, sz;
        if (k > 1.7f) k = 1.7f;
        sz = MSZ[e->type] * k;
        wspr(SPR_SHADOW, e->x, e->y + e->r * 0.9f, e->r * 2.2f, e->r * 0.9f, RGBA(0, 0, 0, 110), 0);
        wspr(SPR_MOB + e->type * 2 + fr, e->x, e->y - e->r * 0.2f, sz, sz, c, fl);
    }
}
static void draw_enemy_glow(const Enemy *e) {           /* above the darkness: glowing eyes, boss aura, status sparks */
    if (e->boss) {
        int bi = e->type - 100;
        halo(e->x, e->y, 56.0f + 5.0f * sinf((float)frame * 0.1f), BOSSC[bi], e->t3 > 0 ? 130 : 60);
        halo(e->x - 7, e->y - 4, 9, RGB(255, 40, 40), 220);
        halo(e->x + 7, e->y - 4, 9, RGB(255, 40, 40), 220);
        if (e->flash > 0) halo(e->x, e->y, 36, WHITE, 120);
        return;
    }
    {
        float k = e->r / ETY[e->type].r, sc, ey;
        if (k > 1.7f) k = 1.7f;
        sc = MSZ[e->type] * k / 16.0f;
        ey = e->y - e->r * 0.2f - 2.4f * sc;
        halo(e->x - 1.3f * sc, ey, 3.6f * sc + 1.5f, ETYE[e->type], 230);
        halo(e->x + 1.3f * sc, ey, 3.6f * sc + 1.5f, ETYE[e->type], 230);
        if (e->elite) halo(e->x, e->y, 10.0f * sc + 6.0f, RGB(255, 200, 60), 90);
        if (e->flash > 0) halo(e->x, e->y, 8.0f * sc + 4.0f, WHITE, 160);
        if (e->stun > 0) wspr(SPR_SPARK, e->x + ctab[(frame >> 1) & (RN - 1)] * 6.0f, e->y - e->r - 6, 10, 10, RGB(255, 245, 110), 0);
    }
}
static void draw_player(void) {
    int moving = (frame & 0x1F) < 16, f = moving ? (int)((frame >> 3) & 1u) : 0;
    if (P.inv > 0 && (frame & 4)) return;
    wspr(SPR_SHADOW, P.x, P.y + 9, 22, 9, RGBA(0, 0, 0, 120), 0);
    wspr(SPR_CHAR + sel_char * 2 + f, P.x, P.y - 4, 32, 32, WHITE, P.fx_ < -0.2f ? 1 : 0);
    if (P.flash > 0) halo(P.x, P.y - 4, 20, RGB(255, 60, 60), 170);
}
static void draw_gem(const Gem *g) {                    /* souls glow in the dark */
    int k = g->v > 40 ? 2 : (g->v > 8 ? 1 : 0);
    float bob = sinf((float)frame * 0.1f + g->x) * 1.2f;
    unsigned gc = k == 2 ? RGB(255, 200, 100) : (k == 1 ? RGB(170, 130, 255) : RGB(130, 230, 200));
    halo(g->x, g->y + bob, 9.0f + 3.0f * (float)k, gc, 110);
    wspr(SPR_GEM + k, g->x, g->y + bob, 12 + 4 * k, 12 + 4 * k, WHITE, 0);
}

/* the magic circle under the mage: grows and gains layers as the spells grow stronger */
static void draw_magic_circle(void) {
    int i, best = -1, pw = 0, f1 = (int)((frame >> 3) & 3u), f2 = 3 - (int)((frame >> 4) & 3u);
    unsigned col;
    float R, pulse = 1.0f + 0.03f * sinf((float)frame * 0.07f), sz, cy = P.y + 8.0f;
    for (i = 0; i < NSP; i++) if (P.sp[i]) { pw += Cs[i].tier + 1; if (best < 0 || P.sp[i] > P.sp[best]) best = i; }
    if (pw < 1) pw = 1;
    col = best >= 0 ? mixcol(Cs[best].col, RGB(255, 235, 210), 0.3f) : RGB(220, 200, 255);
    R = 44.0f + fminf2((float)pw, 40.0f) * 1.5f;
    sz = 96.0f * R / 45.0f * pulse;
    halo(P.x, cy, R * 1.1f, col, 55);
    wspr(SPR_CIRCLE + f1, P.x, cy, sz, sz * 0.6f, with_alpha(col, 190), 0);
    if (pw >= 6) wspr(SPR_CIRCLE + f2, P.x, cy, sz * 0.62f, sz * 0.62f * 0.6f, with_alpha(mixcol(col, WHITE, 0.45f), 170), 0);
    if (pw >= 14) wspr(SPR_CIRCLE + ((f1 + 2) & 3), P.x, cy, sz * 1.25f, sz * 1.25f * 0.6f, with_alpha(col, 90), 0);
    if (lod < 2) for (i = 0; i < 8; i++) {
        float a = (float)frame * 0.02f + (float)i * 0.7854f;
        wspr(SPR_SPARK, P.x + cosf(a) * R * 0.98f, cy + sinf(a) * R * 0.6f, 9, 9, with_alpha(WHITE, 200), 0);
    }
}
/* divine rays: long beams of light radiating from the mage */
static void draw_rays(void) {
    const SpellCalc *c = &Cs[SP_RAYS];
    int i, j, t = c->tier, stepn;
    float len = fminf2(190.0f * S.area * c->areaM * c->size, 270.0f), w = (5.0f + (float)t) * c->size;
    for (i = 0; i < c->n; i++) {
        float a = P.orbang * 0.45f + 6.2832f * (float)i / (float)c->n, ux = cosf(a), uy = sinf(a), stp = (6.0f + w * 0.5f) * (float)(1 + lod);
        stepn = (int)(len / stp);
        for (j = 1; j <= stepn; j++) {
            float d = stp * (float)j, fade = 1.0f - 0.55f * d / len, px = P.x + ux * d, py = P.y + uy * d;
            halo(px, py, w * 1.7f, c->col, (int)(120.0f * fade));
            dot(px, py, w * 0.42f * fade + 0.8f, with_alpha(WHITE, (int)(230.0f * fade)));
        }
        wspr(SPR_SPARK, P.x + ux * len, P.y + uy * len, 18 + 2 * t, 18 + 2 * t, with_alpha(c->col, 230), 0);
    }
}
/* the lantern the mage carries */
static void draw_lantern(void) {
    float bob = sinf((float)frame * 0.09f) * 2.5f, fl = 1.0f + 0.08f * sinf((float)frame * 0.37f) + 0.05f * sinf((float)frame * 0.83f);
    float lx = P.x + 15.0f, ly = P.y - 15.0f + bob;
    if (safe_mode) return;
    halo(lx, ly, 30.0f * fl, RGB(255, 190, 90), 170);
    halo(lx, ly, 12.0f, RGB(255, 240, 190), 200);
    wspr(SPR_LANTERN + ((frame >> 4) & 1), lx, ly, 22, 22, WHITE, 0);
}
/* darkness with a soft pool of lantern light that follows the mage */
static void draw_darkness(void) {
    float R = 350.0f + 6.0f * sinf((float)frame * 0.09f) + 3.0f * sinf((float)frame * 0.23f);
    float cx = (float)SCR_W / 2 + (P.x - camx), cy = (float)SCR_H / 2 + (P.y - camy);
    gfx_rect(0, 0, SCR_W, SCR_H, RGBA(0, 0, 0, 78));                          /* the whole world is dim */
    spr(SPR_GLOW, cx - 230.0f, cy - 160.0f, 460.0f, 320.0f, RGBA(255, 190, 110, 26), 0);   /* warm light on the ground */
    spr(SPR_LAMP, cx - R, cy - R, R * 2.0f, R * 2.0f, RGBA(0, 0, 0, 236), 0);   /* clear near the mage, black far away */
}

static void draw_world(void) {
    int i;
    camx = P.x + sinf((float)frame * 1.9f) * shake * 0.5f;
    camy = P.y + cosf((float)frame * 2.3f) * shake * 0.5f;
    wcount = 0;
    if (safe_mode) lod = 2;
    deco_left = lod == 0 ? 700 : (lod == 1 ? 160 : 0);
    if (safe_mode) { gfx_rect(0, 0, SCR_W, SCR_H, STG[sel_stage].bg); }
    else { draw_ground(); draw_props(); }
    for (i = 0; i < MAX_E; i++) if (E[i].alive && E[i].y <= P.y) draw_enemy(i, &E[i]);
    draw_player();
    for (i = 0; i < MAX_E; i++) if (E[i].alive && E[i].y > P.y) draw_enemy(i, &E[i]);
    if (!safe_mode) { draw_atmosphere(); draw_darkness(); }
    /* ---- everything below glows on top of the darkness ---- */
    draw_magic_circle();
    for (i = 0; i < MAX_FX; i++) if (FX[i].alive) draw_ground_fx(&FX[i]);
    if (P.sp[SP_AURA]) draw_aura();
    for (i = 0; i < MAX_G; i++) if (GM[i].alive) draw_gem(&GM[i]);
    for (i = 0; i < MAX_E; i++) if (E[i].alive) draw_enemy_glow(&E[i]);
    for (i = 0; i < MAX_B; i++)
        if (BL[i].alive) { halo(BL[i].x, BL[i].y, 9, RGB(255, 60, 120), 200); dot(BL[i].x, BL[i].y, 3.0f, RGB(255, 160, 200)); }
    if (P.sp[SP_RAYS]) draw_rays();
    if (P.sp[SP_ORBS]) draw_orbiters(SP_ORBS);
    if (P.sp[SP_SPIRITS]) draw_orbiters(SP_SPIRITS);
    if (P.sp[SP_SCYTHES]) draw_orbiters(SP_SCYTHES);
    if (P.sp[SP_ASTRAL]) draw_orbiters(SP_ASTRAL);
    if (P.sp[SP_SWORDS]) draw_orbiters(SP_SWORDS);
    if (P.sp[SP_FAMILIAR]) {
        const SpellCalc *c = &Cs[SP_FAMILIAR];
        for (i = 0; i < c->n; i++) {
            float fx0, fy0;
            fam_pos(i, c->n, &fx0, &fy0);
            halo(fx0, fy0, 14, c->col, 110);
            wspr(SPR_IMP + ((frame >> 3) & 1), fx0, fy0, 28, 28, WHITE, 0);
        }
    }
    for (i = 0; i < MAX_P; i++) if (PJ[i].alive) draw_proj(&PJ[i]);
    for (i = 0; i < MAX_FX; i++) {
        const Fx *f = &FX[i];
        if (!f->alive || f->t < 0) continue;
        draw_top_fx(f);
    }
    draw_lantern();
    if (!safe_mode) draw_motes();
    lod = wcount > 1800 ? 2 : (wcount > 1200 ? 1 : 0);
}

static void draw_hud(void) {
    char b[48], a[24];
    int i, x, ry;
    draw_bar(6, 6, 110, 9, P.hp / P.maxhp, RGB(176,26,38), RGB(34,6,10));
    fmtnum(P.hp, a, sizeof a); fmtnum(P.maxhp, b, sizeof b);
    { char t[72]; snprintf(t, sizeof t, "%s/%s", a, b); text_s(10, 7, t, 1, RGB(255,255,255)); }
    snprintf(b, sizeof b, "LV %d", P.lvl); text_s(6, 19, b, 2, RGB(255,255,255));
    fmttime(stage_off + P.t, a, sizeof a); text_s(SCR_W - 6 - text_w(a, 2), 6, a, 2, RGB(255,255,255));
    snprintf(b, sizeof b, "KILLS %d", P.kills); text_s(SCR_W - 6 - text_w(b, 1), 24, b, 1, RGB(220,220,220));
    draw_bar(0, SCR_H - 5, SCR_W, 5, P.xp / P.xpneed, RGB(150,110,230), RGB(18,10,30));
    if (boss_alive >= 0) {
        Enemy *e = &E[boss_alive];
        draw_bar(SCR_W / 2 - 100, 6, 200, 8, e->hp / e->maxhp, RGB(190,50,200), RGB(30,10,40));
        text_c(SCR_W / 2, 16, BOSSN[e->type - 100], 1, RGB(255,255,255));
    }
    x = 6; ry = SCR_H - 24;                                   /* spell strip: icon + level, wraps upwards */
    for (i = 0; i < NSP; i++) {
        int wdt;
        if (!P.sp[i]) continue;
        snprintf(b, sizeof b, "%d%s", P.sp[i], Cs[i].raw > SP[i].cap ? "+" : "");
        wdt = 18 + text_w(b, 1) + 5;
        if (x + wdt > SCR_W - 6) { x = 6; ry -= 19; }
        spr(SPR_ICON + i, (float)x, (float)ry, 16, 16, WHITE, 0);
        { int tt; for (tt = 0; tt <= Cs[i].tier; tt++) gfx_rect(x + tt * 3, ry + 17, 2, 1, Cs[i].col); }
        text_s(x + 18, ry + 5, b, 1, RGB(255,255,255));
        x += wdt;
    }
    if (banner_t > 0) text_c(SCR_W / 2, 44, banner, 2, banner_t > 2.5f || ((int)(banner_t * 6) & 1) ? RGB(255,230,120) : RGB(255,255,255));
}

/* text + icon for a level-up card */
static void opt_info(const Opt *o, char *title, int tn, char *desc, int dn, char *tag, int gn, int *icon, int *badge) {
    *badge = -1;
    switch (o->kind) {
    case OK_SPELL: {
        int s = o->a, L = P.sp[s];
        if (L) form_name(s, title, tn); else snprintf(title, tn, "%s", SP[s].name);
        snprintf(desc, dn, "%s", SP[s].desc);
        if (L) snprintf(tag, gn, "LV %d > %d%s%s", L, L + 1,
                        (raw_count(s, L + 1) + ((Cs[s].mods & B(M_MULTI)) ? 2 : 0)) > SP[s].cap && Cs[s].raw <= SP[s].cap ? "  FUSES" : "",
                        tier_for(L + 1) > tier_for(L) ? "  EVOLVES" : "");
        else snprintf(tag, gn, "NEW SPELL");
        *icon = SPR_ICON + s;
    } break;
    case OK_PASSIVE:
        snprintf(title, tn, "%s", PN[o->a]); snprintf(desc, dn, "%s", PD[o->a]);
        snprintf(tag, gn, "LV %d > %d", P.pa[o->a], P.pa[o->a] + 1);
        *icon = SPR_ICON + ICON_PASSIVE + o->a;
        break;
    case OK_NODE: {
        int s = o->a, idx = o->b;
        if (idx < 9) {
            int br = BR[s][idx / 3], m = TPL[br][idx % 3];
            snprintf(title, tn, "%s", MODN[m]); snprintf(desc, dn, "%s", MODD[m]);
            snprintf(tag, gn, "%s T%d OF %s", TPLN[br], idx % 3 + 1, SP[s].name);
            *badge = SPR_BADGE + m;
        } else {
            int b0 = HYB[idx - 9][0], b1 = HYB[idx - 9][1];
            snprintf(title, tn, "HYBRID PATH");
            snprintf(desc, dn, "BOTH T3 EFFECTS AND +25%% DAMAGE");
            snprintf(tag, gn, "%s + %s OF %s", TPLN[BR[s][b0]], TPLN[BR[s][b1]], SP[s].name);
            *badge = SPR_BADGE + TPL[BR[s][b0]][2];
        }
        *icon = SPR_ICON + s;
    } break;
    default: {
        const Combo *c = &CMB[o->a];
        snprintf(title, tn, "COMBINE: %s", SP[c->r].name);
        snprintf(desc, dn, "%s + %s", SP[c->a].name, SP[c->b].name);
        snprintf(tag, gn, "FUSES 2 SPELLS INTO 1, KEEPS UPGRADES");
        *icon = SPR_ICON + c->r;
    } break;
    }
}

static void draw_levelup(void) {
    int i;
    shade_screen(175);
    text_c(SCR_W / 2, 10, "LEVEL UP!", 3, RGB(255,230,120));
    for (i = 0; i < 3; i++) {
        int y = 44 + i * 70, sel = (i == row), icon, badge;
        char ti[64], de[96], tg[80];
        unsigned edge = opt[i].kind == OK_NODE ? (opt[i].b < 9 ? TPLC[BR[opt[i].a][opt[i].b / 3]] : RGB(255,215,110)) : (opt[i].kind == OK_COMBO ? RGB(200,80,200) : RGB(205,165,80));
        opt_info(&opt[i], ti, sizeof ti, de, sizeof de, tg, sizeof tg, &icon, &badge);
        gfx_rect(24, y, 432, 62, sel ? RGB(56,26,34) : RGB(22,14,20));
        if (sel) { gfx_rect(24, y, 432, 2, edge); gfx_rect(24, y + 60, 432, 2, edge); gfx_rect(24, y, 2, 62, edge); gfx_rect(454, y, 2, 62, edge); }
        spr(icon, 34, (float)(y + 7), 48, 48, WHITE, 0);
        if (badge >= 0) spr(badge, 66, (float)(y + 39), 24, 24, WHITE, 0);
        text(96, y + 8, ti, 2, RGB(255,255,255));
        text(96, y + 28, de, 1, RGB(210,210,230));
        text(96, y + 42, tg, 1, edge);
    }
    text_c(SCR_W / 2, 258, "UP/DOWN + X", 1, RGB(200,200,200));
}

static void draw_pause(void) {
    int i, col, rw, s = pz_spell;
    char b[96], nm[64];
    shade_screen(200);
    text(8, 4, "PAUSED", 1, RGB(170,150,150));
    if (!P.sp[s]) { text_c(SCR_W / 2, 130, "NO SPELLS YET", 2, RGB(255,255,255)); return; }
    spr(SPR_ICON + s, 10, 14, 32, 32, WHITE, 0);
    form_name(s, nm, sizeof nm);
    text(50, 16, nm, 2, Cs[s].col);
    { char d[24]; fmtnum(Cs[s].dmg, d, sizeof d);
      snprintf(b, sizeof b, "LV %d  TIER %d  DMG %s  POINTS %d%s", P.sp[s], Cs[s].tier + 1, d, node_points(s), Cs[s].raw > SP[s].cap ? "  FUSED" : "");
      text(50, 36, b, 1, RGB(230,210,150)); }
    for (col = 0; col < 3; col++) {                               /* column headers: the three branches */
        int br = BR[s][col];
        snprintf(b, sizeof b, "%c: %s", 'A' + col, TPLN[br]);
        text(14 + col * 154, 54, b, 1, TPLC[br]);
    }
    for (i = 0; i < 12; i++) {
        int x, y, w = 146, h = 36, m = -1, cur = (i == pz_cur), tk = node_taken(s, i), op = node_open(s, i), buy = node_buyable(s, i);
        unsigned edge, fill;
        char t1[32], t2[40];
        if (i < 9) { col = i / 3; rw = i % 3; m = TPL[BR[s][col]][rw]; x = 10 + col * 154; y = 64 + rw * 40; }
        else { col = i - 9; rw = 3; x = 10 + col * 154; y = 64 + 3 * 40 + 4; h = 34; }
        if (i < 9) edge = TPLC[BR[s][col]];
        else edge = RGB(255,215,110);
        fill = tk ? mixcol(RGB(14,8,14), edge, 0.35f) : (buy ? RGB(40,22,28) : (op ? RGB(26,16,22) : RGB(16,10,14)));
        gfx_rect(x, y, w, h, fill);
        gfx_rect(x, y, w, 1, tk || buy ? edge : mixcol(RGB(40,30,34), edge, 0.25f));
        gfx_rect(x, y + h - 1, w, 1, tk || buy ? edge : mixcol(RGB(40,30,34), edge, 0.25f));
        gfx_rect(x, y, 1, h, tk || buy ? edge : mixcol(RGB(40,30,34), edge, 0.25f));
        gfx_rect(x + w - 1, y, 1, h, tk || buy ? edge : mixcol(RGB(40,30,34), edge, 0.25f));
        if (i < 9) {
            snprintf(t1, sizeof t1, "%s", MODN[m]); snprintf(t2, sizeof t2, "%s", MODD[m]);
            spr(SPR_BADGE + m, (float)(x + 4), (float)(y + 10), 16, 16, tk || op ? WHITE : RGB(90,90,90), 0);
        } else {
            int b0 = HYB[i - 9][0], b1 = HYB[i - 9][1];
            snprintf(t1, sizeof t1, "HYBRID %c+%c", 'A' + b0, 'A' + b1);
            snprintf(t2, sizeof t2, "BOTH T3 +25%% DMG");
            spr(SPR_BADGE + TPL[BR[s][b0]][2], (float)(x + 4), (float)(y + 9), 16, 16, tk || op ? WHITE : RGB(90,90,90), 0);
        }
        text(x + 24, y + 7, t1, 1, tk ? RGB(255,255,255) : (op ? RGB(225,210,200) : RGB(100,90,90)));
        text(x + 24, y + 19, t2, 1, tk ? RGB(230,215,190) : (op ? RGB(170,150,150) : RGB(76,68,68)));
        if (tk) text(x + w - 12, y + 3, "*", 1, RGB(255,215,110));
        else if (buy) text(x + w - 18, y + 3, i < 9 ? "1P" : "2P", 1, RGB(120,255,150));
        if (cur) { gfx_rect(x - 2, y - 2, w + 4, 2, RGB(255,230,120)); gfx_rect(x - 2, y + h, w + 4, 2, RGB(255,230,120)); gfx_rect(x - 2, y, 2, h, RGB(255,230,120)); gfx_rect(x + w, y, 2, h, RGB(255,230,120)); }
    }
    text_c(SCR_W / 2, 262, "L/R SPELL  DPAD MOVE  X BUY NODE  START RESUME  TRIANGLE GIVE UP", 1, RGB(170,150,150));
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
    int i, y = 50, f = (int)((frame >> 4) & 1u);
    char b[120], a[24];
    gfx_rect(0, 0, SCR_W, SCR_H, RGB(10, 6, 12));
    for (i = 0; i < 40; i++) {
        int sx = (i * 97 + 13) % SCR_W, sy = (i * 53 + 7) % SCR_H;
        spr(SPR_SPARK, (float)sx - 4, (float)sy - 4, 9, 9, RGBA(190, 70, 80, 60 + (int)(60.0f * sinf((float)frame * 0.05f + (float)i))), 0);
    }
    text_c(SCR_W / 2, 6, "ARCANE ENDLESS", 4, RGB(196,48,58));
    fmttime(sv.best, a, sizeof a);
    snprintf(b, sizeof b, "BEST %s", a);
    text_c(SCR_W / 2, 34, b, 1, RGB(255,230,120));

    gfx_rect(30, y - 4, 420, 46, row == 0 ? RGB(58,24,32) : RGB(22,14,20));         /* row 0: character */
    text(40, y, "CHARACTER", 1, RGB(200,200,220));
    snprintf(b, sizeof b, "< %s >", CH[sel_char].name);
    text(140, y - 1, b, 2, char_unlocked(sel_char) ? CH[sel_char].col : RGB(120,120,120));
    text(40, y + 14, CH[sel_char].desc, 1, RGB(190,190,210));
    if (!char_unlocked(sel_char)) { snprintf(b, sizeof b, "LOCKED: SURVIVE %d MIN", CH[sel_char].unlock_min); text(40, y + 27, b, 1, RGB(255,120,120)); }
    spr(SPR_CHAR + sel_char * 2 + f, 404, (float)(y - 6), 48, 48, char_unlocked(sel_char) ? WHITE : RGB(70, 70, 80), 0);
    y += 52;

    gfx_rect(30, y - 4, 420, 46, row == 1 ? RGB(58,24,32) : RGB(22,14,20));         /* row 1: stage */
    text(40, y, "STAGE", 1, RGB(200,200,220));
    snprintf(b, sizeof b, "< %s >", STG[sel_stage].name);
    text(140, y - 1, b, 2, stage_unlocked(sel_stage) ? RGB(255,255,255) : RGB(120,120,120));
    snprintf(b, sizeof b, "START AT %d MIN WITH LV %d MAGE", STG[sel_stage].min, STG[sel_stage].lvl + 1);
    text(40, y + 14, b, 1, RGB(190,190,210));
    if (!stage_unlocked(sel_stage)) { snprintf(b, sizeof b, "LOCKED: SURVIVE %d MIN", STG[sel_stage].min); text(40, y + 27, b, 1, RGB(255,120,120)); }
    { int v; for (v = 0; v < 4; v++) spr(SPR_TILE + sel_stage * 5 + (v == 3 ? 4 : v), (float)(404 + (v & 1) * 22), (float)(y - 4 + (v >> 1) * 22), 22, 22, WHITE, 0); }
    y += 52;

    for (i = 0; i < 3; i++) {                                                          /* rows 2-4: relics */
        int r = sv.equip[i];
        gfx_rect(30, y - 3, 420, 24, row == 2 + i ? RGB(58,24,32) : RGB(22,14,20));
        snprintf(b, sizeof b, "RELIC %d", i + 1);
        text(40, y + 6, b, 1, RGB(200,200,220));
        if (r >= 0) {
            spr(SPR_ICON + ICON_RELIC + r, 100, (float)(y), 18, 18, WHITE, 0);
            snprintf(b, sizeof b, "< %s LV %d >", RELN[r], sv.rel[r]);
            text(124, y, b, 1, RGB(255,230,120));
            text(124, y + 9, RELD[r], 1, RGB(170,170,200));
        } else text(124, y + 6, "< EMPTY >", 1, RGB(150,150,170));
        y += 26;
    }
    gfx_rect(160, y, 160, 22, row == 5 ? RGB(150,36,48) : RGB(54,24,30));
    text_c(SCR_W / 2, y + 5, "START RUN", 2, RGB(255,255,255));
    text_c(SCR_W / 2, 260, "UP/DOWN ROW  LEFT/RIGHT CHANGE  X OR START BEGIN", 1, RGB(140,140,170));
}

void game_draw(void) {
    if (state == S_SETUP) { draw_setup(); return; }
    trace("d:world");
    draw_world();
    trace("d:hud");
    draw_hud();
    trace("d:done");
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
    for (i = 0; i < NSP; i++) { P.sp[i] = L; P.cdt[i] = 0.1f; P.nodes[i] = (unsigned short)(rnd() & 0xFFFu); }
    for (i = 0; i < NPA; i++) P.pa[i] = L / 2;
    P.lvl = L; recompute(); P.hp = P.maxhp;
}
void game_test_heal(void) { P.hp = P.maxhp; }
void game_test_only(unsigned long long mask) {
    int i;
    for (i = 0; i < NSP; i++) if (!(mask & (1ull << i))) P.sp[i] = 0;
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
