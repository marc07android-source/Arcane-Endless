/* PSP platform layer for ARCANE ENDLESS (PSPSDK). Draws everything as flat coloured sprites. */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspctrl.h>
#include <psppower.h>
#include <stdint.h>
#include <stddef.h>
#include "game.h"

PSP_MODULE_INFO("ARCANE ENDLESS", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(1024);

#define BUF_W   512
#define FRAME_SIZE (BUF_W * SCR_H * 4)

typedef struct { uint32_t color; int16_t x, y, z, pad; } Vtx;   /* 12 bytes: colour, 3 shorts, pad */

static unsigned int __attribute__((aligned(16))) list[262144];   /* 1 MB display list */
static int frame_rects = 0;
#define MAX_RECTS 6000                                            /* hard safety cap per frame */
#define BATCH 1024
static Vtx *batch = 0;
static int batch_n = 0;
static int running = 1;

/* ---------- exit callback so the HOME button works ---------- */
static int exit_cb(int a1, int a2, void *arg) { (void)a1; (void)a2; (void)arg; running = 0; return 0; }
static int cb_thread(SceSize args, void *argp) {
    int id = sceKernelCreateCallback("exit", exit_cb, NULL);
    (void)args; (void)argp;
    sceKernelRegisterExitCallback(id);
    sceKernelSleepThreadCB();
    return 0;
}
static void setup_callbacks(void) {
    int t = sceKernelCreateThread("cb", cb_thread, 0x11, 0xFA0, 0, 0);
    if (t >= 0) sceKernelStartThread(t, 0, 0);
}

/* ---------- batched rectangles ---------- */
static void flush(void) {
    if (batch_n) {
        sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, batch_n * 2, 0, batch);
        batch_n = 0;
    }
    batch = 0;
}
void gfx_rect(int x, int y, int w, int h, unsigned color) {
    Vtx *v;
    if (frame_rects >= MAX_RECTS) return;
    frame_rects++;
    if (w <= 0 || h <= 0 || x >= SCR_W || y >= SCR_H || x + w <= 0 || y + h <= 0) return;
    if (!batch || batch_n >= BATCH) {
        flush();
        batch = (Vtx *)sceGuGetMemory(BATCH * 2 * sizeof(Vtx));
    }
    v = &batch[batch_n * 2];
    v[0].color = color; v[0].x = (int16_t)x;       v[0].y = (int16_t)y;       v[0].z = 0; v[0].pad = 0;
    v[1].color = color; v[1].x = (int16_t)(x + w); v[1].y = (int16_t)(y + h); v[1].z = 0; v[1].pad = 0;
    batch_n++;
}

static void gu_setup(void) {
    void *fb0 = (void *)0, *fb1 = (void *)FRAME_SIZE, *zb = (void *)(FRAME_SIZE * 2);
    sceGuInit();
    sceGuStart(GU_DIRECT, list);
    sceGuDrawBuffer(GU_PSM_8888, fb0, BUF_W);
    sceGuDispBuffer(SCR_W, SCR_H, fb1, BUF_W);
    sceGuDepthBuffer(zb, BUF_W);
    sceGuOffset(2048 - (SCR_W / 2), 2048 - (SCR_H / 2));
    sceGuViewport(2048, 2048, SCR_W, SCR_H);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDisable(GU_CULL_FACE);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuShadeModel(GU_FLAT);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

int main(void) {
    SceCtrlData pad;
    u64 last, now;
    setup_callbacks();
    scePowerSetClockFrequency(333, 333, 166);        /* run the CPU at full speed */
    gu_setup();
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    last = sceKernelGetSystemTimeWide();
    game_init((unsigned)last);

    while (running && !game_wants_quit()) {
        Input in;
        float dt;
        sceCtrlPeekBufferPositive(&pad, 1);
        in.buttons = 0;
        if (pad.Buttons & PSP_CTRL_UP)       in.buttons |= BTN_UP;
        if (pad.Buttons & PSP_CTRL_DOWN)     in.buttons |= BTN_DOWN;
        if (pad.Buttons & PSP_CTRL_LEFT)     in.buttons |= BTN_LEFT;
        if (pad.Buttons & PSP_CTRL_RIGHT)    in.buttons |= BTN_RIGHT;
        if (pad.Buttons & PSP_CTRL_CROSS)    in.buttons |= BTN_CROSS;
        if (pad.Buttons & PSP_CTRL_CIRCLE)   in.buttons |= BTN_CIRCLE;
        if (pad.Buttons & PSP_CTRL_SQUARE)   in.buttons |= BTN_SQUARE;
        if (pad.Buttons & PSP_CTRL_TRIANGLE) in.buttons |= BTN_TRI;
        if (pad.Buttons & PSP_CTRL_START)    in.buttons |= BTN_START;
        if (pad.Buttons & PSP_CTRL_LTRIGGER) in.buttons |= BTN_L;
        if (pad.Buttons & PSP_CTRL_RTRIGGER) in.buttons |= BTN_R;
        in.ax = (int)pad.Lx - 128; in.ay = (int)pad.Ly - 128;
        if (in.ax > -28 && in.ax < 28) in.ax = 0;     /* analog dead zone */
        if (in.ay > -28 && in.ay < 28) in.ay = 0;

        now = sceKernelGetSystemTimeWide();
        dt = (float)(now - last) / 1000000.0f;
        last = now;
        game_update(&in, dt);                         /* game clamps dt, so slowdowns never explode */

        sceGuStart(GU_DIRECT, list);
        batch = 0; batch_n = 0; frame_rects = 0;
        game_draw();
        flush();
        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplayWaitVblankStart();                  /* 60 fps cap, saves battery */
        sceGuSwapBuffers();
    }
    sceGuTerm();
    sceKernelExitGame();
    return 0;
}
