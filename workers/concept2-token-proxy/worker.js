/**
 * Maximum Trainer — Concept2 Logbook OAuth token-exchange Worker
 *
 * Holds the Concept2 client_secret server-side so it never ships in the app.
 * The app POSTs the authorization `code` (or a `refresh_token`); this worker
 * adds client_id, client_secret and scope and forwards to
 * https://<CONCEPT2_HOST>/oauth/access_token, returning Concept2's JSON.
 *
 * Routing:
 *   POST /concept2/oauth/token   (application/x-www-form-urlencoded body)
 *     authorization_code:  grant_type=authorization_code, code, redirect_uri
 *     refresh_token:       grant_type=refresh_token, refresh_token
 *
 * Config (set via wrangler — never commit the secret):
 *   CONCEPT2_HOST           plain var: log.concept2.com (log-dev.concept2.com for testing)
 *   CONCEPT2_CLIENT_ID      `npx wrangler secret put CONCEPT2_CLIENT_ID`
 *   CONCEPT2_CLIENT_SECRET  `npx wrangler secret put CONCEPT2_CLIENT_SECRET`
 * Deployed by .github/workflows/deploy-concept2-proxy.yml.
 */

const TOKEN_PATH = '/concept2/oauth/token';
const SCOPES = 'user:read,results:write';

// The desktop app identifies itself with X-MT-Client (no browser Origin). The
// web build does not offer the Logbook, so no browser origins are allowed.
// Not a security boundary; it keeps this from being an open relay.
const CLIENT_HEADER = 'x-mt-client';
const ALLOWED_CLIENTS = ['desktop'];

function jsonError(code, status) {
  return new Response(JSON.stringify({ error: code }), {
    status,
    headers: { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' },
  });
}

export default {
  async fetch(request, env) {
    const origin = request.headers.get('Origin') || '';
    const client = (request.headers.get(CLIENT_HEADER) || '').toLowerCase();
    if (origin !== '' || !ALLOWED_CLIENTS.includes(client)) {
      return new Response('Forbidden', { status: 403 });
    }

    const url = new URL(request.url);
    if (request.method !== 'POST' || url.pathname !== TOKEN_PATH) {
      return new Response('Not Found', { status: 404 });
    }

    if (!env.CONCEPT2_CLIENT_ID || !env.CONCEPT2_CLIENT_SECRET) {
      return jsonError('worker_misconfigured', 500);
    }

    const inForm = new URLSearchParams(await request.text());
    const grantType = inForm.get('grant_type');

    const body = new URLSearchParams();
    body.set('client_id', env.CONCEPT2_CLIENT_ID);
    body.set('client_secret', env.CONCEPT2_CLIENT_SECRET);
    body.set('scope', SCOPES);
    body.set('grant_type', grantType || '');

    if (grantType === 'authorization_code') {
      const code = inForm.get('code');
      const redirectUri = inForm.get('redirect_uri');
      if (!code || !redirectUri) return jsonError('missing_code', 400);
      body.set('code', code);
      body.set('redirect_uri', redirectUri);
    } else if (grantType === 'refresh_token') {
      const refreshToken = inForm.get('refresh_token');
      if (!refreshToken) return jsonError('missing_refresh_token', 400);
      body.set('refresh_token', refreshToken);
    } else {
      return jsonError('unsupported_grant_type', 400);
    }

    const host = env.CONCEPT2_HOST || 'log.concept2.com';
    const upstream = await fetch(`https://${host}/oauth/access_token`, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/x-www-form-urlencoded',
        'Accept': 'application/json',
      },
      body: body.toString(),
    });

    return new Response(upstream.body, {
      status: upstream.status,
      statusText: upstream.statusText,
      headers: { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' },
    });
  },
};
