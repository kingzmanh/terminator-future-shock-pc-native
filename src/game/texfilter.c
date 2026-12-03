/* Distance texture filtering for the span renderer (the user: "what are those
 * lines" - rows of light dashes across distant ground).
 *
 * The engine samples one texel per pixel at any distance (no mipmaps): far
 * away a screen row of floor walks along ONE texture row, so a row with a few
 * light specks becomes a dotted line across the whole screen, and the next
 * row picks another texture row.  The original does it too (1x 4:3 shows the
 * same lines, stronger).
 *
 * The textured span routines (table 503b20 / 503b14: 51f760 ...) read
 *   texel = [base + row*256 + col]       base = [rec+40], row/col from u,v in
 *   8.8 fixed point, masked by [rec+4c] (wrapping inside the texture)
 * and get u, v from the record's gradients with a perspective divide every 8
 * pixels:  v(x) = hi32((x*[30] + y*[34] + [38]) * (2^45 / w)) + [1c],
 *          u(x) = hi32((x*[24] + y*[28] + [2c]) * (2^45 / w)) + [18],
 *          w(x+8) = w + 8*[5c]       (w = the span's [esi+8], y = [4f9984])
 * So the texels one pixel covers = |u(x+8)-u(x)| / 8 / 256.  When that is 1.5
 * or more, the span reads a blurred copy of its texture instead (same layout
 * and wrapping, each texel = the average colour of the 2x2 / 4x4 / 8x8 texels
 * around it, back to the nearest texel value) - software mipmapping, the
 * span routines run unchanged.  Copies are cached by (base, mask, level) and
 * checked against the texture each frame (the texture cache reuses memory).
 *
 * [game] TexFilter=1 (Video > Smooth distant textures).
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "rt.h"

extern int settings_int(const char *sec, const char *key, int def, int lo, int hi);
extern u8 vga_pal[768];

#define TF_POOL     0x38000000u     /* guest scratch for the blurred copies */
#define TF_POOL_END 0x3c000000u
#define NCACHE 1024

typedef struct { u32 base, mask, level, copy, sum, frame, used; } Ent;
static Ent cache[NCACHE];
static u32 pool_top = TF_POOL, frame_no, pal_sum;
static int enabled = -1;

int tf_texfilter_on(void) { return settings_int("game", "TexFilter", 1, 0, 1); }

/* called once per 3D frame (N_hr_begin / 1x frames: tf_options_frame) */
void tf_texfilter_frame(void)
{
    frame_no++;
    enabled = tf_texfilter_on();
    {   /* test: <ENV>TEXFILTER_FROM=ms - off until then (before/after in one run, same view) */
        static int from = -1; static DWORD t0;
        if (from < 0) { const char *e = getenv(ENV("TEXFILTER_FROM")); from = e ? atoi(e) : 0; t0 = GetTickCount(); }
        if (from && GetTickCount() - t0 < (DWORD)from) enabled = 0;
    }
    u32 s = 0;
    for (int i = 0; i < 768; i++) s = s * 31 + vga_pal[i];
    if (s != pal_sum) {            /* new palette: the copies' colour choices are stale */
        pal_sum = s;
        memset(cache, 0, sizeof cache);
        pool_top = TF_POOL;
    }
}

/* texture extent from the mask: columns = bits 8-15, rows = bits 24-31 */
static void dims(u32 mask, int *cols, int *rows)
{
    *cols = (int)((mask >> 8) & 0xff) + 1;
    *rows = (int)((mask >> 24) & 0xff) + 1;
}

static u32 tex_sum(u32 base, int cols, int rows)
{
    u32 s = 0;
    int stepr = rows > 16 ? rows / 16 : 1, stepc = cols > 16 ? cols / 16 : 1;
    for (int r = 0; r < rows; r += stepr)
        for (int c = 0; c < cols; c += stepc) s = s * 33 + RD8(base + (u32)r * 256 + (u32)c);
    return s ^ (u32)(cols << 16 | rows);
}

/* the reference shade row: full brightness, unlit (what 53397a uses) */
static u32 shade_row(void)
{
    u32 b = RD32(0x4756d4);
    if (b > 0x3f00) b = 0x3f00;
    return RD32(0x4756d8) + b;
}

static u32 make_copy(u32 base, u32 mask, int level)
{
    int cols, rows;
    dims(mask, &cols, &rows);
    u32 size = (u32)rows * 256;
    if (pool_top + size > TF_POOL_END) { memset(cache, 0, sizeof cache); pool_top = TF_POOL; }
    u32 copy = pool_top;
    pool_top += (size + 0xfff) & ~0xfffu;
    /* each texel = the MOST COMMON texel value in the box around it (wrapping
       like the texture; a box as big as the texture = its most common value).
       Not the average colour: in 256 colours the average often isn't in the
       palette and the nearest one is another hue (a grey wall went green, a
       red stripe orange); the most common value keeps the texture's own
       colours while specks and lines thinner than the box - the dashes -
       drop out. */
    int k = 1 << level;
    int kx = k < cols ? k : cols, ky = k < rows ? k : rows, hx = kx / 2, hy = ky / 2;
    static u8 src[256 * 256];
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) src[r * 256 + c] = RD8(base + (u32)r * 256 + (u32)c);
    if (kx >= cols && ky >= rows) {           /* whole texture: one value */
        u32 cnt[256] = {0};
        int bt = 0;
        for (int r = 0; r < rows; r++) for (int c = 0; c < cols; c++) cnt[src[r * 256 + c]]++;
        for (int t = 1; t < 256; t++) if (cnt[t] > cnt[bt]) bt = t;
        for (int r = 0; r < rows; r++) for (int c = 0; c < cols; c++) WR8(copy + (u32)r * 256 + (u32)c, (u8)bt);
        return copy;
    }
    u16 cnt[256];
    memset(cnt, 0, sizeof cnt);
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            u8 seen[1024]; int ns = 0, bt = src[r * 256 + c], bn = 0;
            for (int dy = -hy; dy < ky - hy; dy++)
                for (int dx = -hx; dx < kx - hx; dx++) {
                    u8 t = src[((r + dy) & (rows - 1)) * 256 + ((c + dx) & (cols - 1))];
                    if (!cnt[t]++) seen[ns++] = t;
                    if (cnt[t] > bn) { bn = cnt[t]; bt = t; }
                }
            for (int i = 0; i < ns; i++) cnt[seen[i]] = 0;
            WR8(copy + (u32)r * 256 + (u32)c, (u8)bt);
        }
    return copy;
}

static u32 blurred(u32 base, u32 mask, int level)
{
    int cols, rows;
    dims(mask, &cols, &rows);
    if (cols < 4 || rows < 4 || (cols & (cols - 1)) || (rows & (rows - 1))) return 0;
    unsigned h = ((base >> 4) ^ mask * 2654435761u ^ (u32)level * 40503u) % NCACHE;
    Ent *e = &cache[h];
    if (e->base == base && e->mask == mask && e->level == (u32)level && e->copy) {
        if (e->frame != frame_no) {          /* once a frame: is it still this texture? */
            e->frame = frame_no;
            if (tex_sum(base, cols, rows) != e->sum) { e->copy = make_copy(base, mask, level); e->sum = tex_sum(base, cols, rows); }
        }
        return e->copy;
    }
    e->base = base; e->mask = mask; e->level = (u32)level; e->frame = frame_no;
    e->copy = make_copy(base, mask, level);
    e->sum = tex_sum(base, cols, rows);
    return e->copy;
}

/* u, v (8.8: 256 a texel) at screen x, y with depth value w, as the span
   routine computes them (the constant [18]/[1c] cancels in differences).
   World routines (51f760...) divide 2000h:0 by w, the object/terrain ones
   (52fa40, 52f400 - the far ground too) 100h:0. */
static double uv_num = (double)((u64)0x2000 << 32);
static void uv_at(u32 rec, s32 x, s32 y, u32 w, double *u, double *v)
{
    double e = uv_num / w;
    double a = (double)(s32)((u32)x * RD32(rec + 0x30) + (u32)y * RD32(rec + 0x34) + RD32(rec + 0x38));
    double b = (double)(s32)((u32)x * RD32(rec + 0x24) + (u32)y * RD32(rec + 0x28) + RD32(rec + 0x2c));
    *v = a * e / 4294967296.0;
    *u = b * e / 4294967296.0;
}

/* the polygon's span on an earlier row (spans go down the screen row by row):
   the step between rows - far floor jumps many texture rows per screen row
   while along the row it barely moves; that is what made the lines */
#define NPREV 1024
static struct { u32 rec, frame, w; s32 x, y; } prev[NPREV];

/* texels per pixel of this span (eax = record, esi = span, ebx = x) */
static double span_step(u32 rec, u32 span, s32 x)
{
    u32 w = RD32(span + 8);
    if (w < 0x100) return 0;                      /* the routine itself would divide badly */
    s32 y = (s32)RD32(0x4f9984);
    s32 g = (s32)RD32(rec + 0x5c);
    u32 w8 = (u32)((s32)w + 8 * g);
    if ((s32)w8 < 0x100) w8 = w;
    double u0, v0, u8, v8;
    uv_at(rec, x, y, w, &u0, &v0);
    uv_at(rec, x + 8, y, w8, &u8, &v8);
    double sx = fmax(fabs(u8 - u0), fabs(v8 - v0)) / 8.0;
    double sy = 0;
    unsigned h = (rec >> 2) % NPREV;
    if (prev[h].rec == rec && prev[h].frame == frame_no && prev[h].y != y && abs(y - prev[h].y) <= 4) {
        u32 wp = (u32)((s32)prev[h].w + g * (x - prev[h].x));   /* that row's depth value at this x */
        if ((s32)wp >= 0x100) {
            double up, vp;
            uv_at(rec, x, prev[h].y, wp, &up, &vp);
            sy = fmax(fabs(u0 - up), fabs(v0 - vp)) / (double)abs(y - prev[h].y);
        }
    }
    prev[h].rec = rec; prev[h].frame = frame_no; prev[h].w = w; prev[h].x = x; prev[h].y = y;
    return fmax(sx, sy) / 256.0;
}

/* object records (504220) carry no mask: the texture block's header has it
   (block = [descriptor+0Ch], mask = [block]) - noted per record at setup */
#define NOBJ 2048
static struct { u32 rec, frame, mask; } objmask[NOBJ];
void N_tf_obj_setup(void)
{
    u32 rec = cpu.r[R_EAX], desc = RD32(rec + 0x40);
    if (desc > 0x1000) {
        u32 block = RD32(desc + 0xc);
        unsigned h = (rec >> 2) % NOBJ;
        objmask[h].rec = rec; objmask[h].frame = frame_no;
        objmask[h].mask = block > 0x1000 ? RD32(block) : 0;
    }
    rt_wrap_orig("N_tf_obj_setup", NULL)();
}

static void span_any(const char *name, int obj)
{
    void (*orig)(void) = rt_wrap_orig(name, NULL);
    if (enabled < 0) enabled = tf_texfilter_on();
    u32 rec = cpu.r[R_EAX], sp = cpu.r[R_ESI];
    if (!enabled || rec < 0x1000 || sp < 0x1000) { orig(); return; }
    u32 base = RD32(rec + 0x40), mask;
    if (obj) {
        unsigned h = (rec >> 2) % NOBJ;
        if (objmask[h].rec != rec || objmask[h].frame != frame_no || !objmask[h].mask) { orig(); return; }
        mask = objmask[h].mask;
        uv_num = (double)((u64)0x100 << 32);
    } else {
        mask = RD32(rec + 0x4c);
        uv_num = (double)((u64)0x2000 << 32);
    }
    double s = span_step(rec, sp, (s32)cpu.r[R_EBX]);
    int level = s < 1.0 ? 0 : s < 1.5 ? 1 : s < 3.0 ? 2 : s < 6.0 ? 3 : s < 12.0 ? 4 : s < 24.0 ? 5 : 6;
    u32 copy = level ? blurred(base, mask, level) : 0;
    if (!copy) { orig(); return; }
    WR32(rec + 0x40, copy);
    orig();
    if (RD32(rec + 0x40) == copy) WR32(rec + 0x40, base);
}

/* the textured span routines: world (503b20 / 503b14) and objects (503b38) */
void N_tf_span_51f760(void) { span_any("N_tf_span_51f760", 0); }
void N_tf_span_520740(void) { span_any("N_tf_span_520740", 0); }
void N_tf_span_51e9a0(void) { span_any("N_tf_span_51e9a0", 0); }
void N_tf_span_52fa40(void) { span_any("N_tf_span_52fa40", 1); }
void N_tf_span_52f400(void) { span_any("N_tf_span_52f400", 1); }

/* the frame's state (the option and the test switch) */
int tf_texfilter_active(void) { return enabled > 0; }
