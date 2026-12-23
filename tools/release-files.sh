#!/usr/bin/env bash
# Gets dist/ ready for tools/publish.sh, after build.sh: adds the preset library, or leaves Stable out when this
# version's section in docs/CHANGES.md starts with the line "Experimental only".
# Usage: tools/release-files.sh <dist folder>
#        tools/release-files.sh --check    fails when the version in version.h has no notes (tools/lint.sh)
set -euo pipefail
cd "$(dirname "$0")/.."
changes=${CHANGES:-docs/CHANGES.md}
version=${VERSION:-$(sed -n 's/#define PHOSPHOR_VERSION_STRING "\(.*\)"/\1/p' src/common/version.h)}
section=$(awk -v v="## $version" '/^## /{on=($0==v); next} on && NF' "$changes")
grep -q '^- ' <<<"$section" || { echo "$changes has no notes for $version"; exit 1; }
if grep -vE '^(- .*|Experimental only)$' <<<"$section"; then echo "$changes: each line for $version is a \"- \" bullet or exactly \"Experimental only\""; exit 1; fi
only=no; if grep -qx 'Experimental only' <<<"$section"; then only=yes; fi
if [ "$1" = --check ]; then
  if [ $only = yes ] && grep -q '^EXP_FEATURES=""' build.sh; then echo "$version is Experimental only, but EXP_FEATURES in build.sh is empty"; exit 1; fi
  exit
fi

if [ $only = yes ]; then
  [ -f "$1/latest-experimental.json" ] || { echo "$version is Experimental only, but there is no Experimental build (EXP_FEATURES in build.sh)"; exit 1; }
  rm -f "$1/latest.json" "$1/Phosphor-$version-portable.zip" "$1/latest-linux.json" "$1/Phosphor-$version-linux.tar.xz"
  exit   # new presets may need this version, so Stable users get them with the next Stable one
fi
[ -f "$1/latest-linux.json" ] || { echo "The Linux version was built without its window (Qt, tools/linux/build-qt.sh)"; exit 1; }
mkdir -p "$1/presets"
cp presets/*.phosphor presets/library.txt presets/suggest.txt "$1/presets/"
