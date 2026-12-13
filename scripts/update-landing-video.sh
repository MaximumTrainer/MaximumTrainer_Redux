#!/usr/bin/env bash
# Renders the landing page's "Ride Real Roads" video: a workout on Milan-San
# Remo, in the draft behind two bots by the sea, 8 s at 60 fps, 1280x720.
# The frames come from --race-video (stepped frame by frame, the same on any
# computer); ffmpeg encodes them to H.264 (every browser plays it).
#
#   scripts/update-landing-video.sh [path/to/MaximumTrainer]
#
# ffmpeg: on the PATH, or FFMPEG=/path/to/ffmpeg.
set -euo pipefail
cd "$(dirname "$0")/.."
BIN=${1:-build/release/MaximumTrainer}
FFMPEG=${FFMPEG:-$(command -v ffmpeg || true)}
DEST=docs/assets/videos
if [[ ! -x "$BIN" ]]; then
  echo "error: binary not found at $BIN" >&2
  exit 1
fi
if [[ -z "$FFMPEG" ]]; then
  echo "error: ffmpeg not found; put it on the PATH or set FFMPEG" >&2
  exit 1
fi
RUN=("$BIN")
[[ "$BIN" == *.AppImage ]] && RUN+=(--appimage-extract-and-run)

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/profile/.config" "$DEST"
export HOME="$WORK/profile" XDG_CONFIG_HOME="$WORK/profile/.config" \
       XDG_DATA_HOME="$WORK/profile/.local/share" XDG_CACHE_HOME="$WORK/profile/.cache"

# 28.5 km from the line: 3 km in, where 2.7 W/kg sits on the front group's wheels.
MT_NO_NETWORK=1 MT_GRAPHICS=high MT_RACE_HOUR=16 MT_RACE_WEATHER=fair \
  MT_PREVIEW_DARK=1 MT_PREVIEW_TOPBAR=1 MT_PREVIEW_WORKOUT=1 \
  MT_RACE_VIDEO_FPS=60 MT_RACE_VIDEO_FRAMES=540 MT_RACE_VIDEO_SIZE=1280x720 \
  MT_RACE_VIDEO_WKG=2.7 MT_RACE_VIDEO_CADENCE=92 MT_RACE_VIDEO_HR=148 \
  "${RUN[@]}" --race-video "$WORK/frames" milan-sanremo 28500

# The first second left out: the sensors' first readings come in during it.
"$FFMPEG" -y -loglevel error -framerate 60 -start_number 60 -i "$WORK/frames/frame-%05d.png" -frames:v 480 \
  -c:v libx264 -preset slow -crf 26 -pix_fmt yuv420p -movflags +faststart "$DEST/course_workout.mp4"
"$FFMPEG" -y -loglevel error -i "$WORK/frames/frame-00060.png" -q:v 3 "$DEST/course_workout.jpg"
ls -l "$DEST"
