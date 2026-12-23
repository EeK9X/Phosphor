#!/usr/bin/env bash
# Tests tools/release-files.sh: what a release is published from. No network.
set -uo pipefail
src=$(cd "$(dirname "$0")/.." && pwd)
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
fails=0
check() { if eval "$2"; then echo "ok: $1"; else echo "FAIL: $1"; fails=$((fails+1)); fi; }
export CHANGES=$t/CHANGES.md VERSION
printf '# Changes\n\n## 2.0.0\nExperimental only\n- Experimental: new\n\n## 1.9.0\n- Fix\n\n## 1.8.0\n\n## 1.7.0\n- Old\n\n## 1.6.0\nExperimental only.\n- New\n' > "$CHANGES"
files() {   # <version> [experimental]
  VERSION=$1; rm -rf "$t/d"; mkdir "$t/d"; touch "$t/d/latest.json" "$t/d/Phosphor-$1-portable.zip" "$t/d/latest-linux.json" "$t/d/Phosphor-$1-linux.tar.xz"
  [ "${2:-}" != no-linux ] || { rm "$t/d/latest-linux.json"; set -- "$1"; }
  if [ -n "${2:-}" ]; then touch "$t/d/latest-experimental.json" "$t/d/Phosphor-$1-experimental-portable.zip"; fi
  bash "$src/tools/release-files.sh" "$t/d" > "$t/out" 2>&1
}
files 1.9.0 experimental; rc=$?
check "a normal version keeps both editions" '[ $rc = 0 ] && [ -f "$t/d/latest.json" ] && [ -f "$t/d/latest-experimental.json" ] && [ -f "$t/d/latest-linux.json" ]'
check "the preset library goes along" '[ -f "$t/d/presets/library.txt" ] && [ "$(ls "$t"/d/presets/*.phosphor | wc -l)" = "$(ls "$src"/presets/*.phosphor | wc -l)" ]'
files 2.0.0 experimental; rc=$?
check "Experimental only leaves Stable out" '[ $rc = 0 ] && [ ! -f "$t/d/latest.json" ] && [ ! -f "$t/d/Phosphor-2.0.0-portable.zip" ] && [ -z "$(ls "$t/d" | grep linux)" ] && [ -f "$t/d/latest-experimental.json" ]'
check "Experimental only leaves the presets of Stable users alone" '[ ! -d "$t/d/presets" ]'
files 2.0.0; rc=$?
check "Experimental only without an Experimental build is refused" '[ $rc != 0 ]'
files 1.9.0 no-linux; rc=$?
check "a Linux version built without its window is refused" '[ $rc != 0 ]'
files 1.8.0; rc=$?
check "a version without notes is refused" '[ $rc != 0 ]'
files 1.6.0 experimental; rc=$?
check "a misspelled \"Experimental only\" is refused" '[ $rc != 0 ]'
exit $fails
