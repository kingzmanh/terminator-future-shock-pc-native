/* Game options from the 2014 "graphics patch" (TFS_ptch.exe, for SHOCK.EXE
 * v1.30), done at run time instead of editing the exe.  The tool wrote:
 *   draw distance (PVR)  file 0xAE8CC = 46c828: 2432 (original), 2944, 3456, 3968
 *   shade distance (SVR) file 0xAE8D4 = 46c830: 1232, 2000 (original), 3024, 4048
 *   damage radius (DR)   file 0x7BFE4 = immediate of "cmp ecx,1130h" at 439f3e:
 *                        4400 (original), 2000 = the AI radius ("Bound AI"),
 *                        or max(PVR, SVR) ("Bound with S(P)VR")
 *   start brightness     file 0x72C3E = high byte of "mov [4756d4],1C00h" at
 *                        430b93: 1Ch original; the tool always wrote 25h, or 3Fh
 *                        with "Brightness=MAX" (F7/F8 still change it in game)
 * The author's reason for the damage fix: DR is far larger than the 2000 units
 * at which enemies wake up, so the player could kill enemies that had not
 * reacted yet, and debris of flying enemies killed out there froze in the air.
 *
 * The two immediates are runtime expressions (tools/subst_shock.txt);
 * PVR/SVR sit in a table the engine reads (no code writes it) - set at every
 * screen update.  ini [game]: DamageRadius 0/1/2, DrawDistance 0..3,
 * ShadeDistance 0..3, StartBrightness 0/1/2.  Defaults: the damage fix on
 * (the user's call: the installer/port applies both fixes), the rest original. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "rt.h"

extern int settings_int(const char *sec, const char *key, int def, int lo, int hi);
extern void settings_set_int(const char *sec, const char *key, int v);

static const u32 pvr_v[4] = { 2432, 2944, 3456, 3968 };
static const u32 svr_v[4] = { 1232, 2000, 3024, 4048 };
static const u32 bright_v[3] = { 0x1c00, 0x2500, 0x3f00 };

u32 tf_damage_radius = 0x1130;      /* subst 439f3e */
u32 tf_start_bright = 0x1c00;       /* subst 430b93 */

static int o_dr = -1, o_pvr, o_svr, o_br;

static void load(void)
{
    o_dr = settings_int("game", "DamageRadius", 1, 0, 2);
    o_pvr = settings_int("game", "DrawDistance", 0, 0, 3);
    o_svr = settings_int("game", "ShadeDistance", 1, 0, 3);
    o_br = settings_int("game", "StartBrightness", 0, 0, 2);
}

static void compute(void)
{
    if (o_dr < 0) load();
    u32 p = pvr_v[o_pvr], s = svr_v[o_svr];
    tf_damage_radius = o_dr == 0 ? 0x1130 : o_dr == 1 ? 2000 : (p > s ? p : s);
    tf_start_bright = bright_v[o_br];
}

/* every screen update (src/game/hires.c N_hr_flush) */
void tf_options_frame(void)
{
    compute();
    WR32(0x46c828, pvr_v[o_pvr]);
    WR32(0x46c830, svr_v[o_svr]);
    {   /* far floor: beyond the detail level's distance (table 46c800 +4,
           threshold 485020 = 2^32 / distance, set by 503cfc) the span
           routines (51f760...) copy a one-row "far strip" instead of the
           texture - every far screen row the same dash pattern: the lines
           across the ground.  With the distance texture filter the real
           texture is drawn there (filtered, src/game/texfilter.c). */
        extern int tf_texfilter_on(void);
        extern void tf_texfilter_frame(void);
        tf_texfilter_frame();
        u32 lvl = RD32(0x46c83c), dist = lvl < 3 ? RD32(0x46c800 + lvl * 0x14 + 4) : 0;
        extern int tf_texfilter_active(void);
        if (tf_texfilter_active()) WR32(0x485020, 0);
        else if (dist) WR32(0x485020, (u32)(0x100000000ull / dist));
    }
}

const char *game_default_ini(void)
{
    return "\r\n[game]\r\n"
           "; Fixes and options from the 2014 graphics patch (TFS_ptch.exe), applied by the port:\r\n"
           "; DamageRadius: 0 = original (4400), 1 = the enemies' AI radius (2000, fixes kills of\r\n"
           ";   enemies that have not reacted yet and frozen debris), 2 = the draw distance\r\n"
           "DamageRadius=1\r\n"
           "; DrawDistance: 0 = original (2432), 1 = 2944, 2 = 3456, 3 = 3968\r\n"
           "DrawDistance=0\r\n"
           "; ShadeDistance (drawn at full brightness up to): 0 = 1232, 1 = original (2000), 2 = 3024, 3 = 4048\r\n"
           "ShadeDistance=1\r\n"
           "; StartBrightness: 0 = original, 1 = brighter (the patch), 2 = maximum (F7/F8 change it in game)\r\n"
           "StartBrightness=0\r\n"
           "; WideView: 1 = true widescreen (the 3D view as wide as the window; a view row is\r\n"
           "; limited to 1023 pixels, so 16:9 renders at 2x; on by default), 0 = the original 4:3 picture\r\n"
           "WideView=1\r\n"
           "; WideHud: with widescreen, 1 = the HUD panel stretched to the full width, 0 = the 4:3 panel centred\r\n"
           "WideHud=1\r\n"
           "; TexFilter: 1 = distant textures smoothed (no rows of dashes on the far ground: the game reads one\r\n"
           ";   texel a pixel at any distance and draws far floor from a one-row strip), 0 = the original look\r\n"
           "TexFilter=1\r\n"
           "; FillCracks: 1 = thin uncovered rows between far ground polygons take the colour around them\r\n"
           "FillCracks=1\r\n";
}

#define ID_DR    2000   /* +0..2 */
#define ID_PVR   2010   /* +0..3 */
#define ID_SVR   2020   /* +0..3 */
#define ID_BR    2030   /* +0..2 */
#define ID_WIDE  2040
#define ID_WHUD  2041
#define ID_TEXF  2042

/* Video menu: Widescreen > On / HUD across the full width */
void tf_options_menu_build(void *video_menu)
{
    HMENU m = (HMENU)video_menu, w = CreatePopupMenu();
    AppendMenuW(w, MF_STRING, ID_WIDE, L"&On");
    AppendMenuW(w, MF_STRING, ID_WHUD, L"&HUD across the full width");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)w, L"Wide&screen");
    AppendMenuW(m, MF_STRING, ID_TEXF, L"&Smooth distant textures");
}

/* Game menu: the 2014 graphics patch's options */
void tf_options_game_menu_build(void *game_menu)
{
    HMENU g = (HMENU)game_menu, dr = CreatePopupMenu(), pv = CreatePopupMenu(),
          sv = CreatePopupMenu(), br = CreatePopupMenu();
    AppendMenuW(dr, MF_STRING, ID_DR + 0, L"Original  (4400)");
    AppendMenuW(dr, MF_STRING, ID_DR + 1, L"Enemies' AI radius  (2000, fix)");
    AppendMenuW(dr, MF_STRING, ID_DR + 2, L"Draw distance");
    AppendMenuW(pv, MF_STRING, ID_PVR + 0, L"Original  (2432)");
    AppendMenuW(pv, MF_STRING, ID_PVR + 1, L"2944");
    AppendMenuW(pv, MF_STRING, ID_PVR + 2, L"3456");
    AppendMenuW(pv, MF_STRING, ID_PVR + 3, L"3968");
    AppendMenuW(sv, MF_STRING, ID_SVR + 0, L"1232");
    AppendMenuW(sv, MF_STRING, ID_SVR + 1, L"Original  (2000)");
    AppendMenuW(sv, MF_STRING, ID_SVR + 2, L"3024");
    AppendMenuW(sv, MF_STRING, ID_SVR + 3, L"4048");
    AppendMenuW(br, MF_STRING, ID_BR + 0, L"Original");
    AppendMenuW(br, MF_STRING, ID_BR + 1, L"Brighter");
    AppendMenuW(br, MF_STRING, ID_BR + 2, L"Maximum");
    AppendMenuW(g, MF_POPUP, (UINT_PTR)pv, L"D&raw distance");
    AppendMenuW(g, MF_POPUP, (UINT_PTR)sv, L"&Shading distance");
    AppendMenuW(g, MF_POPUP, (UINT_PTR)dr, L"&Damage radius");
    AppendMenuW(g, MF_POPUP, (UINT_PTR)br, L"Start &brightness");
}

void tf_options_update(void *menu)
{
    HMENU m = (HMENU)menu;
    if (o_dr < 0) load();
    CheckMenuRadioItem(m, ID_DR, ID_DR + 2, ID_DR + o_dr, MF_BYCOMMAND);
    CheckMenuRadioItem(m, ID_PVR, ID_PVR + 3, ID_PVR + o_pvr, MF_BYCOMMAND);
    CheckMenuRadioItem(m, ID_SVR, ID_SVR + 3, ID_SVR + o_svr, MF_BYCOMMAND);
    CheckMenuRadioItem(m, ID_BR, ID_BR + 2, ID_BR + o_br, MF_BYCOMMAND);
    CheckMenuItem(m, ID_WIDE, MF_BYCOMMAND | (settings_int("game", "WideView", 1, 0, 1) ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(m, ID_WHUD, MF_BYCOMMAND | (settings_int("game", "WideHud", 1, 0, 1) ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(m, ID_TEXF, MF_BYCOMMAND | (settings_int("game", "TexFilter", 1, 0, 1) ? MF_CHECKED : MF_UNCHECKED));
}

/* the window opens 16:9 while widescreen is on (src/rt/video.c) */
int game_wide_window(void) { return settings_int("game", "WideView", 1, 0, 1); }

int tf_options_command(int id)
{
    if (o_dr < 0) load();
    if (id >= ID_DR && id <= ID_DR + 2) { o_dr = id - ID_DR; settings_set_int("game", "DamageRadius", o_dr); }
    else if (id >= ID_PVR && id <= ID_PVR + 3) { o_pvr = id - ID_PVR; settings_set_int("game", "DrawDistance", o_pvr); }
    else if (id >= ID_SVR && id <= ID_SVR + 3) { o_svr = id - ID_SVR; settings_set_int("game", "ShadeDistance", o_svr); }
    else if (id >= ID_BR && id <= ID_BR + 2) { o_br = id - ID_BR; settings_set_int("game", "StartBrightness", o_br); }
    else if (id == ID_WIDE) {
        /* true widescreen follows the window's shape: a 4:3 window (the
           default 1280x960) shows nothing new, so turning it on makes the
           window 16:9 (fullscreen already has the screen's shape) */
        extern void video_make_window_wide(void);
        int on = !settings_int("game", "WideView", 1, 0, 1);
        settings_set_int("game", "WideView", on);
        if (on) video_make_window_wide();
    }
    else if (id == ID_WHUD) settings_set_int("game", "WideHud", !settings_int("game", "WideHud", 1, 0, 1));
    else if (id == ID_TEXF) settings_set_int("game", "TexFilter", !settings_int("game", "TexFilter", 1, 0, 1));
    else return 0;
    compute();
    return 1;
}
