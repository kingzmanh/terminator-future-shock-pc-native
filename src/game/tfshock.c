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
