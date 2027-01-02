/**
 * Maximum Trainer - usage counts
 *
 * Which features are used, as totals per day: "on 2026-12-28, 14 workouts were
 * completed on Windows". Nothing about who: the app sends no identifier, and
 * no address, account or time of day is stored.
 *
 *   POST /count   {"os": "linux", "events": [["2026-12-28", "app_open"], ...]}
 *   GET  /        the dashboard (asks for the key)
 *   GET  /stats?days=90   the totals, with "Authorization: Bearer <DASHBOARD_KEY>"
 *   GET  /health
 *
 * People per day needs no identifier either: each install sends "app_open" and
 * the page events at most once a day, so their totals are the installs that day.
 */

import { DurableObject, WorkerEntrypoint } from 'cloudflare:workers';
import dashboard from './dashboard.html';

// Every event the app may send (src/app/usage_stats.h; tests/usage_stats checks they agree).
export const EVENTS = [
  // once a day per install
  'app_open', 'open_signed_in', 'open_offline',
  'page_courses', 'page_calendar', 'page_stats', 'page_achievements', 'page_devices', 'page_settings',
  'rider_rating',   // looked at one their rides confirm
  'workout_editor', 'workout_import', 'rider_look',
  'get_desktop',   // from the browser version's Courses page
  // every ride
  'workout_graph', 'workout_course', 'course_ride', 'ride_ended_early', 'ride_simulated',
  // what a ride used
  'ride_rowing', 'ride_group', 'ride_group_free', 'ride_group_late', 'ride_test', 'ride_gears', 'ride_zwift_click', 'ride_video_web', 'ride_video_file', 'ride_radio',
  'ride_camera', 'ride_course_sound', 'ride_time_trial', 'ride_pace_rider',
  // every upload
  'upload_strava', 'upload_intervals', 'upload_concept2',
  // group rides: rooms opened and joined, a room that could not be reached or joined, a connection lost for good
  'group_rider', 'group_emote', 'group_host', 'group_host_free', 'group_join', 'group_daily', 'group_daily_free', 'group_ride_on', 'group_failed', 'group_lost',
  // a goal of the week or of the month reached
  'goal_week', 'goal_month',
  // brought from another computer
  'achievements_received', 'settings_received', 'records_received',
  // the choice at the first launch
  'first_pair', 'first_try', 'first_look',
];
// What the other workers add themselves (RelayUsage), never the app: what uses the free plan.
export const RELAY_EVENTS = {
  rooms: 'relay_rooms', riders: 'relay_riders', messages: 'relay_messages',
  riderData: 'rider_data_requests',
};
// A new name starts every total at 0; the ones before stay under the old name ('all', until 2027-01-02).
const TOTALS = 'since-2027-01-02';
const OWN_REQUESTS = 'count_requests';   // counting uses the free plan too
const SYSTEMS = ['linux', 'windows', 'mac', 'web'];
const WEB_ORIGINS = ['https://maximum-trainer.github.io', 'https://maximumtrainer.github.io'];

const ROOM_FORGOTTEN_MS = 45 * 60000;   // a room in use reports at least every 30 minutes
const MAX_EVENTS = 200;      // the app's own queue limit
const MAX_BODY_BYTES = 16384;
const OLDEST_DAYS = 31;      // rides done offline arrive later
const DAY_MS = 86400000;

const json = (body, status = 200, headers = {}) => new Response(JSON.stringify(body), {
  status,
  headers: { 'Content-Type': 'application/json', 'Cache-Control': 'no-store', ...headers },
});

const dayOf = (ms) => new Date(ms).toISOString().slice(0, 10);

/** The countable events of a request body, totalled; null when it is not one of ours. */
export function tally(body, nowMs) {
  if (!body || !SYSTEMS.includes(body.os) || !Array.isArray(body.events) || body.events.length > MAX_EVENTS) return null;
  const oldest = dayOf(nowMs - OLDEST_DAYS * DAY_MS);
  const newest = dayOf(nowMs + DAY_MS);   // a clock a little ahead
  const totals = new Map();
  for (const entry of body.events) {
    if (!Array.isArray(entry)) continue;
    const [day, event] = entry;
    if (typeof day !== 'string' || !/^\d{4}-\d{2}-\d{2}$/.test(day) || day < oldest || day > newest) continue;
    if (!EVENTS.includes(event)) continue;
    const key = `${day} ${event}`;
    totals.set(key, (totals.get(key) || 0) + 1);
  }
  return [...totals].map(([key, count]) => { const [day, event] = key.split(' '); return { day, event, os: body.os, count }; });
}

export class UsageCounts extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    ctx.storage.sql.exec(`CREATE TABLE IF NOT EXISTS counts (
      day TEXT NOT NULL, event TEXT NOT NULL, os TEXT NOT NULL, count INTEGER NOT NULL,
      PRIMARY KEY (day, event, os)) WITHOUT ROWID`);
    ctx.storage.sql.exec('CREATE TABLE IF NOT EXISTS rooms_now (room TEXT PRIMARY KEY, riders INTEGER NOT NULL, at INTEGER NOT NULL) WITHOUT ROWID');
  }

  add(rows) {
    for (const row of rows)
      this.ctx.storage.sql.exec(
        'INSERT INTO counts VALUES (?, ?, ?, ?) ON CONFLICT DO UPDATE SET count = count + excluded.count',
        row.day, row.event, row.os, row.count);
  }

  /** Every call is one request of the free plan, so it counts itself. */
  addAndCountCall(rows, room = null) {
    if (room) this.setRoom(room);
    this.add([...rows, { day: dayOf(Date.now()), event: OWN_REQUESTS, os: 'relay', count: 1 }]);
  }

  /** A group room's riders at this moment; an older report that comes late changes nothing. */
  setRoom({ room, riders, at }) {
    this.ctx.storage.sql.exec(
      'INSERT INTO rooms_now VALUES (?, ?, ?) ON CONFLICT DO UPDATE SET riders = excluded.riders, at = excluded.at WHERE excluded.at >= at',
      room, riders, at);
    this.ctx.storage.sql.exec('DELETE FROM rooms_now WHERE at < ?', Date.now() - ROOM_FORGOTTEN_MS);
  }

  roomsNow() {
    return this.ctx.storage.sql.exec('SELECT COUNT(*) AS rooms, COALESCE(SUM(riders), 0) AS riders FROM rooms_now WHERE riders > 0 AND at >= ?',
      Date.now() - ROOM_FORGOTTEN_MS).one();
  }

  since(day) {
    return this.ctx.storage.sql.exec('SELECT day, event, os, count FROM counts WHERE day >= ? ORDER BY day', day).toArray();
  }
}

// Reached only through the service bindings of the group relay and rider data, not from the internet.
export class RelayUsage extends WorkerEntrypoint {
  async add(totals) {
    const day = dayOf(Date.now());
    const rows = Object.entries(RELAY_EVENTS)
      .map(([name, event]) => ({ day, event, os: 'relay', count: Math.floor(Number(totals?.[name]) || 0) }))
      .filter((row) => row.count > 0);
    const now = totals?.now;
    const room = now ? { room: String(now.room), riders: Math.floor(Number(now.riders) || 0), at: Number(now.at) || Date.now() } : null;
    if (rows.length || room) await this.env.COUNTS.get(this.env.COUNTS.idFromName(TOTALS)).addAndCountCall(rows, room);
  }
}

async function keyMatches(request, env) {
  const given = (request.headers.get('Authorization') || '').replace(/^Bearer /, '');
  const digest = (text) => crypto.subtle.digest('SHA-256', new TextEncoder().encode(text));
  return crypto.subtle.timingSafeEqual(await digest(given), await digest(env.DASHBOARD_KEY));
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    const counts = env.COUNTS.get(env.COUNTS.idFromName(TOTALS));

    if (request.method === 'POST' && url.pathname === '/count') {
      // Not a security boundary; it keeps other sites and stray bots out of the totals.
      const origin = request.headers.get('Origin');
      const fromApp = !origin && request.headers.get('X-MT-Client') === 'desktop';
      if (!fromApp && !WEB_ORIGINS.includes(origin)) return json({ error: 'forbidden' }, 403);
      const cors = origin ? { 'Access-Control-Allow-Origin': origin, Vary: 'Origin' } : {};
      const text = await request.text();
      let body = null;
      try { body = text.length <= MAX_BODY_BYTES ? JSON.parse(text) : null; } catch { /* not JSON */ }
      const rows = tally(body, Date.now());
      if (!rows || (body.os === 'web') !== Boolean(origin)) return json({ error: 'bad_request' }, 400, cors);
      if (rows.length) await counts.addAndCountCall(rows);
      return json({ ok: true, counted: rows.reduce((sum, row) => sum + row.count, 0) }, 200, cors);
    }

    if (request.method === 'GET' && url.pathname === '/stats') {
      if (!env.DASHBOARD_KEY) return json({ error: 'dashboard_key_not_set' }, 503);
      if (!(await keyMatches(request, env))) return json({ error: 'wrong_key' }, 401);
      const days = Math.min(Math.max(Number.parseInt(url.searchParams.get('days'), 10) || 30, 1), 730);
      const today = dayOf(Date.now());
      const from = dayOf(Date.now() - (days - 1) * DAY_MS);
      return json({ from, to: today, events: EVENTS, rows: await counts.since(from), now: await counts.roomsNow() });
    }

    if (request.method === 'GET' && url.pathname === '/health') return json({ ok: true });

    if (request.method === 'GET' && url.pathname === '/')
      return new Response(dashboard, {
        headers: {
          'Content-Type': 'text/html; charset=utf-8',
          'Cache-Control': 'no-store',
          'X-Robots-Tag': 'noindex',
          'Content-Security-Policy': "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'",
        },
      });

    return json({ error: 'not_found' }, 404);
  },
};
