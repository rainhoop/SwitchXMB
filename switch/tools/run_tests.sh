#!/usr/bin/env bash
# All Linux checks: shaders, unit tests and the scripted launcher runs.
#
#   docker exec switchxmb-test bash -lc "cd /work && switch/tools/run_tests.sh"
#
# Pictures land in docs/screenshots/<height>/ (not in git). They are drawn by
# Mesa llvmpipe, so they say nothing about speed on a real console.
set -u
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
BUILD="$ROOT/build-switch-test"
SHOTS="$ROOT/docs/screenshots"
SANDBOX="$BUILD/sandbox"
checks=0
failed=0

# Counts the PASS/FAIL lines of a log and shows the failures.
count() {
  local log=$1 code=$2 name=$3
  local pass bad
  pass=$(grep -c '^PASS' "$log")
  bad=$(grep -c '^FAIL' "$log")
  if [ "$code" -ne 0 ] && [ "$bad" -eq 0 ]; then
    bad=1
    tail -15 "$log"
  fi
  checks=$((checks + pass + bad))
  failed=$((failed + bad))
  grep '^FAIL' "$log"
  printf '%-34s %3d passed, %d failed\n' "$name" "$pass" "$bad"
}

mkdir -p "$BUILD/logs"
for shader in "$ROOT"/switch/shaders/*; do
  if glslangValidator "$shader" >"$BUILD/logs/shader.log" 2>&1; then
    echo "PASS  ${shader##*/}"
  else
    echo "FAIL  ${shader##*/}"
  fi
done >"$BUILD/logs/shaders.log"
count "$BUILD/logs/shaders.log" 0 "shaders"

if ! { cmake -S "$ROOT/switch/tests" -B "$BUILD" -G Ninja && cmake --build "$BUILD"; } \
    >"$BUILD/logs/build.log" 2>&1; then
  grep -E 'error|FAILED' "$BUILD/logs/build.log" | head -20
  echo "RESULT: FAIL (build)"
  exit 1
fi

"$ROOT/switch/tests/setup_sandbox.sh" "$SANDBOX"
rm "$SANDBOX/sdmc:/switch/SwitchXMB/config.txt"  # a fresh start
(cd "$SANDBOX" && "$BUILD/launcher_tests") >"$BUILD/logs/unit.log" 2>&1
count "$BUILD/logs/unit.log" $? "launcher_tests"
cp "$SANDBOX/sdmc:/switch/SwitchXMB/themes/Sample.p3t" "$BUILD/sample.p3t"  # for the themes run
cp "$SANDBOX/sdmc:/switch/SwitchXMB/Flip.p3t" "$BUILD/moving.p3t"
rm -rf "$BUILD/stage-theme"
cp -r "$SANDBOX/sdmc:/switch/SwitchXMB/themes/Real" "$BUILD/stage-theme"
rm -rf "$BUILD/home-card"
"$BUILD/home_tests" "$BUILD/home-card" >"$BUILD/logs/home.log" 2>&1
count "$BUILD/logs/home.log" $? "home_tests"
"$BUILD/updates_tests" >"$BUILD/logs/updates.log" 2>&1
count "$BUILD/logs/updates.log" $? "updates_tests"
rm -rf "$BUILD/content-fixture"
"$BUILD/maxmb_content_tests" "$BUILD/content-fixture" >"$BUILD/logs/content.log" 2>&1
count "$BUILD/logs/content.log" $? "maxmb_content_tests"

ffmpeg -y -v error -f lavfi -i testsrc2=size=854x480:rate=30:duration=1 -pix_fmt yuv420p \
  -c:v libx264 -an -movflags frag_keyframe+empty_moov "$BUILD/loop.mp4"
# The sound sits in a file of its own, as Steam trailers have it.
ffmpeg -y -v error -f lavfi -i sine=frequency=440:duration=1 -c:a aac \
  -movflags frag_keyframe+empty_moov "$BUILD/loop.m4a"
"$BUILD/video_tests" "$BUILD/loop.mp4" >"$BUILD/logs/video.log" 2>&1
count "$BUILD/logs/video.log" $? "video_tests"

XMB_WITH_MEDIA=1 "$ROOT/switch/tests/setup_sandbox.sh" "$SANDBOX"
(cd "$SANDBOX" && "$BUILD/music_tests") >"$BUILD/logs/music.log" 2>&1
count "$BUILD/logs/music.log" $? "music_tests"

# run NAME SCRIPT WIDTH HEIGHT [harness arguments]
# Four at a time, each in a sandbox of its own; collect() counts them in order.
JOBS=${JOBS:-4}
export LP_NUM_THREADS=${LP_NUM_THREADS:-4}
names=()
run() {
  while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n || true; done
  names+=("$1")
  run_one "$@" &
}
collect() {
  wait
  local name
  for name in "${names[@]}"; do
    count "$BUILD/logs/$name.log" "$(cat "$BUILD/logs/$name.code")" "$name"
    rm -rf "$BUILD/sandboxes/$name" "$BUILD/logs/$name.code"
  done
  names=()
}
run_one() {
  local name=$1 script=$2 width=$3 height=$4
  local SANDBOX="$BUILD/sandboxes/$1"
  shift 4
  mkdir -p "$BUILD/sandboxes"
  "$ROOT/switch/tests/setup_sandbox.sh" "$SANDBOX"
  [ -n "${CONFIG:-}" ] && printf "$CONFIG" >"$SANDBOX/sdmc:/switch/SwitchXMB/config.txt"
  [ -n "${LIBRARY:-}" ] && printf "$LIBRARY" >"$SANDBOX/sdmc:/switch/SwitchXMB/library.txt"
  if [ -n "${PS3_THEME:-}" ]; then
    mkdir -p "$SANDBOX/sdmc:/switch/SwitchXMB/themes"
    cp "$BUILD/sample.p3t" "$SANDBOX/sdmc:/switch/SwitchXMB/themes/"
    cp "$BUILD/moving.p3t" "$SANDBOX/sdmc:/switch/SwitchXMB/themes/Zmoving.p3t"
  fi
  if [ -n "${STAGE_THEME:-}" ]; then
    mkdir -p "$SANDBOX/sdmc:/switch/SwitchXMB/themes"
    cp -r "$BUILD/stage-theme" "$SANDBOX/sdmc:/switch/SwitchXMB/themes/Real"
  fi
  mkdir -p "$SHOTS/$height"
  (cd "$SANDBOX" && xvfb-run -a -s "-screen 0 1920x1080x24" "$BUILD/launcher_headless" \
    --width "$width" --height "$height" --out "$SHOTS/$height" \
    --script "$ROOT/switch/tests/scripts/$script.txt" "$@") >"$BUILD/logs/$name.log" 2>&1
  echo $? >"$BUILD/logs/$name.code"
}

run tour-720 tour 1280 720
run tour-1080 tour 1920 1080
run games-720 games 1280 720
run fonts-720 fonts 1280 720
# Every translation, the pictures in docs/screenshots/languages/<code>/
python3 "$ROOT/switch/tools/languages.py" check >"$BUILD/logs/languages.log"
count "$BUILD/logs/languages.log" $? "languages"
language=2
for code in en es fr de it pt pl uk ja; do
  mkdir -p "$SHOTS/languages/$code"
  XMB_LANGUAGE=$language run "language-$code" languages 1280 720 --out "$SHOTS/languages/$code"
  language=$((language + 1))
done
XMB_WITH_MEDIA=1 run media-720 media 1280 720
XMB_WITH_MEDIA=1 run album-r-720 album_r 1280 720
XMB_WITH_MEDIA=1 run player-720 player 1280 720
XMB_WITH_MEDIA=1 XMB_SHOTS=1000 run album-720 album 1280 720
CONFIG='startup_mode=2\nphoto_tab=0\nmusic_tab=0\n' run startup-720 startup 1280 720
run settings-720 settings 1280 720
run users-720 users 1280 720
XMB_WITH_MEDIA=1 run wallpapers-720 wallpapers 1280 720
for way in 1 2 3 4 5; do
  mkdir -p "$SHOTS/ways/$way"
  CONFIG="launch_way=$way\ngame_view=$way\n" run "ways-$way" ways 1280 720 --out "$SHOTS/ways/$way"
  CONFIG="launch_way=$way\n" run "ways-home-$way" ways_home 1280 720 --home 0100000000012000 --out "$SHOTS/ways/$way"
done
run ways-choice-720 ways_choice 1280 720
run splash-720 splash 1280 720
PS3_THEME=1 run catalogue-720 catalogue 1280 720
PS3_THEME=1 run themes-720 themes 1280 720
XMB_FREE_MB=8 run tour-low-memory tour 1280 720
run console-720 console 1280 720
XMB_WITH_MEDIA=1 run artwork-720 artwork 1280 720
run tabs-720 tabs 1280 720
XMB_WITH_TROPHIES=1 run trophies-720 trophies 1280 720
run system-720 system 1280 720
run home-720 home 1280 720
run home-menu-720 home_menu 1280 720 --home 0100000000012000
XMB_WITH_MEDIA=1 run home-music-720 home_music 1280 720 --home music
CONFIG='music_repeat=1\n' XMB_WITH_MEDIA=1 run home-dark-720 home_dark 1280 720 --home music
XMB_WITH_ROMS=1 run roms-720 roms 1280 720
XMB_WITH_ROMS=1 CONFIG='rom_tabs=1\nphoto_tab=0\nmusic_tab=0\n' run home-roms-720 home_roms 1280 720 --home 1
XMB_WITH_ROMS=1 CONFIG='rom_tabs=1\nphoto_tab=0\nmusic_tab=0\n' run home-back-roms-720 home_back_roms 1280 720 --home rom
XMB_WITH_ROMS=1 CONFIG='rom_tabs=1\nphoto_tab=0\nmusic_tab=0\n' run home-roms-card-720 home_roms_card 1280 720 --home 1
XMB_WITH_ROMS=1 XMB_WITH_YOUNG=1 CONFIG='rom_tabs=1\nphoto_tab=0\nmusic_tab=0\n' run home-roms-young-720 home_roms_young 1280 720 --home 1
XMB_WITH_ROMS=1 XMB_WITH_YOUNG=1 CONFIG='rom_tabs=1\nphoto_tab=0\nmusic_tab=0\n' run home-tico-720 home_tico 1280 720 --home 1
XMB_WITH_ROMS=1 CONFIG='menu_scale=1\n' run large-720 large 1280 720
XMB_WITH_ROMS=1 CONFIG='menu_scale=1\npanels=1\n' run large-1080 large 1920 1080
run home-app-720 home_app 1280 720 --home 1
run home-back-app-720 home_back_app 1280 720 --home app
LIBRARY='folder=RPG\nin=0100000000012000|RPG\n' run home-back-folder-720 home_back_folder 1280 720 --home 0100000000012000
run home-back-steered-720 home_back_steered 1280 720 --home 0100000000012000
for view in 0 1 2 3 5 6; do
  mkdir -p "$SHOTS/running/$view"
  CONFIG="game_view=$view\n" run "home-running-$view" home_running 1280 720 --home 0100000000012000 --out "$SHOTS/running/$view"
done
for look in 0 1 2 3; do
  mkdir -p "$SHOTS/status/$look"
  CONFIG="status_look=$look\n" run "status-$look" status 1280 720 --out "$SHOTS/status/$look"
done
run home-dock home_dock 1280 720 --home 0100000000012000
run home-edges home_edges 1280 720 --home 0100000000012000
run home-users home_users 1280 720 --home 0100000000012000
for script in home_stage home_stage_short; do
  CONFIG='theme=sdmc:/switch/SwitchXMB/themes/Real\npicture=1\nwallpaper=sdmc:/switch/SwitchXMB/themes/Real/background.png\n' STAGE_THEME=1 \
    run "$script" "$script" 1280 720 --home 0100000000012000
done
run home-old-720 home_old 1280 720 --home old
run updated-720 updated 1280 720 --home updated
run github-720 github 1280 720
run home-locked-720 home_locked 1280 720 --home locked
XMB_WITH_MEDIA=1 run home-power-720 home_power 1280 720 --home dark-before
run update-720 update 1280 720 --update 99.0.1
run empty-720 empty 1280 720 --titles 0 --applet 1
collect

printf '\nRESULT: %s (%d checks, %d failed)\n' \
  "$([ "$failed" -eq 0 ] && echo PASS || echo FAIL)" "$checks" "$failed"
[ "$failed" -eq 0 ]
