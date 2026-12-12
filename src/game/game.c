/* What is particular to this game.  The runtime (src/rt) calls these hooks.
 *
 * game_main is the launcher.  A game that is one DOS program just runs it;
 * a game with a DOS launcher (a menu program, a batch file, MCP.EXE in
 * Alien Odyssey) gets that launcher rewritten here: rt_run_program(name,
 * args) runs one program on fresh guest memory and returns its exit code.
 * See libs/examples/main_odyssey.c (mcp()) for a six-program chain driven
 * by exit codes, with save-slot and password arguments. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "rt.h"

/* HMISET.CFG (what the DOS SETUP.EXE wrote) for the native sound: digital =
   Sound Blaster (the SOS digital natives ignore the hardware fields), MIDI =
   SOS's built-in callback driver A003h, played on Windows MIDI
   (src/rt/native_sound.c).  Written at every start so an old DOS setup file
   cannot select a hardware driver. */
static void write_hmiset(void)
{
    char path[600];
    snprintf(path, sizeof path, "%s\\hd\\HMISET.CFG", rt_root);
    FILE *f = fopen(path, "wb");
    if (!f) { rt_log("game: cannot write %s\n", path); return; }
    fputs("\r\n[DIGITAL]\r\nDeviceName  = Sound Blaster                 \r\nDeviceIRQ   = 5\r\nDeviceDMA   = 1\r\n"
          "DevicePort  = 0x220\r\nDeviceID    = 0xe000\r\n\r\n[MIDI]\r\nDeviceName  = General MIDI                  \r\n"
          "DevicePort  = 0x330\r\nDeviceID    = 0xa003\r\n", f);
    fclose(f);
}

/* CONTROLS.DAT: the game's own control setup (Options > Controls), 0x9a
   bytes = its table 462845 (read/written by 463aa9 / 4639f9):
     dword 0..16   key per action (scancode; 81h left / 82h right mouse,
                   7Fh none): forward, reverse, turn left, turn right, slide
                   left, slide right, fire, throw/use, activate, slide
                   (modifier), run, jump, crouch, look up, look down,
                   center view, automap
     dword 17,18   mouse sensitivity horizontal / vertical (default 3)
     dword 19,20   joystick sensitivity (0Bh)    dword 21  20h   dword 22  1
     dword 23      joystick reverse (4628a1)
     dword 24      mouse "Reverse vertical" (4628a5): 1 = mouse forward looks up
     dword 25      2      rest 0 (joystick calibration)
     bytes 96h..99h  checksum: sum of dwords 0..36
   The rest are the game's defaults (its table 4628df).  Without the file the
   game takes its 1995 defaults: A/Z forward/back, arrows, mouse forward =
   look down.  Written once, when there is none: modern keys - WASD, mouse
   fire / throw, Space jump, Shift run, E activate, C crouch - and mouse
   forward looks up.  The game's own screen changes and saves it as before. */
static void write_controls(void)
{
    static const u32 keys[17] = {
        0x11, 0x1f, 0x4b, 0x4d, 0x1e, 0x20,   /* W S  arrow left/right  A D */
        0x81, 0x82, 0x12, 0x38, 0x2a, 0x39,   /* left mouse, right mouse, E, Alt, Left Shift, Space */
        0x2e, 0x48, 0x50, 0x47, 0x0f          /* C  arrow up/down  Home  Tab */
    };
    char path[600];
    snprintf(path, sizeof path, "%s\\hd\\CONTROLS.DAT", rt_root);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return;
    u8 b[0x9a] = {0};
    u32 d[37] = {0};
    for (int i = 0; i < 17; i++) d[i] = keys[i];
    d[17] = 3; d[18] = 3; d[19] = 0x0b; d[20] = 0x0b; d[21] = 0x20; d[22] = 1;
    d[23] = 0; d[24] = 1; d[25] = 2;
    u32 sum = 0;
    for (int i = 0; i < 37; i++) { memcpy(b + i * 4, &d[i], 4); sum += d[i]; }
    memcpy(b + 0x96, &sum, 4);
    FILE *f = fopen(path, "wb");
    if (!f) { rt_log("game: cannot write %s\n", path); return; }
    fwrite(b, 1, sizeof b, f);
    fclose(f);
    rt_log("game: wrote the modern control setup %s\n", path);
}

/* the 3D view has true widescreen (Video > Widescreen); the runtime's
   "zoom to the picture" took the dark sky for black bars */
int game_widescreen_crop(void) { return 0; }

/* the window was closed (src/rt/irq.c): the game deletes its virtual-memory
   swap files hd\TFS_SWAP.nnn when it quits - closing the window skips that.
   They are harmless now (it deletes leftovers at start, int 21h 51h fix) but
   should not pile up. */
void game_on_close(void)
{
    extern void dos_close_all(void);
    dos_close_all();
    char pat[600], f[700];
    snprintf(pat, sizeof pat, "%s\\hd\\TFS_SWAP.*", rt_root);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        snprintf(f, sizeof f, "%s\\hd\\%s", rt_root, fd.cFileName);
        if (DeleteFileA(f)) rt_log("game: deleted %s\n", fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

/* INSTALL.DAT: the game's CD check takes the drive from "sourcepath=" and wants a letter
   there, a folder that exists and a drive without free space; the movies are played from
   that path too.  The import writes "." (no drive).  The CD is at game\cd = D:, the game's
   folder on it is D:\SHOCK: that goes in when the CD is there and the line still says ".". */
static void write_install_dat(void)
{
    char path[600], cd[600], b[512];
    snprintf(path, sizeof path, "%s\\hd\\INSTALL.DAT", rt_root);
    snprintf(cd, sizeof cd, "%s\\cd\\SHOCK", rt_root);
    if (GetFileAttributesA(cd) == INVALID_FILE_ATTRIBUTES) return;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    size_t n = fread(b, 1, sizeof b - 1, f);
    fclose(f);
    if (n == sizeof b - 1) return;      /* not the short file the import or the installer writes */
    b[n] = 0;
    char *p = strstr(b, "sourcepath=.");
    if (!p || (p[12] != '\r' && p[12] != '\n' && p[12])) return;
    f = fopen(path, "wb");
    if (!f) { rt_log("game: cannot write %s\n", path); return; }
    fwrite(b, 1, (size_t)(p - b), f);
    fputs("sourcepath=D:\\SHOCK", f);
    fputs(p + 12, f);
    fclose(f);
    rt_log("game: INSTALL.DAT: the CD is D:\\SHOCK\n");
}

void game_main(int state)
{
    (void)state;   /* --state <hex>: free for the launcher (Alien Odyssey: which program/save to start with) */
    write_hmiset();
    write_controls();
    write_install_dat();
    rt_run_program(GAME_FIRST_PROGRAM, "");
}

/* a program is about to start on fresh memory: reset library state */
void game_program_start(const char *name)
{
    (void)name;
#if HAVE_AIL || HAVE_SOS
    sound_reset();
#endif
#if HAVE_HIRES3D
    { extern void hires3d_reset(void); hires3d_reset(); }
#endif
#if HAVE_HDTEXT
    hdtext_reset();
#endif
}

const char *game_controls_text(void)
{
    return "Keyboard and mouse (the game's own Controls screen changes them):\n"
           "W A S D  walk     Mouse  look     Left / right button  fire / throw\n"
           "Space  jump     Shift  run     C  crouch     E  activate     Tab  map\n"
           "1 - 7  weapons     ' ;  next / previous weapon     F1 - F5  grenades\n\n"
           "Controller:\n"
           "Left stick  walk, as fast as it is pushed     Right stick  look\n"
           "RT fire     LT throw     A jump     B crouch     X activate\n"
           "Y or RB / LB  next / previous weapon     Pad left / right  grenade type\n"
           "Pad up  crosshair     Pad down or right stick click  look ahead\n"
           "Left stick click  stay crouched     Back  map     Start  game menu\n"
           "In the menus: sticks move the pointer, A clicks, B goes back, X is Enter.\n\n"
           "PC: Alt+Enter switches fullscreen; in a window the menu bar has the options.";
}

const char *game_about_text(void)
{
    return GAME_TITLE " - PC Native\n\n"
           "The DOS game's code converted to native Windows code, running on a PC\n"
           "runtime that replaces DOS, the extender, and the sound and video hardware.\n\n"
           "Fan preservation project - you need your own copy of the game.";
}

/* game items in the Input menu (ids from 2000), e.g. switching the game's
   own control setting in its config file - see the Alien Odyssey port */
void tf_options_game_menu_build(void *game_menu);
void game_menu_build(void *input_menu) { tf_options_game_menu_build(input_menu); }
/* the game's own Controls screen has mouse sensitivity and Reverse vertical:
   the runtime's duplicates stay out of the menu */
int game_own_mouse_settings(void) { return 1; }
void tf_options_update(void *menu);
int tf_options_command(int id);
void tf_options_menu_build(void *video_menu);
void game_menu_update(void *menu) { tf_options_update(menu); }
void game_video_menu_build(void *video_menu) { tf_options_menu_build(video_menu); }
int game_menu_command(int id) { return tf_options_command(id); }
