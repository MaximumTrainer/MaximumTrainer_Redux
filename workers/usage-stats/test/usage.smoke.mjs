// node usage.smoke.mjs [http://127.0.0.1:8788] [dashboard key]
// Without a key it only checks what changes no totals, so it is safe on the live worker.
import assert from 'node:assert/strict';

const base = process.argv[2] || 'http://127.0.0.1:8788';
const key = process.argv[3];
const post = async (body, headers = { 'X-MT-Client': 'desktop' }) => {
  const response = await fetch(`${base}/count`, { method: 'POST', headers, body: typeof body === 'string' ? body : JSON.stringify(body) });
  return { status: response.status, cors: response.headers.get('Access-Control-Allow-Origin'), ...(await response.json()) };
};
const stats = async (given) => fetch(`${base}/stats?days=7`, { headers: { Authorization: `Bearer ${given}` } });

assert.equal((await (await fetch(`${base}/health`)).json()).ok, true);
assert.match(await (await fetch(`${base}/`)).text(), /MaximumTrainer usage/);
assert.equal((await post({ os: 'linux', events: [] })).counted, 0);
assert.equal((await post({ os: 'linux', events: [] }, {})).status, 403, 'no client header');
assert.equal((await post({ os: 'web', events: [] }, { Origin: 'https://example.com' })).status, 403, 'another site');
assert.equal((await post('not json')).status, 400);
assert.equal((await post({ os: 'beos', events: [] })).status, 400);
assert.equal((await post({ os: 'web', events: [] })).status, 400, 'the desktop app is not the web version');
const page = await post({ os: 'web', events: [] }, { Origin: 'https://maximumtrainer.github.io' });
assert.equal(page.cors, 'https://maximumtrainer.github.io');
assert.ok([401, 503].includes((await stats('wrong')).status));

if (key) {
  const today = new Date().toISOString().slice(0, 10);
  const count = async () => (await (await stats(key)).json()).rows
    .find((row) => row.day === today && row.event === 'ride_rowing' && row.os === 'mac')?.count || 0;
  const before = await count();
  const sent = await post({ os: 'mac', events: [[today, 'ride_rowing'], [today, 'ride_rowing'], [today, 'made_up'], ['2020-01-01', 'app_open'], 'x', null] });
  assert.equal(sent.counted, 2, 'only known events of recent days');
  assert.equal(await count(), before + 2);
}
console.log('usage worker OK');
