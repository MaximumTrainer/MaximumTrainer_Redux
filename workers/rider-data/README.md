# MaximumTrainer rider data

A Cloudflare Worker that keeps what should follow a rider from computer to computer: the
achievements they earned, their preferences and their best times on courses and climbs. One SQLite Durable Object per rider.

## What is stored

For each rider, under their Intervals.icu athlete id: the achievements' keys and when each was earned; the preferences
listed in `src/app/settingssync.cpp` and when each was changed (looks, ride screen, sounds, courses, favourite workouts); the best time for each number
of laps of a course and up each climb, with how far along it they were at each second (for the ghost).
No name, email, ride or token.

The app sends the Intervals.icu token it is signed in with. The worker asks Intervals.icu whose token
it is and only opens that rider's store, so an id sent by a client is never trusted. The token is not
kept or logged.

## API

Every request but `/health` needs `Authorization: Bearer <Intervals.icu token>`.

| Request | Does |
|---|---|
| `POST /v1/achievements` `{"earned": {"rides_10": "2026-03-01T08:00:00Z"}}` | Adds these; answers with all of the rider's. Earned twice: the first time counts. Nothing is removed. |
| `POST /v1/settings` `{"settings": {"courses/bots": {"v": 20, "at": "2026-03-01T08:00:00Z"}}}` | For each, the last change wins; answers with all of the rider's. |
| `POST /v1/records` `{"have": {"flanders/ride/1": {"seconds": 1800.5, "roadM": 11000, "at": "..."}}, "records": {}}` | `have`: the app's bests, without tracks; `records`: those asked for before, with their `track`. Answers with the better ones the app lacks (`records`) and the ones to send (`wanted`). The faster time wins; on a road that changed, the later one. |
| `DELETE /v1/rider` | Deletes everything about the rider. The app has no button for it. |
| `GET /health` | `{"ok": true}` |

Answers: `401` the token is not valid, `502` Intervals.icu could not be asked (the app tries again later).

## Run locally

```bash
cd workers/rider-data
npx wrangler dev --port 8789 --var INTERVALS_ATHLETE:http://127.0.0.1:8790/athlete   # no account needed
node test/rider.smoke.mjs http://127.0.0.1:8789 --local      # plays Intervals.icu itself
```

Without `--var` it asks the real Intervals.icu; run the app against it with
`MT_RIDER_DATA_URL=http://127.0.0.1:8789`.

## Free plan

Shares the account's 100,000 Durable Object requests a day with the group rooms. The app sends three
requests when it opens, one after achievements are earned or settings changed, and two after a best time; each counts as two, itself and its line on
the usage dashboard. Past the limit the app tries again later; nothing is lost.
