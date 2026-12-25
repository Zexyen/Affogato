#!/usr/bin/env bash
# The names release.yml builds with, as lines for $GITHUB_ENV: run from the top of the repository that is released, a
# project that has Affogato in affogato/ or Affogato itself. The game is the one tools/agbuild/build.rs finds.
set -euo pipefail
ag=. game=games/standin
if [ -d affogato/runtime ]; then
  ag=affogato
  found=(games/*/runtime/project.h)
  [ "${#found[@]}" = 1 ] && [ -f "${found[0]}" ] || { echo "games/: one folder with a runtime/project.h is needed" >&2; exit 1; }
  game="${found[0]%/runtime/project.h}"
fi
name() { sed -n "s/^#define PROJECT_$1 \"\([^\"]*\)\".*/\1/p" "$game/runtime/project.h"; }
ui="$game/launcher/ui"
[ -f "$ui/launcher.rml" ] || ui="$ag/launcher/ui"
if [ "${GITHUB_REF_TYPE:-}" = tag ]; then version="$GITHUB_REF_NAME"; else version="dev-${GITHUB_SHA::7}"; fi
echo "AG=$ag"              # the shared code
echo "GAME=$game"
echo "UI=$ui"              # the launcher's screens
echo "APP=$(name NAME)"
files=$(name APPIMAGE_NAME)
[ -n "$files" ] || files=$(name NAME | tr ' ' -)
echo "FILES=$files"        # what the archives' names start with
slug=$(name SLUG) launcher=$(name LAUNCHER) program=$(name PROGRAM)
echo "LAUNCHER=${launcher:-$slug-launcher}"    # runtime/project_names.h has the same defaults
echo "PROGRAM=${program:-$slug-game}"
echo "VERSION=$version"
