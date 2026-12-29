# SwitchXMB — third-party notices

SwitchXMB is a PS3-style launcher for Nintendo Switch homebrew. It contains no Sony code, keys, dumps or assets. Parts of the port
are derived from the sources below; each keeps its own license.

## MaXMB

- https://github.com/MaxiBono/MaXMB — MIT License, Copyright (c) 2026 Maxi Bono.
- Source of the folders-with-`item.json` content model (`src/maxmb/`).
- The layout of `.p3t` theme files was learned from its `p3t.rs`, itself adapted
  from DeckyXMB by Callum Bell (BSD 3-Clause). `src/launcher/p3t.cpp` is our own
  code and ships with no theme file.

## OpenXMB (Switch port foundation)

- The GLES renderer (batches, text, render targets) in `switch/src/` started as
  the `switch/` tree of the GPL-3.0 OpenXMB Switch port repository. Its wave and
  Sony microcode parts are gone; the waves and the glass are this project's own.

## HOME menu replacement (`switch/home/`)

- `loader/` — nx-hbloader (https://github.com/switchbrew/nx-hbloader), Copyright
  2017-2018 nx-hbloader Authors, ISC License (`switch/home/loader/LICENSE.md`).
  Changed to open SwitchXMB and to end the process when an app closes.
- `home_main.cpp` — written for this project. The order of system calls a HOME
  menu has to make follows sSystem of sLaunch
  (https://github.com/SKY1XS/slaunch-xmb-remastered), GPL-3.0. So does the idea of
  running homebrew in the place of an installed game to give it full memory.

## Interfaces described by others

- The layout of a Wi-Fi scan row (nifm commands 35 and 47) in `platform_switch.cpp` was
  learned from the sources of the Eden emulator, GPL-3.0. No code was taken.
- The shape of nifm command 35 comes from the SwIPC notes (https://github.com/reswitched/SwIPC)
  and switchbrew.org.
- The lines of "Save power while asleep" for `system_settings.ini` come from
  https://github.com/Atmosphere-NX/Atmosphere/issues/2528.
- The theme catalogue uses the public API of themezer.net. Themes belong to their
  authors; none is part of this repository.
- Startup films of the Steam Deck come from the list of steamdeckrepo.com. The films belong to their
  authors; none is part of this repository.

## Linked libraries

- FFmpeg 7.1 (devkitPro `switch-ffmpeg`, built with `--enable-gpl`): GPL.
- SDL2, SDL2_image, SDL2_mixer, FreeType, HarfBuzz, libpng, libjpeg-turbo, libcurl, jansson, Mesa and
  libnx from devkitPro under their own licenses.

## Assets in `switch/romfs/` (read-only, non-Sony)

- `fonts/Play-Regular.ttf` — Play font, SIL Open Font License 1.1
  (`romfs/licenses/Play-font-OFL.txt`).
- `fonts/Exo2.ttf`, `Rubik.ttf`, `Montserrat.ttf`, `Comfortaa.ttf`, `Jura.ttf` and `FiraSans-Regular.ttf` —
  SIL Open Font License 1.1, unchanged files from https://github.com/google/fonts. Copyright lines and licenses:
  `romfs/licenses/<name>-font-OFL.txt`.
- `icons/`, `sounds/` — PS3 Icons + Sounds Pack for RetroArch (XMB Menu),
  Copyright (c) 2025 Justin Rankin (JMRDev), MIT License
  (`romfs/licenses/PS3-Icons-Sounds-MIT.txt`). `sounds/*_go.ogg` and `sounds/*_home.ogg` are made by
  `switch/tools/way_sounds.js` for this project. `icons/xmb/`, `icons/roms/` and the SwitchXMB
  logo were drawn for this project. `themes/*/icons/` and `icon_sets/` are restyled from these
  shapes by `switch/tools/icon_styles.cpp`, under the same license.
- `third_party/puff/` — puff.c/puff.h, Copyright (C) 2002-2013 Mark Adler
  (zlib license, see file header).

## License of this repository

GPL-3.0 (`LICENSE`), inherited from the OpenXMB Switch port code carried over
in `switch/`; MIT-licensed parts remain available under MIT as well.
