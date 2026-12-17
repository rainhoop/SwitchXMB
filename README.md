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
- **Current step (5):** the XMB view model (`xmb_view_model`: display list of
  the category row, item rows, drill anchors/back arrows/parent ghosts, picture
  grid with highlight frame, labels and content-information panel, with
  `sys:` icons mapped to the repository's own romfs icons) and the
  renderer-backed `xmb_view` module (7 text styles, persistent texture and
  shaped-text caches, prepared scenes, no allocation while drawing). Covered
  by 276 host unit checks and a software-rendered headless harness capturing
  the view at 720p and 1080p. Still built on top of the earlier steps; `main`
  does not call the new view yet, so the temporary legacy OpenXMB UI remains
  active. See `PORTING_NOTES.md` for the full log.

## Layout

| Path | What |
|---|---|
| `CMakeLists.txt` | Root project (Switch toolchain only), adds `switch/` |
| `switch/CMakeLists.txt` | Switch target `MaXMBSwitch` → `build-switch/MaXMBSwitch.nro` |
| `switch/src/` | Platform layer, GLES renderer, PS3 wave (rsx_cg, ps3_lines, glare), temporary UI |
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
