#ifndef GAME_H
#define GAME_H

#define SCR_W 480
#define SCR_H 272

enum {
    BTN_UP = 1, BTN_DOWN = 2, BTN_LEFT = 4, BTN_RIGHT = 8,
    BTN_CROSS = 16, BTN_CIRCLE = 32, BTN_SQUARE = 64, BTN_TRI = 128,
    BTN_START = 256, BTN_L = 512, BTN_R = 1024
};

typedef struct {
    unsigned buttons;
    int ax, ay;            /* analog stick, -127..127 (deadzone already applied) */
} Input;

/* ---- provided by game.c ---- */
void game_init(unsigned seed);
void game_update(const Input *in, float dt);
void game_draw(void);
int  game_wants_quit(void);

/* ---- provided by the platform layer ---- */
/* color = 0xAABBGGRR */
void gfx_rect(int x, int y, int w, int h, unsigned color);

#ifdef GAME_TEST
void game_bot(Input *in);
void game_test_start(int ch, int stage);
void game_test_maxout(int L);
void game_test_heal(void);
void game_test_only(unsigned mask);
void game_test_stats(float *t, int *lvl, int *enemies, int *state, float *hp);
#endif

#endif
