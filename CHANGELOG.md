# Changes

The section of a version becomes the description of its release on GitHub. The menu shows its first lines under
"What is new".

## 1.17.2

- As the HOME menu: two consoles froze after pressing HOME in a game (issue 3). The menu no longer speeds up the processor
  while it opens over a game, which may be the reason. If it still happens, the logs now show the step where it stops
- Hold R and press A on "Open the system album": the Homebrew Menu opens there, in applet mode when SwitchXMB is the HOME
  menu. It needs hbmenu.nro in the root of the card

## 1.17.1

- Games of older consoles open in tico too: its modules in /tico/modules are found by themselves, and games in /tico/roms
  are listed. With several emulators for a console, choose one with X on a game → Emulator. Closing a game brings
  SwitchXMB back when it is the HOME menu, after "HOME Menu" → "Update"
- Menu size: large icons and letters, as on the PSP. In the settings of the menu

## 1.17.0

- As the HOME menu: collections such as Hotline Miami Collection close their first program to open the chosen game, and the
  menu took that for the end of the game. After that games and the HOME button did not work until a restart. Now the menu
  waits for the next program (issue 3)
- A game that does not react is closed in half the time
- The Apps category can be hidden in the settings of the menu. Apps you put on your own tabs stay there

## 1.16.10

Everything new since 1.16.7.

- Your own tabs: press X on a game or an app and choose "Add to a tab", or make one in the settings under "Your own
  tabs". Every tab has its own name and icon
- Trophies: your RetroAchievements games, their progress and achievements on a tab of their own, and the ones you have just
  earned when you come back from a game. Add your name and Web API key in the settings under "RetroAchievements"; the tab
  can be switched off there
- The search for covers, backgrounds and films no longer takes a sequel or a spin-off for the game: "Minecraft" used to
  get the pictures of "Minecraft Dungeons II"
- "Another game…" in the list of pictures: choose one of the similar games that were found, or type another name
- As the HOME menu on firmware 23: when the console does not hand the screen over after the HOME button, the menu asks
  again instead of staying dark. Written for the reports in issue 3, not confirmed on that firmware yet
- As the HOME menu, `home.log` says more about the start and the end of a game, for the reports of games that do not open

## 1.16.7

- The HOME menu and the service behind it no longer keep the console's time service open. It has few places for all programs
  together, and next to several sysmodules the menu could end before it began, and other homebrew with error 2345-0038
- When the menu ends before it begins, `menu.txt` and `home.log` say why

## 1.16.6

- More consoles in "Games of older consoles": Nintendo 3DS (Dekopon), PlayStation 2 (NetherSX2, ARMSX2-NX), GameCube and Wii
  (Dolphin, Nezumiiruka), Wii U (Cemu), and with RetroArch Mega-CD, 32X, Saturn, PC Engine, Neo Geo Pocket, WonderSwan, Virtual
  Boy, Atari 2600, Lynx, Jaguar and arcade
- DraStic and NooDS open Nintendo DS games, Flycast opens Dreamcast games without RetroArch
- "Where the games go" lists every console with its folder, types of files and emulator
- Homebrew started in place of a game gets as much address space as with R held, which Cemu needs

## 1.16.5

Everything new since 1.15.10.

- Tabs of older consoles for your own game files, off at first: Settings, Menu Settings, "Games of older consoles". Games
  in `/roms` or elsewhere on the SD card appear by console, with covers, backgrounds and films like other games
- They open in an emulator you have installed: RetroArch, mGBA, melonDS or PPSSPP. SwitchXMB brings neither games nor
  emulators
- Covers of these games are downloaded by themselves: from SteamGridDB with your key, else from the box art of libretro.
  "Download covers" beside the tabs turns it off
- The cover carousel is new: the chosen cover stands large in the middle, the others get smaller and darker to the sides.
  Covers that are not square keep their shape
- Motion sensors of controllers can be calibrated: Settings, Controllers and Sensors. Sticks are still calibrated in the
  standard HOME menu
- Fixed: setting the date and time by hand (error 2116-0990)
- Fixed: pressing HOME while homebrew keeps the SD card busy could restart the console into the standard HOME menu. The
  menu gets more time, and if it still does not open, the game or homebrew comes back
- Fixed: "All pictures" restarted the menu when the album held hundreds of screenshots
- Three log files instead of one for every day and every crash: `menu.txt`, `home.log` and `crash.txt`. The old ones are
  removed

## 1.15.10

- Choosing a wallpaper no longer stops the menu for half a second: the folder on the card is read once, when the list
  opens
- A video wallpaper stops less often after several changes in a row. Pictures that are not on the screen give up their
  memory first

## 1.15.9

- Smooth wave edges come back. After a few refusals of memory the menu stopped trying; now it draws the waves in strips,
  which need a quarter of the memory, and goes on trying
- Video wallpapers no longer stand still for a minute when memory is short, and changing them does not stop the menu. The
  3D scene or moving background of a theme gives its memory back while another wallpaper covers it
- "Create user" did not open while a game was suspended (error 2345-0048). The menu now offers to close the game first
- System windows such as the keyboard have the menu behind them, not the system window opened before

## 1.15.8

- Fixed: in place of the HOME menu, themes and pictures stopped loading after the console was put into the dock or taken
  out with the menu open. The menu now keeps the resolution it was opened with, and takes the one of the new screen the
  next time it opens
- A video wallpaper that the console decodes too slowly runs a little slower. It used to jump, with two or three pictures
  a second
- After switching themes quickly, a background that arrived only in part is loaded again. The screen could show a half of
  one theme and a half of another
- The 3D scene of a PS3 theme is tried again when memory is short, and drawn smaller if it has to be, instead of standing
  still on a television
- Leaving "Create user" or the choice of a user icon without a choice is no longer reported as error 2124-0001
- Fewer and shorter logs: one file a day for the last 7 days, a line a minute instead of every ten seconds, repeated
  lines are counted

## 1.15.7

- Fixed: in place of the HOME menu on a television, themes and waves did not load and the menu crashed, until the
  standard menu came back. 1920x1080 left it almost no memory; it now draws in 1600x900 there. Opened with the memory of a
  game it still draws in 1920x1080
- Fixed: the menu could crash when the console was put into the dock
- When there is no memory for the glass of a panel, the panel opens without it instead of crashing

## 1.15.6

- Fixed: with music on, the console went to sleep by itself right after leaving a game, if the power button had turned
  the screen off with music before. The lock screen after that sleep did not answer to the buttons

## 1.15.5

- Fixed: the menu could crash when video wallpapers were changed quickly and memory was short
- Fixed: "Change nickname" of a profile crashed the console. The name is now asked for with the console's keyboard and
  saved by the menu itself, the window that failed is not used any more

## 1.15.4

- The logs have a folder of their own, `/switch/SwitchXMB/logs/`, with a file for each of the last 20 starts and for each
  crash. Before, only the last two starts were kept
- Settings → Menu Settings → Logs turns them off
- Every folder for your files (`wallpapers`, `startup`, `themes`, `music` and the others) is made at the start

## 1.15.3

- Three new status bars without a frame: Large clock, Charge ring and Charge line. They replace "Plain" and "Strip";
  the PS3 frame stays as it was
- Settings → Menu Settings → Status bar. In a theme: `status=frame`, `clock`, `ring` or `line`

## 1.15.2

- The suspended game or app stands out in every view: a mint frame that breathes slowly and a sign in the corner
- Far fewer hitches when new texts appear: the font is read into memory once instead of from the card for every letter

## 1.15.1

- Back from a game or an app, the cursor stands on it, in its folder too
- "Fly past" is the standard way into a game and back
- Fewer hitches: letters are drawn much faster, and the menu no longer waits for the card when it looks for pictures
  and videos of a game, ends a video, saves settings or loads sounds

## 1.15.0

- Five ways into a game and back, with sounds: Fly past, Line, Tunnel, Cascade, Parting. The icons and rows of the menu
  move by themselves; any button cuts the way back short
- Settings → Menu Settings → "Into a game and back". The fade to black stays the standard

## 1.14.2

- Video wallpapers and the list of wallpapers take less memory, so a video keeps playing more often while a game is suspended
- Choosing a video no longer fails with "could not be read" when the console is short of memory

## 1.14.1

- A video wallpaper gives its memory back when the console runs short, instead of the menu closing; its last picture stays
- The crash report holds the last lines of the log

## 1.14.0

- Theme Settings → Wallpapers replaces "Background picture": videos, scenes and pictures from the folder `wallpapers/`, and album screenshots
- Video wallpapers move behind the menu, up to 2560×1440; they rest on the lock screen and while a game is started
- Scenes become a still picture put together from their layers; web pages and programs do not work on the console

## 1.13.0

- 3D scenes of PS3 themes move: models, lights, rain, water (a few scenes still show a still picture)
- Fixed "Not enough memory" when a theme is loaded, and backgrounds that did not appear
- Liquid glass icons in the colour of the theme, and glass panels with straight corners that bend the picture behind them
- Music with the screen off, and a small player on the lock screen (Sound Settings, can be turned off)
- Startup films of the Steam Deck from SteamDeckRepo (Menu Settings → Startup film)
- Album pictures are no longer offered as the background of a game
- "Close the game" closes it at once, without another question
- The theme catalogue scrolls more smoothly
- "Restart SwitchXMB" beside the restart of the console
- Author and repository in the system information

## 1.12.0

- The menu speaks Spanish, French, German, Italian, Portuguese, Polish, Ukrainian and Japanese too
- Six more fonts, and the font changes at once: Exo 2, Rubik, Montserrat, Comfortaa, Jura, Fira Sans
- Games keep their names in the language of the console
- The console no longer turns off if the SD card is slow to answer after sleep
- The HOME menu log says when and why the console went to sleep

## 1.11.0

- Updates from GitHub, right in the settings
- Theme backgrounds appear even when memory is short
- Unpacking a large theme no longer closes the menu
- Music goes on from the same place after the lock screen
- The menu takes less memory
- Themezer themes are downloaded straight to the card

## 1.10

- Sleep no longer drains the battery; the lock screen is ready before the console wakes up
- Updates from the SD card
- The picture of a 3D theme as the background, theme previews in full screen
- "Glass" icons, sorting of apps
- Bluetooth leads to the system's controller window

## 1.9

- Themezer theme catalogue
- Search for Wi-Fi networks and Bluetooth devices
- Carousel, shelf and other folder views, waves with depth

## 1.8

- Console settings inside the menu
- A lock screen with a clock

## 1.7

- Full memory for apps, music in games

## 1.6

- SwitchXMB in place of the HOME menu (needs Atmosphère)

## 1.5

- A music player, an album with photos and films

## 1.0–1.4

- A menu in the style of the PS3, its own waves, `.p3t` themes, covers, backgrounds and films for games
