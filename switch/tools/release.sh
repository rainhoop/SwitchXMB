#!/usr/bin/env bash
# Puts the files of a release into dist/release/. Publishes nothing.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
version=$(sed -n 's/^set(XMB_VERSION \([0-9.]*\)).*/\1/p' switch/launcher.cmake)
program=build-switch/SwitchXMB.nro
out=dist/release
[ -n "$version" ] || { echo "no version in switch/launcher.cmake"; exit 1; }
[ -f "$program" ] || { echo "$program is not built"; exit 1; }
# The version the program was really built with.
grep -aq "SwitchXMB/$version" "$program" || { echo "$program is not version $version, build it again"; exit 1; }
mkdir -p "$out"
cp "$program" "$out/SwitchXMB.nro"
(cd "$out" && sha256sum SwitchXMB.nro | sed 's/ \*/  /' >SwitchXMB.nro.sha256)
tr -d '\r' <CHANGELOG.md | awk -v v="$version" '/^## /{on=($2==v); next} on' | sed '/./,$!d' >"$out/notes.md"
[ -s "$out/notes.md" ] || { echo "CHANGELOG.md has no section $version"; exit 1; }
[ -z "$(git status --porcelain 2>/dev/null)" ] || echo "note: there are changes that are not committed"
echo "v$version"
cat "$out/SwitchXMB.nro.sha256"
ls -l "$out"
