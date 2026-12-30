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
# The cup of the trophies, for romfs/icons/xmb: rom_icons.sh DIR draws it with the others.
draw trophy "translate 13.5,14 scale 0.79,0.79 $W roundrectangle 34,14 94,28 4,4 roundrectangle 38,18 90,58 4,4 ellipse 64,56 26,30 0,360 ellipse 34,38 20,18 0,360 ellipse 94,38 20,18 0,360 $K ellipse 32,38 11,10 0,360 ellipse 96,38 11,10 0,360 $W roundrectangle 38,14 90,56 4,4 polygon 57,82 71,82 75,102 53,102 roundrectangle 40,100 88,114 4,4"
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
draw 3ds "$W roundrectangle 14,10 114,58 7,7 roundrectangle 14,62 114,118 7,7 $K roundrectangle 28,17 100,51 3,3 roundrectangle 41,70 87,104 3,3 $(dot 27 78 7) $(dot 101 71 3.4) $(dot 101 85 3.4) $(dot 94 78 3.4) $(dot 108 78 3.4) roundrectangle 23,94 31,97 1,1 roundrectangle 25.5,91.5 28.5,99.5 1,1 $W $(dot 27 78 3.5)"
draw gc "$W $(dot 34 52 26) $(dot 94 52 26) roundrectangle 30,28 98,88 12,12 roundrectangle 10,46 36,112 12,12 roundrectangle 92,46 118,112 12,12 $K $(dot 32 50 13) $(dot 95 50 8) $(dot 80 59 4) roundrectangle 107,42 111,57 2,2 $(dot 64 48 3.5) $(plus 48 74) $(dot 80 75 8) $W $(dot 32 50 7) $(dot 80 75 4)"
draw wii "$W roundrectangle 44,4 84,124 9,9 $K $(plus 64 24) $(dot 64 50 8) $(dot 54 67 2.6) $(dot 64 67 2.6) $(dot 74 67 2.6) $(dot 64 86 5) $(dot 64 101 5) roundrectangle 56,113 72,116 1,1"
draw wiiu "$W roundrectangle 3,30 125,98 17,17 $K roundrectangle 33,40 95,82 3,3 $(dot 18 50 7) $(dot 110 50 7) $(plus 18 74) $(dot 110 66 3.4) $(dot 110 80 3.4) $(dot 103 73 3.4) $(dot 117 73 3.4) $(dot 64 90 3) $W $(dot 18 50 3.5) $(dot 110 50 3.5)"
draw ps2 "$W roundrectangle 16,32 112,72 17,17 polygon 14,52 44,68 30,104 16,106 8,94 polygon 114,52 84,68 98,104 112,106 120,94 $(dot 20 97 11) $(dot 108 97 11) $(dot 48 76 15) $(dot 80 76 15) $K $(plus 32 50) $(dot 96 41 4.2) $(dot 96 59 4.2) $(dot 87 50 4.2) $(dot 105 50 4.2) $(dot 48 76 10) $(dot 80 76 10) roundrectangle 54,48 60,52 2,2 roundrectangle 68,48 74,52 2,2 $W $(dot 48 76 6) $(dot 80 76 6)"
draw virtualboy "$W roundrectangle 8,18 120,72 15,15 polygon 58,72 70,72 98,112 86,112 64,84 42,112 30,112 roundrectangle 24,107 104,115 3,3 $K roundrectangle 20,32 56,58 9,9 roundrectangle 72,32 108,58 9,9"
draw segacd "$W $(dot 64 64 56) $K $(dot 64 64 21) $W $(dot 64 64 15) $K $(dot 64 64 6) polygon 76,38 88,17 97,23 82,42 polygon 52,90 40,111 31,105 46,86"
draw sega32x "$W roundrectangle 22,20 106,92 13,13 roundrectangle 38,88 90,112 5,5 $K roundrectangle 34,32 94,46 4,4 roundrectangle 34,54 94,57 1,1 roundrectangle 34,63 94,66 1,1 roundrectangle 34,72 94,75 1,1 $(dot 96 84 3)"
draw saturn "$W $(dot 32 62 27) $(dot 96 62 27) rectangle 32,36 96,84 $K $(dot 30 60 15) $(dot 82 70 5.5) $(dot 95 64 5.5) $(dot 108 56 5.5) $(dot 80 54 3.8) $(dot 91 48 3.8) $(dot 102 42 3.8) roundrectangle 55,68 67,72 2,2 $W $(plus 30 60)"
draw pcengine "$W roundrectangle 8,38 120,90 12,12 $K $(dot 32 64 17) $(dot 87 67 8) $(dot 107 67 8) roundrectangle 54,72 60,80 2,2 roundrectangle 65,72 71,80 2,2 roundrectangle 82,48 92,53 2,2 roundrectangle 102,48 112,53 2,2 $W $(plus 32 64)"
draw ngp "$W roundrectangle 6,28 122,100 15,15 $K roundrectangle 40,38 88,84 4,4 $(dot 23 64 10) $(dot 101 70 5.5) $(dot 111 57 5.5) roundrectangle 56,90 72,94 2,2 $W $(dot 23 64 6)"
draw wonderswan "$W roundrectangle 4,32 124,96 13,13 $K roundrectangle 38,41 94,87 4,4 $(dot 21 45 4) $(dot 21 59 4) $(dot 14 52 4) $(dot 28 52 4) $(dot 21 71 4) $(dot 21 85 4) $(dot 14 78 4) $(dot 28 78 4) $(dot 104 72 5) $(dot 114 60 5)"
draw atari2600 "$W roundrectangle 26,74 102,116 9,9 roundrectangle 58,20 70,80 5,5 $(dot 64 22 13) $K $(dot 40 88 7) roundrectangle 48,72 80,76 2,2 $W roundrectangle 58,60 70,84 2,2"
draw lynx "$W roundrectangle 2,36 126,92 19,19 $K roundrectangle 37,46 89,82 4,4 $(plus 19 64) $(dot 101 50 4.5) $(dot 113 54 4.5) $(dot 101 78 4.5) $(dot 113 74 4.5)"
draw jaguar "$W polygon 20,24 108,24 118,60 100,116 28,116 10,60 $(dot 20 32 9) $(dot 108 32 9) $K $(plus 34 46) $(dot 80 54 4.5) $(dot 91 47 4.5) $(dot 102 40 4.5) roundrectangle 46,68 82,108 3,3 $W $(dot 54 75 3) $(dot 64 75 3) $(dot 74 75 3) $(dot 54 84 3) $(dot 64 84 3) $(dot 74 84 3) $(dot 54 93 3) $(dot 64 93 3) $(dot 74 93 3) $(dot 54 102 3) $(dot 64 102 3) $(dot 74 102 3)"
draw arcade "$W polygon 34,8 94,8 100,30 94,34 94,64 108,78 100,86 100,122 28,122 28,86 20,78 34,64 34,34 28,30 $K roundrectangle 42,14 86,24 2,2 roundrectangle 42,34 86,60 3,3 roundrectangle 44,71 47,80 1,1 $(dot 45.5 70 4) $(dot 68 76 3.6) $(dot 80 76 3.6) roundrectangle 54,96 74,112 2,2"
