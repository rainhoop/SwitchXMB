#!/usr/bin/env bash
# Builds an empty SD card for one test run: setup_sandbox.sh DIR
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
DIR=$1
rm -rf "$DIR"
mkdir -p "$DIR/sdmc:/switch/SwitchXMB/titles" "$DIR/sdmc:/icons"
ln -s "$ROOT/switch/romfs" "$DIR/romfs:"
i=0
for c in '#c0392b #f5b041' '#1f618d #5dade2' '#196f3d #82e0aa' '#6c3483 #d2b4de' \
         '#b9770e #f9e79f' '#0e6655 #76d7c4' '#922b21 #f5b7b1' '#212f3d #aeb6bf'; do
  set -- $c
  convert -size 256x256 "gradient:$1-$2" -fill white -stroke '#00000060' -strokewidth 3 \
    -gravity center -draw "circle 128,118 128,60" -fill "$1" -stroke none \
    -pointsize 64 -annotate +0-10 "$((i + 1))" "$DIR/sdmc:/icons/$i.png"
  i=$((i + 1))
done
mkdir -p "$DIR/sdmc:/art"
i=0
for c in '#123a5c #e8a24a' '#2b1140 #d4577a' '#0c3b2c #c9d86a' '#101820 #5c8fb8'; do
  set -- $c
  convert -size 1280x720 "plasma:$1-$2" -blur 0x6 "$DIR/sdmc:/art/$i.jpg"
  i=$((i + 1))
done
ffmpeg -v error -f lavfi -i "testsrc2=size=854x480:rate=30:duration=3" -f lavfi -i sine=duration=3 \
  -pix_fmt yuv420p -c:v libx264 -c:a aac "$DIR/sdmc:/art/film.mp4"
if [ "${XMB_WITH_MEDIA:-0}" = 1 ]; then
  album="$DIR/sdmc:/Nintendo/Album/2026/12"
  mkdir -p "$album/17" "$album/18" "$DIR/sdmc:/music"
  for shot in 17/2026121710300000 17/2026121711300000 18/2026121809150000; do
    convert -size 1280x720 "plasma:#1f4e79-#e08e45" "$album/$shot-ABC.jpg"
  done
  : >"$DIR/sdmc:/music/First Song.mp3"
  : >"$DIR/sdmc:/music/Вторая песня.ogg"
  data="$DIR/sdmc:/switch/SwitchXMB"
  mkdir -p "$data/titles/0100000000010000" "$data/content/Эмуляторы/Мой эмулятор"
  convert -size 1920x1080 gradient:#0b3d2e-#e0b050 "$data/titles/0100000000010000/background.jpg"
  : >"$data/titles/0100000000010000/music.ogg"
  cp "$DIR/sdmc:/icons/4.png" "$data/content/Эмуляторы/Мой эмулятор/icon.png"
  : >"$data/content/Эмуляторы/Мой эмулятор/intro.mp4"
  printf 'show_photo=1\nshow_music=1\nstatus_bar=2\nstartup_mode=0\nlanguage=2\n' >"$data/config.txt"
fi
true
