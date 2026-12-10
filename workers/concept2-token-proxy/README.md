# concept2-token-proxy

Cloudflare Worker that exchanges and refreshes Concept2 Logbook OAuth tokens
for the desktop app, so the Concept2 `client_secret` never ships in the app.

- `POST /concept2/oauth/token` with `grant_type=authorization_code&code=…&redirect_uri=…`
  or `grant_type=refresh_token&refresh_token=…`, header `X-MT-Client: desktop`.
- The worker adds `client_id`, `client_secret` and `scope=user:read,results:write`
  and forwards to `https://$CONCEPT2_HOST/oauth/access_token`.

## Setup

1. Register an application at <https://log.concept2.com/developers/home> with the
   redirect URI `http://localhost:47219/concept2/callback`.
2. Add repository secrets `CONCEPT2_CLIENT_ID` and `CONCEPT2_CLIENT_SECRET`, and the
   repository variable `CONCEPT2_CLIENT_ID` (the app build reads the variable).
3. Run the **Deploy concept2-token-proxy Worker** workflow.

Use `CONCEPT2_HOST = "log-dev.concept2.com"` in `wrangler.toml` (and
`MT_CONCEPT2_HOST=log-dev.concept2.com` for the app) until Concept2 approves the
application for the live Logbook.

## Tests

```bash
node --test workers/concept2-token-proxy/test/worker.test.mjs
```
