#!/usr/bin/env bash
# Course graphics check (#751): a course loads and draws on the graphics card
# at the High level, and Auto detect's benchmark completes.
#
# Usage: scripts/course-graphics-check.sh <app-binary> <out-dir> [course] [seconds]
#
# Rides <course> (default mont-royal) for <seconds> (default 30) with
# --ride-course and MT_GRAPHICS=high, then runs --graphics-bench --all. The
# window grabs and both logs land in <out-dir>. Passes when the ride opened on
# the GPU, frames reached the screen, the view never fell back to the CPU, and
# the benchmark printed its suggestion. Frame rates are logged, not checked: a
# CI runner's virtual GPU says nothing about a real machine's.
set -euo pipefail

app="$1"
out="$2"
course="${3:-mont-royal}"
seconds="${4:-30}"

case "$(uname -s)" in
  Darwin) log="$HOME/Library/Application Support/MaximumTrainer/MaximumTrainer_Redux/MaximumTrainer.log" ;;
  *)      log="${XDG_DATA_HOME:-$HOME/.local/share}/MaximumTrainer/MaximumTrainer_Redux/MaximumTrainer.log" ;;
esac

mkdir -p "$out"
fail() { echo "::error::course graphics check: $*"; exit 1; }

# Runs the app with a time limit (perl alarm: macOS has no timeout(1)) and
# keeps only this run's log lines in $out/<name>.log.
run_app() {
  local name="$1" limit="$2"
  shift 2
  local start_line=0 code=0
  [ -f "$log" ] && start_line=$(wc -l < "$log")
  MT_NO_NETWORK=1 MT_GRAPHICS=high perl -e 'alarm shift; exec @ARGV' "$limit" "$app" "$@" || code=$?
  [ -f "$log" ] || fail "log file not created at $log"
  tail -n +"$((start_line + 1))" "$log" > "$out/$name.log"
  echo "=== $name log ==="
  cat "$out/$name.log"
  echo "================="
  [ "$code" -eq 0 ] || fail "$name: app exited with code $code (142 = killed after $limit s)"
}

run_app ride $((seconds + 90)) --ride-course "$course" "$out/ride" "$seconds"
ride_log="$out/ride.log"
grep -q "CourseCheck: ride open, course view on the GPU" "$ride_log" \
  || fail "the course view did not open on the GPU (see ride.log)"
grep -q "Course view on the GPU:" "$ride_log" || fail "no graphics backend reported"
if grep -q "Course view not drawn" "$ride_log"; then
  fail "the course view fell back: $(grep -m1 'Course view not drawn' "$ride_log")"
fi
frames=$(sed -n 's/.*CourseCheck: \([0-9]*\) GPU frames on screen so far.*/\1/p' "$ride_log" | tail -n 1)
[ -n "$frames" ] && [ "$frames" -gt 0 ] || fail "no GPU frames reached the screen"
ls "$out"/ride/ride-*.png >/dev/null 2>&1 || fail "no window grabs saved"

run_app graphics-bench 300 --graphics-bench 3 --all
grep -q "GRAPHICS target .* suggested" "$out/graphics-bench.log" \
  || fail "the graphics benchmark printed no suggestion"

echo "course graphics check: OK ($course on $(sed -n 's/.*Course view on the GPU: //p' "$ride_log" | head -n 1), $frames frames)"
