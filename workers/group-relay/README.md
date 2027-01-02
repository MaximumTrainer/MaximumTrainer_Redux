# MaximumTrainer group-ride relay

A Cloudflare Worker with one Durable Object per room. Riders connect over a
WebSocket and the room passes small JSON messages between them: the roster,
the host's workout (the `.workout` XML), a shared start time, and live
numbers every second or two. Trainer control never depends on it.

Nothing about a ride is kept. A room stores only what a reconnecting rider
needs (roster tokens, the workout, the start time) and deletes it 30 minutes
after the last rider leaves.

## Protocol (v1)

Connect to `/ws?v=1&create=1&name=…[&look=…]` to host, or `/ws?v=1&code=7KQ2&name=…[&look=…][&token=…]`
to join or rejoin. The relay answers with `welcome` (room code, your rider id,
rejoin token, server time, and the workout/start time if already set) or with
an `error` frame and a close (`room_not_found`, `room_full`, `protocol_mismatch`, …).

Today's ride, one course for everyone and a new one each day, is `/ws?v=1&daily=cycling|rowing&name=…` (with `code` and `token` to rejoin): open to
everyone, no host, no shared start, no chat (only emotes: fixed gestures, one every 10 s and 20 an hour), and heart rates are not passed on. `GET /daily?sport=…`
gives its `course` and how many `riders` are in it. The day turns at 08:00 UTC; riders still going stay
in the room they began in.

| Message   | From            | Fields                                  |
|-----------|-----------------|-----------------------------------------|
| `roster`  | relay           | `hostId`, `riders[{id,name,look,host,ready,sensors}]` |
| `workout` | host            | `name`, `xml` (≤ 64 KB), `course`, `together` |
| `ready`   | rider           | `ready`, `sensors{power,hr,cad}`        |
| `ping`/`pong` | rider/relay | `t0` / `t0`, `serverMs`                 |
| `start`   | host            | `at` (server epoch ms, ≤ 5 min ahead)   |
| `tel`     | rider           | `t,p,tgt,hr,cad,iv,d,v,a,x,st,fr,wkg,aw,lead,ord`; relay adds `id` |
| `leave`   | rider           |                                         |

`wkg` is a rider's W/kg, the only power others see. `fr` marks one without a workout, or done with it. In a group kept together `aw` is a
rider's average W/kg, and `lead` marks the one whose place on the road the others follow; their `ord` is how the others line up behind.

Limits: 20 riders per room (50 in today's ride, then another opens), telemetry at most every 300 ms per rider, rooms
expire after 12 hours, or after 30 minutes without activity (`room_idle`; clock pings and
paused riders do not count).

## Run locally

```bash
cd workers/group-relay
npx wrangler dev --port 8787          # no Cloudflare account needed
node test/relay.smoke.mjs              # relay smoke test
```

App side, against the local relay:

```bash
LD_LIBRARY_PATH=/tmp/qwt6/lib ./build/release/MaximumTrainer --group-sim 20 30
GROUP_RELAY_URL=ws://127.0.0.1:8787 ./build/tests/group_tests -v2
```

## Deploy

```bash
npx wrangler login     # once
npx wrangler deploy
curl https://mt-group-relay.<account-subdomain>.workers.dev/health
```

Free-plan usage: 100,000 requests a day. Incoming WebSocket messages count 20:1, outgoing ones are
free. A rider sends one message every 2 s when the group stays together (1 s at their own pace,
10 s paused), so a day holds about 1,100 rider-hours together, or 550 apart
(free riders in today's ride included). Rooms hibernate
between messages, so a quiet room uses no run time. The relay reports its rooms, riders and
messages to the usage worker, whose dashboard shows the share of the limit used each day.

Deploying does not disconnect rooms in use: they keep their code until they go quiet, for a day at
most. Keep the protocol compatible with the version before.
