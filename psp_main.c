/* PSP platform layer for ARCANE ENDLESS (PSPSDK). Draws everything as flat coloured sprites. */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspctrl.h>
#include <psppower.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include "game.h"
#include "sprites.h"

PSP_MODULE_INFO("ARCANE ENDLESS", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(1024);

#define BUF_W   512
#define FRAME_SIZE (BUF_W * SCR_H * 4)

typedef struct { uint16_t u, v; uint32_t color; int16_t x, y, z, pad; } Vtx;   /* 16 bytes: uv, colour, xyz, pad */
static int use_tex = 1;

static unsigned int __attribute__((aligned(16))) list[262144];   /* 1 MB display list */
static int frame_rects = 0;
#define MAX_RECTS 6000                                            /* hard safety cap per frame */
#define BATCH 512
static Vtx *batch = 0;
static int batch_n = 0;
static int running = 1;
static char base_dir[256] = "";
static char log_path[300] = "log.txt";
static int log_count = 0;

/* Append one line to log.txt next to the EBOOT; opened/closed each time so it survives a crash. */
void dbg_log(const char *msg) {
    SceUID fd;
    if (log_count++ > 400) return;
    fd = sceIoOpen(log_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) { sceIoWrite(fd, msg, (int)strlen(msg)); sceIoWrite(fd, "\n", 1); sceIoClose(fd); }
}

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
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, batch_n * 2, 0, batch);
        batch_n = 0;
    }
    batch = 0;
}
void gfx_sprite(int x, int y, int w, int h, int u, int v, int uw, int vh, unsigned color, int flip) {
    Vtx *vt;
    if (frame_rects >= MAX_RECTS) return;
    frame_rects++;
    if (w <= 0 || h <= 0 || x >= SCR_W || y >= SCR_H || x + w <= 0 || y + h <= 0) return;
    if (!batch || batch_n >= BATCH) {
        flush();
        batch = (Vtx *)sceGuGetMemory(BATCH * 2 * sizeof(Vtx));
    }
    vt = &batch[batch_n * 2];
    vt[0].u = (uint16_t)(flip ? u + uw : u); vt[0].v = (uint16_t)v;
    vt[1].u = (uint16_t)(flip ? u : u + uw); vt[1].v = (uint16_t)(v + vh);
    vt[0].color = color; vt[0].x = (int16_t)x;       vt[0].y = (int16_t)y;       vt[0].z = 0; vt[0].pad = 0;
    vt[1].color = color; vt[1].x = (int16_t)(x + w); vt[1].y = (int16_t)(y + h); vt[1].z = 0; vt[1].pad = 0;
    batch_n++;
}
void gfx_blend(int mode) {
    flush();
    if (mode) sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_FIX, 0, 0xFFFFFFFF);          /* src*alpha + dst: additive glow */
    else sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
}
void gfx_smooth(int on) {
    flush();
    if (use_tex) sceGuTexFilter(on ? GU_LINEAR : GU_NEAREST, on ? GU_LINEAR : GU_NEAREST);
}
/* flat rectangle = a sprite sampled from the solid-white cell of the atlas (texture off in safe mode) */
void gfx_rect(int x, int y, int w, int h, unsigned color) { gfx_sprite(x, y, w, h, 8, 8, 1, 1, color, 0); }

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
    sceGuDisable(GU_CULL_FACE);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuShadeModel(GU_FLAT);
    if (use_tex) sceGuEnable(GU_TEXTURE_2D); else sceGuDisable(GU_TEXTURE_2D);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

int main(int argc, char **argv) {
    SceCtrlData pad;
    u64 last, now;
    int safe = 0;
    setup_callbacks();
    if (argc > 0 && argv && argv[0]) {                 /* folder the EBOOT lives in, for save + log files */
        char *slash;
        strncpy(base_dir, argv[0], sizeof base_dir - 1);
        slash = strrchr(base_dir, '/');
        if (slash) slash[1] = 0; else base_dir[0] = 0;
    }
    snprintf(log_path, sizeof log_path, "%slog.txt", base_dir);
    {   SceUID fd = sceIoOpen(log_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
        if (fd >= 0) sceIoClose(fd); }
    dbg_log("boot");
    dbg_log(base_dir);
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    sceCtrlPeekBufferPositive(&pad, 1);
    if (pad.Buttons & PSP_CTRL_LTRIGGER) safe = 1;     /* hold L while launching: safe mode */
    use_tex = !safe;
    scePowerSetClockFrequency(safe ? 222 : 333, safe ? 222 : 333, safe ? 111 : 166);
    gu_setup();
    dbg_log(safe ? "gu ready (SAFE MODE 222MHz)" : "gu ready (333MHz)");
    game_set_base_dir(base_dir);
    game_set_safe(safe);

    last = sceKernelGetSystemTimeWide();
    game_init((unsigned)last);
    sceKernelDcacheWritebackAll();                    /* make the freshly built atlas visible to the GPU */
    dbg_log("game_init done, entering main loop");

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

        if (game_trace_frames > 0) dbg_log("p:gu start");
        sceGuStart(GU_DIRECT, list);
        if (use_tex) {                                     /* the generated sprite atlas */
            sceGuTexMode(GU_PSM_8888, 0, 0, 0);
            sceGuTexImage(0, ATLAS_W, ATLAS_H, ATLAS_W, sprites_atlas());
            sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
            sceGuTexFilter(GU_NEAREST, GU_NEAREST);
            sceGuTexWrap(GU_CLAMP, GU_CLAMP);
        }
        batch = 0; batch_n = 0; frame_rects = 0;
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
        game_draw();
        flush();
        if (game_trace_frames > 0) dbg_log("p:gu finish");
        sceGuFinish();
        sceGuSync(0, 0);
        if (game_trace_frames > 0) dbg_log("p:gu synced");
        sceDisplayWaitVblankStart();                  /* 60 fps cap, saves battery */
        sceGuSwapBuffers();
        if (game_trace_frames > 0) dbg_log("p:frame swapped");
    }
    sceGuTerm();
    sceKernelExitGame();
    return 0;
}
