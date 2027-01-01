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

# A course ride at 1280x720: up Alpe d'Huez at 8.5 km, a cheer painted on the
# road, the fans along the climb, the valley behind; frame 13 kept.
if [[ -f "$DEST/screenshot_course_race.png" ]]; then
  MT_GRAPHICS=high MT_RACE_HOUR=16 MT_RACE_WEATHER=fair MT_PREVIEW_DARK=1 \
    MT_RACE_VIDEO_FPS=1 MT_RACE_VIDEO_FRAMES=14 MT_RACE_VIDEO_SIZE=1280x720 \
    MT_RACE_VIDEO_WKG=2.7 MT_RACE_VIDEO_CADENCE=82 MT_RACE_VIDEO_HR=158 \
    race_frames "$SHOTS/race" alpe-dhuez 5830
  cp "$SHOTS/race/frame-00013.png" "$DEST/screenshot_course_race.png"
  echo "  updated screenshot_course_race.png"
  updated=$((updated + 1))
fi

# A workout on Mont Ventoux in the evening sun, the whole window at 1280x720:
# 3.5 km up through the vineyards beside a bot, long shadows. Rendered frame
# by frame (--race-video), so it is the same on any computer; frame 20 kept.
if [[ -f "$DEST/screenshot_course_workout.png" ]]; then
  MT_GRAPHICS=high MT_RACE_HOUR=18 MT_RACE_WEATHER=fair MT_PREVIEW_DARK=1 MT_PREVIEW_TOPBAR=1 MT_PREVIEW_WORKOUT=1 \
    MT_RACE_VIDEO_FPS=10 MT_RACE_VIDEO_FRAMES=21 MT_RACE_VIDEO_SIZE=1280x720 \
    MT_RACE_VIDEO_WKG=2.7 MT_RACE_VIDEO_CADENCE=92 MT_RACE_VIDEO_HR=148 \
    race_frames "$SHOTS/workout" mont-ventoux 18000
  cp "$SHOTS/workout/frame-00020.png" "$DEST/screenshot_course_workout.png"
  echo "  updated screenshot_course_workout.png"
  updated=$((updated + 1))
fi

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
