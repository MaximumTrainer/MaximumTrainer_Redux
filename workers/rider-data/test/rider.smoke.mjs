// node rider.smoke.mjs [http://127.0.0.1:8789] [--local]
// Without --local it only checks what needs no rider, so it is safe on the live worker.
// --local: the worker runs with --var INTERVALS_ATHLETE:http://127.0.0.1:8790/athlete, played here.
import assert from 'node:assert/strict';
import { createServer } from 'node:http';

const base = process.argv[2] || 'http://127.0.0.1:8789';
const call = async (method, path, { token, body, origin } = {}) => {
  const response = await fetch(base + path, {
    method,
    headers: { ...(token && { Authorization: `Bearer ${token}` }), ...(origin && { Origin: origin }) },
    body: body === undefined ? undefined : typeof body === 'string' ? body : JSON.stringify(body),
  });
  const text = await response.text();
  return { status: response.status, cors: response.headers.get('Access-Control-Allow-Origin'), ...(text.startsWith('{') ? JSON.parse(text) : {}) };
};
const add = (token, earned) => call('POST', '/v1/achievements', { token, body: { earned } });

assert.equal((await call('GET', '/health')).ok, true);
assert.equal((await add(undefined, {})).status, 401, 'no token');
assert.equal((await call('DELETE', '/v1/rider')).status, 401, 'no token');
assert.equal((await call('POST', '/v1/achievements', { body: 'not json' })).status, 400);
assert.equal((await call('POST', '/v1/achievements', { body: { earned: ['x'] } })).status, 400);
assert.equal((await call('GET', '/v1/achievements')).status, 404);
assert.equal((await call('GET', '/health', { origin: 'https://example.com' })).status, 403, 'another site');
const page = await call('OPTIONS', '/v1/achievements', { origin: 'https://maximumtrainer.github.io' });
assert.deepEqual([page.status, page.cors], [204, 'https://maximumtrainer.github.io']);

if (process.argv.includes('--local')) {
  let down = false;
  const athletes = { 'token-anna': 'i101', 'token-anna-2': 'i101', 'token-ben': 'i202' };
  const intervals = createServer((request, response) => {
    const id = athletes[(request.headers.authorization || '').replace('Bearer ', '')];
    response.writeHead(down ? 500 : id ? 200 : 401, { 'Content-Type': 'application/json' });
    response.end(JSON.stringify(id ? { id, name: 'A Rider' } : { error: 'no' }));
  }).listen(8790);

  for (const token of ['token-anna', 'token-ben']) assert.equal((await call('DELETE', '/v1/rider', { token })).ok, true);
  const march = '2026-03-01T08:00:00.000Z', april = '2026-04-01T08:00:00.000Z';
  assert.deepEqual((await add('token-anna', { rides_10: april, first_test: april })).earned, { first_test: april, rides_10: april });
  // Her other computer: gets those, adds its own; the first time earned counts.
  assert.deepEqual((await add('token-anna-2', { rides_10: march, km_100: april })).earned,
    { first_test: april, km_100: april, rides_10: march });
  assert.equal((await add('token-anna', { rides_10: april })).earned.rides_10, march, 'never later');
  assert.deepEqual((await add('token-ben', {})).earned, {}, 'each rider their own');
  assert.deepEqual((await add('token-ben', { 'Bad Key': march, far: '2999-01-01T00:00:00Z', none: 'soon', old: '1970-01-01T00:00:00Z' })).earned, {});
  assert.equal((await add('token-nobody', {})).status, 401);
  const set = async (token, settings) => (await call('POST', '/v1/settings', { token, body: { settings } })).settings;
  assert.deepEqual(await set('token-anna', { 'courses/bots': { v: 5, at: march }, 'Filter/favourites': { v: ['A', 'B'], at: march }, 'bad key': { v: 1, at: march } }),
    { 'courses/bots': { v: 5, at: march }, 'Filter/favourites': { v: ['A', 'B'], at: march } });
  assert.equal((await set('token-anna-2', { 'courses/bots': { v: 9, at: april } }))['courses/bots'].v, 9, 'the last change wins');
  assert.equal((await set('token-anna', { 'courses/bots': { v: 5, at: march } }))['courses/bots'].v, 9, 'an older one does not');
  assert.deepEqual(await set('token-ben', {}), {}, 'each rider their own');
  const ahead = await set('token-ben', { 'courses/bots_follow_workout': { v: true, at: '2999-01-01T00:00:00Z' } });
  assert.ok(Date.parse(ahead['courses/bots_follow_workout'].at) <= Date.now() + 5000, 'a clock ahead does not win for ever');
  const best = async (token, have, records) => { const { records: better, wanted } = await call('POST', '/v1/records', { token, body: { have, records } }); return { better, wanted }; };
  const climb = 'flanders/climb/Oude Kwaremont@9000-11200';
  const slow = { seconds: 400, roadM: 2200, at: march }, fast = { seconds: 390.5, roadM: 2200, at: april };
  assert.deepEqual(await best('token-anna', { [climb]: slow }), { better: {}, wanted: [climb] }, 'asks for the one it lacks');
  assert.deepEqual(await best('token-anna', { [climb]: slow }, { [climb]: { ...slow, track: 'QUJD' } }), { better: {}, wanted: [] });
  assert.deepEqual(await best('token-anna-2', {}), { better: { [climb]: { ...slow, track: 'QUJD' } }, wanted: [] }, 'her other computer');
  assert.deepEqual(await best('token-anna-2', { [climb]: fast }), { better: {}, wanted: [climb] }, 'a faster one is wanted');
  await best('token-anna-2', { [climb]: fast }, { [climb]: { ...fast, track: 'REVG' } });
  assert.equal((await best('token-anna', { [climb]: slow }, { [climb]: { ...slow, track: 'QUJD' } })).better[climb].seconds, 390.5, 'a slower one never wins');
  const moved = { seconds: 500, roadM: 2300, at: '2026-05-01T08:00:00.000Z' };
  assert.deepEqual((await best('token-anna', { [climb]: moved })).wanted, [climb], 'the road changed: the later one counts');
  assert.deepEqual(await best('token-ben', {}), { better: {}, wanted: [] }, 'each rider their own');
  assert.deepEqual(await best('token-ben', { 'BAD/ride/1': slow, 'flanders/ride/1': { ...slow, seconds: 0 } }), { better: {}, wanted: [] });
  assert.equal((await call('POST', '/v1/records', { token: 'token-ben', body: {} })).status, 400);
  down = true;
  assert.equal((await add('token-anna', {})).status, 502, 'Intervals.icu down: not "signed out"');
  down = false;
  await call('DELETE', '/v1/rider', { token: 'token-anna' });
  assert.deepEqual((await add('token-anna', {})).earned, {}, 'forgotten');
  assert.deepEqual(await set('token-anna', {}), {}, 'forgotten');
  assert.deepEqual(await best('token-anna', {}), { better: {}, wanted: [] }, 'forgotten');
  intervals.close();
}
console.log('rider worker OK');
