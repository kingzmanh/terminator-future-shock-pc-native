/* Real higher internal resolution and true widescreen for Terminator: Future
 * Shock's 3D.
 *
 * The engine draws through one screen block: buffer base 47a148, pitch
 * 47952c, height 479530, clip rectangle 479538/47953c/479540/479544 and the
 * row-offset table 479548 (768 entries, rebuilt from the pitch by 47a524).
 * The span renderer keeps its per-row span heads at 48e0a0 (479530 rows).
 * The view: half size / centre 48502c..485038 (503d70), projection scale
 * 48503c / 485044 (503d14) - both setups derive the rest and patch code.
 *
 * The mission loop (431aa5) per frame: span buffer init 503fb8 (called from
 * 431c84), world + objects, span render (504358 loop), then 478244 and the HUD.
 * So the 3D part is rendered once at N x and/or wider: at 503fb8 the block is
 * switched to a W1*N x 200*N buffer in guest scratch memory (W1 = 320, or
 * wider for the wide view: more columns left and right, same focal length),
 * seeded with the frame as it is (upscaled); at 478244 it is switched back and
 * the centre 320 columns are merged into the game's 320x200 frame (a pixel the
 * pass touched gets its N x block's centre sample).
 *   4:3 - the presenter shows the N x pixels wherever the presented frame
 *         still has the merged pixel, so the HUD drawn later wins;
 *   wide - hires_wide_frame() composes the whole wide picture: the game's 1x
 *         frame (HUD, weapon, messages) in the middle, the wide 3D around it.
 *
 * Limit: the span builder keeps screen x in 11.21 fixed point (504358..:
 * sar 15h), so a pass row must stay under 1024 pixels: 4:3 up to 3x (960),
 * 16:9 (W1 = 427) at 2x.  With the wide view the scale steps down to fit.
 *
 * <ENV>HRSHOT=ms dumps the composite (testing). */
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
#define MAX_ROW  1023            /* pass row width limit (11.21 fixed-point x) */
#define MAX_N    3
#define SW 320
#define SH 200

u32 rt_hr_n = 1, rt_hr_k = 0, rt_hr_rowtab = 0, rt_hr_span = 0;   /* recomp.py substitutions */
u32 rt_hr_w = 320, rt_hr_on = 0;                                    /* the pass's width at 1x */

extern int settings_int(const char *sec, const char *key, int def, int lo, int hi);
extern double video_client_aspect(void);

static int active, n_cur, w1_cur;
static u32 s_base, s_pitch, s_h, s_x0, s_y0, s_x1, s_y1;
static u8 lo_begin[SW * SH], touched[SW * SH], lo_end[SW * SH];
static u8 *hr_pix, *hr_mask;
static size_t hr_size;
static int hr_n, hr_w1;          /* the last frame's scale and 1x width */
static u32 hr_y0, hr_y1;         /* its 3D rows (1x) */
static DWORD frame_time;
static int last_n = 1, last_w1 = SW;   /* of the last mission frame (its span list is at HR_SPAN) */
static u32 *wide_rgb;
static size_t wide_size;

static int want_scale(void)
{
    extern int opt_scale;
    if (opt_scale > MAX_N) opt_scale = MAX_N;     /* the kit's default 4 -> this engine's best, shown in the menu */
    int n = opt_scale < 1 ? 1 : opt_scale;
    while (n > 1 && SH * n > ROWTAB_N) n--;
    return n;
}

int wide_view_on(void) { return settings_int("game", "WideView", 1, 0, 1); }

/* the wide view's 1x width for the window shape (320 = off) */
static int wide_width(void)
{
    if (!wide_view_on()) return SW;
    double a = video_client_aspect();
    if (a <= 4.0 / 3.0 + 0.01) return SW;
    int w = (int)(240.0 * a + 0.5) & ~1;
    if (w > MAX_ROW) w = MAX_ROW & ~1;
    return w < SW ? SW : w;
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

/* n x, e extra 1x columns on each side (wide view: same focal length, wider) */
static void view_set(int n, int e)
{
    /* the derived values (503e30...) divide scale by half size: with only one
       of them scaled the divides overflow - so all raw fields first, then both setups */
    u32 hw = (v_hw + e) * n, hh = v_hh * n, sx = v_sx * n, sy = v_sy * n;
    u32 cx = (v_cx + e) * n + (n - 1) / 2, cy = v_cy * n + (n - 1) / 2;
    WR32(0x48502c, hw); WR32(0x485030, hh); WR32(0x485034, cx); WR32(0x485038, cy);
    WR32(0x48503c, sx); WR32(0x485044, sy);
    call4(0x503d14, sx, sy, 0, 0);
    call4(0x503d70, hw, hh, cx, cy);
    if (e) {
        /* wide: 506e96 (every frame) turns the frustum-normalised camera matrix
           back into the texture/lighting rows (+189c..) with 485070 =
           2000h<<32 / 48506c, and the texture code (533806...) then multiplies
           by 2 * half width again - the two cancel only for the 4:3 shape.  With
           the wider half width every texture gradient was off by the widening:
           stretched near walls, lit faces (muzzle flash) black.  The 4:3 value
           there (found by putting each derived value back, one group at a time). */
        u64 c43 = ((u64)sx << 14) / (u64)(v_hw * n);
        u32 v = c43 ? (u32)(((u64)0x2000 << 32) / c43) : RD32(0x485070);
        WR32(0x485070, v); WR32(0x506e9d, v);
    }
}

/* Cracks in the far ground (the user: "what are those lines").  The game
   never clears the screen: where no polygon covers a pixel, what was there
   before stays.  Far away the ground polygons leave thin rows uncovered, so
   the old picture shows through as rows of light dashes - the original does
   it at 1x too.  Before the pass the 3D rows get a colour the frame does not
   use; afterwards a pixel still of that colour with drawn pixels just above
   and below it (same column, a few rows) is a crack and takes the nearer
   one's colour; any other untouched pixel (the sky) gets back what was
   there.  [game] FillCracks=1. */
static u8 *crack_pre;
static size_t crack_size;
static int crack_on, crack_sent = -1;
static u32 crack_y0, crack_y1, crack_W;

static void crack_mark(int W, int n)
{
    crack_on = settings_int("game", "FillCracks", 1, 0, 1) && crack_sent >= 0;
    if (!crack_on) return;
    crack_y0 = s_y0 * (u32)n; crack_y1 = s_y1 * (u32)n; crack_W = (u32)W;
    size_t sz = (size_t)W * (crack_y1 - crack_y0);
    if (crack_size < sz) { free(crack_pre); crack_pre = malloc(sz); crack_size = sz; }
    if (!crack_pre) { crack_on = 0; return; }
    memcpy(crack_pre, MEM + HR_COL + crack_y0 * W, sz);
    memset(MEM + HR_COL + crack_y0 * W, crack_sent, sz);
}

static void crack_fill(int n)
{
    u32 W = crack_W, H = crack_y1 - crack_y0;
    u8 *b = MEM + HR_COL + crack_y0 * W;
    static u32 hist[256];
    memset(hist, 0, sizeof hist);
    if (crack_on) {
        u8 s = (u8)crack_sent;
        int k = 3 * n;                       /* crack height: up to 3 rows of the 1x picture */
        for (u32 y = 0; y < H; y++)
            for (u32 x = 0; x < W; x++) {
                u8 *p = b + y * W + x;
                if (*p != s) continue;
                int up = -1, dn = -1;
                for (int d = 1; d <= k && (s32)y - d >= 0; d++) if (p[-(s32)(d * W)] != s) { up = d; break; }
                if (up > 0) for (int d = 1; d <= k && y + d < H; d++) if (p[d * W] != s) { dn = d; break; }
                if (up > 0 && dn > 0) *p = up <= dn ? p[-(s32)(up * W)] : p[dn * W];
                else *p = crack_pre[y * W + x];
            }
    }
    for (u32 i = 0; i < W * H; i += 3) hist[b[i]]++;
    /* next frame's marker: a colour this frame did not use */
    int best = -1;
    for (int c = 1; c < 256; c++) if (!hist[c]) { best = c; break; }
    crack_sent = best;
}

/* 503fb8: span buffer init - start of the mission view's 3D */
void N_hr_begin(void)
{
    void (*orig)(void) = rt_wrap_orig("N_hr_begin", NULL);
    int n = want_scale();
    u32 ra = RD32(cpu.r[R_ESP]);
    if (ra == 0x431c84) { extern DWORD tf_mission_frame_ms; tf_mission_frame_ms = GetTickCount(); }
    u32 base = RD32(G_BASE), pitch = RD32(G_PITCH), h = RD32(G_H);
    u32 x0 = RD32(G_X0), x1 = RD32(G_X1);
    int w1 = (x0 == 0 && x1 == SW) ? wide_width() : SW;   /* wide only when the 3D spans the screen */
    while (w1 > SW && n > 1 && w1 * n > MAX_ROW) n--;      /* the wide view wins over the scale */
    if (w1 * n > MAX_ROW) w1 = (MAX_ROW / n) & ~1;
    if (active || (n < 2 && w1 == SW) || ra != 0x431c84 || pitch != SW || h != SH || base < 0x100000) {
        if (ra == 0x431c84 && !active) { last_n = 1; last_w1 = SW; }
        orig();
        return;
    }
    int e = (w1 - SW) / 2, W = w1 * n;
    last_n = n; last_w1 = w1;
    s_base = base; s_pitch = pitch; s_h = h;
    s_x0 = x0; s_y0 = RD32(G_Y0); s_x1 = x1; s_y1 = RD32(G_Y1);
    n_cur = n; w1_cur = w1;
    memcpy(lo_begin, MEM + base, SW * SH);
    for (int y = 0; y < SH; y++) {
        const u8 *s = MEM + base + (u32)y * SW;
        for (int yy = 0; yy < n; yy++) {
            u8 *d = MEM + HR_COL + (u32)((y * n + yy) * W);
            memset(d, s[0], (size_t)e * n);                    /* sides: the row's background */
            for (int x = 0; x < SW; x++) memset(d + (e + x) * n, s[x], n);
            memset(d + (e + SW) * n, s[SW - 1], (size_t)e * n);
        }
    }
    crack_mark(W, n);
    rt_hr_n = (u32)n; rt_hr_w = (u32)w1; rt_hr_on = 1; rt_hr_rowtab = HR_ROW; rt_hr_span = HR_SPAN;
    WR32(G_BASE, HR_COL); WR32(G_PITCH, (u32)W); WR32(G_H, (u32)(SH * n));
    WR32(G_X0, (s_x0 + (e ? 0 : 0)) * n); WR32(G_Y0, s_y0 * n);
    WR32(G_X1, e ? (u32)W : s_x1 * n); WR32(G_Y1, s_y1 * n);
    call_guest(0x47a524);                     /* row table from the new pitch */
    v_hw = RD32(0x48502c); v_hh = RD32(0x485030); v_cx = RD32(0x485034); v_cy = RD32(0x485038);
    v_sx = RD32(0x48503c); v_sy = RD32(0x485044);
    view_set(n, e);
    {
        static int ln, lw;
        if (ln != n || lw != w1) { ln = n; lw = w1; rt_log("hires: 3D clip %u,%u-%u,%u at %dx, %d wide\n", s_x0, s_y0, s_x1, s_y1, n, w1); }
    }
    active = 1;
    orig();
}

static void hr_finish(void)
{
    if (!active) return;
    active = 0;
    int n = n_cur, w1 = w1_cur, e = (w1 - SW) / 2, W = w1 * n;
    WR32(G_BASE, s_base); WR32(G_PITCH, s_pitch); WR32(G_H, s_h);
    WR32(G_X0, s_x0); WR32(G_Y0, s_y0); WR32(G_X1, s_x1); WR32(G_Y1, s_y1);
    rt_hr_n = 1; rt_hr_w = SW; rt_hr_on = 0; rt_hr_rowtab = 0; rt_hr_span = 0;
    view_set(1, 0);
    crack_W = (u32)W; crack_y0 = s_y0 * (u32)n; crack_y1 = s_y1 * (u32)n;
    crack_fill(n);
    size_t sz = (size_t)W * SH * n;
    if (hr_size < sz) {
        free(hr_pix); free(hr_mask);
        hr_pix = calloc(sz, 1); hr_mask = calloc(sz, 1);
        hr_size = sz;
    }
    hr_n = n; hr_w1 = w1; hr_y0 = s_y0; hr_y1 = s_y1;
    u8 *lo = MEM + s_base;
    for (int y = 0; y < SH; y++) {
        for (int x = 0; x < SW; x++) {
            u8 c0 = lo_begin[y * SW + x];
            int t = 0;
            for (int yy = 0; yy < n && !t; yy++) {
                const u8 *b = MEM + HR_COL + (u32)((y * n + yy) * W + (e + x) * n);
                for (int xx = 0; xx < n; xx++) if (b[xx] != c0) { t = 1; break; }
            }
            touched[y * SW + x] = (u8)t;
            if (t) lo[y * SW + x] = RD8(HR_COL + (u32)((y * n + n / 2) * W + (e + x) * n + n / 2));
            lo_end[y * SW + x] = lo[y * SW + x];
        }
    }
    memcpy(hr_pix, MEM + HR_COL, sz);
    frame_time = GetTickCount();
}

/* 4125e6 put pixel (eax = x, edx = y, bl = colour; particles from 43e7b6):
   an N x N block during the pass, so sparks keep their size */
void N_hr_pixel(void)
{
    if (!active || n_cur < 2) { rt_wrap_orig("N_hr_pixel", NULL)(); return; }
    s32 x = (s32)cpu.r[R_EAX], y = (s32)cpu.r[R_EDX];
    int n = n_cur, W = w1_cur * n;
    x -= x % n; y -= y % n;
    for (int yy = 0; yy < n; yy++)
        for (int xx = 0; xx < n; xx++) {
            s32 X = x + xx, Y = y + yy;
            if (X < (s32)RD32(G_X0) || X >= (s32)RD32(G_X1) || Y < (s32)RD32(G_Y0) || Y >= (s32)RD32(G_Y1)) continue;
            WR8(HR_COL + (u32)(Y * W + X), (u8)cpu.r[R_EBX]);
        }
    cpu.r[R_ESP] += 4;
}

/* 44d49b stars: projected with the view (N x / wide during the pass), then
   clipped against the screen rectangle 4592d0..dc, which stays 320x200 - at
   2x/3x only the stars in the top-left part passed (hidden behind what is
   there), in the wide view none in the middle.  The pass's rectangle while
   the stars are drawn; the rest of the game keeps its own. */
void N_hr_stars(void)
{
    void (*orig)(void) = rt_wrap_orig("N_hr_stars", NULL);
    if (!active) { orig(); return; }
    int n = n_cur, e = (w1_cur - SW) / 2, W = w1_cur * n;
    u32 x0 = RD32(0x4592d0), y0 = RD32(0x4592d4), x1 = RD32(0x4592d8), y1 = RD32(0x4592dc);
    WR32(0x4592d0, x0 * n); WR32(0x4592d4, y0 * n);
    WR32(0x4592d8, (e && x1 >= SW) ? (u32)W : (x1 + e) * n);
    WR32(0x4592dc, y1 * n);
    if (e && x0 > 0) WR32(0x4592d0, (x0 + e) * n);
    orig();
    WR32(0x4592d0, x0); WR32(0x4592d4, y0); WR32(0x4592d8, x1); WR32(0x4592dc, y1);
}

/* 50409c pick (eax = x, edx = y: what is drawn there - the span list).  The
   game asks between frames too (433ba5: use / fire at the crosshair); after an
   N x / wide frame the list is that frame's one at HR_SPAN, so ask it there. */
/* <ENV>PICKLOG=1: the pick's result (object, camera-space aim point x/y, depth) - compare 1x and N x */
static void pick_log(int n, int w1)
{
    static int on = -1;
    if (on < 0) on = getenv(ENV("PICKLOG")) != NULL;
    if (on) rt_log("pick %dx w%d: obj %08x aim %d,%d z %d\n", n, w1, cpu.r[R_EAX],
                   (s32)RD32(0x4f9d88), (s32)RD32(0x4f9d8c), (s32)RD32(0x4f9d90));
}

void N_hr_pick(void)
{
    void (*orig)(void) = rt_wrap_orig("N_hr_pick", NULL);
    int n = last_n, w1 = last_w1, e = (w1 - SW) / 2;
    if (active || (n < 2 && w1 == SW)) { orig(); pick_log(1, SW); return; }
    u32 x0 = RD32(G_X0), y0 = RD32(G_Y0), x1 = RD32(G_X1), y1 = RD32(G_Y1);
    WR32(G_X0, (x0 + e) * n); WR32(G_Y0, y0 * n); WR32(G_X1, (x1 + e) * n); WR32(G_Y1, y1 * n);
    u32 px = cpu.r[R_EAX], py = cpu.r[R_EDX];
    u32 qx = (px + e) * n + (n - 1) / 2;
    cpu.r[R_EAX] = qx;
    cpu.r[R_EDX] = py * n + (n - 1) / 2;
    /* a hit also turns the point into the aim point in camera space:
       4f9d88/8c = (x - centre) * z / scale (504153..504198) - with the
       N x / wide view's centre and scale, as the frame was drawn (between
       frames the 1x view is in place) */
    u32 cx = RD32(0x485034), cy = RD32(0x485038), sx = RD32(0x48503c), sy = RD32(0x485044);
    WR32(0x485034, (cx + e) * n + (n - 1) / 2); WR32(0x485038, cy * n + (n - 1) / 2);
    WR32(0x48503c, sx * n); WR32(0x485044, sy * n);
    rt_hr_span = HR_SPAN;
    orig();
    rt_hr_span = 0;
    WR32(0x485034, cx); WR32(0x485038, cy); WR32(0x48503c, sx); WR32(0x485044, sy);
    if (RD32(0x4f9d88) == qx) { WR32(0x4f9d88, px); WR32(0x4f9d8c, py); }   /* no hit: the pick point, as 1x */
    WR32(G_X0, x0); WR32(G_Y0, y0); WR32(G_X1, x1); WR32(G_Y1, y1);
    pick_log(n, w1);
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

static int recent(void) { return hr_pix && frame_time && GetTickCount() - frame_time <= 250; }

/* 4:3: the N x layer over the game's frame */
int hires3d_frame(const u8 **pix, const u8 **mask, int *w, int *h)
{
    extern const u8 *hires3d_lo;
    extern int hires3d_lo_w, hires3d_lo_h;
    int n = hr_n, W = SW * n;
    if (!recent() || hr_w1 != SW || n < 2 || want_scale() != n) return 0;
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

/* wide: the whole picture - the game's frame in the middle (N x where the 3D
   still shows), the wide 3D left and right of it, black beside the HUD rows */
int hires_wide_frame(const u32 *pal, const u32 **pix, int *w, int *h, double *aspect)
{
    extern const u8 *hires3d_lo;
    extern int hires3d_lo_w, hires3d_lo_h;
    if (!recent() || hr_w1 == SW || !wide_view_on()) return 0;
    if (!hires3d_lo || hires3d_lo_w != SW || hires3d_lo_h != SH) return 0;
    int n = hr_n, w1 = hr_w1, e = (w1 - SW) / 2, W = w1 * n, H = SH * n;
    size_t sz = (size_t)W * H;
    if (wide_size < sz) { free(wide_rgb); wide_rgb = malloc(sz * 4); wide_size = sz; }
    for (int y = 0; y < SH; y++) {
        int in3d = (u32)y >= hr_y0 && (u32)y < hr_y1;
        for (int x = 0; x < w1; x++) {
            int cx = x - e, hr = 0;
            u32 c = 0xff000000u;
            if (cx >= 0 && cx < SW) {
                int i = y * SW + cx;
                if (touched[i] && hires3d_lo[i] == lo_end[i]) hr = 1; else c = pal[hires3d_lo[i]];
            } else if (in3d) hr = 1;
            for (int yy = 0; yy < n; yy++) {
                u32 *d = wide_rgb + (size_t)(y * n + yy) * W + x * n;
                if (hr) { const u8 *s = hr_pix + (size_t)(y * n + yy) * W + x * n; for (int xx = 0; xx < n; xx++) d[xx] = pal[s[xx]]; }
                else for (int xx = 0; xx < n; xx++) d[xx] = c;
            }
        }
    }
    if (settings_int("game", "WideHud", 1, 0, 1))
        /* the HUD rows (below the 3D) stretched to the full width instead of
           black corners beside a 4:3 panel - linear across, so the panel's
           pixels stay even */
        for (int y = 0; y < SH; y++) {
            if ((u32)y >= hr_y0 && (u32)y < hr_y1) continue;
            const u8 *src = hires3d_lo + (size_t)y * SW;
            u32 *d = wide_rgb + (size_t)(y * n) * W;
            for (int x = 0; x < W; x++) {
                double fx = (x + 0.5) * SW / W - 0.5;
                int i0 = fx < 0 ? 0 : (int)fx, i1 = i0 + 1 < SW ? i0 + 1 : SW - 1;
                double f = fx - i0; if (f < 0) f = 0;
                u32 a = pal[src[i0]], b = pal[src[i1]], c = 0xff000000u;
                for (int sh = 0; sh < 24; sh += 8) {
                    double v = ((a >> sh) & 255) * (1 - f) + ((b >> sh) & 255) * f;
                    c |= (u32)(v + 0.5) << sh;
                }
                d[x] = c;
            }
            for (int yy = 1; yy < n; yy++) memcpy(d + (size_t)yy * W, d, (size_t)W * 4);
        }
    *pix = wide_rgb; *w = W; *h = H;
    *aspect = (double)w1 / 240.0;              /* 200 rows were shown 4:3: 320 x 240 square */
    return 1;
}

/* <ENV>HRSHOT=ms: the composite -> shots/hr_NNNN.bmp (testing) */
void hires_test_shot(void)
{
    static int ms = -1; static DWORD next; static unsigned k;
    if (ms < 0) { const char *e = getenv(ENV("HRSHOT")); ms = e ? atoi(e) : 0; }
    if (ms <= 0 || GetTickCount() < next || !recent()) return;
    extern const u8 *hires3d_lo;
    extern u8 vga_pal[768];
    u32 pal[256];
    for (int i = 0; i < 256; i++)
        pal[i] = 0xff000000u | (u32)(vga_pal[i * 3] << 2) << 16 | (u32)(vga_pal[i * 3 + 1] << 2) << 8 | (u32)(vga_pal[i * 3 + 2] << 2);
    const u32 *wp; int w, h; double a;
    u32 *tmp = NULL;
    if (!hires_wide_frame(pal, &wp, &w, &h, &a)) {
        const u8 *pix, *mask;
        if (!hires3d_frame(&pix, &mask, &w, &h)) return;
        int n = w / SW;
        tmp = malloc((size_t)w * h * 4);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                tmp[i] = mask[i] ? pal[pix[i]] : pal[hires3d_lo[(y / n) * SW + x / n]];
            }
        wp = tmp;
    }
    next = GetTickCount() + ms;
    char fn[64];
    CreateDirectoryA("shots", NULL);
    snprintf(fn, sizeof fn, "shots/hr_%04u.bmp", k++);
    FILE *f = fopen(fn, "wb");
    if (f) {
        int rs = (w * 3 + 3) & ~3;
        u8 hd[54] = {'B', 'M'};
        *(u32 *)(hd + 2) = 54 + rs * h; *(u32 *)(hd + 10) = 54; *(u32 *)(hd + 14) = 40;
        *(s32 *)(hd + 18) = w; *(s32 *)(hd + 22) = h; *(u16 *)(hd + 26) = 1; *(u16 *)(hd + 28) = 24;
        fwrite(hd, 1, 54, f);
        u8 *row = calloc(rs, 1);
        for (int y = h - 1; y >= 0; y--) {
            for (int x = 0; x < w; x++) { u32 c = wp[(size_t)y * w + x]; row[x * 3] = (u8)c; row[x * 3 + 1] = (u8)(c >> 8); row[x * 3 + 2] = (u8)(c >> 16); }
            fwrite(row, 1, rs, f);
        }
        free(row);
        fclose(f);
    }
    free(tmp);
}
