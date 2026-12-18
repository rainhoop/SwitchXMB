# MaXMBSwitch — MaXMB, ported to the Nintendo Switch as homebrew

C++23 + OpenGL ES 3 port of [MaXMB](https://github.com/MaxiBono/MaXMB) (MIT)
to Nintendo Switch homebrew (.nro, devkitPro / libnx, Atmosphère).

MaXMB is a faithful recreation of the PlayStation 3 XrossMediaBar: the console's
own wave and HDR glare, folders as sections and items (`item.json`), the
category row, item rail, info box, clock, sounds, themes, and the built-in
Music / Photo / Video media apps. The upstream product is a Windows Tauri app
(Rust backend + HTML/CSS/JS in WebView2); there is no browser engine, Tauri or
WebGL2 on the console, so this repository re-implements the product in C++ on
top of the Switch's GLES 3.x renderer, using MaXMB's sources and behaviour as
the specification.

## Status

- **v0.1 scope:** XMB core (sections/items from folders with `item.json`,
  category row, item rail, info box, clock, navigation sounds, Original wave)
  + Music / Photo / Video media apps.
- **Current step (6):** the app screen is now the MaXMB view:
  `openxmb.switch_maxmb_app` (`xmb_app_screen` = `xmb_navigator` + `xmb_view`)
  is wired into `main.cpp` (base columns, Switch input, drill/grid/back
  navigation, action dispatch to libnx applets, resize) and the temporary
  legacy OpenXMB XMB UI is no longer compiled into the app. Background, PS3
  wave/glare, theme, boot overlay and status bar stay in the shell. Covered by
  830 host checks (including a new `maxmb_app_headless` harness at 720p and
  1080p, Mesa llvmpipe software rendering only) and a successful devkitA64
  build (`MaXMBSwitch.nro`, 12 518 276 bytes). Console hardware is not tested
  yet; installed-title (`ns`) source, game launch, library manager, media
  apps and visual fixes are next. See `PORTING_NOTES.md` for the full log.

## Layout

| Path | What |
|---|---|
| `CMakeLists.txt` | Root project (Switch toolchain only), adds `switch/` |
| `switch/CMakeLists.txt` | Switch target `MaXMBSwitch` → `build-switch/MaXMBSwitch.nro` |
| `switch/src/` | Platform layer, GLES renderer, PS3 wave (rsx_cg, ps3_lines, glare), Stage 6 shell on `xmb_app_screen`; legacy XMB screen only in host tests |
| `switch/shaders/` | GLSL ES shaders, embedded at build time |
| `switch/romfs/` | Read-only assets (font, icons, sounds, normal maps) + licenses |
| `switch/tests/`, `switch/tools/` | Host (Linux) headless harness and `run_tests.sh` |
| `THIRD_PARTY_NOTICES.md`, `LICENSE` | Attribution and GPL-3.0 license |

## Build and test

All commands run in Docker containers for this project (`maxmb-dev` for the
Switch build, `maxmb-test` for the headless suite); both mount the repository
at `/work`.

```powershell
# Switch .nro (devkitA64)
docker exec maxmb-dev bash -lc "source /opt/devkitpro/devkita64.sh && cd /work && cmake -S . -B build-switch -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=\$DEVKITPRO/cmake/Switch.cmake && cmake --build build-switch"

# Headless render tests (host GCC, Xvfb, Mesa llvmpipe; software rendering only)
docker exec maxmb-test bash -lc "cd /work && switch/tools/run_tests.sh"
```

The built NRO is `build-switch/MaXMBSwitch.nro`.

## Legal

- Homebrew only: no Sony code, keys, dumps or assets are redistributed here.
- The console's `lines.qrc` (Original wave microcode and month backgrounds) is
  **not bundled**: the user supplies their own copy in
  `sdmc:/switch/OpenXMB/lines.qrc` (the SD data directory keeps its legacy
  path for now; see `PORTING_NOTES.md`). Without it the wave falls back to the
  stand-in `ps3_wave` shaders.
- MaXMB is MIT © 2026 Maxi Bono; its third-party ports and assets keep their
  own licenses. See `THIRD_PARTY_NOTICES.md` and `switch/romfs/licenses/`.
- The Switch platform and renderer code carried over from the OpenXMB port is
  GPL-3.0; this repository as a whole is GPL-3.0 (`LICENSE`).
