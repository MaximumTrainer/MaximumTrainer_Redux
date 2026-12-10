// Unit tests for the Concept2 token worker: node --test workers/concept2-token-proxy/test/worker.test.mjs
import { test, beforeEach, afterEach } from 'node:test';
import assert from 'node:assert/strict';
import worker from '../worker.js';

const env = { CONCEPT2_CLIENT_ID: 'id-1', CONCEPT2_CLIENT_SECRET: 'secret-1', CONCEPT2_HOST: 'log-dev.concept2.com' };
let upstreamCalls;
let upstreamResponse;
const realFetch = globalThis.fetch;

beforeEach(() => {
  upstreamCalls = [];
  upstreamResponse = () => new Response(JSON.stringify({ access_token: 'a', refresh_token: 'r', expires_in: 604800 }), { status: 200 });
  globalThis.fetch = async (url, init) => {
    upstreamCalls.push({ url, init });
    return upstreamResponse();
  };
});
afterEach(() => { globalThis.fetch = realFetch; });

function tokenRequest(form, headers = { 'X-MT-Client': 'desktop' }) {
  return new Request('https://worker.example/concept2/oauth/token', {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded', ...headers },
    body: new URLSearchParams(form).toString(),
  });
}

test('code exchange forwards with credentials and scope', async () => {
  const response = await worker.fetch(tokenRequest({
    grant_type: 'authorization_code', code: 'c1', redirect_uri: 'http://localhost:47219/concept2/callback',
  }), env);
  assert.equal(response.status, 200);
  assert.equal((await response.json()).access_token, 'a');
  assert.equal(upstreamCalls.length, 1);
  assert.equal(upstreamCalls[0].url, 'https://log-dev.concept2.com/oauth/access_token');
  const sent = new URLSearchParams(upstreamCalls[0].init.body);
  assert.equal(sent.get('client_id'), 'id-1');
  assert.equal(sent.get('client_secret'), 'secret-1');
  assert.equal(sent.get('scope'), 'user:read,results:write');
  assert.equal(sent.get('grant_type'), 'authorization_code');
  assert.equal(sent.get('code'), 'c1');
  assert.equal(sent.get('redirect_uri'), 'http://localhost:47219/concept2/callback');
});

test('refresh forwards the refresh token', async () => {
  const response = await worker.fetch(tokenRequest({ grant_type: 'refresh_token', refresh_token: 'r0' }), env);
  assert.equal(response.status, 200);
  const sent = new URLSearchParams(upstreamCalls[0].init.body);
  assert.equal(sent.get('grant_type'), 'refresh_token');
  assert.equal(sent.get('refresh_token'), 'r0');
});

test('a bad code passes Concept2\'s error through without the secret', async () => {
  upstreamResponse = () => new Response(JSON.stringify({ error: 'invalid_request' }), { status: 400 });
  const response = await worker.fetch(tokenRequest({
    grant_type: 'authorization_code', code: 'bad', redirect_uri: 'http://localhost:47219/concept2/callback',
  }), env);
  assert.equal(response.status, 400);
  const text = await response.text();
  assert.match(text, /invalid_request/);
  assert.doesNotMatch(text, /secret-1/);
});

test('missing secret answers worker_misconfigured', async () => {
  const response = await worker.fetch(tokenRequest({ grant_type: 'refresh_token', refresh_token: 'r0' }),
    { CONCEPT2_CLIENT_ID: 'id-1' });
  assert.equal(response.status, 500);
  assert.equal((await response.json()).error, 'worker_misconfigured');
  assert.equal(upstreamCalls.length, 0);
});

test('requests without the desktop header or from a browser are refused', async () => {
  const noHeader = await worker.fetch(tokenRequest({ grant_type: 'refresh_token', refresh_token: 'r0' }, {}), env);
  assert.equal(noHeader.status, 403);
  const browser = await worker.fetch(tokenRequest({ grant_type: 'refresh_token', refresh_token: 'r0' },
    { 'X-MT-Client': 'desktop', Origin: 'https://evil.example' }), env);
  assert.equal(browser.status, 403);
  assert.equal(upstreamCalls.length, 0);
});

test('unknown grant types and paths are rejected', async () => {
  const grant = await worker.fetch(tokenRequest({ grant_type: 'password', username: 'u' }), env);
  assert.equal(grant.status, 400);
  const missing = await worker.fetch(tokenRequest({ grant_type: 'authorization_code' }), env);
  assert.equal(missing.status, 400);
  const path = await worker.fetch(new Request('https://worker.example/other', {
    method: 'POST', headers: { 'X-MT-Client': 'desktop' },
  }), env);
  assert.equal(path.status, 404);
  assert.equal(upstreamCalls.length, 0);
});
