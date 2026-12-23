# TANGLEWOOD for Nintendo 3DS

An unofficial, native Nintendo 3DS port of [TANGLEWOOD](https://github.com/BigEvilCorporation/TANGLEWOOD), the Mega Drive
puzzle-platformer by Matt Phillips / Big Evil Corporation. It is not made or endorsed by Big Evil Corporation.

Apart from the screenshots, this repository holds only the code of the port. The original source and artwork are **not included**: the folder `TANGLEWOOD`
is a git submodule, a link to Big Evil Corporation's own repository, and is downloaded from there.

> **Please support the original.** Big Evil Corporation asks people not to distribute unmodified binaries of the game. It is on sale at
> [tanglewoodgame.com](http://www.tanglewoodgame.com), [Steam](https://store.steampowered.com/app/837190/TANGLEWOOD/),
> [GOG](https://www.gog.com/game/tanglewoodr) and [itch.io](https://bigevilcorporation.itch.io/tanglewood).

## Screenshots
Upper and lower screen; the lower one shows the controls on the blurred background of the upper one.

<p align="center">
<img src="screenshots/screenshot1.png" width="260" alt="Screenshot 1">
<img src="screenshots/screenshot2.png" width="260" alt="Screenshot 2">
<img src="screenshots/screenshot3.png" width="260" alt="Screenshot 3">
</p>

The pictures show the game's original artwork, (c) Big Evil Corporation.

## Features
- Native code, no emulator: the original assembly is translated to C at build time
- Full 400x240 view on the upper screen; menus and credits are extended to the sides with matching artwork
- Stereoscopic 3D: the background lies behind the screen; text, falling leaves, rain, lightning and the ball of light come out of it
- Saving at the last checkpoint, in addition to the original passwords
- The lower screen shows the controls, on the strongly blurred background of the upper screen

## Building
```sh
git clone --recurse-submodules https://github.com/TomTheDragon/TANGLEWOOD_3DS.git
cd TANGLEWOOD_3DS
./port/build-docker.sh
```
This needs only Docker; it uses devkitPro's image `devkitpro/devkitarm`. The result is `port/build/tanglewood.3dsx`.
In a clone made without `--recurse-submodules`, first run `git submodule update --init`.

Without Docker: install devkitPro's `3ds-dev` group and Python 3, then run `make` in `port`.

## Installing
Copy `tanglewood.3dsx` to the folder `3ds` on the SD card and start it from the Homebrew Launcher.
Sound needs the console's DSP firmware, dumped once to `sdmc:/3ds/dspfirm.cdc`.

## Controls
| Button | Action |
|---|---|
| D-Pad / Circle Pad | move |
| B | jump |
| A | colour power, confirm in menus |
| X / Y | interact |
| START | pause; then A saves the game |
| L + R + START | reset |
| L + R + SELECT | quit |

To continue a saved game, choose *Password*, then *Load saved game*. There is one slot, `sdmc:/3ds/tanglewood/save.dat`. The previous
save is kept as `save.bak` and used if `save.dat` is damaged. Checkpoints only fit the build that wrote them: after a rebuild that
changes the game, an old save starts at the beginning of its act.

## How it works
Everything is in `port/`. The original source is never edited; all changes are applied while it is translated.

| File | Purpose |
|---|---|
| `tools/asm68.py` | reads the SNASM68K sources: macros, structs, assets |
| `tools/gen_c.py` | turns every 68000 routine into a C function; `tools/symbols.txt` lists the names the C code uses |
| `tools/wide.txt` | the game's constants changed for the 400x240 view |
| `tools/patches.txt` | code added to the game's own files, for saving |
| `tools/extend.txt`, `extend.py` | pieces of world 1's levels that continue the 320-pixel screens to the sides |
| `tools/icon.py` | makes the icon from the player's sprite |
| `runtime/hooks.c` | I/O, interrupts, and the few routines replaced by hand |
| `runtime/vdp.c` | graphics chip: keeps planes and sprites as textures and lists rectangles for the GPU; decides what is in front in 3D |
| `runtime/vdp_soft.c` | draws the same picture on the CPU, as a reference for tests on Linux |
| `runtime/sound.c` | native replacement for the Echo sound driver, FM, PSG and PCM |
| `runtime/save.c`, `panel.c` | saving; the lower screen |
| `ctr/` | the 3DS program: GPU, buttons, sound thread, frame pacing |
| `host/` | the test program for Linux |

One routine differs on purpose: `WyrmFindSandDune` (act 7-3) is rewritten, because the original loop overruns its table.

## Testing on Linux
The test program runs the game without a screen and writes pictures. In `port`:
```sh
make -f Makefile.host                               # SAN=_san adds AddressSanitizer
python3 tools/levels.py build/game.pkl              # addresses of the acts
mkdir -p out
TW_LEVEL=<address> build/tw_host 2400 out 60 "1000:s 1010: 1100:s 1110:"
```
The arguments are the number of frames, the output folder, how often to write a picture, and which buttons to hold from which frame on.
Options are set as environment variables:

| Variable | Effect |
|---|---|
| `TW_LEVEL=address` | start this act instead of the first |
| `TW_DEPTH=pixels` | 3D; also writes the right eye's pictures |
| `TW_FUZZ=seed` | random input |
| `TW_GPU=1` | compare the GPU's rectangles with the reference picture |
| `TW_CHECK=1` | compare the visible map with the level data |
| `TW_SUM=1` | print a checksum of all pictures instead of writing them |
| `TW_WAV=file`, `TW_PANEL=file` | write the sound; the lower screen |
| `TW_SAVE=folder` | where the save file goes (default: the output folder) |

`host/main.c` describes the rest.

## License
GNU General Public License, version 3: see [LICENSE](LICENSE). TANGLEWOOD is (c) 2018 Big Evil Corporation and released under the same license;
this port is a modified version of it, made in 2026. The game's sound driver, replaced here by native code, is
[Echo](https://github.com/sikthehedgehog/Echo) by Javier Degirolmo.
