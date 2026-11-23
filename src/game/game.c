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

void game_main(int state)
{
    (void)state;   /* --state <hex>: free for the launcher (Alien Odyssey: which program/save to start with) */
    write_hmiset();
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
    return "The game's own controls, as on DOS.\n\n"
           "PC: Alt+Enter switches fullscreen; in a window the menu bar has the video options.";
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
void game_menu_build(void *input_menu) { (void)input_menu; }
void tf_options_update(void *menu);
int tf_options_command(int id);
void tf_options_menu_build(void *video_menu);
void game_menu_update(void *menu) { tf_options_update(menu); }
void game_video_menu_build(void *video_menu) { tf_options_menu_build(video_menu); }
int game_menu_command(int id) { return tf_options_command(id); }
