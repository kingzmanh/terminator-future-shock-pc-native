/* Real higher internal resolution for Terminator: Future Shock's 3D.
 *
 * The engine draws through one screen block: buffer base 47a148, pitch
 * 47952c, height 479530, clip rectangle 479538/47953c/479540/479544 and the
 * row-offset table 479548 (768 entries, rebuilt from the pitch by 47a524).
 * The span renderer keeps its per-row span heads at 48e0a0 (479530 rows).
 *
 * The mission loop (431aa5) per frame: span buffer init 503fb8 (called from
 * 431c84), world + objects, span render (504358 loop), then 478244 and the HUD.
 * So the 3D part is rendered once at N x: at 503fb8 the block is switched to
 * an N x buffer in guest scratch memory (seeded with the frame as it is,
 * upscaled), at 478244 it is switched back and the N x picture is merged into
 * the game's 320x200 frame (a pixel the pass touched gets its N x block's
 * centre sample).  The presenter shows the N x pixels wherever the presented
 * frame still has the merged pixel, so the HUD drawn later wins.
 *
 * <ENV>HRSHOT=ms dumps the N x layer next to the 1x frame (testing). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "rt.h"

#define HR_COL   0x30000000u     /* guest scratch: N x colour buffer */
#define G_BASE   0x47a148u
#define G_PITCH  0x47952cu
#define G_H      0x479530u
#define G_X0     0x479538u
#define G_Y0     0x47953cu
#define G_X1     0x479540u
#define G_Y1     0x479544u
#define HR_ROW   0x31000000u     /* guest scratch: row-offset table during the pass (tools/subst_shock.txt) */
#define HR_SPAN  0x32000000u     /* guest scratch: span heads + span pool during the pass */
#define ROWTAB_N 4096            /* entries of the scratch row table */

u32 rt_hr_n = 1, rt_hr_k = 0, rt_hr_rowtab = 0, rt_hr_span = 0;   /* recomp.py substitutions */
/* at most 3x: the texture span drawers are unrolled for 1024 pixels (patched-RET
   loops, 16 bytes per pixel) - a 4x row is 1280 wide and its long spans break */
#define MAX_N 3
#define SW 320
#define SH 200

static int active, n_cur;
static u32 s_base, s_pitch, s_h, s_x0, s_y0, s_x1, s_y1;
static u8 lo_begin[SW * SH], touched[SW * SH], lo_end[SW * SH];
static u8 *hr_pix, *hr_mask;
static int hr_n;
static DWORD frame_time;
static int last_n = 1;            /* scale of the last mission frame (its span list is at HR_SPAN when > 1) */

static int want_scale(void)
{
    extern int opt_scale;
    int n = opt_scale < 1 ? 1 : opt_scale > MAX_N ? MAX_N : opt_scale;
    while (n > 1 && SH * n > ROWTAB_N) n--;
    return n;
}

int hires3d_scales(void) { return (1 << 1) | (1 << 2) | (1 << 3); }
void hires3d_base(int *w, int *h) { *w = SW; *h = SH; }
void hires3d_reset(void) { active = 0; frame_time = 0; }

static void call_guest(u32 addr)
{
    CPU save = cpu;
    rt_call_guest(addr);
    memcpy(cpu.r, save.r, sizeof save.r);
}

/* the engine's own view setup, so every derived value and code patch follows:
   503d70 (eax, edx = half width/height, ebx, ecx = centre) -> 48502c..485038
   503d14 (eax, edx = projection scale x/y)                -> 48503c / 485044 */
static void call4(u32 addr, u32 a, u32 d, u32 b, u32 c)
{
    CPU save = cpu;
    cpu.r[R_EAX] = a; cpu.r[R_EDX] = d; cpu.r[R_EBX] = b; cpu.r[R_ECX] = c;
    rt_call_guest(addr);
    memcpy(cpu.r, save.r, sizeof save.r);
}
static u32 v_hw, v_hh, v_cx, v_cy, v_sx, v_sy;

static void view_set(int n)
{
    /* the derived values (503e30...) divide scale by half size: with only one
       of them scaled the divides overflow at 4x - so all raw fields first,
       then both setups */
    u32 hw = v_hw * n, hh = v_hh * n, sx = v_sx * n, sy = v_sy * n;
    u32 cx = n == 1 ? v_cx : v_cx * n + (n - 1) / 2, cy = n == 1 ? v_cy : v_cy * n + (n - 1) / 2;
    WR32(0x48502c, hw); WR32(0x485030, hh); WR32(0x485034, cx); WR32(0x485038, cy);
    WR32(0x48503c, sx); WR32(0x485044, sy);
    call4(0x503d14, sx, sy, 0, 0);
    call4(0x503d70, hw, hh, cx, cy);
}

/* 503fb8: span buffer init - start of the mission view's 3D */
void N_hr_begin(void)
{
    void (*orig)(void) = rt_wrap_orig("N_hr_begin", NULL);
    int n = want_scale();
    u32 ra = RD32(cpu.r[R_ESP]);
    u32 base = RD32(G_BASE), pitch = RD32(G_PITCH), h = RD32(G_H);
    if (active || n < 2 || ra != 0x431c84 || pitch != SW || h != SH || base < 0x100000) {
        if (ra == 0x431c84 && !active) last_n = 1;
        orig();
        return;
    }
    last_n = n;
    s_base = base; s_pitch = pitch; s_h = h;
    s_x0 = RD32(G_X0); s_y0 = RD32(G_Y0); s_x1 = RD32(G_X1); s_y1 = RD32(G_Y1);
    n_cur = n;
    int W = SW * n;
    memcpy(lo_begin, MEM + base, SW * SH);
    for (int y = 0; y < SH; y++) {
        const u8 *s = MEM + base + (u32)y * SW;
        for (int yy = 0; yy < n; yy++) {
            u8 *d = MEM + HR_COL + (u32)((y * n + yy) * W);
            for (int x = 0; x < SW; x++) memset(d + x * n, s[x], n);
        }
    }
    rt_hr_n = (u32)n; rt_hr_rowtab = HR_ROW; rt_hr_span = HR_SPAN;
    WR32(G_BASE, HR_COL); WR32(G_PITCH, (u32)W); WR32(G_H, (u32)(SH * n));
    WR32(G_X0, s_x0 * n); WR32(G_Y0, s_y0 * n); WR32(G_X1, s_x1 * n); WR32(G_Y1, s_y1 * n);
    call_guest(0x47a524);                     /* row table from the new pitch */
    v_hw = RD32(0x48502c); v_hh = RD32(0x485030); v_cx = RD32(0x485034); v_cy = RD32(0x485038);
    v_sx = RD32(0x48503c); v_sy = RD32(0x485044);
    view_set(n);
    {
        static int ln;
        if (ln != n) { ln = n; rt_log("hires: 3D clip %u,%u-%u,%u at %dx\n", s_x0, s_y0, s_x1, s_y1, n); }
    }
    active = 1;
    orig();
}

static void hr_finish(void)
{
    if (!active) return;
    active = 0;
    int n = n_cur, W = SW * n;
    WR32(G_BASE, s_base); WR32(G_PITCH, s_pitch); WR32(G_H, s_h);
    WR32(G_X0, s_x0); WR32(G_Y0, s_y0); WR32(G_X1, s_x1); WR32(G_Y1, s_y1);
    rt_hr_n = 1; rt_hr_rowtab = 0; rt_hr_span = 0;
    view_set(1);
    if (hr_n != n) {
        hr_n = n;
        free(hr_pix); free(hr_mask);
        hr_pix = calloc((size_t)W * SH * n, 1);
        hr_mask = calloc((size_t)W * SH * n, 1);
    }
    u8 *lo = MEM + s_base;
    for (int y = 0; y < SH; y++) {
        for (int x = 0; x < SW; x++) {
            u8 c0 = lo_begin[y * SW + x];
            int t = 0;
            for (int yy = 0; yy < n && !t; yy++) {
                const u8 *b = MEM + HR_COL + (u32)((y * n + yy) * W + x * n);
                for (int xx = 0; xx < n; xx++) if (b[xx] != c0) { t = 1; break; }
            }
            touched[y * SW + x] = (u8)t;
            if (t) lo[y * SW + x] = RD8(HR_COL + (u32)((y * n + n / 2) * W + x * n + n / 2));
            lo_end[y * SW + x] = lo[y * SW + x];
        }
    }
    memcpy(hr_pix, MEM + HR_COL, (size_t)W * SH * n);
    frame_time = GetTickCount();
}

/* 4125e6 put pixel (eax = x, edx = y, bl = colour; particles from 43e7b6):
   an N x N block during the pass, so sparks keep their size */
void N_hr_pixel(void)
{
    if (!active || n_cur < 2) { rt_wrap_orig("N_hr_pixel", NULL)(); return; }
    s32 x = (s32)cpu.r[R_EAX], y = (s32)cpu.r[R_EDX];
    int n = n_cur;
    x -= x % n; y -= y % n;
    for (int yy = 0; yy < n; yy++)
        for (int xx = 0; xx < n; xx++) {
            s32 X = x + xx, Y = y + yy;
            if (X < (s32)RD32(G_X0) || X >= (s32)RD32(G_X1) || Y < (s32)RD32(G_Y0) || Y >= (s32)RD32(G_Y1)) continue;
            WR8(HR_COL + (u32)(Y * SW * n + X), (u8)cpu.r[R_EBX]);
        }
    cpu.r[R_ESP] += 4;
}

/* 50409c pick (eax = x, edx = y: what is drawn there - the span list).  The
   game asks between frames too (433ba5: use / fire at the crosshair); after an
   N x frame the list is the N x one at HR_SPAN, so ask it at the N x point. */
void N_hr_pick(void)
{
    void (*orig)(void) = rt_wrap_orig("N_hr_pick", NULL);
    int n = last_n;
    if (active || n < 2) { orig(); return; }
    u32 x0 = RD32(G_X0), y0 = RD32(G_Y0), x1 = RD32(G_X1), y1 = RD32(G_Y1);
    WR32(G_X0, x0 * n); WR32(G_Y0, y0 * n); WR32(G_X1, x1 * n); WR32(G_Y1, y1 * n);
    u32 px = cpu.r[R_EAX], py = cpu.r[R_EDX];
    cpu.r[R_EAX] = cpu.r[R_EAX] * n + (n - 1) / 2;
    cpu.r[R_EDX] = cpu.r[R_EDX] * n + (n - 1) / 2;
    rt_hr_span = HR_SPAN;
    orig();
    rt_hr_span = 0;
    if (RD32(0x4f9d88) == px * n + (n - 1) / 2) { WR32(0x4f9d88, px); WR32(0x4f9d8c, py); }   /* the pick point, as 1x */
    WR32(G_X0, x0); WR32(G_Y0, y0); WR32(G_X1, x1); WR32(G_Y1, y1);
}

/* 478244: after the span render - back to 1x, merge */
void N_hr_end(void)
{
    hr_finish();
    rt_wrap_orig("N_hr_end", NULL)();
}

/* 47a5a0: screen update - never leave the block switched (safety) */
void N_hr_flush(void)
{
    { extern void tf_options_frame(void); tf_options_frame(); }
    if (active) { rt_log("hires: pass not closed before the flush\n"); hr_finish(); }
    rt_wrap_orig("N_hr_flush", NULL)();
}

int hires3d_frame(const u8 **pix, const u8 **mask, int *w, int *h)
{
    extern const u8 *hires3d_lo;
    extern int hires3d_lo_w, hires3d_lo_h;
    int n = hr_n, W = SW * n;
    if (!hr_pix || want_scale() != n || !frame_time || GetTickCount() - frame_time > 250) return 0;
    if (!hires3d_lo || hires3d_lo_w != SW || hires3d_lo_h != SH) return 0;
    memset(hr_mask, 0, (size_t)W * SH * n);
    int any = 0;
    for (int y = 0; y < SH; y++)
        for (int x = 0; x < SW; x++) {
            int i = y * SW + x;
            if (!touched[i] || hires3d_lo[i] != lo_end[i]) continue;
            any = 1;
            for (int yy = 0; yy < n; yy++) memset(hr_mask + (size_t)(y * n + yy) * W + x * n, 1, n);
        }
    if (!any) return 0;
    *pix = hr_pix; *mask = hr_mask; *w = W; *h = SH * n;
    return 1;
}

/* <ENV>HRSHOT=ms: N x composite next to the 1x frame -> shots/hr_NNNN.bmp */
void hires_test_shot(void)
{
    static int ms = -1; static DWORD next; static unsigned k;
    if (ms < 0) { const char *e = getenv(ENV("HRSHOT")); ms = e ? atoi(e) : 0; }
    if (ms <= 0 || GetTickCount() < next) return;
    const u8 *pix, *mask; int w, h;
    if (!hires3d_frame(&pix, &mask, &w, &h)) return;
    extern const u8 *hires3d_lo;
    extern u8 vga_pal[768];
    next = GetTickCount() + ms;
    int n = w / SW, ow = w * 2;
    char fn[64];
    CreateDirectoryA("shots", NULL);
    snprintf(fn, sizeof fn, "shots/hr_%04u.bmp", k++);
    FILE *f = fopen(fn, "wb");
    if (!f) return;
    int rs = (ow * 3 + 3) & ~3;
    u8 hd[54] = {'B', 'M'};
    *(u32 *)(hd + 2) = 54 + rs * h; *(u32 *)(hd + 10) = 54; *(u32 *)(hd + 14) = 40;
    *(s32 *)(hd + 18) = ow; *(s32 *)(hd + 22) = h; *(u16 *)(hd + 26) = 1; *(u16 *)(hd + 28) = 24;
    fwrite(hd, 1, 54, f);
    u8 *row = calloc(rs, 1);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < ow; x++) {
            int X = x % w;
            u8 c = (x < w && mask[(size_t)y * w + X]) ? pix[(size_t)y * w + X] : hires3d_lo[(y / n) * SW + X / n];
            row[x * 3] = vga_pal[c * 3 + 2] << 2; row[x * 3 + 1] = vga_pal[c * 3 + 1] << 2; row[x * 3 + 2] = vga_pal[c * 3] << 2;
        }
        fwrite(row, 1, rs, f);
    }
    free(row);
    fclose(f);
}
