#!/usr/bin/env bash
# Capture the final Original-background stills used by docs/screenshots/REPORT.md.
#   red   = --month 11 (November anchor, hue 0.9)
#   green = --month 4  (April anchor, hue 118.1; --month is 1-based)
# --time 20 is the post-boot steady state that the desktop reference shows.
set -eu
cd /work
out=docs/screenshots/switch
tmp=/tmp/final
rm -rf "$tmp" && mkdir -p "$tmp" "$out"

capture() { # name month width height time
  local name=$1 month=$2 width=$3 height=$4 time=$5
  rm -f "$tmp"/*.png
  xvfb-run -a ./build-switch-test/xmb_headless --only bg_original \
    --time "$time" --month "$month" --width "$width" --height "$height" \
    --out "$tmp" >/dev/null 2>&1
  cp "$tmp/bg_original_${width}x${height}.png" "$out/$name.png"
  identify "$out/$name.png"
}

capture ribbon_red_1280x720 11 1280 720 20
capture ribbon_red_1920x1080 11 1920 1080 20
capture ribbon_green_1280x720 4 1280 720 20
capture ribbon_green_1920x1080 4 1920 1080 20
capture ribbon_red_boot_1280x720 11 1280 720 0
