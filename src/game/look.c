/* Looking around: mouse and controller, the same speed left/right and up/down.
 *
 * The game's own way (478ed2 + 43ae00 / 43c5ff / 43cf00): every poll adds the
 * mouse counts to an accumulator, the cursor is accumulator / 3, and the look
 * routine turns by the cursor's move and then sets the accumulator back to
 * cursor * 3.  At today's frame rates a poll brings 1 or 2 counts, so
 *   - right / down: 1 or 2 counts are 0 cursor steps and are thrown away,
 *   - left / up:    1 or 2 counts are a whole step back (the division rounds
 *                   down), three times too much,
 *   - a fast turn:  the cursor stops at the screen edge, 40 px up/down/left/
 *                   right of where it may be, and the rest is thrown away.
 * Slow aiming was dead one way and fast the other.  On top of that the view's
 * projection (x 200, y 180 for 320x200 pixels shown 4:3, so 180 * 1.2 = 216)
 * moves the picture 8% faster up/down than left/right for the same angle.
 *
 * Here the raw counts are added up as they come, turned into engine angles
 * (2048 = a full turn) with the fraction kept for the next frame, and handed
 * to the game's own look routines as an exact cursor move - so its limits,
 * vehicles and "Reverse vertical" work as before.  The sensitivity sliders of
 * the game's Controls screen keep their meaning. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdlib.h>
#include "rt.h"
#include "pad.h"

#define CUR_X  0x478d10u     /* cursor, last poll's cursor, accumulators, counts per step */
#define OLD_X  0x478d14u
#define CUR_Y  0x478d18u
#define OLD_Y  0x478d1cu
#define ACC_X  0x478d20u
#define ACC_Y  0x478d24u
#define CNT    0x478d28u
#define MUL_X  0x43276bu     /* 16.16: angle per cursor step */
#define MUL_Y  0x43276fu
#define SENS_X 0x462889u     /* Controls screen: counts per angle step (3 = default, less = faster) */
#define SENS_Y 0x46288du
#define REVERSE 0x45b02cu    /* 1 = mouse forward looks up */
#define SLIDE_MOUSE 0x432787u  /* 2 = the "slide" key is held: the mouse walks, it does not look */

extern int opt_mouse_sens, opt_mouse_invert;
extern int settings_int(const char *sec, const char *key, int def, int lo, int hi);
int game_mouse_look(void);

static double raw_x, raw_y;        /* mouse counts not used yet */
static double rem_yaw, rem_pitch;  /* angle fractions not used yet */

/* every mouse move (src/rt/bios.c mouse_motion) */
void game_mouse_raw(int dx, int dy)
{
    if (!game_mouse_look()) { raw_x = raw_y = 0; return; }
    raw_x += dx;
    raw_y += opt_mouse_invert ? -dy : dy;
}

/* up/down angle for the same way on the screen as left/right */
static double vertical(void)
{
    static int pct = -1;
    if (pct < 0) pct = settings_int("input", "VerticalLook", 100, 25, 400);
    u32 px = RD32(0x48503c), py = RD32(0x485044);
    double k = px && py ? px / (py * 1.2) : 1.0;
    if (k < 0.5 || k > 2.0) k = 1.0;
    return k * pct / 100.0;
}

/* seconds since the last look */
static double frame_seconds(void)
{
    static LARGE_INTEGER f, last;
    LARGE_INTEGER n;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&n);
    double s = last.QuadPart ? (double)(n.QuadPart - last.QuadPart) / (double)f.QuadPart : 0;
    last = n;
    return s < 0 ? 0 : s > 0.1 ? 0.1 : s;
}

/* the mouse's turn since the last look, in engine angles; pitch + = down */
static void mouse_turn(double *yaw, double *pitch)
{
    double k = opt_mouse_sens / 400.0;     /* 100% = a quarter of the counts, as mouse_motion */
    s32 sx = (s32)RD32(SENS_X), sy = (s32)RD32(SENS_Y);
    *yaw = raw_x * k / (sx > 0 ? sx : 3);
    *pitch = raw_y * k / (sy > 0 ? sy : 3) * vertical();
    if (RD32(REVERSE) != 1) *pitch = -*pitch;
    raw_x = raw_y = 0;
}

/* the cursor move the look routine will read */
static void hand_over(int yaw, int pitch, u32 mul)
{
    s32 c = (s32)RD32(CNT);
    if (c <= 0) c = 1;
    if (RD32(REVERSE) != 1) pitch = -pitch;
    WR32(CUR_X, 160); WR32(OLD_X, (u32)(160 - yaw));   WR32(ACC_X, (u32)(160 * c));
    WR32(CUR_Y, 100); WR32(OLD_Y, (u32)(100 - pitch)); WR32(ACC_Y, (u32)(100 * c));
    WR32(MUL_X, mul); WR32(MUL_Y, mul);
}

/* the log says which of the three the player is in (once per change) */
static void look_mode(const char *m)
{
    static const char *last;
    if (last != m) { last = m; rt_log("look: %s\n", m); }
}

static void look_angles(void)
{
    double my, mp, py, pp, s = frame_seconds();
    mouse_turn(&my, &mp);
    if (RD32(SLIDE_MOUSE) == 2) my = mp = 0;
    pad_look(&py, &pp);                                 /* angles per second */
    rem_yaw += my + py * s;
    rem_pitch += mp + pp * s * vertical();
    int y = (int)lround(rem_yaw), p = (int)lround(rem_pitch);
    rem_yaw -= y; rem_pitch -= p;
    hand_over(y, p, 0x10000);
}

/* 43ae00: on foot */
void N_tf_look_foot(void) { look_mode("on foot"); look_angles(); rt_wrap_orig("N_tf_look_foot", NULL)(); }

/* 43c5ff: the car's gun; with a head-mounted display (47de08 = 1) the routine does nothing */
void N_tf_look_gun(void)
{
    look_mode("car");
    if (RD8(0x47de08) != 1) look_angles();
    rt_wrap_orig("N_tf_look_gun", NULL)();
}

/* 43cf00: the flying machine turns at a speed (43ce00 / 43ce04, /256 = angles
   per second, 512 at most) that follows a target by 1536 a second per second;
   the game's target is the cursor's move per frame (one step = 1000h, 32 =
   full).  Per frame: at today's frame rates the mouse hardly turned it any
   more.  Here the mouse sets how far it is to turn, and the target is the speed
   that gets it there without overshooting; the stick sets the speed itself. */
static double fly_speed(double left, double s)
{
    double d = fabs(left), v = sqrt(2 * 1536 * 0.6 * d);
    if (d < 0.5) return 0;
    if (v > d * 10) v = d * 10;
    if (s > 0.001 && v < 0.7 / s) v = 0.7 / s;          /* the game rounds to whole angles a frame: less than half of one is none */
    if (v > 512) v = 512;
    return left < 0 ? -v : v;
}

void N_tf_look_fly(void)
{
    static double left_y, left_p;                       /* angles the mouse still wants */
    static DWORD last;
    double my, mp, py, pp;
    look_mode("flying");
    double s = frame_seconds();
    mouse_turn(&my, &mp);
    pad_stick_look(&py, &pp);                           /* -1..1 */
    rem_yaw = rem_pitch = 0;
    if (GetTickCount() - last > 500 || py || pp) left_y = left_p = 0;
    last = GetTickCount();
    left_y += my; left_p += mp;
    left_y = left_y > 256 ? 256 : left_y < -256 ? -256 : left_y;
    left_p = left_p > 256 ? 256 : left_p < -256 ? -256 : left_p;
    double vy = fly_speed(left_y, s) / 16 + py * 32, vp = fly_speed(left_p, s) / 16 + pp * 32;   /* steps */
    hand_over((int)lround(vy * 16), (int)lround(vp * 16), 0x1000);
    s32 y0 = (s32)RD32(0x5075ac), p0 = (s32)RD32(0x5075a8);
    rt_wrap_orig("N_tf_look_fly", NULL)();
    s32 dy = (s32)RD32(0x5075ac) - y0, dp = (s32)RD32(0x5075a8) - p0;
    if (abs(dy) < 256) left_y -= dy;
    if (abs(dp) < 256) left_p -= dp;
    if (abs((s32)RD32(0x5075a8)) >= 0x100) left_p = 0;  /* its limit up / down */
}

/* 433585: walking speed from the movement keys.  43db08 forward (run 400, walk
   250, back -250), 43db00 to the right (+-310 running).  The stick presses the
   movement keys too (pad.c), so everything that asks for them works; the speed
   itself follows how far it is pushed. */
void N_tf_walk(void)
{
    static double vf, vr;
    static int on;
    static LARGE_INTEGER f, last;
    LARGE_INTEGER n;
    double x, y;
    rt_wrap_orig("N_tf_walk", NULL)();
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&n);
    double s = (double)(n.QuadPart - last.QuadPart) / (double)f.QuadPart;
    last = n;
    if (s > 0.1 || s < 0) s = 0.1;
    if (RD32(0x431140) || RD32(SLIDE_MOUSE) == 2 || !pad_move(&x, &y)) { on = 0; return; }
    if (!on) { vf = (s32)RD32(0x43db08); vr = (s32)RD32(0x43db00); on = 1; }
    double tf = y > 0 ? y * 400 : y * 250, tr = x * 310, step = 2400 * s;
    vf += tf - vf > step ? step : tf - vf < -step ? -step : tf - vf;
    vr += tr - vr > step ? step : tr - vr < -step ? -step : tr - vr;
    WR32(0x43db08, (u32)(s32)lround(vf));
    WR32(0x43db00, (u32)(s32)lround(vr));
    WR32(0x432710, RD32(0x432710) | 0x80000000u);       /* "the player does something" */
}

/* 43c1ec: driving.  The steering keys turn the front wheels (43bf9c) further
   and further, up to +-4600h; with the stick they stop where it points. */
void N_tf_car(void)
{
    double x, y;
    rt_wrap_orig("N_tf_car", NULL)();
    if (!pad_move(&x, &y)) return;
    s32 w = (s32)RD32(0x43bf9c), t = (s32)lround(x * 0x4600);
    if ((t >= 0 && w > t) || (t <= 0 && w < t)) WR32(0x43bf9c, (u32)t);
}

/* 459b00: the map.  Its loop closes it as soon as the map key is down - on a
   1995 PC the key was long up again when the map had been drawn, today a tap
   opens and closes it (or opens it twice).  The press that opened it, and the
   one that closed it, count once. */
void N_tf_map(void)
{
    u32 k = RD32(0x432a1f);
    if (k < 0x80) WR8(0x478307 + k, 0);      /* the game's "key is down" table */
    rt_wrap_orig("N_tf_map", NULL)();
    k = RD32(0x432a1f);
    if (k < 0x80) WR8(0x478307 + k, 0);
    WR8(0x478308, 0);                        /* Esc: out of the map, not into the menu */
}
