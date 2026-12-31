# Hocus Pocus — SDL2 / C11 port

[![CI](https://github.com/team-plunder/hocus-pocus/actions/workflows/ci.yml/badge.svg)](https://github.com/team-plunder/hocus-pocus/actions/workflows/ci.yml)

A native Linux port of **Hocus Pocus** (Apogee Software, 1994), built from the
K1n9_Duk3 source reconstruction.  Team Plunder's port replaces the DOS/Borland
runtime, planar VGA card, PC timer, keyboard ISR and x86 assembly blitters with
portable C11 and SDL2, and ships the original shareware Episode 1 data
unmodified.

**Status:** v0.7.0 — playable shareware Episode 1 with digitized sound
effects, MIDI music, joystick/gamepad input, the ported `hocus-setup`
configuration tool, level progression through the Episode 1 finale and
high-score entry, an input-driven playthrough of level 1 through the ordinary
keyboard path (`tools/test_playthrough.py`), reproducible release archives
built by `make dist`, and headless tests for all nine levels
(`tools/test_levels.py`), the setup tool round-trip (`tools/test_setup.py`),
long-path / long-config-dir regression (`tools/test_paths.py`), the full
level 1→9 → finale → high-score path (`tools/test_finale.py`), the level 1
playthrough (`tools/test_playthrough.py`), and the release archive
(`tools/test_dist.py`), all run by a GitHub Actions workflow on every push.

## Screenshots

| | |
|---|---|
| ![Title](screenshots/title.png) | ![Main menu](screenshots/main_menu.png) |
| ![Episode select](screenshots/episode_select.png) | ![Gameplay](screenshots/gameplay_message.png) |
| ![Jumping](screenshots/gameplay_jump.png) | ![Firing](screenshots/gameplay_fire.png) |
| ![Quit screen](screenshots/quit_screen.png) | ![Setup tool](screenshots/setup.png) |

## What works

- 320×200 256-colour Mode X display emulation (four planes, latches, write
  modes 0/1, plane mask, CRTC page flipping, palette DAC) rendered through
  SDL2, or headlessly for scripted tests.
- 80×25 VGA text mode for the DOS exit screen, error messages and the
  standalone `hocus-setup` configuration tool.
- Title screen, Apogee intro, main menu, new-game episode and skill menus.
- Gameplay: level rendering (tiles + backdrop using the original two-page
  layout), player movement, jumping, firing, HUD, wizard message boxes.
- Keyboard input via an emulated BIOS int 9 handler and ASCII keyboard queue.
- Joystick/gamepad input through SDL2 (GameController mapping with raw
  joystick fallback; see **Joystick** below).
- 140 Hz PC timer thread driving the original frame pacing and gameplay ticks.
- Digitized sound effects and music from the original `HOCUS.DAT` chunks, mixed
  through SDL2 audio (see **Audio** below).
- Standalone `hocus-setup` configuration tool (the original `SETUP.C`):
  music card / MIDI port, sound FX card / voices / mixing quality, controller
  selection, save or abort — writes `HOCUS.SAV`.
- Headless scripted test harness with PPM screenshots.

- Level completion, the intermission results screen, `WarpScreen`, both
  Episode 1 finale text pages, the high-score check and name entry, and the
  `HOCUS.SAV` high-score save.  v0.5.0 fixed a crash at level completion: the
  reconstructed `GameLoop` exit called `fclose()` on a never-opened `FILE *`.
  v0.5.1 bounds `argv[0]` basename handling (`/` is now recognised as a path
  separator) and `configPath` construction with `snprintf`, enlarging
  `configPath` to `CONFIG_PATH_MAX` (4096), so long invocation paths and long
  `APOGEECD` directories no longer overflow fixed 82-byte buffers.
- Headless progression test (`tools/test_finale.py`): runs all nine levels to
  the finale and back to the main menu, using the `HOCUS_TEST_COLLECT=1` test
  hook to complete each level on its first tick.
- Input-driven level 1 playthrough (`tools/test_playthrough.py`): collects all
  five crystals, takes the silver key through the first locked door, then the
  gold key and the second door to the exit, using ordinary movement, jump and
  fire input through the keyboard ISR with no test-collection hook.

## Not yet implemented

- Scripted full-level playthroughs beyond Episode 1 level 1.  Levels 2–9 are
  loaded, rendered and walked individually through the in-game Restore menu
  (`tools/test_levels.py`); full Episode 1 progression to the finale uses the
  `HOCUS_TEST_COLLECT` hook (`tools/test_finale.py`).

## Audio

The port replaces the Apogee Sound System with `platform/audio.c`, a small
self-contained SDL2 mixer.  It decodes the original data straight from the
buffers the game loads from `HOCUS.DAT`:

- **Sound effects:** Creative Voice File (`.VOC`) chunks — 8-bit unsigned PCM
  block type 1/2 and 16-bit PCM block type 9 — resampled to 44.1 kHz and mixed
  with up to 16 polyphonic voices, per-call gain and the game's priority
  scheme.
- **Music:** Standard MIDI File chunks (the `FANFARE` and `MUSIC01`–`MUSIC10`
  tracks) are parsed and rendered offline to 44.1 kHz mono PCM with a compact
  General-MIDI-flavoured software synth (per-family waveforms and envelopes,
  volume/pitch-bend/program change, channel-10 drums), then looped or played
  once.  Track changes are rendered in well under a second.
- **No device / `noAudio`:** if SDL cannot open an audio device the calls become
  no-ops and the game keeps running silently.

The synthesis is intentionally lightweight rather than an exact OPL/Gravis or
General MIDI reproduction, and only the digitized `VOC` chunks are used — the
PC-speaker `SOUNDxx_SFX` data and Gravis Ultrasound patches in `HOCUS.DAT` are
not interpreted.

Set `HOCUS_AUDIO_DEBUG=1` to log device setup, MIDI render statistics and FX
decodes to stderr.  For a headless smoke test use `SDL_AUDIODRIVER=dummy`
(or `disk` with `SDL_DISKAUDIOFILE=/tmp/out.raw` to capture the 44.1 kHz mono
S16 output).

## Joystick

The port reads SDL2 joystick/gamepad state in `platform/joystick.c` and feeds
the original game's `ReadJoy()` globals.  Open devices are rescanned every
250 ms, so controllers can be plugged in at runtime.

Default **GameController** mapping:

| Action | Gamepad |
|---|---|
| Move left / right | Left stick or D-pad |
| Aim up / down, climb | Left stick or D-pad |
| Fire / jump | A / B (whichever button is pressed first during calibration is the fire button) |
| Scroll level | X / Y or left / right shoulder |

Raw joysticks fall back to axes 0/1, buttons 0–3 and hat 0.  In-game joystick
support follows the original `config.controlMode` flag: turn on **Joystick**
in the game options menu (the game then asks you to center the stick and press
a fire button to calibrate) or set `controlMode = 1` in `HOCUS.SAV`.  Menus
also accept joystick directions and buttons when enabled.  The keyboard stays
active alongside the joystick.

## Building

Requirements: a C11 compiler, `make`, POSIX threads, and the SDL2 runtime
library (`libSDL2-2.0.so.0`).  SDL2 headers are bundled under
`vendor/SDL2/include`, so the SDL2 development package is optional.

```sh
make -j$(nproc)
```

This builds both `hocus-pocus` and `hocus-setup`; use `make hocus-pocus` or
`make hocus-setup` for one of them.  The Makefile uses `pkg-config sdl2` when
available, otherwise the bundled SDL2
2.30.10 headers and the plain `libSDL2-2.0.so.0` runtime.  Override if needed:

```sh
make SDL2_CFLAGS="-I/usr/include/SDL2" SDL2_LIBS="-lSDL2"
```

### Release archive

`make dist` builds both binaries and packs a self-contained source/binary
tarball `dist/hocus-pocus-<version>-linux-x86_64.tar.gz` containing
`hocus-pocus`, `hocus-setup`, `COPYING`, `NOTICE`, `README.md`, the pristine
`shareware/` data and the test scripts under `tools/`.  Archive members are
sorted, mtimes are fixed at the epoch, owners are numeric root,
`gzip -n` is used and the Makefile sets `VERSION` (currently `0.7.0`), so two
runs on the same tree produce the same bytes.  `dist/SHA256SUMS` holds the
digest.

```sh
make dist        # writes dist/hocus-pocus-<version>-linux-x86_64.tar.gz
make dist-check  # verifies reproducibility, layout and extracted tests
```

## Running

The game opens `HOCUS.DAT` and `HOCUS.SAV` from the current working directory.
Run a copy of the binary from a writable copy of the `shareware/` directory so
the pristine data is never modified:

```sh
cp hocus-pocus shareware/
cd shareware
./hocus-pocus
```

`HOCUS.DAT` is opened read/write by the original code path; `HOCUS.SAV` holds
key bindings, volumes and save slots and is written by the options menu and
high-score screens.

The `hocus-setup` configuration tool is built alongside the game.  Put it in a
writable copy of the `shareware/` directory and run it:

```sh
cp hocus-setup shareware/
cd shareware
HOCUS_WINDOW=1 ./hocus-setup
```

It shows the original 80×25 text-mode setup UI (music card and MIDI port,
sound FX card, voices and mixing quality, controller, save/abort); use the
arrow keys, Enter and Esc.  Without `HOCUS_WINDOW=1` it runs headlessly and can
be driven by the script harness, which is useful for automated config tests.
`hocus-setup` writes `HOCUS.SAV` (or `$APOGEECD/HOCUS.SAV` when `APOGEECD` is
set) in the same 990-byte format as the game.  Most hardware choices are
recorded for compatibility; the port's audio mixer and SDL2 joystick backend
handle playback/input themselves, while controller/joystick selection and
volumes take effect in-game.

## Controls (default `HOCUS.SAV` bindings)

| Action | Key |
|---|---|
| Move left / right | Left / Right arrows |
| Aim up / down, climb | Up / Down arrows |
| Jump | Ctrl |
| Fire | Alt |
| Scroll level | PgUp / PgDn |
| Pause | P |
| In-game menu / help | Esc (F1 for help) |
| Quit to menu / DOS | Esc in game menu; main menu `Q` then Enter |

Key bindings can be changed from the in-game options menu.

## Test harness

The port keeps the original game code intact and drives it headlessly by
default (no window, no X display required).

| Variable | Effect |
|---|---|
| `HOCUS_WINDOW=1` | Open an SDL2 window (960×600, software renderer). |
| `HOCUS_FAST=1` | Skip fixed `WaitMilliSecs`/`SleepMilliSecs` delays and vertical-retrace waits (intro fades, hints), so scripted tests start from the menu deterministically. Gameplay pacing still uses the 140 Hz timer tick. |
| `HOCUS_SCRIPT=<file>` | Run timed scripted input/Screenshot events. |
| `HOCUS_DEBUG=1` | Log script events, ISR scancodes and framebuffer diagnostics to stderr. |
| `HOCUS_AUDIO_DEBUG=1` | Log audio device setup, MIDI renders and FX decodes to stderr. |
| `HOCUS_TEST_COLLECT=1` | Test hook: marks all crystals collected on each tick so the level-complete path runs; used by `tools/test_finale.py`. |
| `HOCUS_BOOT_KEYS=<keys>` | Comma-separated key names injected one at a time after 24 consecutive empty `kbhit()` polls, so startup menu navigation does not depend on intro fade timing. |
| `HOCUS_BOT=1` | Read non-blocking key commands from stdin while running: `keydown <key>`, `keyup <key>`, `key <key>`, `shot <path>`, `quit`. |
| `HOCUS_STEP=1` | With `HOCUS_BOT=1`, lock-step the game: read one stdin line per game tick holding a button mask (`1` left, `2` right, `4` jump, `8` fire, `16` up, `32` down; `shot <path>` and `quit` are also accepted). |
| `HOCUS_TRACE=1` | Log one `TRACE` line per gameplay tick to stderr: frame, x, y, crystals, total, health, jumping, jumpIndex, falling, dir, teleport, doneCountdown, deathCountdown. |

Script format — one event per line, time in milliseconds since startup:

```
11000 key enter 100          # press+release, 100 ms hold
18500 key space 100          # dismiss the first-level wizard message
19000 keydown right          # hold
19500 keyup right
20000 key ctrl 150           # jump
22000 key alt 150            # fire
23000 joy x 1                # virtual gamepad: left stick right (-1..1)
24000 joy x 0
24500 joy b1 1               # gamepad A down (b1..b4 = A/B/X/Y)
24700 joy b1 0
25000 shot /tmp/out.ppm      # write current frame (320x200 P6 PPM)
30000 quit                   # exit
```

Key names: `esc enter space tab backspace up down left right home end pgup
pgdn ins del ctrl alt shift lshift rshift f1`–`f12`, single letters/digits and
punctuation names (`minus`, `equal`, `comma`, `period`, `slash`, etc.).
Joystick events (`joy x`, `joy y`, `joy b1`–`joy b4`) attach an SDL virtual
game controller on demand, so joystick-driven menu navigation and gameplay can
be scripted headlessly.  The virtual controller only exists when a script uses
`joy` events; real controllers and keyboards are unaffected.
`HOCUS_FAST=1` with a script like the above gives a deterministic smoke test:

```sh
cd shareware
HOCUS_FAST=1 HOCUS_SCRIPT=/tmp/smoke.script ./hocus-pocus
```

`tools/test_levels.py` automates a per-level smoke test using the game's own
save-slot format: for each of the nine Episode 1 levels it writes a temporary
`HOCUS.SAV` restore slot, picks Main menu → Restore an old game → slot 1, and
checks the rendered frame and that walking moves the player.  Run it from the
repository root after building (`make test` or `python3 tools/test_levels.py`,
~3 minutes).

`tools/test_setup.py` checks the standalone `hocus-setup` tool headlessly: it
drives Select Controller, turns Joystick/Gamepad on, returns to the main menu,
picks Save Settings & Exit, and verifies the written 990-byte `HOCUS.SAV` has
`controlMode == 1` and the captured menu frame is not blank.

`tools/test_paths.py` copies both binaries into a nested directory over 81
characters long and sets `APOGEECD` to another >81-character directory.  It
checks the game still reaches the menu and renders, that `hocus-setup` saves
its updated `HOCUS.SAV` into the long config directory, and that the game
loads its config from that same long directory.

`tools/test_finale.py` runs Episode 1 from the first level through the
intermission screens, `WarpScreen`, both finale text pages and high-score
entry back to the main menu (~110 s).  Menu navigation uses
`HOCUS_BOOT_KEYS=enter,enter,enter,enter` so the run does not depend on intro
fade timing.  With `HOCUS_TEST_COLLECT=1` each level completes on its first
tick, so the test exercises the real level-transition, finale and high-score
code without playing the levels.  It logs the three key frames and checks the
saved high-score table entry.

`tools/test_playthrough.py` clears Episode 1 level 1 using only ordinary
player input.  It writes a level 1 Restore save slot, picks it through the
main menu with `HOCUS_BOOT_KEYS=down,enter,enter`, then runs the game in
lock-step (`HOCUS_BOT=1 HOCUS_STEP=1`) and feeds the 1376 button masks in
`tools/level1_input.txt` through the normal keyboard handler while reading
the `HOCUS_TRACE=1` state stream.  It passes when all five crystals are
collected, the player is still alive and the level-complete countdown has
started, without using `HOCUS_TEST_COLLECT`.

`tools/test_dist.py` builds the release archive twice and checks that both
tarballs have the same sha256 and that `SHA256SUMS` matches.  It inspects the
archive layout (sorted members, epoch mtimes, numeric root ownership,
executable binaries/tests, no object files), extracts it, and runs the
long-path, `hocus-setup` and level 1 playthrough tests against the extracted
binaries and data.

The GitHub Actions workflow in `.github/workflows/ci.yml` runs the same build
and all six tests on every push and pull request against `ubuntu-latest`,
installing the SDL2 runtime and uploading the screenshots as a build artifact.
Locally, `make test` builds both binaries first if needed; `make dist-check`
runs only the release archive test.

## How the port is put together

- `HP_*.C` / `HP_*.H` — reconstructed game code.  Changes are limited to
  compiler/layout compatibility (packing pragmas, 32-bit typedefs), VGA memory
  access macros (`VG_PEEK`/`VG_POKE`), removal of Borland inline assembly, and
  portable rewrites of the four active tile/backdrop blitters in `HP_DRAW.C`.
- `platform/vga.c`, `platform/vga.h` — planar VGA emulation: 4×64 KiB planes,
  sequencer/graphics/CRTC/DAC registers, latch logic, Mode X scanout and
  text-mode scanout.
- `platform/sdldisp.c` — timing, SDL2 window/presenter, scripted harness,
  VGA text renderer (8×16 font from `platform/vga_font8x16.h`), retrace clock.
- `platform/joystick.c`, `platform/joystick.h` — SDL2 GameController/joystick
  backend, hotplug rescan, deadzone handling and the scripted virtual pad.
- `SETUP.C`, `platform/setup_main.c` — the original DOS setup tool compiled
  against the same platform layer as `hocus-setup` (entry point renamed so
  `setup_main.c` can initialise the platform first).  `ReadJoystick()` uses the
  SDL backend instead of inline x86 assembly.
- Text-mode rendering squeezes the 16-row VGA font into the 320×200 output by
  OR-ing row pairs, keeping thin strokes and box-drawing seams intact; the
  scancode-to-ASCII table includes Esc for tools that read `getch()` directly.
- `platform/doscompat.c` — BIOS/DOS shims, keyboard queues and int 9 dispatch,
  memory/string helpers, port I/O.
- `platform/ass.c` — 140 Hz PC timer thread (`TS_*` API).
- `platform/audio.c` — Apogee Sound System API (`FX_*`/`MUSIC_*`) backed by a
  self-contained SDL2 mixer: VOC decoder, MIDI parser, software synth and
  offline MIDI renderer.
- `platform/include/` — uppercase DOS-era header shims so the original
  `#include <DOS.H>`-style includes resolve to the compatibility layer.
- `shareware/` — the 14 unmodified Hocus Pocus shareware Episode 1 files
  (including `VENDOR.DOC`) from the shareware distribution.
- `vendor/SDL2/` — SDL2 2.30.10 public headers and zlib license, used only as
  a build fallback.

## Provenance and license

- **Game source:** reconstructed by K1n9_Duk3 (2026), published under
  GNU GPL-2.0-or-later:
  <https://k1n9duk3.shikadi.net/files/modding/hocuspocussource.zip>.
  Original game code © 1994 Apogee Software, Ltd. / Moonlite Software.
- **Port changes:** Team Plunder, 2026 — GNU GPL-2.0-or-later (see `COPYING`).
- **Shareware data:** Hocus Pocus shareware Episode 1, © 1994 Apogee Software,
  Ltd.  The files under `shareware/` are byte-for-byte unmodified copies of
  the shareware release, redistributed under the terms of
  `shareware/VENDOR.DOC`; do not modify or repackage them separately from that
  notice.  Obtained from the data directory of the HocusPocus-SDL mirror at
  commit `12e533b56efded5ecdb7af84f38399b6cd094e0f`.
- **SDL2 headers:** © 1997–2024 Sam Lantinga and contributors, zlib license
  (`vendor/SDL2/LICENSE.txt`).
- **VGA font:** `platform/vga_font8x16.h` is derived from the Linux console
  font `Lat15-VGA16`, distributed under GPL-2.0 with the font embedding
  exception; attribution is included in the file header.
- **Apogee Sound System API:** interface from the reconstructed source; this
  port supplies its own SDL2 mixer implementation in `platform/audio.c`.

Hocus Pocus, Apogee and the Apogee comet logo are trademarks of their
respective owners.  This is an unofficial source port of the freely
redistributable shareware episode.
