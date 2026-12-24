#!/usr/bin/env bash
# Draws the pictures of README.md into docs/images/, in the test container after
# run_tests.sh has built everything.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
BUILD="$ROOT/build-switch-test"
XMB_WITH_MEDIA=1 "$ROOT/switch/tests/setup_sandbox.sh" "$BUILD/sandbox"
cd "$BUILD/sandbox"
# The look of a first start: the clock in its short frame, not across the screen.
sed -i '/^status_look=/d' "sdmc:/switch/SwitchXMB/config.txt"
XMB_ENGLISH=1 xvfb-run -a -s "-screen 0 1920x1080x24" "$BUILD/launcher_headless" --width 1280 --height 720 \
  --out "$ROOT/docs/images" --script "$ROOT/switch/tests/scripts/readme.txt" | grep -E '^FAIL|^RESULT'
