#!/usr/bin/env bash
#
# Frame-time benchmark for the course view: rides a few demanding scenes at
# 1920x1080 on the real graphics card and checks each against the frame budget.
#
# Target: 30 FPS at 1080p on a 2022-2023 integrated GPU (Intel Arc or
# Radeon 680M class). Budgets are for the reference machine (AMD Radeon
# 780M, 60 FPS there), about twice as fast, so a scene that fits here
# leaves room on the target:
#   GPU draw   <= 16 ms   (GPU timestamps, QSG_RHI_PROFILE=1)
#   CPU        <= 12 ms   (painting the cards + recording the GPU frame)
# Slower or faster cards: scale with MT_BENCH_SCALE (2 = budgets twice as loose).
#
# CI runners have no GPU (software rendering), so this is a local check:
# run it before and after any course rendering change.
#
# Usage:
#   scripts/course-gpu-bench.sh [path-to-MaximumTrainer]
# QWT in a non-standard prefix needs LD_LIBRARY_PATH, e.g.:
#   LD_LIBRARY_PATH=/tmp/qwt6/lib scripts/course-gpu-bench.sh
# MT_BENCH_PROFILE=DIR reuses a profile directory (keeps downloaded map data
# between runs); by default a throwaway one is used.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="${1:-$REPO_ROOT/build/release/MaximumTrainer}"
SCALE="${MT_BENCH_SCALE:-1}"
GPU_BUDGET_MS=$(awk -v s="$SCALE" 'BEGIN { print 16 * s }')
CPU_BUDGET_MS=$(awk -v s="$SCALE" 'BEGIN { print 12 * s }')

if [[ ! -x "$BIN" ]]; then
  echo "error: binary not found at $BIN (build first, see CLAUDE.md)" >&2
  exit 1
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
PROFILE="${MT_BENCH_PROFILE:-$WORK/profile}"
mkdir -p "$PROFILE/.config" "$PROFILE/.local/share"

# name | course | metres before the line | hour
SCENES=(
  "milan start crowd|milan-sanremo|31600|13"
  "milan town golden hour|milan-sanremo|31600|17.5"
  "cipressa fields|milan-sanremo|24280|15.5"
  "ventoux|mont-ventoux|16800|13"
  "mont-royal|mont-royal|9000|13"
)

failed=0
printf '%-24s %10s %10s %10s  %s\n' scene "GPU ms" "CPU ms" "frame ms" verdict
for scene in "${SCENES[@]}"; do
  IFS='|' read -r name course before hour <<< "$scene"
  log="$WORK/$course-$before-$hour.log"
  HOME="$PROFILE" XDG_CONFIG_HOME="$PROFILE/.config" XDG_DATA_HOME="$PROFILE/.local/share" \
  QSG_RHI_PROFILE=1 MT_COURSE_GPU=1 MT_RACE_HOUR="$hour" MT_RACE_VIDEO_TIMING=1 \
  MT_RACE_VIDEO_FPS=30 MT_RACE_VIDEO_WKG=3.0 MT_RACE_VIDEO_SIZE=1920x1080 MT_RACE_VIDEO_FRAMES=150 \
    "$BIN" --race-video "$WORK/out" "$course" "$before" > "$log" 2>&1 || true
  # The last report: frames 101-150, once the scene has settled.
  line=$(grep "frames to 150" "$log" | tail -1 || true)
  if [[ -z "$line" ]]; then
    printf '%-24s %10s %10s %10s  %s\n' "$name" - - - "NO RESULT (see $log)"
    failed=1
    continue
  fi
  frame=$(sed -E 's/.*: ([0-9.]+) ms average.*/\1/' <<< "$line")
  paint=$(sed -E 's/.*paint ([0-9.]+) ms.*/\1/' <<< "$line")
  record=$(sed -E 's/.*GPU record ([0-9.]+) ms.*/\1/' <<< "$line")
  gpu=$(sed -E 's/.*GPU draw ([0-9.]+) ms.*/\1/' <<< "$line")
  cpu=$(awk -v a="$paint" -v b="$record" 'BEGIN { printf "%.2f", a + b }')
  verdict=$(awk -v g="$gpu" -v c="$cpu" -v gb="$GPU_BUDGET_MS" -v cb="$CPU_BUDGET_MS" \
    'BEGIN { if (g == 0) print "no GPU timing"; else if (g > gb || c > cb) print "OVER"; else print "ok" }')
  [[ "$verdict" == ok ]] || failed=1
  printf '%-24s %10s %10s %10s  %s\n' "$name" "$gpu" "$cpu" "$frame" "$verdict"
done
echo "budgets: GPU <= ${GPU_BUDGET_MS} ms, CPU <= ${CPU_BUDGET_MS} ms (scale $SCALE)"
exit "$failed"
