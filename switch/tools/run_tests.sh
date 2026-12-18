#!/usr/bin/env bash
# Headless render tests for the Nintendo Switch port.
#
# Run inside the xmb-test container:
#   docker exec xmb-test bash -lc "cd /work && switch/tools/run_tests.sh"
#
# The script builds switch/tests with the host toolchain, validates every GLSL
# shader, renders the deterministic scenes at 720p and 1080p under Xvfb and
# checks the frames, the FBO status and the GL error count. Docker screenshots
# come from Mesa llvmpipe (software rendering), not from Switch hardware.
set -u

ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"

BUILD_DIR=${XMB_TEST_BUILD_DIR:-"$ROOT/build-switch-test"}
OUT_DIR=${XMB_TEST_OUT_DIR:-"$ROOT/docs/screenshots/switch"}
LOG_DIR="$BUILD_DIR/headless-logs"
BIN="$BUILD_DIR/xmb_headless"
FAILURES=0
CHECKS=0

mkdir -p "$LOG_DIR" "$OUT_DIR"

pass() {
  CHECKS=$((CHECKS + 1))
  printf '  PASS  %s\n' "$1"
}

fail() {
  CHECKS=$((CHECKS + 1))
  FAILURES=$((FAILURES + 1))
  printf '  FAIL  %s\n' "$1"
}

section() {
  printf '\n== %s ==\n' "$1"
}

# 1. Shader compilation ------------------------------------------------------
section "GLSL ES shaders"
if ! command -v glslangValidator >/dev/null 2>&1; then
  fail "glslangValidator is missing (install glslang-tools in xmb-test)"
else
  shader_count=0
  shader_failures=0
  for shader in switch/shaders/*.vert switch/shaders/*.frag; do
    [ -e "$shader" ] || continue
    shader_count=$((shader_count + 1))
    case "$shader" in
      *.vert) stage=vert ;;
      *.frag) stage=frag ;;
    esac
    if glslangValidator -S "$stage" "$shader" >"$LOG_DIR/shader-$(basename "$shader").log" 2>&1; then
      :
    else
      shader_failures=$((shader_failures + 1))
      printf '  shader error: %s\n' "$shader"
      sed -n '1,12p' "$LOG_DIR/shader-$(basename "$shader").log"
    fi
  done
  if [ "$shader_count" -eq 0 ]; then
    fail "no shaders found in switch/shaders"
  elif [ "$shader_failures" -eq 0 ]; then
    pass "$shader_count shaders compile (glslangValidator)"
    # Stage B6 adds procedural_wave.vert/.frag to the twelve stage A/B3
    # shaders; V11.1 adds the PS3 wave sheet pair (ps3_wave.vert/.frag). An
    # unexpected count means a shader was added or dropped without updating
    # this check.
    if [ "$shader_count" -eq 16 ]; then
      pass "shader set is 16 (B6 ribbon pair + V11.1 ps3 wave pair)"
    else
      fail "expected 16 shaders after V11.1, found $shader_count"
    fi
  else
    fail "$shader_failures of $shader_count shaders failed"
  fi
fi

# 2. Build -------------------------------------------------------------------
section "Build"
if cmake -S switch/tests -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    >"$LOG_DIR/configure.log" 2>&1 &&
    cmake --build "$BUILD_DIR" >"$LOG_DIR/build.log" 2>&1; then
  pass "xmb_headless built ($(stat -c %s "$BIN" 2>/dev/null || echo '?') bytes)"
else
  fail "xmb_headless build failed (see $LOG_DIR/configure.log, $LOG_DIR/build.log)"
  tail -30 "$LOG_DIR/build.log" 2>/dev/null
  printf '\nRESULT: FAIL (%d checks, %d failed)\n' "$CHECKS" "$FAILURES"
  exit 1
fi

# 2b. MaXMB content model -----------------------------------------------------
section "MaXMB content model"
CONTENT_FIXTURE="$BUILD_DIR/maxmb-content-fixture"
rm -rf "$CONTENT_FIXTURE"
"$BUILD_DIR/maxmb_content_tests" "$CONTENT_FIXTURE" >"$LOG_DIR/maxmb-content.log" 2>&1
content_rc=$?
while IFS= read -r line; do
  case "$line" in
    "PASS  "*) pass "${line#PASS  }" ;;
    "FAIL  "*) fail "${line#FAIL  }" ;;
  esac
done <"$LOG_DIR/maxmb-content.log"
if [ "$content_rc" -ne 0 ]; then
  fail "maxmb_content_tests exited with $content_rc (see $LOG_DIR/maxmb-content.log)"
  sed -n '1,20p' "$LOG_DIR/maxmb-content.log"
fi

# 2c. MaXMB XMB column/category model ----------------------------------------
section "MaXMB XMB model"
"$BUILD_DIR/maxmb_xmb_model_tests" >"$LOG_DIR/maxmb-xmb-model.log" 2>&1
model_rc=$?
while IFS= read -r line; do
  case "$line" in
    "PASS  "*) pass "${line#PASS  }" ;;
    "FAIL  "*) fail "${line#FAIL  }" ;;
  esac
done <"$LOG_DIR/maxmb-xmb-model.log"
if [ "$model_rc" -ne 0 ]; then
  fail "maxmb_xmb_model_tests exited with $model_rc (see $LOG_DIR/maxmb-xmb-model.log)"
  sed -n '1,20p' "$LOG_DIR/maxmb-xmb-model.log"
fi

# 2d. MaXMB XMB layout and navigation model ----------------------------------
section "MaXMB XMB layout"
"$BUILD_DIR/maxmb_xmb_layout_tests" >"$LOG_DIR/maxmb-xmb-layout.log" 2>&1
layout_rc=$?
while IFS= read -r line; do
  case "$line" in
    "PASS  "*) pass "${line#PASS  }" ;;
    "FAIL  "*) fail "${line#FAIL  }" ;;
  esac
done <"$LOG_DIR/maxmb-xmb-layout.log"
if [ "$layout_rc" -ne 0 ]; then
  fail "maxmb_xmb_layout_tests exited with $layout_rc (see $LOG_DIR/maxmb-xmb-layout.log)"
  sed -n '1,20p' "$LOG_DIR/maxmb-xmb-layout.log"
fi

# 2e. MaXMB XMB view model ----------------------------------------------------
section "MaXMB XMB view model"
"$BUILD_DIR/maxmb_xmb_view_model_tests" >"$LOG_DIR/maxmb-xmb-view.log" 2>&1
view_rc=$?
while IFS= read -r line; do
  case "$line" in
    "PASS  "*) pass "${line#PASS  }" ;;
    "FAIL  "*) fail "${line#FAIL  }" ;;
  esac
done <"$LOG_DIR/maxmb-xmb-view.log"
if [ "$view_rc" -ne 0 ]; then
  fail "maxmb_xmb_view_model_tests exited with $view_rc (see $LOG_DIR/maxmb-xmb-view.log)"
  sed -n '1,20p' "$LOG_DIR/maxmb-xmb-view.log"
fi

# 3. Render runs -------------------------------------------------------------
run_render() {
  label=$1
  width=$2
  height=$3
  shift 3
  log="$LOG_DIR/${label}.log"
  out_dir=${RUN_OUT_DIR:-$OUT_DIR}
  printf '  ...  %s (%dx%d)\n' "$label" "$width" "$height"
  if xvfb-run -a -s "-screen 0 ${width}x${height}x24" \
      "$BIN" --width "$width" --height "$height" \
      --romfs "$ROOT/switch/romfs" --out "$out_dir" "$@" >"$log" 2>&1; then
    pass "$label exited with 0"
  else
    fail "$label exited non-zero (see $log)"
    tail -20 "$log"
  fi

  if grep -q "exit after [0-9][0-9]* frames, gl errors: 0" "$log"; then
    pass "$label: gl errors 0"
  else
    fail "$label: missing 'gl errors: 0' log line"
  fi

  if grep -q "FBO incomplete" "$log"; then
    fail "$label: FBO incomplete"
  elif [ "$label" = "render-720p" ] || [ "$label" = "render-1080p" ]; then
    if grep -q "FBO .* complete" "$log"; then
      pass "$label: FBO complete"
    else
      fail "$label: FBO complete line missing"
    fi
  fi

  if grep -q "capture FAILED" "$log"; then
    fail "$label: blank/NaN capture reported"
  else
    pass "$label: all captures non-blank"
  fi

  if grep -q "navigate_to(.* gave up" "$log"; then
    fail "$label: navigation did not reach the requested scene"
  else
    pass "$label: navigation settled"
  fi
}

section "Render 720p"
run_render render-720p 1280 720

section "Render 1080p"
run_render render-1080p 1920 1080

section "Functional catalogue (V6)"
if grep -q "catalogue audit: categories=8 actions=25 exits=1" \
    "$LOG_DIR/render-720p.log"; then
  pass "7 original-order rails, 19 real item actions, 1 exit"
else
  fail "catalogue audit missing or unexpected (stub item or hidden category)"
fi

section "System language (V3)"
# The console selects the string table from the system language at startup; the
# harness can force either table with --lang. RU must translate the category
# label and produce a different frame from the English capture.
RUN_OUT_DIR="$BUILD_DIR/lang-ru"
mkdir -p "$RUN_OUT_DIR"
run_render lang-ru 1280 720 --only root_settings_first_all --lang ru
RUN_OUT_DIR="$OUT_DIR"
if grep -q 'language=ru, category\[1\]=\"Настройки\"' "$LOG_DIR/lang-ru.log"; then
  pass "Russian system language translates the category label"
else
  fail "RU label missing (system-language table not applied)"
fi
if grep -q 'language=en, category\[1\]=\"Settings\"' "$LOG_DIR/render-720p.log"; then
  pass "English remains the default string table"
else
  fail "EN language log line missing or wrong"
fi
if [ -s "$BUILD_DIR/lang-ru/root_settings_first_all_1280x720.png" ] &&
    ! cmp -s "$BUILD_DIR/lang-ru/root_settings_first_all_1280x720.png" \
        "$OUT_DIR/root_settings_first_all_1280x720.png"; then
  pass "RU capture differs from EN (translated labels drawn)"
else
  fail "RU capture missing or identical to EN"
fi

section "Real-title plumbing (V4)"
# The console fills the Game rail from libnx ns/NACP. The harness cannot start
# those services, so --real-titles feeds the same catalogue/application-id and
# launch_title path with synthetic rows.
RUN_OUT_DIR="$BUILD_DIR/real-titles"
mkdir -p "$RUN_OUT_DIR"
run_render real-titles 1280 720 --real-titles 3 --only root_game_first_all
RUN_OUT_DIR="$OUT_DIR"
if grep -q 'real titles: 3, first id=0100000000000001 action=9' \
    "$LOG_DIR/real-titles.log"; then
  pass "real-title rows carry launch_title and an application id"
else
  fail "real-title catalogue plumbing log missing or wrong"
fi
if [ -s "$BUILD_DIR/real-titles/root_game_first_all_1280x720.png" ]; then
  pass "real-title Game capture written"
else
  fail "real-title Game capture missing"
fi

section "Per-game media (V5)"
# The launcher reads user files only: <id>/background + music, with a shared
# fallback. Create both in the harness sdmc: tree and assert resolution order.
MEDIA_DIR="$ROOT/sdmc-fake/switch/OpenXMB"
MEDIA_TITLE=0100000000000002
mkdir -p "$MEDIA_DIR/titles/$MEDIA_TITLE"
cp switch/romfs/icons/homebrew/icon_homebrew_0.png \
  "$MEDIA_DIR/titles/$MEDIA_TITLE/background.png"
printf 'probe' > "$MEDIA_DIR/titles/$MEDIA_TITLE/music.ogg"
printf 'fallback' > "$MEDIA_DIR/background.png"
printf 'fallback' > "$MEDIA_DIR/music.ogg"
# Stage V7: the SteamGridDB worker writes <id>.png|jpg and <id>.none markers.
SGDB_DIR="$MEDIA_DIR/cache/steamgriddb"
mkdir -p "$SGDB_DIR"
cp switch/romfs/icons/homebrew/icon_homebrew_0.png \
  "$SGDB_DIR/$MEDIA_TITLE.jpg"
run_render media-probe 1280 720 --media-probe "$MEDIA_TITLE" \
  --only root_network_first_all
if grep -q "media probe 0100000000000002: background=.*titles/$MEDIA_TITLE/background.png music=.*titles/$MEDIA_TITLE/music.ogg" \
    "$LOG_DIR/media-probe.log"; then
  pass "per-title background and music take precedence"
else
  fail "per-title media resolution missing"
fi
if grep -q "media fallback: background=.*switch/OpenXMB/background.png music=.*switch/OpenXMB/music.ogg" \
    "$LOG_DIR/media-probe.log"; then
  pass "shared background and music fallback resolve"
else
  fail "shared media fallback resolution missing"
fi
if grep -q "steamgriddb cache: art=.*cache/steamgriddb/$MEDIA_TITLE.jpg miss=no" \
    "$LOG_DIR/media-probe.log"; then
  pass "SteamGridDB cached hero artwork resolves"
else
  fail "SteamGridDB cached hero artwork missing"
fi

# A .none marker must suppress a second API search for the same title.
MISS_TITLE=01000000000000ff
printf 'none' > "$SGDB_DIR/$MISS_TITLE.none"
run_render media-probe-miss 1280 720 --media-probe "$MISS_TITLE" \
  --only root_network_first_all
if grep -q "steamgriddb cache: art=- miss=yes" \
    "$LOG_DIR/media-probe-miss.log"; then
  pass "SteamGridDB miss marker suppresses repeat searches"
else
  fail "SteamGridDB miss marker not resolved"
fi

# The API key must survive load -> save -> load; the save path rewrites config.
run_render config-probe 1280 720 --config-probe --only root_network_first_all
if grep -q 'config reload: key="test-key-123" blur=full media=on' \
    "$LOG_DIR/config-probe.log"; then
  pass "SteamGridDB key survives config save/load (blur/media flags too)"
else
  fail "SteamGridDB config round trip missing"
fi
if grep -q 'config reload: key="test-key-123" blur=full media=on' \
    "$LOG_DIR/config-probe.log"; then
  pass "media_categories flag survives config save/load"
else
  fail "media_categories config round trip missing"
fi

# V10.2 wave/motion knobs must also survive the load -> save -> load pass.
if grep -q 'motion=normal, waves=1.00/1.00/4' "$LOG_DIR/config-probe.log"; then
  pass "Motion and wave config keys survive save/load"
else
  fail "Motion/wave config round trip missing"
fi

# Exercise the renderer's image background path (cover fit, opaque pass).
RUN_OUT_DIR="$BUILD_DIR/media-image"
mkdir -p "$RUN_OUT_DIR"
run_render media-image 1280 720 \
  --background-image "$ROOT/switch/romfs/icons/homebrew/icon_homebrew_0.png" \
  --only root_game_first_all
RUN_OUT_DIR="$OUT_DIR"
if grep -q "media background: .* ([0-9]*x[0-9]*)" "$LOG_DIR/media-image.log"; then
  pass "user background texture loaded"
else
  fail "user background texture not loaded"
fi
if [ -s "$BUILD_DIR/media-image/root_game_first_all_1280x720.png" ] &&
    ! cmp -s "$BUILD_DIR/media-image/root_game_first_all_1280x720.png" \
        "$OUT_DIR/root_game_first_all_1280x720.png"; then
  pass "image background replaces the procedural frame"
else
  fail "image background capture missing or identical"
fi

# Stage V6: original category order, SD-card Music rail and automatic art.
section "Restored rails (V6)"
RUN_OUT_DIR="$BUILD_DIR/music-tracks"
mkdir -p "$RUN_OUT_DIR"
run_render music-tracks 1280 720 --music-tracks 3 --only root_music
RUN_OUT_DIR="$OUT_DIR"
if grep -q "fake music tracks: 3, first action=18" "$LOG_DIR/music-tracks.log"; then
  pass "SD-card Music rail lists tracks with play_track"
else
  fail "Music rail catalogue log missing or wrong"
fi
if [ -s "$BUILD_DIR/music-tracks/root_music_first_all_1280x720.png" ] &&
    [ -s "$BUILD_DIR/music-tracks/root_music_last_all_1280x720.png" ]; then
  pass "Music rail captures written"
else
  fail "Music rail captures missing"
fi
if grep -q "automatic art: game\\[0\\]=romfs:/covers/cover_0.png" \
    "$LOG_DIR/render-720p.log"; then
  pass "Game rows expose automatic cover art for the background"
else
  fail "automatic Game art fallback missing"
fi

section "Glass icons"
if grep -q "glass: [1-9][0-9]* materials loaded" "$LOG_DIR/render-720p.log"; then
  pass "liquid-glass materials loaded for the root catalogue"
else
  fail "glass materials were not loaded (see $LOG_DIR/render-720p.log)"
fi
if grep "glass: no material for" "$LOG_DIR/render-720p.log" |
    grep -qv "icon_homebrew_"; then
  fail "a non-title icon is missing its glass material"
else
  pass "only fake installed-title icons fall back to flat tint"
fi
if grep -q "icon tint=rgb" "$LOG_DIR/render-720p.log"; then
  pass "theme icon tint logged (xmb_icon_colour parity)"
else
  fail "theme icon tint log line missing"
fi
# B2: the pinned desktop shader declares ambient/environment samplers but
# never samples them, so GLSL drops both uniforms. If this check starts
# failing, the shader gained a real ambient/environment term and the parity
# notes must be updated.
if grep -q "u_ambient=-1, u_environment=-1" "$LOG_DIR/render-720p.log"; then
  pass "pinned glass shader consumes no ambient/environment maps"
else
  fail "glass shader now samples u_ambient/u_environment; update parity notes"
fi
# B2: every ported glass input was byte-identical to the desktop assets. The
# new MaXMBSwitch repository does not carry the desktop tree, so the exact
# bytes are pinned in switch/tests/glass_assets.sha256 (hashes captured from
# the ported romfs when the desktop tree was still alongside). Any altered or
# missing glass texture fails this check.
if (cd "$ROOT" && sha256sum --quiet -c switch/tests/glass_assets.sha256) \
    >"$LOG_DIR/glass-assets.log" 2>&1; then
  pass "glass materials and normalmaps match the pinned desktop hashes"
else
  fail "a ported glass texture differs from the pinned desktop hashes (see $LOG_DIR/glass-assets.log)"
fi

section "Descriptions and hints"
if grep -q "text [0-9][0-9]*/[0-9][0-9]* lines shaped" \
    "$LOG_DIR/render-720p.log"; then
  pass "item labels and descriptions pre-shaped at startup"
else
  fail "text shaping summary missing"
fi
if grep -q "status bar: style=[0-9][0-9]* hints off" "$LOG_DIR/render-720p.log" &&
    grep -q "status bar: style=[0-9][0-9]* hints off" "$LOG_DIR/render-1080p.log"; then
  pass "button hints are off by default"
else
  fail "default hints state is not off"
fi
if [ -s "$OUT_DIR/hints_on_1280x720.png" ] &&
    [ -s "$OUT_DIR/hints_on_1920x1080.png" ]; then
  pass "hints_on captures exist in both resolutions"
else
  fail "hints_on captures missing"
fi

section "FX coverage"
if grep -q "xmb: FX: rounded on, additive on, glass on, status on, blur off" \
    "$LOG_DIR/render-720p.log"; then
  pass "FX line lists every render effect"
else
  fail "FX effect list is incomplete"
fi

section "Blur quality"
if grep -q "blur: simplified pipeline" "$LOG_DIR/render-720p.log" &&
    grep -q "blur simplified scratch" "$LOG_DIR/render-720p.log"; then
  pass "simplified blur pipeline created for the effect captures"
else
  fail "simplified blur pipeline log lines missing"
fi
if grep -q "xmb: FX: .*blur on" "$LOG_DIR/render-720p.log"; then
  pass "FX line reports blur on for fx_blur/fx_all"
else
  fail "FX line never reports blur on"
fi
if [ -s "$OUT_DIR/fx_blur_1280x720.png" ] &&
    ! cmp -s "$OUT_DIR/fx_blur_1280x720.png" "$OUT_DIR/fx_none_1280x720.png"; then
  pass "fx_blur capture differs from fx_none (blur pass ran)"
else
  fail "fx_blur capture is missing or identical to fx_none"
fi
RUN_OUT_DIR="$BUILD_DIR/blur-full"
mkdir -p "$RUN_OUT_DIR"
run_render blur-full 1280 720 --only fx_blur --blur full
RUN_OUT_DIR="$OUT_DIR"
if grep -q "blur: full pipeline" "$LOG_DIR/blur-full.log" &&
    grep -q "blur full scratch" "$LOG_DIR/blur-full.log" &&
    [ -s "$BUILD_DIR/blur-full/fx_blur_1280x720.png" ]; then
  pass "full-quality blur pipeline runs at 720p"
else
  fail "full-quality blur run did not produce its capture"
fi

section "Anti-aliasing (C1)"
# The desktop renderer defaults to 4x MSAA (config.cppm sampleCount = e4), so
# the harness resolves `auto` to 4x whenever the driver reports it.
if grep -q "aa: 4x MSAA (requested=4, GL_MAX_SAMPLES=" \
    "$LOG_DIR/render-720p.log"; then
  pass "auto AA resolves to 4x MSAA (desktop default)"
else
  fail "auto AA did not resolve to 4x MSAA"
fi
if grep -q "MSAA FBO .* complete" "$LOG_DIR/render-720p.log" &&
    ! grep -q "MSAA FBO incomplete\|aa: .*target creation failed" \
        "$LOG_DIR/render-720p.log"; then
  pass "multisampled background and overlay FBOs complete"
else
  fail "multisampled FBO creation failed or was incomplete"
fi
RUN_OUT_DIR="$BUILD_DIR/aa-off"
mkdir -p "$RUN_OUT_DIR"
run_render aa-off 1280 720 --only root_settings_first_all --aa off
RUN_OUT_DIR="$OUT_DIR"
if grep -q "aa: 1x MSAA (requested=1" "$LOG_DIR/aa-off.log"; then
  pass "aa=off keeps the single-sample path"
else
  fail "aa=off did not disable MSAA"
fi
if [ -s "$BUILD_DIR/aa-off/root_settings_first_all_1280x720.png" ] &&
    [ -s "$OUT_DIR/root_settings_first_all_1280x720.png" ] &&
    ! cmp -s "$BUILD_DIR/aa-off/root_settings_first_all_1280x720.png" \
        "$OUT_DIR/root_settings_first_all_1280x720.png"; then
  pass "4x MSAA changes the frame against aa=off (geometry edges smoothed)"
else
  fail "4x MSAA capture is missing or byte-identical to aa=off"
fi

section "Backgrounds (B3/B6)"
if grep -q "background shaders compiled and linked at startup (wave + procedural ribbon + captured wave + monthly)" \
    "$LOG_DIR/render-720p.log"; then
  pass "all background programs compile and link at startup"
else
  fail "background-program startup log line missing"
fi
if grep -q "captured wave program uniforms:" "$LOG_DIR/render-720p.log" &&
    grep -q "monthly program uniforms:" "$LOG_DIR/render-720p.log"; then
  pass "captured wave and monthly uniform sets resolved"
else
  fail "background uniform log line missing"
fi
if grep -q "procedural wave program uniforms: u_settings=0, u_control=11" \
    "$LOG_DIR/render-720p.log" &&
    grep -q "procedural wave resources: grid=100x100, indices=58806, control=28x64 R32F" \
    "$LOG_DIR/render-720p.log"; then
  pass "procedural ribbon uniforms and grid/control resources resolved"
else
  fail "procedural ribbon uniform/resource log line missing"
fi
if grep -q "procedural wave sparkles: [1-9][0-9]* instances" \
    "$LOG_DIR/render-720p.log"; then
  pass "sparkle pass dispatches with mode_motion.x = 1"
else
  fail "sparkle pass did not dispatch (mode_motion.x regression)"
fi
if grep -q "ps3 wave program uniforms: u_ctrl=0" "$LOG_DIR/render-720p.log" &&
    grep -q "ps3 wave resources: sheet=128x128, indices=96774, control=19x19 RGBA32F, warm=" \
    "$LOG_DIR/render-720p.log"; then
  pass "PS3 wave sheet resources resolved (19x19 control, 128x128 sheet)"
else
  fail "PS3 wave resource log line missing"
fi
if grep -q "background programs warmed up (wave, procedural ribbon, captured wave, monthly)" \
    "$LOG_DIR/render-720p.log"; then
  pass "all background programs warmed up before the first frame"
else
  fail "background warm-up did not cover every program"
fi
backgrounds_differ=1
for pair in "bg_captured_wave bg_original" "bg_monthly bg_original" \
    "bg_captured_wave bg_monthly" "bg_wave bg_original"; do
  set -- $pair
  if cmp -s "$OUT_DIR/$1_1280x720.png" "$OUT_DIR/$2_1280x720.png"; then
    backgrounds_differ=0
  fi
done
if [ "$backgrounds_differ" -eq 1 ]; then
  pass "captured wave, monthly and simple waves capture distinct pixels"
else
  fail "a background capture is identical to another mode"
fi
# The simple-wave background sits on the month gradient, so May must differ
# from the default November capture.
RUN_OUT_DIR="$BUILD_DIR/waves-may"
mkdir -p "$RUN_OUT_DIR"
run_render waves-may 1280 720 --only bg_wave --month 5 --hour 13
RUN_OUT_DIR="$OUT_DIR"
if [ -s "$BUILD_DIR/waves-may/bg_wave_1280x720.png" ] &&
    ! cmp -s "$BUILD_DIR/waves-may/bg_wave_1280x720.png" \
        "$OUT_DIR/bg_wave_1280x720.png"; then
  pass "simple-wave month palette differs (May vs default)"
else
  fail "simple-wave month selection did not change the background"
fi
# Month selection: January at 22:00 must produce a different monthly palette
# and pass the same non-blank checks (the harness clock stays deterministic, so
# only --month/--hour vary here).
RUN_OUT_DIR="$BUILD_DIR/month-january-night"
mkdir -p "$RUN_OUT_DIR"
run_render monthly-january-night 1280 720 --only bg_monthly --month 1 --hour 22
RUN_OUT_DIR="$OUT_DIR"
if [ -s "$BUILD_DIR/month-january-night/bg_monthly_1280x720.png" ] &&
    ! cmp -s "$BUILD_DIR/month-january-night/bg_monthly_1280x720.png" \
        "$OUT_DIR/bg_monthly_1280x720.png"; then
  pass "month=1/night palette differs from the November daytime capture"
else
  fail "month selection did not change the monthly background"
fi

section "PS3 lines1 (authentic wave)"
# Sony's lines1 microcode lives in the user's lines.qrc (never bundled). When the
# archive is present the transpiled program must link; when it is absent Original
# must fall back to the ps3_wave.* stand-in instead of failing the frame.
if grep -q "lines1 authentic program ready" "$LOG_DIR/render-720p.log"; then
  pass "user lines.qrc transpiled and lines1 program linked"
  if grep -q "lines1 authentic program ready (.*: spacing=407.658 thinness=1.000 brightness=0.702 fresnel=0.639 bias=1.867)" \
      "$LOG_DIR/render-720p.log"; then
    pass "lines1 preset (override/day/LINE1.mnu) decoded"
  else
    fail "lines1 preset values missing or unexpected"
  fi
  if grep -q "lines1 program uniforms: u_ctrl=[0-9][0-9]*, u_tint=[0-9][0-9]*" \
      "$LOG_DIR/render-720p.log"; then
    pass "lines1 uniforms resolved (control, tint, preset, samplers)"
  else
    fail "lines1 uniform log line missing"
  fi
  if grep -q "LinesController ready (.*: exposure=1.050 white=0.899 colours=0.847/0.846/0.846 0.925/0.923/0.923)" \
      "$LOG_DIR/render-720p.log"; then
    pass "LinesController decoded (exposure, white level, background colours)"
  else
    fail "LinesController log line missing or unexpected"
  fi
  if grep -q "glare ready (RGBA16F: level=1.102 sum pow=0.557" \
      "$LOG_DIR/render-720p.log" &&
      grep -q "glare chain ready" "$LOG_DIR/render-720p.log"; then
    pass "Sony glare chain (GlareSourcePre, Copy, Gaussian, AccGlare) ready"
  else
    fail "glare chain log line missing"
  fi
  if grep -q "wave path: authentic (lines\.qrc: .*LinesController=yes glare=yes)" \
      "$LOG_DIR/render-720p.log"; then
    pass "wave path log states authentic (lines1 + LinesController + glare)"
  else
    fail "explicit authentic wave path log line missing"
  fi
  # The glare is fed with the console's display (month gradient + wave through
  # LinesController), so the halo must reach the frame: with the chain switched
  # off the Original capture has to differ.
  RUN_OUT_DIR="$BUILD_DIR/original-glare-off"
  mkdir -p "$RUN_OUT_DIR"
  if xvfb-run -a -s "-screen 0 1280x720x24" \
      env OPENXMB_GLARE=0 \
      "$BIN" --width 1280 --height 720 --romfs "$ROOT/switch/romfs" \
      --out "$BUILD_DIR/original-glare-off" --only bg_original \
      >"$LOG_DIR/original-glare-off.log" 2>&1 &&
      grep -q "exit after [0-9][0-9]* frames, gl errors: 0" \
          "$LOG_DIR/original-glare-off.log" &&
      [ -s "$BUILD_DIR/original-glare-off/bg_original_1280x720.png" ] &&
      ! cmp -s "$BUILD_DIR/original-glare-off/bg_original_1280x720.png" \
          "$OUT_DIR/bg_original_1280x720.png"; then
    pass "HDR glare adds its halo (glare on differs from glare off)"
  else
    fail "glare on/off captures identical (glare contributes nothing)"
  fi
  RUN_OUT_DIR="$OUT_DIR"
elif grep -q "lines1 unavailable (.*): " "$LOG_DIR/render-720p.log" &&
    grep -q "wave path: FALLBACK ps3_wave" "$LOG_DIR/render-720p.log"; then
  pass "lines.qrc absent: Original logs FALLBACK ps3_wave (ps3_wave.* stand-in)"
else
  fail "neither authentic nor fallback lines1 decision logged"
fi
RUN_OUT_DIR="$BUILD_DIR/original-no-waves"
mkdir -p "$RUN_OUT_DIR"
run_render original-no-waves 1280 720 --only bg_original --no-waves
RUN_OUT_DIR="$OUT_DIR"
if [ -s "$BUILD_DIR/original-no-waves/bg_original_1280x720.png" ] &&
    ! cmp -s "$BUILD_DIR/original-no-waves/bg_original_1280x720.png" \
        "$OUT_DIR/bg_original_1280x720.png"; then
  pass "Original composites the wave layer over the month background"
else
  fail "Original capture missing or identical with waves disabled"
fi
RUN_OUT_DIR="$BUILD_DIR/original-fallback"
mkdir -p "$RUN_OUT_DIR"
if xvfb-run -a -s "-screen 0 1280x720x24" \
    env OPENXMB_LINES_QRC=/nonexistent/lines.qrc \
    "$BIN" --width 1280 --height 720 --romfs "$ROOT/switch/romfs" \
    --out "$BUILD_DIR/original-fallback" --only bg_original \
    >"$LOG_DIR/original-fallback.log" 2>&1 &&
    grep -q "lines1 unavailable (/nonexistent/lines.qrc)" \
        "$LOG_DIR/original-fallback.log" &&
    grep -q "wave path: FALLBACK ps3_wave (stand-in ps3_wave\.\* shaders, not the console's lines1)" \
        "$LOG_DIR/original-fallback.log" &&
    grep -q "exit after [0-9][0-9]* frames, gl errors: 0" \
        "$LOG_DIR/original-fallback.log"; then
  pass "missing lines.qrc logs FALLBACK ps3_wave and renders through the stand-in program"
else
  fail "missing lines.qrc did not fall back cleanly (see $LOG_DIR/original-fallback.log)"
fi
RUN_OUT_DIR="$OUT_DIR"

section "Day/Night, context panel, startup"
day_night_diff=1
for size in 1280x720 1920x1080; do
  if [ ! -s "$OUT_DIR/day_night_day_${size}.png" ] ||
      [ ! -s "$OUT_DIR/day_night_night_${size}.png" ] ||
      cmp -s "$OUT_DIR/day_night_day_${size}.png" \
          "$OUT_DIR/day_night_night_${size}.png"; then
    day_night_diff=0
  fi
done
if [ "$day_night_diff" -eq 1 ]; then
  pass "Day/Night day and night captures differ in both resolutions"
else
  fail "Day/Night captures are missing or identical"
fi
if grep -q "day/night day: effective hour=13.000" \
    "$LOG_DIR/render-720p.log" &&
    grep -q "day/night night: effective hour=22.000" \
    "$LOG_DIR/render-720p.log"; then
  pass "desktop fixed hours sampled (day 13.0, night 22.0)"
else
  fail "Day/Night effective-hour log lines missing"
fi
panel_diff=0
for size in 1280x720 1920x1080; do
  if [ -s "$OUT_DIR/context_panel_${size}.png" ] &&
      ! cmp -s "$OUT_DIR/context_panel_${size}.png" \
          "$OUT_DIR/root_game_first_all_${size}.png"; then
    panel_diff=$((panel_diff + 1))
  fi
done
if [ "$panel_diff" -eq 2 ]; then
  pass "context panel captures differ from the root background"
else
  fail "context panel captures are missing or identical to the background"
fi
if [ -s "$OUT_DIR/boot_identity_1280x720.png" ] &&
    [ -s "$OUT_DIR/boot_warning_1280x720.png" ] &&
    [ -s "$OUT_DIR/boot_identity_1920x1080.png" ] &&
    [ -s "$OUT_DIR/boot_warning_1920x1080.png" ]; then
  pass "startup identity and warning captures exist in both resolutions"
else
  fail "startup captures missing"
fi
if grep -q "boot sample 3.50 s (boot_identity)" "$LOG_DIR/render-720p.log" &&
    grep -q "boot sample 9.00 s (boot_warning)" "$LOG_DIR/render-720p.log"; then
  pass "startup timeline sampled at identity and warning milestones"
else
  fail "startup timeline log lines missing"
fi

# V10.3: the identity slot is the supplied SwitchXMB wordmark, not text.
if grep -q "boot: identity logo .* loaded from romfs:/logo_switchxmb.png" \
    "$LOG_DIR/render-720p.log"; then
  pass "startup identity renders the SwitchXMB wordmark"
else
  fail "startup identity logo not loaded"
fi
if cmp -s "$OUT_DIR/boot_identity_1280x720.png" \
    "$OUT_DIR/boot_warning_1280x720.png"; then
  fail "boot identity and warning frames are identical"
else
  pass "boot identity and warning frames are distinct"
fi

section "Painter triangles (B4)"
if grep -q "painter ordering: far-to-near stable sort verified" \
    "$LOG_DIR/render-720p.log" &&
    grep -q "painter ordering: far-to-near stable sort verified" \
    "$LOG_DIR/render-1080p.log"; then
  pass "painter ordering draws depth-enabled triangles far-to-near"
else
  fail "painter ordering verification line missing"
fi

section "Resolution change"
run_render resize 1280 720 --resize-test
if grep -q "resize test skipped" "$LOG_DIR/resize.log"; then
  fail "resize test skipped (hidden SDL window did not resize)"
elif grep -q "resize: 1280x720 -> 1920x1080" "$LOG_DIR/resize.log"; then
  pass "drawable changed 1280x720 -> 1920x1080"
else
  fail "resize log line missing"
fi
if grep -q "capture FAILED" "$LOG_DIR/resize.log"; then
  fail "resize frames are blank"
else
  pass "resize frames are non-blank"
fi

section "MaXMB XMB view renderer (software only)"
# maxmb_view_headless draws the xmb_view_model display list through the real
# renderer (xmb_view module) under Xvfb. llvmpipe is software rendering: these
# captures prove the draw path and the geometry, not Switch GPU behaviour.
for size_pair in "1280 720" "1920 1080"; do
  view_w=${size_pair% *}
  view_h=${size_pair#* }
  label="maxmb-view-${view_w}x${view_h}"
  log="$LOG_DIR/$label.log"
  printf '  ...  %s (%sx%s)\n' "$label" "$view_w" "$view_h"
  if xvfb-run -a -s "-screen 0 ${view_w}x${view_h}x24" \
      "$BUILD_DIR/maxmb_view_headless" --width "$view_w" --height "$view_h" \
      --romfs "$ROOT/switch/romfs" --out "$OUT_DIR" >"$log" 2>&1; then
    pass "$label exited with 0"
  else
    fail "$label exited non-zero (see $log)"
    tail -20 "$log"
  fi

  if grep -q "exit after [0-9][0-9]* frames, gl errors: 0" "$log"; then
    pass "$label: gl errors 0"
  else
    fail "$label: missing 'gl errors: 0' log line"
  fi
  if grep -q "result: PASS (image_errors=0 scene_failures=0)" "$log" &&
      grep -q "textures_missing=0 text_cache=[0-9][0-9]* text_failures=0" "$log"; then
    pass "$label: scenes PASS, all textures loaded, all texts shaped"
  else
    fail "$label: scene, texture or text shaping failure"
  fi
  scenes_ok=1
  for view_scene in root drilled grid panel; do
    if ! grep -q "scene $view_scene: prepared=1 " "$log"; then
      scenes_ok=0
    fi
  done
  if [ "$scenes_ok" -eq 1 ] &&
      grep -q "scene grid: prepared=1 .* panel=0 grid=1" "$log" &&
      grep -q "scene panel: prepared=1 .* panel=1 grid=0" "$log" &&
      grep -q "resize: scene dropped=1 rebuilt=1" "$log"; then
    pass "$label: root/drilled/grid/panel scenes built and resize rebuilt"
  else
    fail "$label: scene log lines missing or unexpected"
  fi
  if grep -q "GL_RENDERER=.*\(llvmpipe\|softpipe\|software\)" "$log"; then
    pass "$label: software renderer recorded (captures are not hardware)"
  else
    printf '  note: GL_RENDERER=%s\n' "$(grep -m1 'GL_RENDERER=' "$log" | sed 's/.*GL_RENDERER=//')"
    pass "$label: renderer recorded"
  fi

  captures_bad=0
  for shot in xmb_root xmb_drilled xmb_grid xmb_grid_glow xmb_panel; do
    file="$OUT_DIR/${shot}_${view_w}x${view_h}.png"
    if [ ! -s "$file" ]; then
      printf '  missing: %s\n' "$file"
      captures_bad=$((captures_bad + 1))
      continue
    fi
    dimensions=$(identify -format '%wx%h' "$file" 2>/dev/null)
    if [ "$dimensions" != "${view_w}x${view_h}" ]; then
      printf '  wrong size: %s (%s)\n' "$file" "$dimensions"
      captures_bad=$((captures_bad + 1))
    fi
  done
  if [ "$captures_bad" -eq 0 ]; then
    pass "$label: 5 captures present with ${view_w}x${view_h} size"
  else
    fail "$label: $captures_bad of 5 captures missing or wrong size"
  fi
  if [ -s "$OUT_DIR/xmb_grid_${view_w}x${view_h}.png" ] &&
      [ -s "$OUT_DIR/xmb_grid_glow_${view_w}x${view_h}.png" ] &&
      ! cmp -s "$OUT_DIR/xmb_grid_${view_w}x${view_h}.png" \
          "$OUT_DIR/xmb_grid_glow_${view_w}x${view_h}.png"; then
    pass "$label: grid glow pulse capture differs from grid"
  else
    fail "$label: grid and grid_glow captures missing or identical"
  fi
done

section "MaXMB app screen (software only)"
# maxmb_app_headless drives the Step 6 app boundary (xmb_app_screen =
# xmb_navigator + xmb_view) through base columns, drill/grid navigation,
# action results and resize. llvmpipe is software rendering: captures prove the
# draw path and app navigation, not Switch hardware behaviour.
for size_pair in "1280 720" "1920 1080"; do
  app_w=${size_pair% *}
  app_h=${size_pair#* }
  label="maxmb-app-${app_w}x${app_h}"
  log="$LOG_DIR/$label.log"
  printf '  ...  %s (%sx%s)\n' "$label" "$app_w" "$app_h"
  if xvfb-run -a -s "-screen 0 ${app_w}x${app_h}x24" \
      "$BUILD_DIR/maxmb_app_headless" --width "$app_w" --height "$app_h" \
      --romfs "$ROOT/switch/romfs" --out "$OUT_DIR" >"$log" 2>&1; then
    pass "$label exited with 0"
  else
    fail "$label exited non-zero (see $log)"
    tail -30 "$log"
  fi

  if grep -q "exit after [0-9][0-9]* frames, gl errors: 0" "$log"; then
    pass "$label: gl errors 0"
  else
    fail "$label: missing 'gl errors: 0' log line"
  fi
  if grep -q "result: PASS (image_errors=0 app_failures=0 gl_errors=0)" "$log"; then
    pass "$label: app navigation, scenes and captures PASS"
  else
    fail "$label: app screen check failed (see $log)"
    grep -m5 "FAIL " "$log" || true
  fi
  if grep -q "PASS media hidden by default: Settings -> TV/Video Services" "$log" &&
      grep -q "PASS media_categories flag restores Photo after Settings" "$log" &&
      grep -q "PASS Game column lists installed titles sorted naturally" "$log" &&
      grep -q "PASS installed title row reports launch_title with its id" "$log"; then
    pass "$label: hidden media flag, ns-style Game rows and A launch result verified"
  else
    fail "$label: hidden-media/Game-row/launch checks missing from log"
  fi
  prepares_ok=1
  for prepare_name in "base users" "base settings" "base photo gallery" \
      "custom grid" "custom tools" "resize 640x360" "resize back"; do
    if ! grep -q "prepare ${prepare_name}: ok=1 dirty=0 ready=1 " "$log"; then
      prepares_ok=0
      printf '  missing prepare: %s\n' "$prepare_name"
    fi
  done
  if [ "$prepares_ok" -eq 1 ] &&
      grep -q "PASS custom fixture textures all resolve (no missing files)" "$log" &&
      grep -q "PASS every shaped text cache entry prepared (no failures)" "$log"; then
    pass "$label: every prepare rebuilt cleanly, textures and texts resolved"
  else
    fail "$label: prepare/texture/text check missing or failed"
  fi

  captures_bad=0
  for shot in xmb_app_users xmb_app_settings xmb_app_game xmb_app_photo \
      xmb_app_grid xmb_app_grid_glow xmb_app_drilled; do
    file="$OUT_DIR/${shot}_${app_w}x${app_h}.png"
    if [ ! -s "$file" ]; then
      printf '  missing: %s\n' "$file"
      captures_bad=$((captures_bad + 1))
      continue
    fi
    dimensions=$(identify -format '%wx%h' "$file" 2>/dev/null)
    if [ "$dimensions" != "${app_w}x${app_h}" ]; then
      printf '  wrong size: %s (%s)\n' "$file" "$dimensions"
      captures_bad=$((captures_bad + 1))
    fi
  done
  for resize_shot in "xmb_app_resize_640x360" "xmb_app_resize_${app_w}x${app_h}"; do
    file="$OUT_DIR/${resize_shot}.png"
    if [ ! -s "$file" ]; then
      printf '  missing: %s\n' "$file"
      captures_bad=$((captures_bad + 1))
    fi
  done
  if [ "$captures_bad" -eq 0 ]; then
    pass "$label: 9 app captures present with expected sizes"
  else
    fail "$label: $captures_bad of 9 app captures missing or wrong size"
  fi
  if [ -s "$OUT_DIR/xmb_app_grid_${app_w}x${app_h}.png" ] &&
      [ -s "$OUT_DIR/xmb_app_grid_glow_${app_w}x${app_h}.png" ] &&
      ! cmp -s "$OUT_DIR/xmb_app_grid_${app_w}x${app_h}.png" \
          "$OUT_DIR/xmb_app_grid_glow_${app_w}x${app_h}.png"; then
    pass "$label: app grid glow pulse capture differs from grid"
  else
    fail "$label: app grid and grid_glow captures missing or identical"
  fi
  if grep -q "GL_RENDERER=.*\(llvmpipe\|softpipe\|software\)" "$log"; then
    pass "$label: software renderer recorded (captures are not hardware)"
  else
    printf '  note: GL_RENDERER=%s\n' "$(grep -m1 'GL_RENDERER=' "$log" | sed 's/.*GL_RENDERER=//')"
    pass "$label: renderer recorded"
  fi
done

section "Installed-title counts"
for titles in 0 1 5 50; do
  run_render "titles-$titles" 1280 720 --titles "$titles" --only root_game
done

# 4. Screenshot checks -------------------------------------------------------
section "Screenshots"
for size in 1280x720 1920x1080; do
  count=0
  bad=0
  for scene in root_users_first_all root_users_last_all \
      root_settings_first_all root_settings_last_all \
      root_theme_settings_first_all root_theme_settings_last_all \
      root_photo_first_all root_music_empty_all root_video_first_all \
      root_game_first_all root_game_last_all root_network_first_all \
      fx_none fx_rounded fx_additive fx_combo fx_glass fx_status fx_blur fx_all \
      bg_wave bg_original bg_captured_wave bg_monthly \
      painter_triangles \
      scale_1 scale_0.75 scale_0.5 \
      fx_debug_overlay debug_bg_wave debug_bg_original \
      debug_bg_captured_wave debug_bg_monthly hints_on \
      day_night_day day_night_night context_panel theme_month \
      theme_original_rail theme_waves_rail \
      status_classic status_plain status_panel status_weekday status_icons \
      boot_identity boot_warning; do
    file="$OUT_DIR/${scene}_${size}.png"
    count=$((count + 1))
    if [ ! -s "$file" ]; then
      printf '  missing: %s\n' "$file"
      bad=$((bad + 1))
      continue
    fi
    dimensions=$(identify -format '%wx%h' "$file" 2>/dev/null)
    if [ "$dimensions" != "$size" ]; then
      printf '  wrong size: %s (%s)\n' "$file" "$dimensions"
      bad=$((bad + 1))
    fi
    bytes=$(stat -c %s "$file")
    # The B4 painter fixture deliberately has a mostly dark clear colour and
    # three flat triangles, so lossless PNG compression is far smaller than
    # the full XMB scenes. It remains covered by the non-blank capture check
    # and has a conservative fixture-specific 4 KB floor.
    minimum_bytes=20000
    if [ "$scene" = "painter_triangles" ]; then
      minimum_bytes=4000
    fi
    if [ "$bytes" -lt "$minimum_bytes" ]; then
      printf '  suspiciously small: %s (%s bytes)\n' "$file" "$bytes"
      bad=$((bad + 1))
    fi
  done
  if [ "$bad" -eq 0 ]; then
    pass "$size: $count screenshots present and non-blank"
  else
    fail "$size: $bad of $count screenshots invalid"
  fi
done

# The 0/1/5/50-title runs are 720p-only; the 500-title catalogue is covered by
# the root_game_* captures above in both resolutions.
title_bad=0
title_count=0
for scene in root_game_0_empty_all root_game_1_first_all \
    root_game_5_first_all root_game_5_last_all \
    root_game_50_first_all root_game_50_last_all; do
  file="$OUT_DIR/${scene}_1280x720.png"
  title_count=$((title_count + 1))
  if [ ! -s "$file" ]; then
    printf '  missing: %s\n' "$file"
    title_bad=$((title_bad + 1))
  fi
done
if [ "$title_bad" -eq 0 ]; then
  pass "installed-title counts: $title_count screenshots present"
else
  fail "installed-title counts: $title_bad of $title_count screenshots invalid"
fi
for titles in 0 1 5 50; do
  if grep -q "fake installed titles: $titles\$" "$LOG_DIR/titles-$titles.log"; then
    pass "titles-$titles: catalogue built with $titles entries"
  else
    fail "titles-$titles: catalogue log line missing or wrong"
  fi
done

if ls "$OUT_DIR"/resize_before_1280x720.png >/dev/null 2>&1 &&
    ls "$OUT_DIR"/resize_after_1920x1080.png >/dev/null 2>&1; then
  pass "resize screenshots written"
else
  fail "resize screenshots missing"
fi

# 5. Software renderer marker -----------------------------------------------
section "Renderer identity"
renderer=$(grep -m1 "GL_RENDERER=" "$LOG_DIR/render-720p.log" | sed 's/.*GL_RENDERER=//')
if [ -z "$renderer" ] || printf '%s' "$renderer" | grep -qi 'llvmpipe\|softpipe\|software\|null'; then
  pass "software renderer detected ($renderer) - screenshots are not hardware"
else
  printf '  note: GL_RENDERER=%s\n' "$renderer"
  pass "renderer recorded"
fi
{
  printf 'OpenXMB headless test run\n'
  printf 'date: %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
  printf 'GL_VENDOR=%s\n' "$(grep -m1 'GL_VENDOR=' "$LOG_DIR/render-720p.log" | sed 's/.*GL_VENDOR=//')"
  printf 'GL_RENDERER=%s\n' "$renderer"
  printf 'GL_VERSION=%s\n' "$(grep -m1 'GL_VERSION=' "$LOG_DIR/render-720p.log" | sed 's/.*GL_VERSION=//')"
  printf 'GLSL=%s\n' "$(grep -m1 'GL_SHADING_LANGUAGE_VERSION=' "$LOG_DIR/render-720p.log" | sed 's/.*GL_SHADING_LANGUAGE_VERSION=//')"
  printf 'checks: %d\nfailures: %d\n' "$CHECKS" "$FAILURES"
} >"$LOG_DIR/summary.txt"

printf '\nRESULT: %s (%d checks, %d failed)\n' \
  "$([ "$FAILURES" -eq 0 ] && echo PASS || echo FAIL)" "$CHECKS" "$FAILURES"
exit "$([ "$FAILURES" -eq 0 ] && echo 0 || echo 1)"
