# SwitchXMB — third-party notices

SwitchXMB is a PS3-style launcher for Nintendo Switch homebrew. It contains no Sony code, keys, dumps or assets. Parts of the port
are derived from the sources below; each keeps its own license.

## MaXMB

- https://github.com/MaxiBono/MaXMB — MIT License, Copyright (c) 2026 Maxi Bono.
- Source of the folders-with-`item.json` content model and of the CPU
  wave/particle simulation (`src/js/ps3wave/*`).
- MaXMB's wave styles and ports in turn carry their own notices (moyou,
  linkev/PlayStation-3-XMB, PS3 Icons + Sounds Pack); see the "Credits" and
  license files of the upstream project.

## OpenXMB (Switch port foundation)

- The Switch platform layer, GLES renderer, C++ wave simulation (`ps3_wave`),
  `rsx_cg` transpiler, `qrc` reader, `ps3_lines` (LinesController + HDR glare
  chain) in `switch/` started as the `switch/` tree
  of the GPL-3.0 OpenXMB Switch port repository.
- `src/rsx_cg.cpp` is a port of moyou's `rsx/cgbinary.cpp` + `rsx/glsl.cpp`
  (MIT).
- `src/ps3_wave.*`, `src/ps3_lines.*`, `src/qrc.*` follow the PS3 wave research
  of moyou / MaXMB / linkev (MIT).

## Assets in `switch/romfs/` (read-only, non-Sony)

- `fonts/Play-Regular.ttf` — Play font, SIL Open Font License 1.1
  (`romfs/licenses/Play-font-OFL.txt`).
- `icons/`, `sounds/` — PS3 Icons + Sounds Pack for RetroArch (XMB Menu),
  Copyright (c) 2025 Justin Rankin (JMRDev), MIT License
  (`romfs/licenses/PS3-Icons-Sounds-MIT.txt`). `icons/xmb/` and the SwitchXMB
  logo were drawn for this project.
- `third_party/puff/` — puff.c/puff.h, Copyright (C) 2002-2013 Mark Adler
  (zlib license, see file header).

## Runtime-only user data (never redistributed)

- `lines.qrc` — the user's own copy of the console's wave microcode and month
  maps; not in this repository (git-ignored under `sdmc-fake/`).

## License of this repository

GPL-3.0 (`LICENSE`), inherited from the OpenXMB Switch port code carried over
in `switch/`; MIT-licensed parts remain available under MIT as well.
