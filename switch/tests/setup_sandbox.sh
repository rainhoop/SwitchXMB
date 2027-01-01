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
python3 "$ROOT/switch/tests/make_wallpapers.py" "$DIR/sdmc:/switch/SwitchXMB/wallpapers"
ffmpeg -v error -f lavfi -i "testsrc2=size=854x480:rate=30:duration=3" -f lavfi -i sine=duration=3 \
  -pix_fmt yuv420p -c:v libx264 -c:a aac "$DIR/sdmc:/art/film.mp4"
if [ "${XMB_WITH_ROMS:-0}" = 1 ]; then  # invented names, empty files
  roms="$DIR/sdmc:/roms"
  boxes="$DIR/sdmc:/retroarch/thumbnails/Nintendo - Super Nintendo Entertainment System/Named_Boxarts"
  mkdir -p "$roms/snes/images" "$roms/GBA" "$roms/psx/Echo Station" "$roms/megadrive" "$boxes" "$DIR/sdmc:/retroarch/cores"
  for core in snes9x mesen-s mgba pcsx_rearmed; do : >"$DIR/sdmc:/retroarch/cores/${core}_libretro_libnx.nro"; done
  : >"$DIR/sdmc:/switch/mGBA.nro"
  mkdir -p "$DIR/sdmc:/Games/My ones" "$DIR/sdmc:/switch/ppsspp"  # outside of /roms
  : >"$DIR/sdmc:/switch/ppsspp/PPSSPPSDL.nro"
  if [ "${XMB_WITH_YOUNG:-0}" = 1 ]; then  # consoles of the 2000s
    mkdir -p "$roms/3ds" "$roms/ps2" "$roms/gc" "$roms/wii" "$roms/wiiu/Tin Harbour/code"
    for name in dekopon/dekopon nethersx2/NetherSX2 dolphin/dolphin cemu/cemu; do mkdir -p "$DIR/sdmc:/switch/${name%/*}"; : >"$DIR/sdmc:/switch/$name.nro"; done
    mkdir -p "$DIR/sdmc:/tico/modules/ppsspp" "$DIR/sdmc:/tico/modules/gambatte" "$DIR/sdmc:/tico/roms/gbc"
    : >"$DIR/sdmc:/tico/modules/ppsspp/tico-ppsspp.nro"
    printf '{ "name": "PPSSPP", "nro": "tico-ppsspp.nro", // one\n "launch": "\\"{nro}\\" \\"{rom}\\"", "systems": [{"slug": "psp"}] }' >"$DIR/sdmc:/tico/modules/ppsspp/module.json"
    : >"$DIR/sdmc:/tico/modules/gambatte/tico-gambatte.nro"
    printf '{ "name": "Gambatte", "nro": "tico-gambatte.nro", "launch": "\\"{nro}\\" \\"{slug}\\" \\"{rom}\\"", "systems": [{"slug": "gb"}, {"slug": "gbc"}] }' >"$DIR/sdmc:/tico/modules/gambatte/module.json"
    : >"$DIR/sdmc:/tico/roms/gbc/Lantern Path (Europe).gbc"
    : >"$roms/3ds/Paper Comet (Europe).cci"
    : >"$roms/ps2/Glass Canyon (USA).iso"
    : >"$roms/gc/Moth Parade (USA).rvz"
    : >"$roms/wii/Kite Season (Europe).wbfs"
    : >"$roms/wiiu/Tin Harbour/code/boat.rpx"
  fi
  { head -c 32776 /dev/zero; printf 'PSP GAME            '; } >"$DIR/sdmc:/Games/My ones/Night Train (Europe).iso"
  for name in "Amber Valley (Europe).sfc" "Cloud Courier (USA).zip" "Dragon Orchard (Japan) [!].smc" "Harbor_Lights.sfc" \
              "Iron Comet (USA).sfc" "Iron Comet (Europe).sfc" "Last Lantern, The (USA).sfc" "readme.txt"; do : >"$roms/snes/$name"; done
  for name in "Fern Tactics (USA).gba" "Pocket Railway (Europe).gba"; do : >"$roms/GBA/$name"; done
  : >"$roms/megadrive/Steel Falcon (World).md"
  : >"$roms/psx/Crimson Alley (USA).chd"
  for disc in 1 2; do : >"$roms/psx/Echo Station/Echo Station (Disc $disc).cue"; done
  printf 'Echo Station (Disc 1).cue\nEcho Station (Disc 2).cue\n' >"$roms/psx/Echo Station/Echo Station.m3u"
  convert -size 360x500 "plasma:#1b2a6b-#f08a5d" "$roms/snes/images/Cloud Courier (USA).png"
  convert -size 500x360 "plasma:#0b4f6c-#8fd8d2" "$boxes/Dragon Orchard (Japan) [!].png"
fi
if [ "${XMB_WITH_MEDIA:-0}" = 1 ]; then
  album="$DIR/sdmc:/Nintendo/Album/2026/12"
  mkdir -p "$album/17" "$album/18" "$DIR/sdmc:/music"
  for shot in 17/2026121710300000 17/2026121711300000 18/2026121809150000; do
    convert -size 1280x720 "plasma:#1f4e79-#e08e45" "$album/$shot-ABC.jpg"
  done
  ffmpeg -v error -f lavfi -i "testsrc2=size=1280x720:rate=30:duration=4" -f lavfi -i sine=duration=4 \
    -pix_fmt yuv420p -c:v libx264 -c:a aac "$album/18/2026121810000000-ABC.mp4"
  # The album in the console's own memory
  mkdir -p "$DIR/sdmc:/nand/2026/12/16"
  convert -size 1280x720 "plasma:#31572c-#ecf39e" "$DIR/sdmc:/nand/2026/12/16/2026121608000000-ABC.jpg"
  cp "$album/18/2026121810000000-ABC.mp4" "$DIR/sdmc:/nand/2026/12/16/2026121609000000-ABC.mp4"
  # an album of somebody who takes many screenshots
  if [ "${XMB_SHOTS:-0}" -gt 0 ]; then
    mkdir -p "$album/19"
    for i in $(seq -f %06g "$XMB_SHOTS"); do
      ln "$album/17/2026121710300000-ABC.jpg" "$album/19/20261219$i"00-0123456789ABCDEF0123456789ABCDEF.jpg
    done
  fi
  # song FILE FREQUENCY COVER TAG...
  song() {
    local file=$1 tone=$2 cover=$3 tags=() one
    shift 3
    for one in "$@"; do tags+=(-metadata "$one"); done
    mkdir -p "$(dirname "$file")"
    if [ -n "$cover" ]; then
      ffmpeg -v error -f lavfi -i "sine=frequency=$tone:duration=20" -i "$cover" -map 0:a -map 1:v \
        -c:v copy -disposition:v attached_pic "${tags[@]}" "$file"
    else
      ffmpeg -v error -f lavfi -i "sine=frequency=$tone:duration=20" "${tags[@]}" "$file"
    fi
  }
  music="$DIR/sdmc:/music"
  convert -size 600x600 "plasma:#0f2a44-#7fb7d8" -blur 0x3 -fill none -stroke white -strokewidth 8 \
    -draw "circle 300,300 300,140" "$DIR/north.jpg"
  convert -size 500x500 "gradient:#ff5e62-#2b1055" -fill '#ffd166' -draw "circle 250,230 250,120" "$DIR/neon.png"
  convert -size 800x600 "plasma:#3d2b1f-#d9a566" -blur 0x8 "$DIR/rooms.jpg"
  i=1
  for title in "Первый снег" "Долгая дорога" "Огни за рекой"; do
    song "$music/Северный ветер/0$i.mp3" $((300 + i * 40)) "$DIR/north.jpg" "title=$title" \
      "artist=Тихий берег" "album=Северный ветер" "date=2021" "genre=Инди" "track=$i/3"
    i=$((i + 1))
  done
  song "$music/Neon Drive/a.flac" 500 "$DIR/neon.png" "title=Night Run" "artist=Vector Sun" \
    "album=Neon Drive" "date=2019" "genre=Synthwave" "track=1"
  song "$music/Neon Drive/b.flac" 520 "$DIR/neon.png" "title=Midnight Signal (Extended Mix for a Very Long Road)" \
    "artist=Vector Sun" "album=Neon Drive" "date=2019" "genre=Synthwave" "track=2"
  # A rising tone: the bit rate rises too, which misleads the seeking of FFmpeg.
  ffmpeg -v error -y -f lavfi -i "aevalsrc=0.5*sin(2*PI*(200*t+50*t*t)):s=44100:d=60" -q:a 5 "$DIR/sdmc:/rising.mp3"
  song "$music/rooms.m4a" 600 "$DIR/rooms.jpg" "title=Quiet Rooms" "artist=Anna Lind" "album=Quiet Rooms" \
    "date=2023" "genre=Ambient"
  song "$music/Записи/Вторая песня.ogg" 440 ""
  song "$music/First Song.wav" 440 ""
  : >"$music/Записи/Битый файл.mp3"
  printf '#EXTM3U\nСеверный ветер\\02.mp3\nrooms.m4a\nmissing.mp3\n' >"$music/В дорогу.m3u"
  data="$DIR/sdmc:/switch/SwitchXMB"
  mkdir -p "$data/titles/0100000000010000" "$data/content/Эмуляторы/Мой эмулятор"
  convert -size 1920x1080 gradient:#0b3d2e-#e0b050 "$data/titles/0100000000010000/background.jpg"
  : >"$data/titles/0100000000010000/music.ogg"
  cp "$DIR/sdmc:/icons/4.png" "$data/content/Эмуляторы/Мой эмулятор/icon.png"
  : >"$data/content/Эмуляторы/Мой эмулятор/intro.mp4"
  printf 'status_look=3\nstartup_mode=0\nlanguage=2\n' >"$data/config.txt"
else  # the other scripts count the columns without these two
  printf 'photo_tab=0\nmusic_tab=0\n' >"$DIR/sdmc:/switch/SwitchXMB/config.txt"
fi
if [ "${XMB_WITH_TROPHIES:-0}" = 1 ]; then  # an account, and an older trophy that was seen
  data="$DIR/sdmc:/switch/SwitchXMB"
  mkdir -p "$data/cache"
  printf 'trophy_user=Tester\ntrophy_key=invented\n' >>"$data/config.txt"
  printf '2026-12-16 10:00:00\n' >"$data/cache/trophies.txt"
fi
true
