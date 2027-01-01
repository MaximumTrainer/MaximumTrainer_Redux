#!/usr/bin/env bash
#
# Regenerate the README / GitHub Pages screenshots in docs/assets/screenshots/.
#
# The app has a headless capture mode (--screenshots) that runs a scripted demo
# workout and dumps PNGs, then quits. This script runs that mode in dark theme
# (what the docs use) and copies the freshly captured images over the ones the
# docs already reference. Files the docs use but the capture mode does not
# produce are left untouched.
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
printf '[General]\napp_theme=1\n\n[courses]\ngraphics=high\n' > "$PROFILE/.config/MaximumTrainer/MaximumTrainer_Redux.conf"
# English day and month names whatever this computer's language.
export LC_ALL=C.UTF-8 LANG=C.UTF-8 LANGUAGE=en
export HOME="$PROFILE" XDG_CONFIG_HOME="$PROFILE/.config" \
       XDG_DATA_HOME="$PROFILE/.local/share" XDG_CACHE_HOME="$PROFILE/.cache"

echo "Capturing screenshots to $SHOTS ..."
# No window opens: the pages are drawn off screen (MT_COURSE_GPU=1 keeps the
# Courses settings, hidden without a graphics chip), the courses frame by frame.
# (A release AppImage has no offscreen plugin: SCREENSHOT_PLATFORM=xcb.)
QT_QPA_PLATFORM="${SCREENSHOT_PLATFORM:-offscreen}" MT_COURSE_GPU=1 "${RUN[@]}" --screenshots "$SHOTS/out"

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

# Runs --race-video; without a graphics chip the road is missing, so nothing is kept.
race_frames() {
  "${RUN[@]}" --race-video "$@" 2>&1 | tee "$SHOTS/race.log"
  if ! grep -q "Course scene and pipelines ready" "$SHOTS/race.log"; then
    echo "error: no graphics chip here: the course was not drawn, its picture is left as it was" >&2
    exit 1
  fi
}

# One frame of a ride at 1280x720 (--race-video: the same on any computer).
# course_shot NAME COURSE METRES_LEFT HOUR WEATHER W/KG CADENCE HEART_RATE FRAME
course_shot() {
  [[ -f "$DEST/screenshot_$1.png" ]] || return 0
  MT_GRAPHICS=high MT_RACE_HOUR=$4 MT_RACE_WEATHER=$5 MT_PREVIEW_DARK=1 \
    MT_RACE_VIDEO_FPS=${FPS:-1} MT_RACE_VIDEO_FRAMES=$(($9 + 1)) MT_RACE_VIDEO_SIZE=1280x720 \
    MT_RACE_VIDEO_WKG=$6 MT_RACE_VIDEO_CADENCE=$7 MT_RACE_VIDEO_HR=$8 \
    race_frames "$SHOTS/$1" "$2" "$3"
  cp "$SHOTS/$1/frame-$(printf '%05d' "$9").png" "$DEST/screenshot_$1.png"
  echo "  updated screenshot_$1.png"
  updated=$((updated + 1))
}
# Out of the saddle on Alpe d'Huez, over ALLEZ painted on the road.
MT_RACE_VIDEO_BOTS=50 course_shot course_race alpe-dhuez 6700 15 fair 3.05 82 162 8
# A workout near the top of Mont Ventoux, in a wheel.
MT_PREVIEW_TOPBAR=1 MT_PREVIEW_WORKOUT=1 course_shot course_workout mont-ventoux 1500 17 fair 2.7 92 148 8
# The cobbles of the Oude Kwaremont, between the fans.
course_shot cobbles flanders 8000 15 grey 2.9 74 164 5
# The mountains by Lake Minnewanka.
FPS=2 course_shot snow lake-minnewanka 3000 14 fair 2.9 88 151 11
# Down to the lighthouse of Formentor.
course_shot lighthouse cap-de-formentor 1000 17 fair 2.8 86 155 9

# A workout with five friends on the Central Park loop, rendered frame by frame.
if [[ -f "$DEST/screenshot_group_workout.png" ]]; then
  MT_GRAPHICS=high MT_RACE_HOUR=10 MT_RACE_WEATHER=fair MT_PREVIEW_DARK=1 MT_PREVIEW_TOPBAR=1 MT_PREVIEW_WORKOUT=1 \
    MT_PREVIEW_GROUP=5 MT_PREVIEW_CHAT="1.6|Julie|Last one, hold on!" MT_RACE_VIDEO_FPS=10 MT_RACE_VIDEO_FRAMES=31 MT_RACE_VIDEO_SIZE=1280x720 \
    MT_RACE_VIDEO_WKG=2.7 MT_RACE_VIDEO_CADENCE=92 MT_RACE_VIDEO_HR=148 \
    race_frames "$SHOTS/group" central-park 7000
  cp "$SHOTS/group/frame-00030.png" "$DEST/screenshot_group_workout.png"
  echo "  updated screenshot_group_workout.png"
  updated=$((updated + 1))
fi

# A workout on the Central Park loop in the rain: the wet road reflecting the park.
if [[ -f "$DEST/screenshot_workout_rain.png" ]]; then
  MT_GRAPHICS=high MT_RACE_HOUR=16 MT_RACE_WEATHER=rain MT_PREVIEW_DARK=1 MT_PREVIEW_TOPBAR=1 MT_PREVIEW_WORKOUT=1 \
    MT_RACE_VIDEO_FPS=10 MT_RACE_VIDEO_FRAMES=41 MT_RACE_VIDEO_SIZE=1280x720 \
    MT_RACE_VIDEO_WKG=2.7 MT_RACE_VIDEO_CADENCE=92 MT_RACE_VIDEO_HR=148 \
    race_frames "$SHOTS/rain" central-park 16700
  cp "$SHOTS/rain/frame-00040.png" "$DEST/screenshot_workout_rain.png"
  echo "  updated screenshot_workout_rain.png"
  updated=$((updated + 1))
fi

echo "Done. $updated image(s) updated."
echo "Review with 'git diff --stat docs/assets/screenshots' and commit what you want."
