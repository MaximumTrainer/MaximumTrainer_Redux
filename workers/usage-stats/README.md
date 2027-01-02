# Usage counts

Daily totals of the features MaximumTrainer's users use, to decide what to work on or remove, and a
dashboard to read them. Cloudflare Worker + one SQLite Durable Object (Free plan).

**Dashboard:** <https://mt-usage-stats.intervals-login.workers.dev/> - asks for the key (the
`USAGE_DASHBOARD_KEY` repository secret). To set or change it: `gh secret set USAGE_DASHBOARD_KEY`, then
run the *Deploy usage-stats Worker* workflow.

## What is stored

One table: day, event, system (`windows`, `mac`, `linux`, `web`), count. No identifier, IP address,
account, workout name or time of day, and Worker logs are off. "People per day" works without an
identifier because each install sends `app_open` and the page events (and `group_rider`, in a group ride) at most once a day.

- **Completed** rides: `workout_graph`, `workout_course` and `course_ride` (course without a
  workout). A ride cut short and saved is `ride_ended_early`; one thrown away or
  only opened is not counted. Rides on simulated sensors are only `ride_simulated`.
- Only CI builds count, only after sign-in. There is no notice or switch in the app; the user
  guide's FAQ says what is counted.

## Adding an event

Add it to `src/app/usage_stats.h`, to `EVENTS` in `worker.js` (a test checks they agree) and to `NAMES`
in `dashboard.html`. Every new feature gets one.

## Starting again from 0

Give `TOTALS` in `worker.js` a new name: everything counts from 0 once deployed. The old totals stay under the old name.

## Free limit used

The group relay reports its rooms, riders and messages, and rider data its requests, through a service
binding (`RelayUsage`), stored as system `relay`. Not reachable from outside. This worker adds its own
requests. The dashboard shows their share of the account's 100,000 Durable Object requests a day.
**A new worker with a Durable Object reports here too.**

The relay also says how many riders each room has (under an id nobody can join with), for the two
"right now" numbers on the dashboard. Only the latest number is kept.

## Local copy

```bash
cd workers/usage-stats
echo 'DASHBOARD_KEY=testkey' > .dev.vars
npx wrangler@4 dev --port 8788
node test/usage.smoke.mjs http://127.0.0.1:8788 testkey
MT_USAGE_URL=http://127.0.0.1:8788/count ./build/release/MaximumTrainer    # from the repo root
```
