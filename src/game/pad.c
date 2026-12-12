/* Game controllers (anything SDL knows as one: Xbox, PlayStation, Switch...).
 *
 * In the mission the left stick walks (as fast as it is pushed), the right one
 * looks (look.c), and the buttons press the key or mouse button the player's
 * own Controls screen has for that action (its table 462845), so a changed
 * setup keeps working.  In the menus, the map and the briefing the sticks move
 * the game's pointer, A clicks and B goes back.
 *
 *   mission                              menus
 *   left stick   walk / drive            pointer
 *   right stick  look / aim              pointer
 *   RT / LT      fire / throw            click
 *   A / B        jump / crouch           click / back (Esc)
 *   X            activate                Enter
 *   Y, RB / LB   next / previous weapon  RB / LB map zoom
 *   pad left/right  grenade type         arrow keys (map)
 *   pad down     look straight ahead
 *   pad up       crosshair
 *   left stick click   crouch, stays down until clicked again
 *   Back / Start map / game menu         back (Esc)
 *
 * <ENV>PAD=ms:control:value;...  plays a controller in test runs (no real one
 * is opened then): lx ly rx ry lt rt -1..1, a b x y lb rb ls rs back start up
 * down left right 0/1. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "rt.h"
#include "pad.h"

int game_mouse_look(void);
extern int settings_int(const char *sec, const char *key, int def, int lo, int hi);
extern int video_has_focus(void);
extern void input_key(u8 sc, int down);            /* irq.c: scancode + BIOS key, as a key press */
extern void mouse_button_event(int b, int down);

enum { B_A, B_B, B_X, B_Y, B_BACK, B_START, B_LS, B_RS, B_LB, B_RB, B_UP, B_DOWN, B_LEFT, B_RIGHT,
       B_LT, B_RT, B_WF, B_WB, B_WL, B_WR, NB };
static const struct { const char *name; int sdl; } btn[] = {
    {"a", SDL_CONTROLLER_BUTTON_A}, {"b", SDL_CONTROLLER_BUTTON_B}, {"x", SDL_CONTROLLER_BUTTON_X},
    {"y", SDL_CONTROLLER_BUTTON_Y}, {"back", SDL_CONTROLLER_BUTTON_BACK}, {"start", SDL_CONTROLLER_BUTTON_START},
    {"ls", SDL_CONTROLLER_BUTTON_LEFTSTICK}, {"rs", SDL_CONTROLLER_BUTTON_RIGHTSTICK},
    {"lb", SDL_CONTROLLER_BUTTON_LEFTSHOULDER}, {"rb", SDL_CONTROLLER_BUTTON_RIGHTSHOULDER},
    {"up", SDL_CONTROLLER_BUTTON_DPAD_UP}, {"down", SDL_CONTROLLER_BUTTON_DPAD_DOWN},
    {"left", SDL_CONTROLLER_BUTTON_DPAD_LEFT}, {"right", SDL_CONTROLLER_BUTTON_DPAD_RIGHT},
};
#define NBTN ((int)(sizeof btn / sizeof btn[0]))
enum { AX_LX, AX_LY, AX_RX, AX_RY, AX_LT, AX_RT, NAX };
static const char *const axis_name[NAX] = { "lx", "ly", "rx", "ry", "lt", "rt" };

typedef struct { double ax[NAX]; u8 b[NBTN]; } State;

static double mx, my, lx, ly;       /* walk and look stick after dead zone and curve */
static int mission;                 /* the buttons have their mission meaning */
static int crouch_lock;

/* ---- options ([controller] in the ini, Game > Controller in the menu) ---- */
int pad_opt_on = -1, pad_opt_speed, pad_opt_invert;    /* options.c has the menu items */
static double dead_l, dead_r;
void pad_options_load(void)
{
    pad_opt_on = settings_int("controller", "Enabled", 1, 0, 1);
    pad_opt_speed = settings_int("controller", "LookSpeed", 100, 10, 500);
    pad_opt_invert = settings_int("controller", "InvertLook", 0, 0, 1);
    dead_l = settings_int("controller", "DeadZoneMove", 16, 0, 60) / 100.0;
    dead_r = settings_int("controller", "DeadZoneLook", 12, 0, 60) / 100.0;
}

/* ---- the device ---- */
static SDL_GameController *pads[4];

static void devices(void)
{
    static u64 next;
    static int init;
    u64 now = SDL_GetTicks64();
    if (!init) {
        init = 1;
        if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) < 0) { rt_log("pad: %s\n", SDL_GetError()); next = ~0ull; return; }
    }
    if (now < next) return;
    next = now + 1000;
    for (int i = 0; i < 4; i++)
        if (pads[i] && !SDL_GameControllerGetAttached(pads[i])) { rt_log("pad: disconnected\n"); SDL_GameControllerClose(pads[i]); pads[i] = NULL; }
    int n = SDL_NumJoysticks();
    for (int j = 0; j < n; j++) {
        if (!SDL_IsGameController(j)) continue;
        SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(j);
        int have = 0, slot = -1;
        for (int i = 0; i < 4; i++) {
            if (!pads[i]) { if (slot < 0) slot = i; }
            else if (SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads[i])) == id) have = 1;
        }
        if (have || slot < 0) continue;
        pads[slot] = SDL_GameControllerOpen(j);
        if (pads[slot]) rt_log("pad: %s\n", SDL_GameControllerName(pads[slot]) ? SDL_GameControllerName(pads[slot]) : "controller");
    }
}

/* every connected controller plays: the one pushed furthest counts */
static void read_pads(State *s)
{
    static const int sdl_ax[NAX] = { SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY, SDL_CONTROLLER_AXIS_RIGHTX,
                                     SDL_CONTROLLER_AXIS_RIGHTY, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_CONTROLLER_AXIS_TRIGGERRIGHT };
    for (int i = 0; i < 4; i++) {
        if (!pads[i] || !SDL_GameControllerGetAttached(pads[i])) continue;     /* switched off: its last values count no more */
        for (int a = 0; a < NAX; a++) {
            double v = SDL_GameControllerGetAxis(pads[i], (SDL_GameControllerAxis)sdl_ax[a]) / 32767.0;
            if (v < -1) v = -1;
            if (fabs(v) > fabs(s->ax[a])) s->ax[a] = v;
        }
        for (int b = 0; b < NBTN; b++) s->b[b] |= SDL_GameControllerGetButton(pads[i], (SDL_GameControllerButton)btn[b].sdl);
    }
}

static int scripted(State *out)
{
    static State s;
    static char buf[8192];
    static char *p;
    static int init, on;
    if (!init) {
        const char *e = getenv(ENV("PAD"));
        init = 1;
        if (e) { snprintf(buf, sizeof buf, "%s", e); p = buf; on = 1; }
    }
    if (!on) return 0;
    int ms; char nm[16]; double v;
    while (p && *p && sscanf(p, "%d:%15[^:]:%lf", &ms, nm, &v) == 3 && SDL_GetTicks64() >= (u64)ms) {
        for (int a = 0; a < NAX; a++) if (!strcmp(nm, axis_name[a])) s.ax[a] = v;
        for (int b = 0; b < NBTN; b++) if (!strcmp(nm, btn[b].name)) s.b[b] = v != 0;
        rt_log("test: pad %s %g\n", nm, v);
        p = strchr(p, ';');
        if (p) p++;
    }
    *out = s;
    return 1;
}

/* round dead zone: full way from its edge to the rim, the direction stays */
static void stick(double x, double y, double dead, double power, double *ox, double *oy)
{
    double m = sqrt(x * x + y * y);
    *ox = *oy = 0;
    if (m <= dead || m <= 0) return;
    double t = (m - dead) / (0.96 - dead);
    if (t > 1) t = 1;
    t = pow(t, power);
    *ox = x / m * t; *oy = y / m * t;
}

/* ---- what the buttons press: a scancode, or 81h / 82h for the mouse buttons ---- */
static u8 key_count[256];
static int mouse_held;

static void out_key(int code, int down)
{
    if (code <= 0 || code > 0x82 || code == 0x80 || code == 0x7f) return;   /* 7Fh none, 83h.. the DOS joystick */
    if (down) { if (key_count[code]++) return; }
    else { if (!key_count[code] || --key_count[code]) return; }
    if (code == 0x81 || code == 0x82) {
        int b = code == 0x81 ? 1 : 2;
        if (down) mouse_held |= b; else mouse_held &= ~b;
        mouse_button_event(b, down);
    } else input_key((u8)code, down);
}
int pad_buttons(void) { return mouse_held; }

/* the player's key for an action (game.c write_controls has the list) */
static int action(int i) { return (int)RD32(0x462845u + (u32)i * 4); }

/* the next grenade type the player has (its keys F1..F5 = items 0Eh 0Dh 0Fh 11h 12h) */
static int grenade_key(int dir)
{
    static const u8 item[5] = { 0x0e, 0x0d, 0x0f, 0x11, 0x12 };
    int at = 0, cur = (int)RD32(0x449af6);
    for (int i = 0; i < 5; i++) if (item[i] == cur) at = i;
    for (int k = 1; k < 5; k++) {
        int i = (at + dir * k + 10) % 5;
        if (RD32(0x448f3cu + item[i] * 0x60u + 0x5c) & 1) return 0x3b + i;
    }
    return 0;
}

static int button_code(int b, int in_mission)
{
    if (in_mission) switch (b) {
        case B_A: return action(11);
        case B_B: return action(12);
        case B_X: return action(8);
        case B_Y: case B_RB: return (int)RD32(0x432a67);       /* next / previous weapon: ' and ; */
        case B_LB: return (int)RD32(0x432a6f);
        case B_RT: return action(6);
        case B_LT: return action(7);
        case B_BACK: return action(16);
        case B_START: return 0x01;
        case B_UP: return 0x43;                                /* F9 crosshair */
        case B_DOWN: case B_RS: return action(15);             /* centre view */
        case B_LEFT: return grenade_key(-1);
        case B_RIGHT: return grenade_key(1);
        case B_WF: return action(0);
        case B_WB: return action(1);
        case B_WL: return action(4);
        case B_WR: return action(5);
        default: return 0;
    }
    switch (b) {
        case B_A: case B_RT: return 0x81;
        case B_B: case B_BACK: case B_START: return 0x01;
        case B_X: return 0x1c;
        case B_RB: return 0x4e;
        case B_LB: return 0x4a;
        case B_UP: return 0x48;
        case B_DOWN: return 0x50;
        case B_LEFT: return 0x4b;
        case B_RIGHT: return 0x4d;
        default: return 0;
    }
}

static u8 held[NB], blocked[NB];
static int code_of[NB];

static void release_all(void)
{
    for (int i = 0; i < NB; i++)
        if (held[i]) { out_key(code_of[i], 0); held[i] = 0; blocked[i] = i < B_WF; }
    if (crouch_lock) { out_key(crouch_lock, 0); crouch_lock = 0; }
}

static void set_button(int b, int down)
{
    if (blocked[b]) { if (!down) blocked[b] = 0; return; }
    if (down == held[b]) return;
    held[b] = (u8)down;
    if (b == B_LS) {                /* crouch that stays */
        if (!down || !mission) return;
        if (crouch_lock) { out_key(crouch_lock, 0); crouch_lock = 0; }
        else { crouch_lock = action(12); out_key(crouch_lock, 1); }
        return;
    }
    if (down) code_of[b] = button_code(b, mission);
    out_key(code_of[b], down);
}

/* the menus' pointer: src/rt/irq.c mouse_x / mouse_y, where the Windows pointer is */
static void pointer(double x, double y, double s)
{
    static double fx, fy;
    if (video_w <= 0 || video_h <= 0 || (!x && !y)) return;
    if ((int)fx != mouse_x) fx = mouse_x + 0.5;
    if ((int)fy != mouse_y) fy = mouse_y + 0.5;
    fx += x * s * video_w * 0.75;
    fy += y * s * video_h;      /* the same way on the 4:3 picture */
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    if (fx > video_w - 1) fx = video_w - 1;
    if (fy > video_h - 1) fy = video_h - 1;
    mouse_x = (int)fx; mouse_y = (int)fy;
}

void pad_poll(void)
{
    static u64 last;
    u64 now = SDL_GetTicks64();
    double s = last && now > last ? (now - last) / 1000.0 : 0;
    last = now;
    if (s > 0.1) s = 0.1;
    if (pad_opt_on < 0) pad_options_load();

    State st;
    memset(&st, 0, sizeof st);
    if (!scripted(&st)) {
        if (getenv(ENV("HIDDEN"))) return;
        if (pad_opt_on) { devices(); if (video_has_focus()) read_pads(&st); }
    }
    int m = game_mouse_look();
    if (m != mission) { release_all(); mission = m; }

    stick(st.ax[AX_LX], st.ax[AX_LY], dead_l, 1.0, &mx, &my);
    stick(st.ax[AX_RX], st.ax[AX_RY], dead_r, 2.0, &lx, &ly);
    for (int b = 0; b < NBTN; b++) set_button(b, st.b[b]);
    set_button(B_LT, st.ax[AX_LT] > (held[B_LT] ? 0.25 : 0.4));
    set_button(B_RT, st.ax[AX_RT] > (held[B_RT] ? 0.25 : 0.4));
    /* the movement keys: on foot the speed is analog (N_tf_walk), in the car the steering (N_tf_car) */
    set_button(B_WF, mission && -my > (held[B_WF] ? 0.15 : 0.25));
    set_button(B_WB, mission && my > (held[B_WB] ? 0.15 : 0.25));
    set_button(B_WL, mission && -mx > (held[B_WL] ? 0.15 : 0.25));
    set_button(B_WR, mission && mx > (held[B_WR] ? 0.15 : 0.25));
    if (!mission) {
        double x = mx + lx, y = my + ly;
        x += 0.35 * (held[B_RIGHT] - held[B_LEFT]);
        y += 0.35 * (held[B_DOWN] - held[B_UP]);
        pointer(x > 1 ? 1 : x < -1 ? -1 : x, y > 1 ? 1 : y < -1 ? -1 : y, s);
    }
}

void pad_stick_look(double *x, double *y)
{
    *x = mission ? lx : 0;
    *y = mission ? (pad_opt_invert ? -ly : ly) : 0;
}

void pad_look(double *yaw, double *pitch)
{
    /* full tilt at 100%: 200 degrees a second, 2048 angles a turn */
    double k = 200.0 * 2048 / 360 * pad_opt_speed / 100.0, x, y;
    pad_stick_look(&x, &y);
    *yaw = x * k; *pitch = y * k;
}

int pad_move(double *x, double *y)
{
    if (!mission || (!mx && !my)) return 0;
    *x = mx; *y = -my;
    return 1;
}
