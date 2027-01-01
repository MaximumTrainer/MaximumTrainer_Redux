#!/usr/bin/env bash
# Renders the landing page's two videos, 1280x720 at 60 fps. "Ride Real Roads":
# a sprint to the line at Longchamp, a workout in a group in the sun on Alpe
# d'Huez, the cobbles of Flanders, two gear shifts in first person by snowy Lake
# Minnewanka, then the rain in Central Park, 23 s. "Ride Together": five friends
# by the sea on Milan-San Remo, in the snow, in Central Park at night, then
# through the crowd on Alpe d'Huez, messages coming in, 23 s.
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

# clip NAME COURSE METRES_BEFORE_THE_LINE WEATHER HOUR W/KG CADENCE HEART_RATE
clip() {
  MT_NO_NETWORK=1 MT_GRAPHICS=high MT_RACE_HOUR=$5 MT_RACE_WEATHER=$4 MT_PREVIEW_DARK=1 \
    MT_RACE_VIDEO_FPS=60 MT_RACE_VIDEO_FRAMES=${FRAMES:-390} MT_RACE_VIDEO_SIZE=1280x720 \
    MT_RACE_VIDEO_WKG=$6 MT_RACE_VIDEO_CADENCE=$7 MT_RACE_VIDEO_HR=$8 \
    "${RUN[@]}" --race-video "$WORK/$1" "$2" "$3"
}
# From the 200 m banner on a wheel, out of the draft and past it, to just before the line.
MT_RACE_VIDEO_SPRINT="3.5|9.9" FRAMES=1000 clip sprint longchamp 220 fair 17 2.98 108 181 & sprint=$!
MT_PREVIEW_CAMERA=first_person MT_PREVIEW_SHIFT="2.2|1;3.8|1" FRAMES=330 clip snow lake-minnewanka 14300 fair 13 3.0 88 149 & snow=$!
# The Oude Kwaremont, 8 km from the line.
clip cobbles flanders 8060 fair 15 2.9 74 164 & cobbles=$!
wait "$sprint"
wait "$snow"
wait "$cobbles"
export MT_PREVIEW_TOPBAR=1 MT_PREVIEW_WORKOUT=1
# 5.9 km from the top, the church ahead: 2.98 W/kg sits on the front group's wheels.
clip sun alpe-dhuez 5945 fair 16 2.98 88 158 & sun=$!
# 1.2 km in, the front group still together.
clip rain central-park 17981 rain 14 3.0 91 151 & rain=$!
wait "$sun"
wait "$rain"
# 4.1 km in, the village on the hill ahead.
MT_PREVIEW_GROUP=5 MT_PREVIEW_CHAT="2.5|Julie|Look at that view!" FRAMES=390 \
  clip together milan-sanremo 27450 fair 10 3.0 90 149 & together=$!
MT_PREVIEW_GROUP=5 MT_PREVIEW_CHAT="2.4|Sam|My bottle is frozen" FRAMES=390 \
  clip white lake-minnewanka 23000 fair 14 2.9 88 151 & white=$!
MT_PREVIEW_GROUP=5 MT_PREVIEW_CHAT="2.4|Alex|One more lap?" FRAMES=390 \
  clip night central-park 16700 fair 21 2.9 91 147 & night=$!
wait "$together"
wait "$white"
wait "$night"
# Where the fans come onto the road, 3.5 km in.
MT_PREVIEW_GROUP=5 MT_RACE_VIDEO_NAME=Leo MT_PREVIEW_CAMERA=first_person MT_PREVIEW_CHAT="2.6|Julie|This crowd!!;6|Marc|Allez allez!" FRAMES=570 \
  clip crowd alpe-dhuez 10774 fair 16 3.0 85 155 & crowd=$!
wait "$crowd"

# The first second of each left out: the sensors' first readings come in during it.
"$FFMPEG" -y -loglevel error -framerate 60 -start_number 695 -i "$WORK/sprint/frame-%05d.png" \
  -framerate 60 -start_number 60 -i "$WORK/sun/frame-%05d.png" \
  -framerate 60 -start_number 60 -i "$WORK/cobbles/frame-%05d.png" \
  -framerate 60 -start_number 60 -i "$WORK/snow/frame-%05d.png" \
  -framerate 60 -start_number 60 -i "$WORK/rain/frame-%05d.png" \
  -filter_complex "[0][1]xfade=transition=fade:duration=0.5:offset=4.5[a];[a][2]xfade=transition=fade:duration=0.5:offset=9[b];[b][3]xfade=transition=fade:duration=0.5:offset=13.5[c];[c][4]xfade=transition=fade:duration=0.5:offset=17.5" \
  -c:v libx264 -preset slow -t 23 -crf 28 -pix_fmt yuv420p -movflags +faststart "$DEST/course_workout.mp4"
"$FFMPEG" -y -loglevel error -i "$WORK/sprint/frame-00720.png" -q:v 3 "$DEST/course_workout.jpg"
"$FFMPEG" -y -loglevel error -framerate 60 -start_number 60 -i "$WORK/together/frame-%05d.png" \
  -framerate 60 -start_number 60 -i "$WORK/white/frame-%05d.png" \
  -framerate 60 -start_number 60 -i "$WORK/night/frame-%05d.png" \
  -framerate 60 -start_number 60 -i "$WORK/crowd/frame-%05d.png" \
  -filter_complex "[0][1]xfade=transition=fade:duration=0.5:offset=5[a];[a][2]xfade=transition=fade:duration=0.5:offset=10[b];[b][3]xfade=transition=fade:duration=0.5:offset=15" \
  -t 23 -c:v libx264 -preset slow -crf 27 -pix_fmt yuv420p -movflags +faststart "$DEST/group_workout.mp4"
# Its poster with a message on it.
"$FFMPEG" -y -loglevel error -i "$WORK/crowd/frame-00260.png" -q:v 3 "$DEST/group_workout.jpg"
ls -l "$DEST"
