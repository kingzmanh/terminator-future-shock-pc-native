/* Natives particular to Terminator: Future Shock (SHOCK.EXE v1.30). */
#include "rt.h"

#define RET() (cpu.r[R_ESP] += 4)

void irq_magic(u32 n);
void irq_abort_handler(void);
int irq_in_handler(void);
void irq_call_handler(u32 h);

/* 471dc8 (wrapped): decode one VID block into the back buffer [47a148].
 * TF_VIDDUMP=1 appends the 320x200 picture after every block to viddump.raw
 * (compare with an offline decode). */
#include <stdio.h>
#include <stdlib.h>
void N_tf_vid_block(void)
{
    static int dump = -1;
    if (dump < 0) dump = getenv(ENV("VIDDUMP")) != NULL;
    u32 src = RD32(0x471ac9);
    rt_wrap_orig("N_tf_vid_block", NULL)();
    if (dump) {
        FILE *f = fopen("viddump.raw", "ab");
        if (f) {
            u32 hdr[2] = { src, RD8(src) };
            fwrite(hdr, 4, 2, f);
            fwrite(MEM + RD32(0x47a148), 1, 64000, f);
            fclose(f);
        }
    }
}

/* 41adb1: called from the timer callback (414a07) when the game's own timer
 * ISR (41ab75) is installed ([54523c] != 0).  The original drops the ISR's
 * frame (mov esp,[545232] / popad / lss esp,[54422a]) and far-jumps to the
 * previous int 8 handler kept at [544210]:[544214], which then irets to the
 * interrupted program - the rest of the callback never runs.  Here: run the
 * previous handler and abort the guest handler; call_handler restores the
 * interrupted registers. */
void N_tf_timer_chain(void)
{
    if (!RD32(0x54523c)) { RET(); return; }
    WR16(0x54523a, 0);                  /* "inside the ISR" flag, as 41adbe */
    u32 old = RD32(0x544210);
    if (old >= MAGIC_IRET && old < MAGIC_IRET + 0x100) irq_magic(old - MAGIC_IRET);
    else if (old) irq_call_handler(old);
    if (irq_in_handler()) irq_abort_handler();
    rt_log("tf: timer chain outside an interrupt (old %08x)\n", old);
    RET();
}

/* ---- mouse: Windows pointer in the menus, captured mouse look in the mission ----
 * The game's mouse module (478e00..): 478ed2 polls the driver - buttons
 * (int 33h/03) and relative motion (0Bh) added to accumulators 478d20/478d24
 * (pixels * [478d28]); cursor 478d10/478d18 clamped to 478d00..478d0c, the
 * previous one in 478d14/478d1c, this poll's move in 478d2c/478d30 (the
 * mission's look reads the move).  Every screen uses relative motion, so on
 * Windows the pointer had to be captured all the time and the window's menu
 * bar was out of reach.  Now only the mission view (its frames: hires.c
 * N_hr_begin from 431c84) captures; elsewhere the game's cursor is put where
 * the Windows pointer is, after the game's own poll. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
DWORD tf_mission_frame_ms;

int game_mouse_look(void)
{
    return tf_mission_frame_ms && GetTickCount() - tf_mission_frame_ms < 300;
}

void N_tf_mouse_poll(void)
{
    extern int mouse_x, mouse_y;
    rt_wrap_orig("N_tf_mouse_poll", NULL)();
    if (game_mouse_look() || video_w <= 0 || video_h <= 0) return;
    s32 div = (s32)RD32(0x478d28);
    if (div <= 0) div = 1;
    s32 sw = (s32)RD32(0x47952c), sh = (s32)RD32(0x479530);
    if (sw <= 0 || sh <= 0) return;
    s32 x = mouse_x * sw / video_w, y = mouse_y * sh / video_h;
    s32 x0 = (s32)RD32(0x478d00), y0 = (s32)RD32(0x478d04), x1 = (s32)RD32(0x478d08), y1 = (s32)RD32(0x478d0c);
    if (x1 > x0) { if (x < x0) x = x0; if (x > x1) x = x1; }
    if (y1 > y0) { if (y < y0) y = y0; if (y > y1) y = y1; }
    WR32(0x478d10, (u32)x); WR32(0x478d2c, (u32)(x - (s32)RD32(0x478d14))); WR32(0x478d20, (u32)(x * div));
    WR32(0x478d18, (u32)y); WR32(0x478d30, (u32)(y - (s32)RD32(0x478d1c))); WR32(0x478d24, (u32)(y * div));
}
