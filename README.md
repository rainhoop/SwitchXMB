<div align="center">

![SwitchXMB: the PS3 menu on your Switch](docs/images/banner.jpg)

[![Release](https://img.shields.io/github/v/release/rainhoop/SwitchXMB?style=flat-square&color=7b3fb8&label=release)](https://github.com/rainhoop/SwitchXMB/releases/latest)
[![Licence](https://img.shields.io/badge/licence-GPL--3.0-7b3fb8?style=flat-square)](LICENSE)
![Atmosphère](https://img.shields.io/badge/needs-Atmosph%C3%A8re-7b3fb8?style=flat-square)

**[Download](https://github.com/rainhoop/SwitchXMB/releases/latest)** · [Install](#install) · [HOME menu](#in-place-of-the-home-menu) · [Controls](#controls) · [Guide](#guide) · [Changes](CHANGELOG.md) · [Report a problem](https://github.com/rainhoop/SwitchXMB/issues)

</div>

SwitchXMB is a launcher for Nintendo Switch in the style of the PlayStation 3 menu (XMB). One homebrew `.nro`, written in
C++23 and OpenGL ES 3 by rainhoop.

## A quick look

<table>
<tr><td width="50%"><img src="docs/images/game.jpg" alt="A game with its cover"></td><td width="50%"><img src="docs/images/carousel.jpg" alt="The carousel"></td></tr>
<tr><td align="center"><b>Your games</b>, with covers, backgrounds and films</td><td align="center"><b>Seven views</b>: list, grids, carousel, shelf, names</td></tr>
<tr><td width="50%"><img src="docs/images/consoles.jpg" alt="A tab for GameCube games"></td><td width="50%"><img src="docs/images/player.jpg" alt="The music player"></td></tr>
<tr><td align="center"><b>28 consoles</b>, opened in emulators you installed</td><td align="center"><b>A music player</b> with playlists, queue and search</td></tr>
<tr><td width="50%"><img src="docs/images/lock.jpg" alt="The lock screen"></td><td width="50%"><img src="docs/images/settings.jpg" alt="The settings"></td></tr>
<tr><td align="center"><b>A lock screen</b> with the music that plays</td><td align="center"><b>The console's settings</b>, right in the menu</td></tr>
</table>

## Themes and waves

![Six of the built-in themes](docs/images/themes.png)

Nine built-in themes, eleven kinds of waves drawn for this project and eighteen colours. Icons of liquid glass let the waves
through. PS3 themes from `.p3t` files work too, and a [catalogue](#guide) of them is part of the menu.

## Highlights

| | |
|---|---|
| **Games** | Pin, hide, sort, or put them into folders of your own. Play time, version and size of each game |
| **Artwork** | Covers, backgrounds and films from Steam, Nintendo and SteamGridDB, with a preview and undo |
| **Into a game and back** | Icons fly past, gather in a line or turn into a tunnel, each way with its own sounds |
| **Startup films** | Thousands made for the Steam Deck: search, download, see at once |
| **Photos and films** | The console's album by day, with sound and seeking |
| **Settings** | Wi-Fi, Bluetooth, controllers, data, display, sound, time, sleep, profiles |
| **Languages** | English, Russian, Spanish, French, German, Italian, Portuguese, Polish, Ukrainian, Japanese |

## Install

You need a console that already runs homebrew (Atmosphère).

1. Download **[SwitchXMB.nro](https://github.com/rainhoop/SwitchXMB/releases/latest)** and copy it to `/switch/` on the SD card.
2. Hold **R** while starting any game to open hbmenu.
3. Choose **SwitchXMB**.

It also works from the album, but the system limits that mode. Updates come through the menu: Settings → SwitchXMB Update.

<details>
<summary><b>Open SwitchXMB instead of hbmenu</b></summary>

To open SwitchXMB instead of hbmenu, rename `/hbmenu.nro` to `/switch/hbmenu.nro` and copy `SwitchXMB.nro` as
`/hbmenu.nro`. hbmenu stays in the Apps section. "Leave SwitchXMB" then opens SwitchXMB again, so leave with the HOME button.

Settings and the key from the old folder `/switch/OpenXMB` are copied at the first start; the old folder is not changed.

</details>

<details>
<summary><b>How updates work</b></summary>

- **From the internet.** Settings → SwitchXMB Update → "Check for updates", then "Download and update". The file comes
  from the Releases page of this project; its size and SHA-256 are checked. Once a day the menu looks by itself and only
  tells about a new version; this can be turned off there.
- **From the SD card.** Copy the new `.nro` to the root, `/switch` or `/switch/SwitchXMB`, with a name that begins with
  `SwitchXMB`. The menu offers the update the next time it opens.

Your settings stay. The previous version is kept in `/switch/SwitchXMB/`. If SwitchXMB is in place of the HOME menu, the
service is updated as well and asks for a restart.

</details>

## In place of the HOME menu

Settings → HOME Menu → **Put SwitchXMB in place of the HOME menu**. After a restart it opens right away and with the HOME
button. The game is suspended meanwhile: A goes back to it, X can close it.

> [!WARNING]
> This is experimental and needs Atmosphère. **Back up the SD card first.** A modified system always carries the risk of a ban,
> and replacing the menu does not reduce it.

To get the standard menu back, use the same section of the settings. If the console does not reach the menu twice in a row,
SwitchXMB removes the replacement itself.

<details>
<summary><b>What changes, which files it writes, removing it by hand</b></summary>

While the replacement is installed:

- there are no system settings, eShop or news: they are part of the standard menu;
- homebrew from the Apps section runs in place of one of the installed games and gets its memory. The files of the game
  are not changed: a loader is put into `atmosphere/contents/<game ID>` for the start and removed right after it. Another
  game can be chosen for this in its own menu with X; it can be turned off in Settings → HOME Menu.

It writes `atmosphere/contents/0100000000001000/exefs.nsp` (a service in place of qlaunch) and
`atmosphere/contents/0100000000001013/exefs.nsp` (the loader). If another replacement is already there, it is kept
beside them and comes back when SwitchXMB is removed.

To remove it by hand: switch the console off and delete
`atmosphere/contents/0100000000001000` on a computer.

</details>

<details>
<summary><b>Music in games, the lock screen and the power button</b></summary>

Music from the player goes on in games ("Music in games" in Sound Settings). After sleep a lock screen shows the
time, date, battery and the suspended game; it can be used in games too. After 30 seconds without a button the console
goes back to sleep.

While a song plays, the power button turns only the screen off; pressing it again shows the lock screen with a small
player (L and R change the song, Y pauses). The console falls asleep by itself when the music ends, at 10% of battery or
after the time set in Sound Settings → Music with the screen off, where this can also be turned off. Without the
replacement the player's options menu (X) has "Turn the screen off".

</details>

## Controls

| Button | Action |
|---|---|
| D-pad, stick | Move |
| A / B | Choose / back |
| X or + | Options of the chosen row |
| Y | Sort the games |
| − | Game information |
| L / R | Next section; 8 rows inside a folder |
| ZL / ZR | 8 rows up / down |

In the player: A pauses, L / R change the song, left / right seek, Y shuffles, − repeats, up adds to the favourites,
down opens the queue, X the options, and B goes back to the list while the music plays on. Watching a film: A pauses,
left / right seek, L / R open the neighbouring files, B closes.

A touch chooses a row, a second one opens it, a long one shows its options.

## Guide

<details>
<summary><b>Everything it does</b></summary>

- **Games.** All installed games with their real names and icons, started with A. Pinning, hiding, your own folders,
  four sort orders, deleting. Seven folder views: a list, three grids, a carousel, a shelf and names only; each of
  your folders can have its own. The cover on the right, the icon size and the line under the name can be changed.
- **Game details.** Version, size, play time, number of starts.
- **Its own waves.** Eleven kinds: Ribbon (as on the PS3), Silk, Threads, Aurora, Tide, Dunes, Pulse, Helix, Bend,
  Haze and Breeze, with sparks, eighteen colours and a change of day and night. The cloth is lit: its folds have a
  bright and a shaded side, highlights and perspective. Drawn for this project.
- **Liquid glass.** Icons are cast in clear glass that takes the colour of the theme and lets the waves through. Menus,
  dialogs and the status panel bend the picture behind them at their edges. Clear panels with white icons are one
  setting away.
- **Themes.** Nine built-in ones with their own waves and icons, PS3 themes from `.p3t` files, your own in a folder on
  the card, "Save as a theme". Icons can come from another theme: Settings → Theme Settings → Icons.
- **Startup films.** Thousands of startup films made for the Steam Deck, from SteamDeckRepo: search, download and see
  it at once. Settings → Menu Settings → Startup film. Your own one is `startup/video.mp4`.
- **Into a game and back.** The icons and rows fly past, gather in a line, turn into a tunnel, fall one by one or drive
  apart, each with sounds of its own. Settings → Menu Settings → Into a game and back.
- **Themezer catalogue.** PS3 themes from themezer.net: browse, search, sort, download and apply in the menu.
  Settings → Theme Settings → Themezer theme catalogue.
- **Focus on the game.** The neighbouring rows are dimmed a little. This can be turned off or made stronger, with a
  blurred and dark background, in Settings → Game Settings.
- **Artwork.** A cover, background and film for every game from Steam, Nintendo, SteamGridDB or the console's
  icon, with a preview and undo. The film plays with sound on the right, in place of the cover; Y opens it full screen.
- **Console settings** in the menu: Wi-Fi search and saved networks, Bluetooth search, controllers and sensors, data
  management (archive, delete, saves), notifications, display and TV, sound, time zone, sleep, name, language and
  region. Installing firmware, setting up parental controls, stick calibration and resets stay in the standard menu.
- **Apps.** Every `.nro` on the card, the system album, the browser.
- **Users.** Choosing the profile that counts the play time, creating and editing profiles.
- **Power.** Sleep, restart and power off, with a confirmation, and a restart of SwitchXMB alone.
- **Photos and films.** Screenshots and clips of the console's album, from the card and the internal memory, by day.
  Films play with sound, pause and seeking. The system album is the first row.
- **Music.** A player with covers: albums, artists, songs, genres, favourites, your own playlists and `.m3u`, search,
  queue, repeat and shuffle. Reads the tags of MP3, FLAC, OGG, Opus, M4A, AAC, WAV, WMA, APE and AIFF. Music goes on
  when the player screen is closed, and with the screen off. Photos and music can both be hidden: Settings → Menu Settings.
- Ten languages: English, Russian, Spanish, French, German, Italian, Portuguese (Brazil), Polish, Ukrainian and
  Japanese. All but the first two are machine translations nobody has proofread yet: corrections to
  `switch/romfs/lang/*.txt` are welcome.
- Eight fonts, gamepad and touch screen.

</details>

<details>
<summary><b>Games of other consoles: folders and emulators</b></summary>

Off at first: Settings → Menu Settings → Games of older consoles. SwitchXMB brings neither games nor emulators; it shows
the files you put on the card and opens them in an emulator you installed yourself.

| Console | Folder in `/roms` | Emulator |
|---|---|---|
| NES | `nes` | RetroArch: FCEUmm, Nestopia, Mesen |
| SNES | `snes` | RetroArch: Snes9x, Mesen-S |
| Nintendo 64 | `n64` | RetroArch: Mupen64Plus-Next |
| Game Boy, Game Boy Color | `gb`, `gbc` | RetroArch: Gambatte, mGBA, SameBoy; mGBA |
| Game Boy Advance | `gba` | mGBA; RetroArch: mGBA, VBA Next |
| Nintendo DS | `nds` | melonDS, DraStic, NooDS; RetroArch: melonDS, DeSmuME |
| Nintendo 3DS | `3ds` | Dekopon |
| GameCube, Wii | `gc`, `wii` | Dolphin (dolphin-nx), Nezumiiruka |
| Wii U | `wiiu` | Cemu (Cemu-nx) |
| Virtual Boy | `virtualboy` | RetroArch: Beetle VB |
| Master System, Game Gear | `mastersystem`, `gamegear` | RetroArch: Genesis Plus GX, Gearsystem, PicoDrive |
| Mega Drive | `megadrive` | RetroArch: Genesis Plus GX, PicoDrive |
| Mega-CD, 32X | `segacd`, `sega32x` | RetroArch: Genesis Plus GX (Mega-CD), PicoDrive |
| Saturn | `saturn` | RetroArch: Yabause |
| Dreamcast | `dreamcast` | Flycast; RetroArch: Flycast |
| PlayStation | `psx` | RetroArch: PCSX ReARMed |
| PlayStation 2 | `ps2` | NetherSX2, ARMSX2-NX (`armsx2nx.nro`) |
| PSP | `psp` | PPSSPP; RetroArch: PPSSPP |
| PC Engine | `pcengine` | RetroArch: Beetle PCE, Geargrafx |
| Neo Geo Pocket, WonderSwan | `ngp`, `wonderswan` | RetroArch: Beetle NeoPop, RACE; Beetle WonderSwan |
| Atari 2600, Lynx, Jaguar | `atari2600`, `atarilynx`, `atarijaguar` | RetroArch: Stella; Handy, Beetle Lynx; Virtual Jaguar |
| Arcade | `arcade` | RetroArch: FinalBurn Neo, MAME 2003-Plus |

[tico](https://github.com/ticohq/tico) works too, for every console it has a module for: modules installed in tico are found by
themselves, and games in `/tico/roms` get their tabs.

"Where the games go" in the same settings shows the folder, the types of files and the emulator of each console. How well the
younger consoles run depends on the emulator; some of them need a BIOS from your own console. A Wii U game may also be a folder with
`code`, `content` and `meta`. A `.cia` for the 3DS is not
listed: it is a package to install, not a game to open.

Games elsewhere on the card are found too, except archives, `.chd`, `.cue` and `.pbp` files outside of a folder named after the
console. The whole card is searched the first time and with "Look again".

A console gets a tab once it has games. X → Emulator chooses another one for the whole console. A cover is a picture with the
name of the game beside it or in `images/`, a box art RetroArch has downloaded, one SwitchXMB downloads by itself, or one from X → Artwork. Discs listed in an
`.m3u` file are one game.

</details>

<details>
<summary><b>Your own files: covers, films, music, wallpapers</b></summary>

Everything is in `/switch/SwitchXMB/` on the SD card. The folders are made at the first start.

| Path | What for |
|---|---|
| `wallpapers/` | Pictures and videos (up to 2560×1440) for the background of the menu, and wallpaper folders with a `project.json` |
| `themes/<Name>.p3t` | A PS3 theme, see below |
| `themes/<Theme>/theme.txt` | Your own theme, see below |
| `titles/<game ID>/icon.png` or `.jpg` | Cover of a game |
| `titles/<game ID>/background.png` or `.jpg` | Background of a game |
| `titles/<game ID>/video.mp4`, `.webm`, `.mkv` | Film of a game, best at 480p. The sound comes from the file or from `video.m4a` beside it |
| `titles/<game ID>/music.ogg`, `.mp3`, `.flac`, `.wav` | Music of a game |
| `content/<Section>/` | Your own section of the menu: folders with `item.json` as in MaXMB |
| `music/` (and `/music` in the root of the card) | The Music section. The cover comes from the file or from `cover.jpg` beside it |
| `playlists/` | Playlists made in SwitchXMB, as `.m3u8` |
| `logs/` | Logs of the menu and the service, crash reports |

The ID of a game is in its options, under "Information".

What you choose in "Artwork" is kept beside these files as `picked_icon`, `picked_background` and `picked_video` and is
used first. Your own files are not changed: "Standard" brings them back.

</details>

<details>
<summary><b>PS3 themes</b></summary>

Put a `.p3t` file into `/switch/SwitchXMB/themes/` and open Settings → Theme Settings → Theme. The file is unpacked once into a
folder of the same name. You can also just leave it there: it is unpacked at the next start.

The background, icons, menu sounds, name and the picture for the list are taken over. The colours are matched to the
picture of the theme. Its font and pointer are not used. Dynamic themes made of video frames show an animated
background. A theme with a real 3D scene shows that scene in motion; only figures moved by bones stand still. Themes
unpacked by a version before 1.13 are unpacked again once. SwitchXMB contains no themes by Sony.

</details>

<details>
<summary><b>Your own theme</b></summary>

A folder in `/switch/SwitchXMB/themes/` with a file `theme.txt`. No line is required.

```
name=My theme
top=#001413        colour at the top
bottom=#00584a     colour at the bottom
wave=#3fd9bd       colour of the waves
ink=#ffffff        colour of the text and icons
waves=ribbon       ribbon, silk, threads, aurora, tide, dunes, pulse,
                   helix, bend, smoke, breeze, none
speed=100          0–200
brightness=100     40–140
sparks=1           0 or 1
panels=glass       glass (with blur) or classic
status=frame       frame, clock, ring or line
icons=color        the icons in icons/ have colours; without this line they are painted in ink
icon_set=          folder of another theme to take icons from, or standard
```

Leave the explanations on the right out of the real file. Beside it you can put `background.png` or `.jpg`,
`preview.png` for the list of themes, a folder `icons/` (names as in `switch/romfs/icons/`) and a folder `sounds/`
(`up`, `down`, `ok`, `cancel`, `notice`, `launch` as `.ogg` or `.wav`).

</details>

<details>
<summary><b>What goes to the internet</b></summary>

Once a day and with "Check for updates" the menu asks api.github.com about the latest release. The request holds
nothing but the name and version of SwitchXMB. The daily check can be turned off: Settings → SwitchXMB Update.

The list of startup films contacts steamdeckrepo.com only when you have opened it, and sends the words of your search;
some films come from i.imgur.com. The films belong to their authors.

The theme catalogue contacts themezer.net only when you have opened it, and sends the words of your search. Themes
belong to their authors; 18+ themes are not shown.

The name of a game is sent only when you open "Artwork" or turn on "Download backgrounds". It goes to
store.steampowered.com, searching.nintendo-europe.com and, with your own key, steamgriddb.com.

With the tabs of older consoles on, "Download covers" sends the names of the files that have no cover to steamgriddb.com
(with your key) and asks thumbnails.libretro.com for the box art. It can be turned off beside the tabs.

</details>

<details>
<summary><b>Limits</b></summary>

- Without the HOME menu replacement SwitchXMB is an ordinary app: the HOME button opens the standard menu.
- Firmware updates, setting up parental controls, data transfer and the eShop always stay in the standard HOME menu.
- The console applies some settings only after a restart.
- Music plays while SwitchXMB is open. It stops when a game starts, unless SwitchXMB is in place of the HOME menu.
- Films are decoded by the processor, on one core. Files larger than 1080p do not open.

</details>

<details>
<summary><b>Building</b></summary>

You need devkitPro (devkitA64, libnx) and the packages `switch-mesa`, `switch-sdl2`, `switch-sdl2_image`,
`switch-sdl2_mixer`, `switch-ffmpeg`, `switch-curl`, `switch-jansson`, `switch-freetype`, `switch-harfbuzz`,
`switch-libpng` and `switch-libjpeg-turbo`. These are the commands for the containers the project is built in:

```powershell
docker exec switchxmb-dev bash -lc 'source /opt/devkitpro/devkita64.sh && cd /work && cmake -S . -B build-switch -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake && cmake --build build-switch'
docker exec switchxmb-test bash -lc 'cd /work && switch/tools/run_tests.sh'
```

The result is `build-switch/SwitchXMB.nro`. `switch/tools/release.sh` prepares the files for the Releases page. The
tests draw in software, without a console.

</details>

## Something does not work?

[Open an issue](https://github.com/rainhoop/SwitchXMB/issues) and say which firmware, Atmosphère version and sysmodules you use. Please attach the logs:
they are in `/switch/SwitchXMB/logs/`: `menu.txt` of the menu, `crash.txt` with its
crashes and `home.log` of the service. Settings → Menu Settings → Logs turns them
off.

## Licences

The code is GPL-3.0 (`LICENSE`); other people's parts are listed in `THIRD_PARTY_NOTICES.md`. There are no files of Sony
or Nintendo in this project.
