# The Terminator: Future Shock – PC Native

A native Windows port of *The Terminator: Future Shock* (Bethesda Softworks, 1995).
The game's own code (`SHOCK.EXE` v1.30, DOS/4GW) is converted from x86 machine code to C by a static
recompiler and runs on a new runtime that replaces DOS, the DOS extender, the BIOS, the VGA card, the mouse
driver and the HMI sound drivers with code written for today's PCs. It doesn't use DOSBox or any other emulator.

**This repository contains no game files and no game code.** You need your own copy of the game.

![Title screen](docs/title.png)

![True widescreen at 2x](docs/widescreen.png)

## What's new compared to the original

- **Real higher resolution** – Video > Internal Resolution: the 3D view is drawn again at 2x or 3x by the
  game's own renderer, not just scaled up.
- **True widescreen** – Video > Widescreen: the 3D view fills a 16:9 window and shows more to the sides
  (same field of view up and down); the status panel is stretched across the full width. On by default.
- **Smooth distant textures** – Video > Smooth distant textures: the engine reads one texel per pixel at
  any distance and draws far floor from a one-row strip, which puts rows of dashes across the far ground;
  far surfaces now read a filtered copy of their texture (software mipmapping). On by default.
- **Modern controls** – WASD to move, mouse to look and aim (not inverted), left button fire, right button
  throw, Space jump, Shift run, E activate, C crouch. The game's own Controls screen still changes them.
  The mouse pointer is free in the menus, so the window's menu bar is easy to reach.
- **The 2014 graphics patch, built in** – Game menu: draw distance, shading distance, start brightness, and
  the damage-radius fix (enemies that have not noticed you yet can't be killed from across the map).
- **Sound and music** – the game's digital sound through the PC's audio and its own MIDI music player on
  Windows MIDI.
- **Presentation** – upscale filters (xBR, bicubic, nearest, bilinear, sharp bilinear), contrast-adaptive
  sharpening, FXAA, 4:3 / stretch / integer scaling, window sizes, Alt+Enter fullscreen.

![Mission briefing](docs/briefing.png)

![Firing in widescreen](docs/firing.png)

## Options

Menu bar of the game window (or `tfshock_pc.ini` next to the exe):

- **Video** – Fullscreen, Window Size, Internal Resolution (1x–3x), Smooth distant textures, Widescreen (on / HUD across the full
  width), Advanced (upscale filter, sharpening, FXAA, aspect ratio, frame limit, FPS counter)
- **Game** – Draw distance, Shading distance, Damage radius, Start brightness
- **Help** – Controls, About

## Building and running

Windows Python 3 with capstone + Pillow, MSYS2 MINGW64 (gcc, SDL2), Ghidra only to remake the function list.

1. Put `SHOCK.EXE` v1.30 in `gamedata/SHOCK.EXE` and a copy of the CD in `gamedata/cd/`.
2. Make the play folders: `game/cd/` = the CD, `game/hd/` = the installed game folder (the CD's `SHOCK`
   folder with the v1.30 update files).

```bash
python dosport.py ghidra     # function list -> re/shock/functions.tsv (already in the repo)
./build.sh gen               # recompile + build -> tfshock.exe
./run_test.sh 30             # hidden test run (switches: TF_SHOT=ms, TF_KEYS=..., TF_TYPE=..., see the kit's KNOWLEDGE.md)
```

The exe gets the game's own icon from `game/hd/SHOCK.ICO` when it is there.

Made with the Dos tools kit (from the Aliens: A Comic Book Adventure, Alien Odyssey, Alien Trilogy and
Star Trek: The Next Generation – A Final Unity ports).
