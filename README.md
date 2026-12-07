# System Shock for Tanmatsu

System Shock (1994) for the Tanmatsu badge (ESP32-P4) from Nicolai
Electronics and Badge.Team. The game runs on
[Shockolate](https://github.com/Interrupt/systemshock), the portable version
of the source code that Night Dive Studios released under the GPL.

> **Status: playable.** The intro, the menus with music, sound effects and
> a new game work on the badge. Not every part of the game has been tested
> yet.

The app also builds for the Konsool, which is the same hardware.

## Game data

This repository and the app do not include game data. You need the DOS CD
version of System Shock. The GOG "System Shock: Classic Edition" has it.
The floppy version does not work with Shockolate.

Copy these folders to the SD card:

| From | To |
|---|---|
| `SSHOCK/DATA` | `/shock/res/data` |
| `SSHOCK/SOUND` | `/shock/res/sound` |

The GOG installer puts them in
`GOG Games/System Shock - Classic Edition/SSHOCK`. With Wine, that is in
`~/.wine/drive_c`.

The French and German files (`FRN*`, `GER*`, `MFDFRN.RES`, `MFDGER.RES`,
`LOFRINTR.RES`, `LOGEINTR.RES`, `SVFRINTR.RES`, `SVGEINTR.RES`) are only
needed for those languages. Without them, the data is about 113 MB.

The game keeps its settings (`prefs.txt`, `keybinds.txt`) and saved games in
`/shock`.

## Known issues

- **The ending movie may not fit in memory.** The port loads a whole movie
  file into PSRAM before it plays it (`port/movie_tanmatsu.c`). The ending
  movie, `SVGAEND.RES`, is about 4.5 MB, and the largest free block of PSRAM
  measured during play was 4.1 to 6.4 MB. If the block is too small, the
  ending does not play, and the game can go back to the launcher or crash.
  Nobody has tested this yet, because you must finish the game to see it.
  Keep a saved game near the end. The fix is to stream the movie from the
  SD card.

## Controls

System Shock is played with a mouse and the keyboard. Plug a USB mouse into
the USB-A host port, or use the badge's own keys:

| Key | Action |
|---|---|
| Arrow keys | Move the cursor. Hold to go faster. In mouselook mode, turn and look. |
| Left space bar | Left mouse button |
| Right space bar | Right mouse button |
| Middle space bar | Jump |
| W, A, S, D | Walk and step sideways |
| F | Mouselook on or off |
| Q, E | Lean left, right |
| Volume keys | Speaker volume |
| Alt+F2 | Show or hide the frame rate |
| Other keys | The game's own keyboard commands |

The badge has no F7 to F12 keys, so the game commands on those keys need
the menu or a rebinding in `keybinds.txt`.

To stop playing, choose Quit in the main menu: the badge then returns to the
launcher. The power button also returns to the launcher.

## Building

Install ESP-IDF v6.0.2 (`make prepare`), or put the path of an existing copy
in a file called `.IDF_PATH`. Then:

```sh
git clone --recursive https://github.com/annejan/tanmatsu-shockolate.git
cd tanmatsu-shockolate
make build DEVICE=tanmatsu
make badgelink                      # once, gets the upload tool
make install-sd DEVICE=tanmatsu     # upload the app to the SD card over USB
make run DEVICE=tanmatsu            # start it
```

`make install-sd` puts the app in `/sd/apps/com.annejan.systemshock` on the
SD card. The launcher copies it into AppFS when it starts, and can remove
that copy again when AppFS is full. `make install` puts it in AppFS only.

Use `DEVICE=konsool` for the Konsool.

This is the debug build. It writes a log to `/sd/shock/log.txt`, with the
frame rate every 5 seconds, and after a crash or a hang it writes a report to
the log of the next run. The engine's own messages go to
`/sd/shock/engine.txt`.

The debug build also samples which code the game's core runs, 1000 times a
second, into `/sd/shock/profile.bin` (`port/profiler.c`): 32-bit
little-endian addresses. Turn them into function names with
`riscv32-esp-elf-addr2line -f -e build/tanmatsu/application.elf`. Add
`RELEASE=1` to `make build` and `make install` for the release build, which
leaves all that out (in `build/<device>-release`).

The build needs a C++ compiler for the host: it builds a tool that makes the
music synthesizer's instrument bank data.

## How it works

- `components/shockolate/ss` is Shockolate as a git submodule, without
  changes. The component reads its source lists from upstream's CMake files.
- Shockolate is written for SDL2 and SDL_mixer. `shim/SDL.h` and
  `shim/SDL_mixer.h` declare the part of them that the engine uses, and
  `port/` implements it on the badge:
  - `sdl_video.c` copies the game's 8-bit picture with the GDMA (3 ms a
    frame at 640×480), and the game goes on with the next frame. On the
    second core, the P4's Pixel Processing Accelerator (PPA) turns the copy
    into RGB565 with its palette: a blend with L8 input through a colour
    table. ESP-IDF's driver has no API for that, so
    `components/esp_driver_ppa` is a copy of it with one added call (from
    the Descent port). A CPU loop (14 ms a frame) stays as the fallback.
    `display.c` (from [tanmatsu-lara](https://github.com/annejan/tanmatsu-lara))
    then scales the picture onto the 800×480 panel with the PPA, on the same
    core. 640×480 fills the height of the panel.
  - `fastmath.c` has faster versions of engine maths that give exactly the
    same results, such as `fix_div()` and `g3_vec_mag()`. `fastmap.c`,
    `fastper.c` and `fastlin.c` do the same for the lit texture mappers
    (walls, floors, perspective and linear), which draw most of the 3D
    view, `fastscl.c` for scaled bitmaps (objects and the HUD) and
    `fastmono.c` for text. `fastcopy.c` writes the next frame's clear of
    the 3D view behind the copy of it to the screen, while those memory
    lines are still in the cache.
  - `sdl_input.c` makes SDL key and mouse events from the badge's keyboard
    and a USB mouse (`main/usb_mouse.c` and `components/badge_hid`, from
    [tanmatsu-descent](https://github.com/annejan/tanmatsu-descent)), and
    lets the arrow keys and space bars stand in for the mouse.
  - `sdl_audio.c` mixes the sound effects (Creative VOC files), the music
    and the speech of the movies and audio logs into one 48000 Hz stream.
    `audio.c` sends it to the codec.
  - `sdl_system.c` has the time, threads, mutexes and paths.
  - `shock_tanmatsu.c` starts the game on a task with a 256 KB stack in
    PSRAM, and takes the engine's relative file paths (`res/data/...`)
    relative to `/sd/shock`, because ESP-IDF has no working directory.
- The music is the game's XMI files played through
  [libADLMIDI](https://github.com/Wohlstand/libADLMIDI) with the DOSBox OPL3
  emulator, as on a Sound Blaster. `components/adlmidi` builds it with only
  the two instrument banks that the game uses. The Descent port shares this
  component.
- On this compiler `int32_t` is `long`, and upstream mixes it with `int` in
  prototypes and definitions. The engine sources are compiled with `int32_t`
  as `int`, which has the same size.
- The engine's static data goes to PSRAM (`linker.lf`).

## Licence

System Shock for Tanmatsu is licensed like Shockolate: under the GNU General
Public License, version 3 or later. [LICENSE](LICENSE) has the full text.

Some parts have a different licence. The project follows the
[REUSE](https://reuse.software/) specification: every file states its
copyright and licence in an SPDX header or in [REUSE.toml](REUSE.toml), and
the licence texts are in [LICENSES/](LICENSES). Run `reuse lint` to check.
The git submodules (Shockolate and libADLMIDI) come with their own licence
files.

System Shock is a trademark of Night Dive Studios. This project is not
affiliated with or endorsed by Night Dive Studios.
