# SwitchXMB

A launcher for Nintendo Switch in the style of the PlayStation 3 menu (XMB). A homebrew `.nro` in C++23 and
OpenGL ES 3 by rainhoop. [Русский](README.md), which is the full manual.

![The menu](docs/images/menu.png)

The pictures come from the test build on a PC; the games in them are made up.

## What it does

- Games with their real names and icons, own folders, seven views, sorting, hiding and pinning
- Covers, backgrounds and films for every game from Steam, Nintendo, SteamGridDB or the album
- Own waves drawn for this project, nine themes, PS3 `.p3t` themes and a catalogue of themezer.net
- A music player with albums, playlists and search; photos and films of the console's album
- Settings of the console in the menu: Wi-Fi, Bluetooth, controllers, data, display, sound, sleep
- Can take the place of the HOME menu (Atmosphère, experimental), with a lock screen
- Russian and English, gamepad and touch

## Installing

A console that already runs homebrew is needed.

1. Download `SwitchXMB.nro` from [Releases](https://github.com/rainhoop/SwitchXMB/releases) and copy it to
   `/switch/` on the SD card.
2. Open hbmenu by **holding R while starting any game** and choose SwitchXMB.
3. To use it in place of the HOME menu: Settings → HOME Menu. **Back up the SD card first.** If the console does not
   reach the menu twice in a row, SwitchXMB removes itself. By hand: delete
   `atmosphere/contents/0100000000001000` on a computer.

A modified system always carries the risk of a ban; SwitchXMB does not reduce it.

## Updates

Settings → SwitchXMB Update checks the releases of this repository, downloads the file and compares its size and
SHA-256. Once a day the menu looks by itself and only tells about a new version; this can be turned off there.
A new `.nro` copied to the SD card is offered as well.

## What goes to the internet

- api.github.com: the question about the latest release, with nothing but the name and version of SwitchXMB
- themezer.net: your search, only while the theme catalogue is open
- store.steampowered.com, searching.nintendo-europe.com and, with your own key, steamgriddb.com: the name of a game,
  only when you open "Artwork" or turn on automatic backgrounds

## Building

See "Сборка" in [README.md](README.md). License: GPL-3.0; other people's parts are listed in
`THIRD_PARTY_NOTICES.md`. There are no files of Sony or Nintendo in this project.
