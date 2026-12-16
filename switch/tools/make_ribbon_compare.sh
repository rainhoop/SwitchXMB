#!/usr/bin/env bash
# Build the report figure: desktop reference (top) vs Switch port (bottom) at
# four phases. The crop keeps the ribbon band and the empty particle strip.
#
# Prerequisite (run from /work):
#   xvfb-run -a ./build-switch-test/xmb_headless --only ribbon_motion \
#     --out /tmp/ribbon/steady720 --month 11 --time-base 20
set -eu
cd /work
out=docs/screenshots/switch/ribbon_compare_1280x720.png
tmp=/tmp/cmp
rm -rf "$tmp" && mkdir -p "$tmp"
for n in 001 011 021 031; do
  convert "docs/reference_frames/motion_ribbon_5fps/m$n.jpg" \
    -crop 640x320+640+270 +repage -resize 480x240 \
    -bordercolor '#202020' -border 1 "$tmp/ref_$n.png"
  convert "/tmp/ribbon/steady720/ribbon_m${n}_1280x720.png" \
    -crop 640x320+640+270 +repage -resize 480x240 \
    -bordercolor '#202020' -border 1 "$tmp/port_$n.png"
done
montage -label 'desktop m001' "$tmp/ref_001.png" \
        -label 'desktop m011' "$tmp/ref_011.png" \
        -label 'desktop m021' "$tmp/ref_021.png" \
        -label 'desktop m031' "$tmp/ref_031.png" \
        -label 'port m001' "$tmp/port_001.png" \
        -label 'port m011' "$tmp/port_011.png" \
        -label 'port m021' "$tmp/port_021.png" \
        -label 'port m031' "$tmp/port_031.png" \
        -tile 4x2 -geometry +6+6 -background '#101010' -fill '#dddddd' \
        -pointsize 15 "$out"
identify "$out"
