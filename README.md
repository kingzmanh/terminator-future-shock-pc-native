# The Terminator: Future Shock — PC native

The Terminator: Future Shock (Bethesda Softworks, 1995, DOS) running as a native Windows program.
The game's own x86 code (`SHOCK.EXE` v1.30, DOS/4GW) is translated to C ahead of time by our recompiler and compiled into `tfshock.exe`; DOS, the DOS extender, the BIOS, the VGA card, the mouse driver and the HMI sound drivers are replaced by PC code written for today's Windows (`src/rt`). It doesn't use DOSBox or any other emulator.
You supply your own copy of the CD; the installer includes Bethesda's official 1.30 update.

| | |
|---|---|
| ![Title screen](docs/title.png) | ![True widescreen at 2x](docs/widescreen.png) |
| ![Mission briefing](docs/briefing.png) | ![Firing in widescreen](docs/firing.png) |

Features: the original game at version 1.30; its 3D drawn again at 2x or 3x by the game's own renderer; true 16:9 widescreen (more to the sides, same view up and down); WASD and mouse look; the 2014 graphics patch's options and its damage-radius fix built in; the game's digital sound and its own MIDI music; upscale filters and sharpening; fullscreen.

## Install

Run `Terminator-Future-Shock-PC-Native-Setup.exe` and pick your own copy of the game: the **CD image** (`.ccd`/`.img`, `.iso`, `.cue`/`.bin` or `.nrg`), **SHOCK.EXE** on the disc in your drive, or `SHOCK.EXE` in a game folder.

The CD is version 1.0 and the port is built on 1.30. Setup includes Bethesda's official 1.30 update (`TFS130.EXE`) and applies it itself, producing exactly the files Bethesda's DOS patch program writes. A game folder that is already version 1.30 is copied as it is.

Setup copies the CD into the game folder (about 60 MB, so the disc is never needed again) and lays out the full install the game's own installer makes.

Without the installer: start `tfshock.exe`; on first start it asks for your copy and then for `TFS130.EXE` (or the `.zip` it came in). `tfshock.exe --import FILE [--patch TFS130.EXE]` does the same step from the command line.

The installer is built with Inno Setup: put `TFS130.EXE` in `gamedata\`, then `make release` (`ISCC installer\tfshock.iss`).

## Play

| Key / mouse | Does |
|---|---|
| W A S D | Move and sidestep |
| Mouse | Look and aim |
| Left button | Fire |
| Right button | Throw |
| Space | Jump |
| Shift | Run |
| E | Activate |
| C | Crouch |
| F7 / F8 | Darker / brighter |
| Alt+Enter | Fullscreen |

Controller (any SDL knows: Xbox, PlayStation, ...): left stick walks as fast as it is pushed, right stick looks, RT fire, LT throw, A jump, B crouch (left stick click: stay crouched), X activate, Y or RB / LB next / previous weapon, pad left / right grenade type, pad up crosshair, pad down look ahead, Back map, Start game menu. In the menus the sticks move the pointer, A clicks, B goes back, X is Enter.

Mouse and stick turn the view the same way on the screen up/down as left/right (`src/game/look.c`); `VerticalLook` in the ini changes that.

The game's own Controls screen still changes the keys. The mouse pointer is free in the menus, so the window's menu bar is easy to reach.

The menu bar of the game window has the PC options:

| Menu | Options |
|---|---|
| Video | Fullscreen, Window Size, Internal Resolution (1x–3x), Widescreen (on / HUD across the full width), Advanced (upscale filter, sharpening, FXAA, aspect ratio, frame limit, FPS counter) |
| Game | Draw distance, Shading distance, Damage radius, Start brightness (the 2014 graphics patch's options) |
| Help | Controls, About |

Settings are kept in `tfshock_pc.ini` next to the exe. Uninstalling leaves the `game` folder (your copied CD, the game's files and your saved games); delete it by hand if you no longer want it.
`tfshock.log` records what the runtime did.

## Build

Needs an MSYS2 MINGW64 shell, Windows Python 3 with capstone and Pillow, and your copy of the game. Ghidra is only needed to remake the function list.

```
pacman -S --needed make mingw-w64-x86_64-gcc mingw-w64-x86_64-SDL2
tfshock.exe --import <CD image> --patch TFS130.EXE   # or copy by hand: game/hd = the installed game, game/cd = the CD
cp game/hd/SHOCK.EXE gamedata/SHOCK.EXE              # the v1.30 program the recompiler reads
python dosport.py ghidra   # function list -> re/shock/functions.tsv (already in the repository)
./build.sh gen             # recompile + build -> tfshock.exe
cp TFS130.EXE gamedata/                              # the official 1.30 update, bundled in the installer
make release               # installer/Output/Terminator-Future-Shock-PC-Native-Setup.exe
```

The generated C in `src/gen/` is made from the game's program, so it is not in this repository.

## How it is put together

| Part | What it is |
|---|---|
| `dosport.py`, `tools/recomp.py`, `tools/x86an.py` | the Dos tools kit's x86 to C recompiler and code analysis |
| `re/shock/functions.tsv` | Ghidra's function list of `SHOCK.EXE`, where the recompiler starts |
| `tools/native_shock.txt`, `tools/subst_shock.txt`, `tools/jit_shock.txt` | game functions replaced or wrapped by native C, run-time values, the game's run-time code templates |
| `src/rt/main.c`, `le.c`, `dpmi.c`, `dos.c`, `bios.c`, `irq.c` | the runtime: loads the game's LE program, DOS/4GW, DOS, BIOS, timer and keyboard |
| `src/rt/video.c` | the VGA picture on Direct3D 9: upscale filters, sharpening, FXAA, the menu bar |
| `src/rt/native_sound.c` | the HMI SOS sound calls mixed through SDL2; the game's MIDI player on Windows MIDI |
| `src/game/hires.c` | 2x/3x rendering and true widescreen |
| `src/game/options.c`, `game.c`, `tfshock.c` | the 2014 graphics patch's options, controls, menus, the game's own natives |
| `src/game/import.c`, `rtpatch.c`, `src/rt/cdsrc.c` | your CD (image, drive or folder) to the game folder, and the official 1.30 update applied without DOS |
| `installer/tfshock.iss` | the Windows installer |

- 2x/3x: the game's own span renderer draws the 3D view again into a larger screen block; the HUD and menus stay the game's own 320x200 picture.
- Widescreen: the view is made wider with the same focal length, so the middle of the picture is exactly the 4:3 one. A view row is limited to 1023 pixels by the engine's fixed-point span builder, so 16:9 is drawn at 2x.
- The 1.30 update (`TFS130.EXE`, an .RTPatch 3.10 patch) is read by `rtpatch.c`: its compressed streams and the copy/insert commands in them rebuild the 18 changed files, checked against the official result.

## Testing

Everything here runs with no window on screen and no sound.

```
./run_test.sh 30                                   # hidden, muted 30 s run; tfshock.log
./run_ingame.sh 50                                 # menu -> new game -> briefing -> mission 1
TF_SHOT=45000 ./run_ingame.sh 50                   # screenshot to shots/
tfshock.exe --import FILE --patch TFS130.EXE       # the installer's step: builds game\ from your CD
```

Other switches: `TF_KEYS=ms:scancode:hold;...`, `TF_CLICK=x,y,ms;...`, `TF_MOUSE=ms:dx:dy;...`, `TF_TYPE=ms:text`, `TF_HRSHOT=ms` (the N x picture), `TF_WINSIZE=WxH`, `TF_INI=file` (see the Dos tools kit's KNOWLEDGE.md).

## Credits

The Terminator: Future Shock and its 1.30 update © 1995–1996 Bethesda Softworks. This repository contains none of the game's code or data.
Sound output, audio mixing and timers use SDL2.
