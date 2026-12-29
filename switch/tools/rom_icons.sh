#!/usr/bin/env bash
# Draws the icons of the console tabs, romfs/icons/roms/*.png: rom_icons.sh [DIR]
# Our own drawings; needs ImageMagick. White is the shape, black a hole in it.
set -eu
OUT=${1:-$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)/romfs/icons/roms}
mkdir -p "$OUT"
draw() {
  convert -size 512x512 xc:black -draw "scale 4,4 $2" -resize 128x128 -colorspace gray \
    \( +clone -fill white -colorize 100 \) +swap -alpha off -compose CopyOpacity -composite -strip "PNG32:$OUT/$1.png"
}
W="fill white"; K="fill black"
plus() { echo "roundrectangle $(($1-3)),$(($2-9)) $(($1+3)),$(($2+9)) 1.5,1.5 roundrectangle $(($1-9)),$(($2-3)) $(($1+9)),$(($2+3)) 1.5,1.5"; }
dot() { echo "circle $1,$2 $1,$(awk "BEGIN{print $2+$3}")"; }
draw nes "$W roundrectangle 6,38 122,90 7,7 $K $(plus 28 64) $(dot 88 67 6.5) $(dot 106 67 6.5) roundrectangle 45,66 57,71 2,2 roundrectangle 62,66 74,71 2,2"
draw snes "$W $(dot 34 64 28) $(dot 94 64 28) rectangle 34,40 94,80 $K $(plus 33 64) $(dot 94 53 5.5) $(dot 94 75 5.5) $(dot 83 64 5.5) $(dot 105 64 5.5) roundrectangle 52,64 60,68 2,2 roundrectangle 65,64 73,68 2,2"
draw n64 "$W roundrectangle 10,32 118,70 19,19 roundrectangle 10,40 32,102 11,11 roundrectangle 53,40 75,112 11,11 roundrectangle 96,40 118,102 11,11 $K $(plus 28 52) $(dot 64 72 8) $(dot 88 58 5) $(dot 98 47 4.5) $(dot 107 55 4.5) $W $(dot 64 72 4)"
draw gba "$W roundrectangle 6,36 122,92 22,22 $K roundrectangle 37,45 91,83 4,4 $(plus 22 60) $(dot 101 66 5) $(dot 111 57 5)"
draw nds "$W roundrectangle 22,12 106,60 7,7 roundrectangle 22,64 106,116 7,7 $K roundrectangle 41,19 87,53 3,3 roundrectangle 41,72 87,106 3,3 $(dot 96 82 4) $(dot 96 95 4) roundrectangle 30,79 34,95 1,1 roundrectangle 26,85 38,89 1,1"
draw megadrive "$W $(dot 36 64 30) $(dot 92 64 30) rectangle 36,38 92,78 $K $(dot 36 62 16) $(dot 79 73 6) $(dot 93 66 6) $(dot 106 57 6) roundrectangle 62,48 76,53 2,2 $W $(plus 36 62)"
draw psx "$W roundrectangle 16,34 112,76 18,18 polygon 14,56 44,70 30,102 16,104 8,92 polygon 114,56 84,70 98,102 112,104 120,92 $(dot 20 94 11) $(dot 108 94 11) $K $(plus 34 53) $(dot 94 44 4.5) $(dot 94 62 4.5) $(dot 85 53 4.5) $(dot 103 53 4.5) roundrectangle 53,51 60,55 2,2 roundrectangle 68,51 75,55 2,2"
draw psp "$W roundrectangle 3,38 125,90 25,25 $K roundrectangle 33,45 95,83 3,3 $(plus 18 58) $(dot 110 50 3.6) $(dot 110 66 3.6) $(dot 102 58 3.6) $(dot 118 58 3.6) $(dot 18 77 4)"
draw gb "$W roundrectangle 28,6 100,122 9,9 $K roundrectangle 38,17 90,60 4,4 $(plus 46 86) $(dot 74 91 6) $(dot 89 82 6) roundrectangle 50,108 60,112 2,2 roundrectangle 66,108 76,112 2,2"
draw mastersystem "$W roundrectangle 6,36 122,92 9,9 $K roundrectangle 14,46 50,82 5,5 $(dot 82 70 8) $(dot 104 70 8) $W $(plus 32 64)"
draw gamegear "$W roundrectangle 4,34 124,94 24,24 $K roundrectangle 38,43 90,81 4,4 $(dot 21 62 13) $(dot 101 68 5) $(dot 111 58 5) $W $(plus 21 62)"
draw dreamcast "$W $(dot 30 62 25) $(dot 98 62 25) rectangle 30,37 98,92 roundrectangle 24,40 104,104 26,26 $K roundrectangle 48,42 80,68 4,4 $(plus 26 72) $(dot 26 51 5) $(dot 101 50 4.5) $(dot 101 68 4.5) $(dot 92 59 4.5) $(dot 110 59 4.5) polygon 58,88 70,88 64,79"
