# CLAUDE.md — fast-start for AI agents

Operational guide for working in this repo. For deep architecture, design
patterns, and the testing strategy, read **`agents.md`** (don't duplicate it
here). For user-facing build/setup details, see **`README.md`**.

This file is the "how to actually get work done here" cheat sheet.

---

## What this is

MaximumTrainer — a cross-platform (Linux / Windows / macOS / WASM) Qt 6 / C++20
indoor cycling & rowing trainer app. BLE sensors, ERG-mode interval workouts,
FIT export, QWT plots. Build system is **CMake** (`CMakeLists.txt`, Ninja). qmake was
removed in the CMake migration; only QWT itself is still built with its own qmake project.

---

## Build & run locally (Linux)

The app builds against **QWT 6.3.0 built from source** (no Qt6 QWT apt package
exists) and points CMake at it via `-DQWT_INSTALL=...`.

```bash
# 1. Build QWT 6.3.0 once (if /tmp/qwt6 is gone — it's ephemeral):
cd /tmp && curl -L -o qwt.tar.bz2 \
  "https://sourceforge.net/projects/qwt/files/qwt/6.3.0/qwt-6.3.0.tar.bz2/download"
tar xf qwt.tar.bz2 && cd qwt-6.3.0
qmake6 qwt.pro && make -j$(nproc)
make install INSTALL_ROOT=/tmp/qwt6-stage
mkdir -p /tmp/qwt6 && mv /tmp/qwt6-stage/usr/local/qwt-6.3.0/* /tmp/qwt6/

# 2. Build the app and the test suites (from repo root):
cmake -S . -B build -G Ninja -DQWT_INSTALL=/tmp/qwt6
cmake --build build
ctest --test-dir build -j$(nproc)    # all Qt Test suites (isolate HOME, see below)

# 3. Run (QWT in a non-standard prefix needs LD_LIBRARY_PATH):
LD_LIBRARY_PATH=/tmp/qwt6/lib ./build/release/MaximumTrainer
```

- No distro Qt new enough (Ubuntu 24.04 ships 6.4)? Install CI's Qt in your home, no sudo:
  `python3 -m venv ~/.local/share/mt-tools && ~/.local/share/mt-tools/bin/pip install aqtinstall==3.3.0`, then
  `AQT_CONFIG=.github/aqt-settings.ini ~/.local/share/mt-tools/bin/aqt install-qt linux desktop 6.11.3 linux_gcc_64 -O ~/Qt -m qtwebengine qtconnectivity qtwebchannel qtpositioning qtmultimedia qtwebsockets`;
  build QWT with `~/Qt/6.11.3/gcc_64/bin/qmake` and configure with `-DCMAKE_PREFIX_PATH=$HOME/Qt/6.11.3/gcc_64`.
  System packages: `build-essential cmake ninja-build ccache python3-venv libssl-dev libusb-1.0-0-dev libgl1-mesa-dev libxkbcommon-dev libxcb-cursor0 libfontconfig1-dev libdbus-1-dev libnss3`.
- Local Qt may be a system install (`qmake6` only matters for building QWT). CI pins Qt **6.11.3** (interim - 6.11 is not LTS; 6.12.0 is blocked: its Windows WebEngine package is a July pre-release build that cannot load against the final qtbase, so wait for 6.12.1, see #332) - local Qt may differ.
- **Layout:** root `CMakeLists.txt` + `cmake/` helpers; `src/CMakeLists.txt` lists every app source (`mt_core` object library + `MaximumTrainer` executable); `tests/CMakeLists.txt` declares each suite with `mt_add_test`. **Adding a source file means adding it to the CMake list.**
- **Options:** `MT_BUILD_APP=OFF` (suites only, no QWT/WebEngine), `MT_WERROR=ON` (CI), `MT_SANITIZE="address;undefined"`.
- **Incremental builds:** `cmake --build build`. Ninja tracks dependencies, so no clean builds are needed after config changes.

### Verifying a change without a GUI session
Screenshot mode runs a real demo workout headlessly and dumps PNGs, then quits —
ideal for confirming a change renders:

```bash
LD_LIBRARY_PATH=/tmp/qwt6/lib ./build/release/MaximumTrainer --screenshots /tmp/shots
```

Note: the AppImage/release build only bundles the `xcb` platform plugin (no
`offscreen`). Locally, `xcb` works via XWayland on a Wayland session.

---

## Git / PR workflow (IMPORTANT — direct upstream access)

`maximus321` now has **write access to upstream**, so we branch and PR directly
on the main repo. **Do not use the fork** — fork PRs don't receive CI secrets
(`INTERVALS_ICU_*`, Strava), so the live integration tests would `QSKIP` instead
of actually running.

- `origin` → `MaximumTrainer/MaximumTrainer_Redux` (upstream; **push here**)
- `fork`   → `maximus321/MaximumTrainer_Redux` (legacy; **don't use for now**)

**Standard flow for any change:**
```bash
git checkout master && git fetch origin master:master   # sync upstream
git checkout -b my-feature-branch
# ... work, commit ...
git push -u origin my-feature-branch          # build.yml runs on push (with secrets)
gh pr create --repo MaximumTrainer/MaximumTrainer_Redux \
  --base master --head my-feature-branch --title "..." --body-file /tmp/body.md
```

- Pushing to an upstream branch triggers the full cross-platform `build.yml`
  immediately (`on: push: branches: ["**"]`); superseded runs auto-cancel.
- **Prune merged branches** off the shared repo: `git push origin --delete <branch>`.
- **Versions:** every green master push is released with the patch bumped (`build.yml` `compute_version`).
  For a minor or major release set `.github/release-version` (e.g. `1.1.0`): the next master build takes
  that version and later ones count on from it.

**Gotchas learned the hard way:**
- **`gh pr edit` / `gh pr create` may print a GraphQL error** about "Projects
  (classic) deprecation" and silently fail the edit. Workaround: use the REST
  API — `gh api -X PATCH repos/OWNER/REPO/pulls/N --input payload.json` (build
  payload with `jq -Rs '{body: .}' body.md`). `gh pr create` via `--body-file`
  usually still works; verify with `gh pr view N --json body`.
- **Commit trailer:** end commit messages with
  `Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>` (no real email).
  PR bodies end with the Claude Code generated-with line.
- **Stacked PRs:** if branch B depends on branch A's commits, prefer keeping them
  as **independent branches off master when they touch disjoint files** (they
  merge in any order, no conflict). Only stack when files genuinely overlap.

---

## Qt6 migration gotchas (this codebase specifically)

The app was migrated Qt5 → Qt6; a few traps recur:

- **`QComboBox::currentIndexChanged(const QString&)` was REMOVED in Qt6.** Any
  `connectSlotsByName` auto-slot named `on_<combo>_currentIndexChanged(QString)`
  **silently never fires.** Use an explicit `connect(...->currentTextChanged, ...)`.
  Watch the startup log for `connectSlotsByName: No matching signal` warnings —
  each is either a dead slot or a broken auto-connection.
- **`main.cpp` forces `QT_QPA_PLATFORM=xcb` under Wayland** (QtWebEngine + native
  child widgets are unstable on the Wayland QPA plugin).
- **`main.cpp` sets `QT_QPA_PLATFORMTHEME=xdgdesktopportal`** so the app picks up
  the desktop light/dark scheme under xcb (otherwise System theme → always Light).
- **`AA_ShareOpenGLContexts` is set before `QApplication`** — required or embedded
  QtWebEngine views tear down their host widget.

## AppImage packaging gotchas (Linux release)

`linuxdeploy`'s static scan misses libraries that Qt `dlopen()`s at runtime.
`release-linux.yml` therefore manually bundles:
- **NSS modules** (`libsoftokn3` & friends) — else QtWebEngine crashes on first HTTPS.
- **The OpenSSL pair** (`libssl.so.3` + `libcrypto.so.3`, matched) — a lone
  `libcrypto` causes `QSslSocket: TLS initialization failed` on hosts with a
  different OpenSSL 3.0.x point release.
- The **xdg-desktop-portal theme plugin** (for dark mode).

When adding a feature that `dlopen()`s anything, bundle it explicitly + add a
verify step.

---

## Conventions

- See `agents.md §5.4` for full coding conventions and `§4.1` for the TDD
  expectation (tests in the matching `tests/<suite>/` project).
- **Comments: minimal.** Only explain a non-obvious *why*. Do not narrate what
  standard code does, and do not annotate one-way migrations (the rationale goes
  in the commit message, not the source).
- Prefer verbose, descriptive variable names; include type info where the
  language allows.
- **clang-tidy is a CI gate** (`.clang-tidy`, job `clang_tidy` in
  `sanitizers.yml`): every enabled check must report zero findings. Locally:
  `pip install clang-tidy==23.1.4`, build once (CMake writes
  `build/compile_commands.json` and the generated moc/uic headers), then
  `clang-tidy -p build <file.cpp>`. Settings keys go through `SettingKeys`
  (`src/app/setting_keys.h`), never string literals.

---

## Documentation — keep it in sync (validate on EVERY PR)

There are **three** user-facing docs that drift out of sync with the code if you
let them. On any PR that changes a feature, the UI, a menu/label, a setting, a
build step, or an integration, **re-validate all three against the actual code**
(don't trust the existing prose — it has been wrong before):

- **`README.md`** — project/infra: what it is, Download (releases), build-from-source,
  testing. Keep it scoped to install/build/infra; link the User Guide for *how to use*
  the app rather than duplicating how-to content here.
- **`docs/index.html`** — the GitHub Pages **landing page** (features, gallery,
  download cards, specs, license).
- **`docs/user-guide.html`** — the GitHub Pages **User Guide** (the full how-to:
  pairing, workouts, training, uploads, settings, shortcuts).

Validation checklist:
- Cross-check every UI claim (menu paths, tab/button labels, settings categories,
  keyboard shortcuts) against the `.ui` files and slots — grep the source, don't guess.
- Cross-check build commands against `.github/workflows/build-*.yml` (Qt version,
  modules, QWT, CMake invocation). **No SFML/VLC** — media is QtMultimedia.
- Don't reference removed features (PowerCurve, Course, SelfLoops/TrainingPeaks,
  ANT+, the old web frontend) or unshipped/broken ones.
- Screenshots live in `docs/assets/screenshots/`; regenerate with
  `--screenshots /tmp/shots` (set `app_theme=1` in the QSettings conf for dark mode)
  when the UI changes. The README/guide reference them via `docs/assets/...`.
  Shortcut: run `scripts/update-screenshots.sh` — it captures the app in dark theme
  on a throwaway profile (defaults, no personal data) and overwrites the docs
  screenshots in place. Nothing opens on screen. Pass the release AppImage (with `SCREENSHOT_PLATFORM=xcb`) as the argument if the local
  build draws the desktop font instead of Inter (happens with a patched distro Qt).
  The landing page's "Ride Real Roads" video (`docs/assets/videos/course_workout.mp4`) and "Ride Together" video (`group_workout.mp4`) come from
  `scripts/update-landing-video.sh` (`--race-video` frames, then ffmpeg from the PATH or `$FFMPEG`).

---

## Known dormant features (don't extend; slated for removal)

Per `agents.md §7`:
- **PowerCurve** — fully removed (UI/page in #242; last remnants — the
  `UserStudio::usingPowerCurve` field and dead `Account` physio fields — stripped
  afterwards). **Do not confuse** with the live `show_power_curve` /
  `checkBox_PowerCurve` / `workoutplot::powerCurve`: those toggle the power line
  on the workout graph (alongside cadence/HR/speed) and are not dormant.
- **Course** — feature fully removed end to end (Group 1 / #230: `course.*`,
  `main_coursepage.*`, `googlemapwidget.*`, etc.). Only the **FIT-SDK** course
  message headers (`src/fitness/fit/fit_course_*.hpp`) and the `.workout`
  "COURSE DATA" parser were intentionally kept. Any stray `on_action*Course*`
  slot is safe to delete.

**Removed integrations (don't re-add):** SelfLoops & TrainingPeaks uploads
(#244 — uploads now focus on Strava + Intervals.icu), the maximumtrainer.com
web frontend (#245), and ANT+ support (#240).

**Studio mode (multi-rider on one PC) was removed** with the persistent device
connections work: no demand, and Windows tops out around 7-8 BLE links. Bring it
back only on a real request (git history has the native version from #253).

---

## Feature map (as of 2026-12-13 — check `gh pr list` / `gh issue list` for what is open)

Everything below is in master. Where to look, and the headless helpers that let
you check a feature without hardware or a GUI session:

- **Courses / races** (`src/race/`): a bot race on real roads. `RaceSimulation`
  (physics, drafting, steering), `RaceView` + `CourseGpuView` (QRhi 3D view;
  `MT_COURSE_GPU` compile flag, required in release builds via
  `-DMT_REQUIRE_COURSE_GPU=ON`), courses as `resources/courses/*.json`. Graphics
  levels low/medium/high (`courses/graphics` setting; `MT_GRAPHICS=…` forces one
  for a run), "Auto detect" = `GraphicsBenchmark` (each level in the Ventoux forest, the heaviest place, in fair weather then in rain; the slower counts; `MT_BENCH_COURSE=course@metres[@level]` measures another place). Weather:
  `RaceWeather` (the day's kind; on Random some days a shower along the ride, the
  road drying after it; `MT_RACE_WEATHER=fair|grey|rain|shower` forces one). Once a course is loaded the
  cards are painted into an image the GPU view blends in its last pass (only
  changed 64 px tiles are uploaded); the `RaceOverlay` widget paints them only
  while loading or when the GPU view isn't ready. Cameras: `racecamera.h` (`MT_PREVIEW_CAMERA=first_person|front|helicopter|tv` picks one for a run). Helpers: `--ride-course
  <course> <dir> [secs]` (real window, grabs every 5 s; `MT_COURSE_CHECK_*` env
  vars), `--race-shot out.png [course] [secs]`, `--race-video`, `--graphics-bench
  [secs] [--all]`. Tests: `tests/race/` (logic), `tests/race_perf/`.
  `MT_COURSE_GPU=1` forces the GPU view on a software renderer (screenshots).
- **Rowing mode (Beta)**: FTMS rowers (`src/btle/ftms_rower_data.h`) and the
  Concept2 PM5, Concept2 Logbook upload (`src/persistence/db/concept2_*`,
  token exchange via `workers/concept2-token-proxy/`). Tests: `tests/rowing/`,
  `tests/concept2/`. Real-hardware validation is still open (#387).
- **Group rides** (`src/group/`): a workout on a course with friends, opened or joined from the
  Courses page. `GroupSession` (QWebSocket client), `GroupCourseRide` (friends on the road, group
  card, messages; a child of the `RaceView`), `RaceSimulation::setKeepTogether`. Without a workout (empty `xml` on the wire, `SharedWorkout::isFreeRide`) it is a free ride:
  own pace, drafting, a finish; finishers keep sending `Done` with their time and place and are drawn riding on. No bots: each
  client would simulate them differently. Relay = Cloudflare Worker + one Durable Object per room in
  `workers/group-relay/` (`deploy-group-relay.yml`, probed by `proxy-healthcheck.yml`); its load
  against the free limit is on the usage dashboard. `MT_GROUP_RELAY_URL` points the app at another
  relay. Helpers: `--group-sim [riders] [secs] [--relay URL] [--join CODE]`, `MT_COURSE_CHECK_ROOM=n`
  with `--ride-course` (opens a room, starts with n riders in it), `MT_COURSE_CHECK_JOIN=code` (a second
  copy in that room; `MT_COURSE_CHECK_PLACES=1` logs where each copy has everyone,
  `MT_COURSE_CHECK_FREE=1` a free interval, `MT_COURSE_CHECK_NO_WORKOUT=1` a free ride, `MT_COURSE_CHECK_LAPS=n`, `MT_SIM_WATTS=250` steady watts), `MT_PREVIEW_GROUP=n` with
  `--race-video`. Tests: `tests/group/` (live test needs `GROUP_RELAY_URL`). Durable Object gotcha:
  with the hibernation API, `webSocketClose` must call `ws.close()` or the client's close hangs.
- **Strava upload**: per-user OAuth via the **system browser** (loopback
  redirect, not an embedded webview), token exchange/refresh through
  `workers/strava-token-proxy/` (holds the client secret). Code:
  `strava_oauth_flow.*`, `strava_service.*`; tests in `tests/strava/`.
- **Persistent device connections**: `DeviceSession` (`src/btle/device_session.*`,
  owned by MainWindow, started after login) keeps the saved sensors and Zwift
  Click connected for the whole run; rides borrow the hubs. Bottom-bar chip per
  device. Hardware check: `--device-session-check DIR`; `--sensor-check`.
- **Workout dialog timer**: a `Clock` QObject on a worker `QThread` ticking
  every 25 ms, elapsed time from a monotonic clock (no drift). The bottom
  mini-graphs (`WorkoutPlotZoomer`) are throttled to ~20 fps.
- **Accounts** (several riders on one PC): `AccountScope` (`src/app/account_scope.h`,
  header-only) scopes each rider's settings (`SettingKey::pathString()` adds
  `accounts/<id>/data/` to the account groups listed in `isAccountSetting`),
  credential-store services (`-<id>`), data folders (`Accounts/<id>`) and the
  workout browser profile. `AccountProfiles` keeps the list; the account signed
  in before the feature owns the unprefixed data (nothing moved). A new sign-in
  writes to a pending scope until the athlete is known (`adoptPending`). Picker
  in `DialogLogin`; tests in `tests/accounts/`. New settings: decide whether the
  key belongs to the rider or to the computer.
- **Usage counts** (`src/app/usage_stats.*`, `workers/usage-stats/`): anonymous daily
  totals per feature, dashboard at the worker's `/` (key = `USAGE_DASHBOARD_KEY` secret).
  Only CI builds count (`APP_RELEASE_BUILD`); `MT_USAGE_URL`
  points any build at a worker. **Every new feature gets its event**, in the same PR (see the
  worker's README). Tests: `tests/usage_stats/`.
- **Achievements online** (`src/fitness/achievements/achievementsync.*`, `workers/rider-data/`): a
  signed-in rider's achievements on every computer. The worker asks Intervals.icu whose token it got;
  one Durable Object per athlete. Merging only ever adds. Only CI builds use it; `MT_RIDER_DATA_URL`
  points any build at a worker. Tests: `tests/achievement_sync/`.
- **Settings online** (`src/app/settingssync.*`, same worker): the preferences listed there follow the
  rider, last change wins; taken at sign-in only, before anything reads them. **A new setting of the
  rider's goes in that list**, one of the computer's (hardware, volume, windows) does not. Tests:
  `tests/settings_sync/`.
- **Startup**: `--startup-check` (quits after the login dialog; CI's
  `scripts/startup-smoke.sh` checks its log), `--stall-check`.

## Shared agent skills

Shared skills live in [MaximumTrainer/agent-skills](https://github.com/MaximumTrainer/agent-skills). Before writing a new
skill, runbook or repeated procedure, check the catalogue - and send genuinely
general improvements back so the other repositories get them too.

```bash
python3 .claude/skills/skill-exchange/scripts/skills.py list
python3 .claude/skills/skill-exchange/scripts/skills.py status
```

See `.claude/skills/skill-exchange/` for the workflow.
