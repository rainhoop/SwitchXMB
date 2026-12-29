#!/usr/bin/env bash
# Draws the pictures of README.md into docs/images/, in the test container after
# run_tests.sh has built everything. The games and songs in them are invented.
# readme_art.js then makes the banner and the page of themes from them.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
BUILD="$ROOT/build-switch-test"
WORK=$BUILD/readme
OUT="$WORK/shots"
mkdir -p "$WORK" "$OUT"
XMB_WITH_MEDIA=1 XMB_WITH_ROMS=1 XMB_WITH_YOUNG=1 "$ROOT/switch/tests/setup_sandbox.sh" "$WORK/card"
data="switch/SwitchXMB"
(
  cd "$WORK/card/sdmc:"
  for i in 0 1 2 3 4 5 6 7 8 9; do convert "$ROOT/switch/tests/covers/$i.jpg" "icons/$i.png"; done
  rm -rf "$data"/titles/* "$data"/content/*
  mkdir -p roms/gc/images

  for name in "Cosmic Flight 2" "Night Train" "The Lost Island" "Super Racer 8 Deluxe" "Forest Walk"; do
    : >"roms/gc/$name.rvz"
    case $name in Cosmic*) i=2 ;; Night*) i=9 ;; The*) i=0 ;; Super*) i=1 ;; *) i=7 ;; esac
    cp "$ROOT/switch/tests/covers/$i.jpg" "roms/gc/images/$name.jpg"
  done
  rm -f "roms/gc/Moth Parade (USA).rvz"
  n=1
  for title in "First Snow" "Long Road" "Lights over the River"; do  # the songs of the lock screen
    file="music/Северный ветер/0$n.mp3"
    ffmpeg -v error -y -i "$file" -map 0 -c copy -metadata title="$title" -metadata artist="Quiet Shore" -metadata album="North Wind" "$WORK/song.mp3"
    mv "$WORK/song.mp3" "$file"
    n=$((n + 1))
  done
)
# shot NAME "config lines" [arguments of the harness], the script on stdin
shot() {
  local name=$1 config=$2 card="$WORK/$1"
  shift 2
  rm -rf "$card"
  cp -a "$WORK/card" "$card"
  printf 'language=2\nstartup_mode=0\nlogs=0\n%b' "$config" >"$card/sdmc:/$data/config.txt"
  cat >"$WORK/$name.txt"
  (cd "$card" && XMB_ENGLISH=1 LP_NUM_THREADS=2 xvfb-run -a -s "-screen 0 1920x1080x24" "$BUILD/launcher_headless" --width "${WIDTH:-1280}" --height "${HEIGHT:-720}" \
    --titles 10 --out "$OUT" --script "$WORK/$name.txt" "$@" 2>&1 | grep -aE '^FAIL|^RESULT' | sed "s/^/$name: /")
}
# The look of a built-in theme, as if it had been chosen.
theme() {
  local file="$ROOT/switch/romfs/themes/$1/theme.txt" n=0 one
  value() { sed -n "s/^$1=//p" "$file" | tr -d '\r'; }
  for one in ribbon silk threads aurora none tide dunes pulse helix bend smoke breeze; do
    [ "$one" = "$(value waves)" ] && break
    n=$((n + 1))
  done
  printf 'theme=romfs:/themes/%s\\ncolor=100\\nwaves=%s\\nwave_speed_pct=%s\\nwave_brightness=%s\\nparticles=%s\\n' \
    "$1" "$n" "$(value speed)" "$(value brightness)" "$(value sparks)"
}
one_theme() {  # NAME ROW
  printf 'settle\nhold up 20\nsettle\npress down %s\nsettle\nwait 3\nshot theme_%s\n' "$2" "$1" |
    shot "theme_$1" "photo_tab=1\nmusic_tab=1\n$(theme "$1")"
}
# The start of the menu: the waves alone, behind the banner.
printf 'wait 1.2\nwait 1\nshot start\n' | WIDTH=1920 HEIGHT=1080 shot start "$(theme neon)startup_mode=1\n" &
shot menu 'photo_tab=1\nmusic_tab=1\n' <"$ROOT/switch/tests/scripts/readme.txt" &
one_theme neon 5 &
one_theme ocean 1 &
one_theme sakura 6 &
wait
one_theme emerald 8 &
one_theme sunset 2 &
one_theme night 10 &
one_theme aurora 3 &
wait
printf 'settle\nhold up 20\nsettle\npress a\nsettle\npress right 4\nsettle\nwait 2\nshot carousel\n' | shot carousel "photo_tab=1\nmusic_tab=1\ngame_view=5\n$(theme ocean)" &
printf 'settle\nwait 1\npress right 2\nsettle\nexpect roms-gc:\npress down 1\nsettle\nwait 2\nshot consoles\n' |
  shot consoles "rom_tabs=1\nphoto_tab=0\nmusic_tab=0\n$(theme emerald)" --home 1 &
printf 'settle\nwait 1\npower\nwait 0.5\npower\nwait 2\nexpect locked\nshot lock\n' | shot lock "music_repeat=1\n$(theme neon)" --home music &
wait
for name in game carousel consoles player lock settings; do convert "$OUT/$name.png" -quality 90 "$ROOT/docs/images/$name.jpg"; done
