/**
 * Maximum Trainer - what follows a rider from computer to computer
 *
 * The achievements earned and the preferences. Each rider has one store of their own (a
 * Durable Object), named after their Intervals.icu athlete id. The app sends
 * the Intervals.icu token it is signed in with; the worker asks Intervals.icu
 * whose it is, so nobody reaches another rider's store. The token is not kept.
 *
 *   POST   /v1/achievements   {"earned": {"rides_10": "2026-03-01T08:00:00Z", ...}}
 *                             adds these, answers {"earned": {...}} with all of them
 *   POST   /v1/settings       {"settings": {"courses/bots": {"v": 20, "at": "2026-03-01T08:00:00Z"}, ...}}
 *                             the last change of each wins, answers with all of them
 *   DELETE /v1/rider          forgets everything about the rider
 *   GET    /health
 *
 * Every request but /health needs "Authorization: Bearer <token>".
 */

import { DurableObject } from 'cloudflare:workers';

const INTERVALS_ATHLETE = 'https://intervals.icu/api/v1/athlete/0';   // 0: whoever the token belongs to
const WEB_ORIGINS = ['https://maximum-trainer.github.io', 'https://maximumtrainer.github.io'];

const MAX_BODY_BYTES = 65536;
const MAX_ACHIEVEMENTS = 500;   // a rider's; the app has far fewer
const DAY_MS = 86400000;
const FIRST_DAY_MS = Date.UTC(2000, 0, 1);

/** The achievements of a request body, as [key, time] pairs; null when it is not one of ours. */
export function readEarned(body, nowMs) {
  const earned = body?.earned;
  if (!earned || typeof earned !== 'object' || Array.isArray(earned)) return null;
  const entries = Object.entries(earned);
  if (entries.length > MAX_ACHIEVEMENTS) return null;
  return entries
    .filter(([key, when]) => /^[a-z0-9_]{1,48}$/.test(key) && typeof when === 'string')
    .map(([key, when]) => [key, Date.parse(when)])
    .filter(([, at]) => at >= FIRST_DAY_MS && at <= nowMs + DAY_MS);   // a clock a little ahead
}

export class RiderData extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.createTables();
  }

  createTables() {
    this.ctx.storage.sql.exec('CREATE TABLE IF NOT EXISTS earned (key TEXT PRIMARY KEY, at INTEGER NOT NULL) WITHOUT ROWID');
    this.ctx.storage.sql.exec('CREATE TABLE IF NOT EXISTS settings (key TEXT PRIMARY KEY, value TEXT NOT NULL, at INTEGER NOT NULL) WITHOUT ROWID');
  }

  /** Earned on two computers: the first time counts. */
  addEarned(entries) {
    const sql = this.ctx.storage.sql;
    const known = new Map(sql.exec('SELECT key, at FROM earned').toArray().map((row) => [row.key, row.at]));
    for (const [key, at] of entries) {
      if (known.has(key) ? known.get(key) <= at : known.size >= MAX_ACHIEVEMENTS) continue;
      sql.exec('INSERT INTO earned VALUES (?, ?) ON CONFLICT DO UPDATE SET at = excluded.at', key, at);
      known.set(key, at);
    }
    return Object.fromEntries([...known].map(([key, at]) => [key, new Date(at).toISOString()]));
  }

  /** The last change wins. */
  changeSettings(entries) {
    const sql = this.ctx.storage.sql;
    const known = new Map(sql.exec('SELECT key, value, at FROM settings').toArray().map((row) => [row.key, row]));
    for (const [key, value, at] of entries) {
      if (known.has(key) ? known.get(key).at >= at : known.size >= MAX_SETTINGS) continue;
      sql.exec('INSERT INTO settings VALUES (?, ?, ?) ON CONFLICT DO UPDATE SET value = excluded.value, at = excluded.at', key, value, at);
      known.set(key, { value, at });
    }
    return Object.fromEntries([...known].map(([key, { value, at }]) => [key, { v: JSON.parse(value), at: new Date(at).toISOString() }]));
  }

  async forget() {
    await this.ctx.storage.deleteAll();
    this.createTables();
  }
}

const MAX_SETTINGS = 200;
const MAX_VALUE_CHARS = 8192;   // a list of favourite workouts

/** The settings of a request body, as [key, JSON value, time of the change]; null when it is not one of ours. */
export function readSettings(body, nowMs) {
  const settings = body?.settings;
  if (!settings || typeof settings !== 'object' || Array.isArray(settings)) return null;
  const entries = Object.entries(settings);
  if (entries.length > MAX_SETTINGS) return null;
  return entries
    .filter(([key, one]) => /^[A-Za-z]{1,24}\/[A-Za-z0-9_]{1,64}$/.test(key) && one && one.v !== undefined && one.v !== null)
    .map(([key, one]) => [key, JSON.stringify(one.v), Math.min(Date.parse(one.at), nowMs)])   // a clock ahead does not win for ever
    .filter(([, value, at]) => value.length <= MAX_VALUE_CHARS && at >= FIRST_DAY_MS);
}

/** The athlete the request's token belongs to: { id }, or { status } when it cannot be told. */
async function whoAsks(request, env) {
  const authorization = request.headers.get('Authorization') || '';
  if (!/^Bearer \S+$/.test(authorization)) return { status: 401 };
  let answer;
  try {
    answer = await fetch(env.INTERVALS_ATHLETE || INTERVALS_ATHLETE, {
      headers: { Authorization: authorization, Accept: 'application/json' },
    });
  } catch {
    return { status: 502 };
  }
  if (answer.status === 401 || answer.status === 403) return { status: 401 };
  if (!answer.ok) return { status: 502 };
  const id = (await answer.json().catch(() => null))?.id;
  return typeof id === 'string' && /^i?\d+$/.test(id) ? { id } : { status: 502 };
}

async function respond(request, env, ctx, json) {
  const { pathname } = new URL(request.url);
  if (request.method === 'GET' && pathname === '/health') return json({ ok: true });

  const adds = request.method === 'POST' && pathname === '/v1/achievements';
  const changes = request.method === 'POST' && pathname === '/v1/settings';
  const forgets = request.method === 'DELETE' && pathname === '/v1/rider';
  if (!adds && !changes && !forgets) return json({ error: 'not_found' }, 404);

  let entries = null;
  if (adds || changes) {
    const text = await request.text();
    let body = null;
    try { body = text.length <= MAX_BODY_BYTES ? JSON.parse(text) : null; } catch { /* not JSON */ }
    entries = adds ? readEarned(body, Date.now()) : readSettings(body, Date.now());
    if (!entries) return json({ error: 'bad_request' }, 400);
  }

  const rider = await whoAsks(request, env);
  if (!rider.id) return json({ error: rider.status === 401 ? 'not_signed_in' : 'intervals_unavailable' }, rider.status);
  const store = env.RIDERS.get(env.RIDERS.idFromName(`intervals:${rider.id}`));
  if (env.USAGE) ctx.waitUntil(env.USAGE.add({ riderData: 1 }).catch(() => { /* not counted */ }));
  if (forgets) {
    await store.forget();
    return json({ ok: true });
  }
  if (changes) return json({ settings: await store.changeSettings(entries) });
  return json({ earned: await store.addEarned(entries) });
}

export default {
  async fetch(request, env, ctx) {
    const origin = request.headers.get('Origin');
    if (origin && !WEB_ORIGINS.includes(origin)) return new Response('forbidden', { status: 403 });
    const cors = origin ? {
      'Access-Control-Allow-Origin': origin,
      'Access-Control-Allow-Methods': 'POST, DELETE, OPTIONS',
      'Access-Control-Allow-Headers': 'authorization, content-type',
      'Access-Control-Max-Age': '86400',
      Vary: 'Origin',
    } : {};
    if (request.method === 'OPTIONS') return new Response(null, { status: 204, headers: cors });
    const json = (body, status = 200) => new Response(JSON.stringify(body), {
      status,
      headers: { 'Content-Type': 'application/json', 'Cache-Control': 'no-store', ...cors },
    });
    return respond(request, env, ctx, json);
  },
};
