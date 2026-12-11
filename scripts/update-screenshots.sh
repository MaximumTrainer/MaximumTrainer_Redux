#!/usr/bin/env bash
#
# Regenerate the README / GitHub Pages screenshots in docs/assets/screenshots/.
#
# The app has a headless capture mode (--screenshots) that runs a scripted demo
# workout and dumps PNGs, then quits. This script runs that mode in dark theme
# (what the docs use) and copies the freshly captured images over the ones the
# docs already reference. Files the docs use but the capture mode does not
# produce (e.g. the group workout images) are left untouched.
#
# The capture runs on a throwaway profile (its own HOME and XDG dirs, dark
# theme only), so the images show defaults and never your weight, trainer or
# sign-ins, and your real settings are not touched.
#
# Usage:
#   scripts/update-screenshots.sh [path-to-MaximumTrainer-binary-or-AppImage]
#
# Defaults to build/release/MaximumTrainer. Build first (see CLAUDE.md) if it
# does not exist. QWT in a non-standard prefix needs LD_LIBRARY_PATH set, e.g.:
#   LD_LIBRARY_PATH=/tmp/qwt6/lib scripts/update-screenshots.sh
# A release AppImage works too and renders with the Qt the app ships with
# (a distro Qt can swap the bundled Inter font for the desktop font).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="${1:-$REPO_ROOT/build/release/MaximumTrainer}"
DEST="$REPO_ROOT/docs/assets/screenshots"
SHOTS="$(mktemp -d)"

# Capture-mode output name -> docs filename. Most match 1:1; the Bluetooth page
# is captured as "sensors" but the docs call it "devices".
declare -A RENAME=( [screenshot_sensors.png]=screenshot_devices.png )

trap 'rm -rf "$SHOTS"' EXIT

if [[ ! -x "$BIN" ]]; then
  echo "error: binary not found at $BIN" >&2
  echo "       build it first (see CLAUDE.md) or pass the path as an argument." >&2
  exit 1
fi

RUN=("$BIN")
[[ "$BIN" == *.AppImage ]] && RUN+=(--appimage-extract-and-run)

PROFILE="$SHOTS/profile"
mkdir -p "$PROFILE/.config/MaximumTrainer" "$SHOTS/out"
printf '[General]\napp_theme=1\n' > "$PROFILE/.config/MaximumTrainer/MaximumTrainer_Redux.conf"
export HOME="$PROFILE" XDG_CONFIG_HOME="$PROFILE/.config" \
       XDG_DATA_HOME="$PROFILE/.local/share" XDG_CACHE_HOME="$PROFILE/.cache"

echo "Capturing screenshots to $SHOTS ..."
"${RUN[@]}" --screenshots "$SHOTS/out"

echo "Updating docs screenshots in $DEST ..."
updated=0
for src in "$SHOTS"/out/*.png; do
  [[ -e "$src" ]] || continue
  name="$(basename "$src")"
  target="${RENAME[$name]:-$name}"
  # Only refresh images the docs already use; don't dump unused captures.
  if [[ -f "$DEST/$target" ]]; then
    cp "$src" "$DEST/$target"
    echo "  updated $target"
    updated=$((updated + 1))
  fi
done

# A course ride, the whole window at 1280x720: the start of Milan-San Remo,
# in the bunch between the fans; shots 5 s apart, the one 16 s in kept (the
# course takes about 12 s to load on a software renderer).
if [[ -f "$DEST/screenshot_course_race.png" ]]; then
  MT_FAST_FORWARD=1 MT_COURSE_GPU=1 MT_RACE_HOUR=16 MT_COURSE_CHECK_SIZE=1280x720 \
    "${RUN[@]}" --ride-course milan-sanremo "$SHOTS/race" 20
  cp "$SHOTS/race/screen-04.png" "$DEST/screenshot_course_race.png"
  echo "  updated screenshot_course_race.png"
  updated=$((updated + 1))
fi

# A workout on Milan-San Remo, the whole window at 1280x720 (as on a small
# screen): warped 22 s through the first town, then a minute at real speed
# among the bots, the last capture kept.
if [[ -f "$DEST/screenshot_course_workout.png" ]]; then
  MT_FAST_FORWARD=1 MT_COURSE_GPU=1 MT_RACE_HOUR=16 MT_COURSE_CHECK_WORKOUT=1 MT_COURSE_CHECK_SIZE=1280x720 \
    MT_COURSE_CHECK_WARP=3 MT_COURSE_CHECK_WARP_FOR=22 \
    "${RUN[@]}" --ride-course milan-sanremo "$SHOTS/workout" 60
  cp "$(ls "$SHOTS"/workout/screen-*.png | sort -V | tail -1)" "$DEST/screenshot_course_workout.png"
  echo "  updated screenshot_course_workout.png"
  updated=$((updated + 1))
fi

# A workout on Alpe d'Huez, the whole window at 1280x720: warped 50 s up the
# climb to the meadows at hairpin 14 (5 km), then real speed, the shot 75 s in.
if [[ -f "$DEST/screenshot_workout_alpe.png" ]]; then
  MT_FAST_FORWARD=1 MT_COURSE_GPU=1 MT_RACE_HOUR=16 MT_COURSE_CHECK_WORKOUT=1 MT_COURSE_CHECK_SIZE=1280x720 \
    MT_COURSE_CHECK_WARP=6 MT_COURSE_CHECK_WARP_FOR=50 \
    "${RUN[@]}" --ride-course alpe-dhuez "$SHOTS/alpe" 75
  cp "$SHOTS/alpe/screen-16.png" "$DEST/screenshot_workout_alpe.png"
  echo "  updated screenshot_workout_alpe.png"
  updated=$((updated + 1))
fi

echo "Done. $updated image(s) updated."
echo "Review with 'git diff --stat docs/assets/screenshots' and commit what you want."
