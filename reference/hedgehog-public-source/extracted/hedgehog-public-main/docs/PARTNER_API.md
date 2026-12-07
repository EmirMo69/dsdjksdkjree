# HedgeHog Partner API

How another backgammon application (a desktop study tool, a browser app, a club
or play site) sends a match or a position to HedgeHog for analysis on behalf of
one of its users, and reads the result back, without ever handling that user's
HedgeHog password. It is written for the partner's developer, and it is the
contract.

Production base URL: **`https://hedgehog-bg.com`**. Every path below is
relative to it.

## 1. Overview

- **OAuth 2.0 authorization code flow with PKCE**, `S256` only (RFC 6749,
  RFC 7636). The user clicks "Connect HedgeHog" in your app, logs in on
  HedgeHog, approves what your app may do, and is sent back to you with a code
  you exchange for tokens.
- **Every client is public.** There is no client secret, and a metadata
  document that asks for one is refused. PKCE, exact redirect URIs and rotated
  refresh tokens carry the security.
- **Your `client_id` is a URL.** You publish a JSON metadata document at an
  HTTPS URL you control (a Client ID Metadata Document,
  `draft-ietf-oauth-client-id-metadata-document`), and that URL is your
  `client_id`. HedgeHog fetches it when a user connects. Nothing else is
  registered.
- **Desktop apps redirect to a loopback address on any port** (RFC 8252 7.3).
  **Browser apps** call the token endpoint and the API directly; both answer
  CORS.
- **Everything is charged to the connecting user's own plan**, gated exactly as
  if the user had submitted it on HedgeHog, and every refusal is a coded JSON
  body whose `message` you can show the user as it is (section 11).
- **Results come back by polling.** A client with a server can also be given
  webhooks (section 12).

## 2. Getting approved

Registration is by approval only (`OAUTH_OPEN_CLIENTS` is off): an application
that is not approved cannot start a connection, and the user sees "This
application is not approved to connect to HedgeHog yet." on HedgeHog.

To apply, write to **hello@hedgehog-bg.com** with your application's name, its
`client_id` (the URL of its metadata document) and what it will do with
HedgeHog. Approval covers either one `client_id` or a whole host
(`https://example.com`, every document published there). Getting approved means
accepting the Developer Terms, which come with the approval; among
other things they require you to show HedgeHog's refusals as returned, to
attribute results with "Analysed by HedgeHog", and to refresh one token at a
time.

Per application, HedgeHog can also:

- mark it **verified**, which shows a badge on the consent screen;
- raise its **daily budget** above the default (section 10.3);
- configure a **webhook** URL and secret (section 12);
- **block** it, which refuses new connections and revokes every live one.
  A block may name a whole host.

## 3. The metadata document

Publish JSON at your `client_id` URL:

```json
{
  "client_id": "https://example.com/oauth/client.json",
  "client_name": "Example Trainer",
  "client_uri": "https://example.com",
  "logo_uri": "https://example.com/oauth/logo.png",
  "redirect_uris": ["http://127.0.0.1/callback"],
  "token_endpoint_auth_method": "none",
  "grant_types": ["authorization_code", "refresh_token"],
  "response_types": ["code"]
}
```

### 3.1 What the resolver enforces

A document that breaks any of these is refused, and the user sees the reason on
HedgeHog (never on your redirect URI).

| Rule | Detail |
|---|---|
| `client_id` URL | `https`, a host, a path other than `/`, no query, no fragment, no userinfo, no `.` or `..` segments, at most 512 characters |
| Self-reference | The document's `client_id` equals the URL it was fetched from, byte for byte |
| No secret | `token_endpoint_auth_method` is exactly `"none"` |
| `redirect_uris` | A non-empty array. Each is either an `https` URL with a host, or a loopback IP literal over `http` (`http://127.0.0.1/...`, `http://[::1]/...`). The hostname `localhost` is refused, since it can resolve elsewhere. No fragment, no userinfo |
| `grant_types` | Defaults to `["authorization_code"]`. Must contain `authorization_code` and nothing outside `authorization_code` and `refresh_token`. **List `refresh_token`, or no refresh token is issued** and your user reconnects every 15 minutes |
| `response_types` | Absent, or exactly `["code"]` |
| `client_uri`, `logo_uri` | When present, `https` on the `client_id`'s own host |
| `client_name` | When present, a string of at most 100 characters |

**The fetch.** HedgeHog resolves your host itself and refuses it unless every
address it resolves to is public; it follows no redirects, waits at most 3 s,
reads at most 10 KiB, and accepts only `Content-Type: application/json`. The
document must answer HTTP 200.

**Caching.** A good document is cached for its `Cache-Control: max-age`,
clamped to between 5 minutes and 24 hours (5 minutes when there is no
`max-age`, or `no-store`/`no-cache`). A failure is not cached, so a fix takes
effect on the next attempt. Only the authorize step fetches: the token endpoint
never does, so an outage of your host stops new connections and never stops
refreshes.

**The logo** is fetched the same way, must be a PNG, JPEG or WebP (by
`Content-Type` and by its first bytes) of at most 100 KiB, and is shown inline
on the consent screen, never hotlinked. A logo that fails is simply not shown.

### 3.2 Redirect URI matching

Exact string match against `redirect_uris`, with one exception: for a loopback
IP literal the **port is ignored**, so a desktop app registers
`http://127.0.0.1/callback` and binds any free port at run time. Scheme,
address, path and query must still match exactly. The same `redirect_uri` must
be sent again, exactly, when you exchange the code.

## 4. Discovery

`GET /.well-known/oauth-authorization-server` (RFC 8414):

```json
{
  "issuer": "https://hedgehog-bg.com",
  "authorization_endpoint": "https://hedgehog-bg.com/oauth/authorize",
  "token_endpoint": "https://hedgehog-bg.com/api/v1/oauth/token",
  "revocation_endpoint": "https://hedgehog-bg.com/api/v1/oauth/revoke",
  "scopes_supported": ["profile", "analyze"],
  "response_types_supported": ["code"],
  "response_modes_supported": ["query"],
  "grant_types_supported": ["authorization_code", "refresh_token"],
  "token_endpoint_auth_methods_supported": ["none"],
  "revocation_endpoint_auth_methods_supported": ["none"],
  "code_challenge_methods_supported": ["S256"],
  "authorization_response_iss_parameter_supported": true,
  "client_id_metadata_document_supported": true,
  "service_documentation": "https://hedgehog-bg.com/help"
}
```

## 5. Connecting a user

### 5.1 The authorization request

Send the user's browser to `https://hedgehog-bg.com/oauth/authorize` with:

| Parameter | Value |
|---|---|
| `response_type` | `code` |
| `client_id` | Your metadata document's URL |
| `redirect_uri` | Required. One of your `redirect_uris` (any port on a loopback one) |
| `scope` | Space-separated, from section 7. `profile` is always added; omitting `scope` asks for `profile` alone |
| `state` | A random value you check on return. Strongly recommended |
| `code_challenge` | `BASE64URL(SHA256(code_verifier))`, no padding. Required |
| `code_challenge_method` | `S256`. `plain` and a missing challenge are refused |

`code_verifier` is a random string of 43 to 128 characters from
`[A-Za-z0-9-._~]` (`secrets.token_urlsafe(64)` qualifies).

`/oauth/authorize` is a page of the HedgeHog web app, not an API: a signed-out
user logs in first and returns to it. It shows your **host** first and your
`client_name` second, since the host is what the user can check, together with
the scopes and what the connection will cost them (section 10). The page cannot
be framed.

- **Returning users.** Consent is remembered per user, `client_id` and scope. A
  signed-in, verified user with nothing new to approve is redirected straight
  back with a code and sees no screen. Asking for a scope not yet granted shows
  the screen again.
- **Unverified email.** The user is offered the verification link instead of
  Allow and comes back to the same screen once verified. Only if they leave do
  you receive `error=access_denied&error_description=unverified`.

### 5.2 The authorization response

The browser is sent to your `redirect_uri` with query parameters. Success:

```
http://127.0.0.1:53817/callback?code=...&state=...&iss=https%3A%2F%2Fhedgehog-bg.com
```

Failure: `error`, `error_description` when there is one, `state` and `iss`.
The errors you can receive are `access_denied` (the user declined, or left
while unverified), `invalid_scope` (a scope outside section 7, including the
reserved `matches:read`), `invalid_request` (for instance a missing or `plain`
PKCE challenge) and `unsupported_response_type`.

**Check `state` and check `iss` equals `https://hedgehog-bg.com`** (RFC 9207;
it is present on success and error alike) before you use the code.

An unresolvable or unapproved `client_id`, a blocked client, or a
`redirect_uri` not in your document **never redirects**: HedgeHog shows the
error on its own page, since redirecting on those would make it an open
redirector. Your app simply never hears back, so offer the user a way to cancel.

### 5.3 Exchanging the code

The code is single-use and lives 60 seconds. A failed exchange (a wrong
verifier, say) burns it.

```
POST /api/v1/oauth/token
Content-Type: application/x-www-form-urlencoded

grant_type=authorization_code&code=...&redirect_uri=<exactly as sent>&client_id=<your URL>&code_verifier=...
```

```json
{
  "token_type": "Bearer",
  "access_token": "hho_...",
  "refresh_token": "hhr_...",
  "expires_in": 900,
  "scope": "profile analyze"
}
```

Send the access token as `Authorization: Bearer hho_...` on every API call.
Tokens are opaque: do not parse them. Protocol errors from this endpoint use the
RFC 6749 shape, `{"error": ..., "error_description": ...}` (section 11.4).

### 5.4 Desktop apps

Bind an HTTP listener on `127.0.0.1`, port 0 (let the OS choose), register
`http://127.0.0.1/<path>` in your document, open the system browser at the
authorization URL with `redirect_uri=http://127.0.0.1:<port>/<path>`, and read
`code`, `state` and `iss` off the one request that arrives. Section 13 is a
complete example. Never embed HedgeHog in a web view you control: the user must
be able to see they are typing their password into hedgehog-bg.com.

### 5.5 Browser apps

Register an `https` redirect URI on your own origin. Keep `state` and the
`code_verifier` in `sessionStorage` across the redirect, and call the token
endpoint with `fetch` from the page. The token endpoint, the revocation
endpoint, the discovery document and every scoped API route answer
`Access-Control-Allow-Origin: *`, allow the `Authorization` header and answer
preflight. They **never** send `Access-Control-Allow-Credentials`: send tokens
in the `Authorization` header, never in a cookie, and make requests without
`credentials: 'include'`.

## 6. Tokens

| Token | Prefix | Lifetime |
|---|---|---|
| Authorization code | none | 60 s, single use |
| Access token | `hho_` | 15 minutes (`expires_in`), cut short near the connection's end |
| Refresh token | `hhr_` | 30 days unused, never past the connection's absolute limit |
| The connection itself | | **180 days** from the first authorization, whatever the refreshes |

### 6.1 Refreshing

```
POST /api/v1/oauth/token
Content-Type: application/x-www-form-urlencoded

grant_type=refresh_token&refresh_token=hhr_...&client_id=<your URL>
```

The answer is a new access token **and a new refresh token**: every refresh
rotates, and the old refresh token is dead from then on. Store the new pair
before you use it. A `scope` parameter on a refresh is ignored; the new pair
carries the connection's scopes.

- **Grace window.** For 30 seconds after a rotation, presenting the old refresh
  token again (same `client_id`) returns the same new pair and issues nothing,
  provided the new pair has not been used yet. This covers a refresh whose
  response was lost in transit: retry it.
- **Reuse revokes.** Presenting a rotated-out refresh token outside that
  window, or after the new pair has been used, revokes the whole connection,
  because only a stolen copy can do that. The answer is `invalid_grant`, and
  the user must connect again.
- **Serialize your refreshes.** Two threads or tabs refreshing the same token
  at once is exactly the pattern above. Hold one lock around refresh in your
  app, share the resulting pair, and refresh only when a call answers
  `invalid_token` or shortly before `expires_in` runs out.
- **The 180-day limit.** Rotation never extends the connection. When it ends,
  refresh answers `invalid_grant`; send the user through authorize again.
  Consent is remembered, so a signed-in user sees a redirect and no screen.

### 6.2 Revocation

```
POST /api/v1/oauth/revoke
Content-Type: application/x-www-form-urlencoded

token=<access or refresh token>&client_id=<your URL>&token_type_hint=refresh_token
```

`token_type_hint` is optional. The answer is `200 {}`, also for an unknown
token (RFC 7009). **Revoking either token ends the whole connection**: every
token it issued, and the remembered consent, so the user sees the consent
screen next time. Call it when the user disconnects HedgeHog in your app.

A connection also ends when the user disconnects your app under "Connected
apps" in their HedgeHog settings, changes or resets their password, or when
HedgeHog blocks your app. You notice as `401 invalid_token` on an API call and
`invalid_grant` on the next refresh.

## 7. Scopes and routes

| Scope | Grants |
|---|---|
| `profile` | `GET /api/v1/oauth/me` (section 8). Always granted |
| `analyze` | Submit matches and positions, and read the results **of what your app submitted** |
| `matches:read` | Reserved: not offered. Asking for it is `invalid_scope` |

**Default deny.** A token reaches only these routes; any other route answers
`403 insufficient_scope` with `required_scope: null`.

| Route | Scope | Purpose |
|---|---|---|
| `GET /api/v1/oauth/me` | `profile` | The user's capabilities |
| `POST /api/v1/matches/save` | `analyze` | Store a match (OGXM JSON or binary) |
| `POST /api/v1/matches/import/{mat,xg,bgf,sgf}` | `analyze` | Convert a `.mat` or another program's match file to OGXM JSON (does not store it) |
| `POST /api/v1/analyze` | `analyze` | Analyse a stored match at a preset |
| `GET /api/v1/analysis/<id>` | `analyze` | The analysis: status and summary |
| `GET /api/v1/analysis/<id>/blunders` | `analyze` | Its mistakes, paginated |
| `GET /api/v1/analysis/<id>/ogxm` | `analyze` | The full analysis file |
| `POST /api/v1/analyze/position` | `analyze` | Analyse one position |
| `POST /api/v1/analyze/positions` | `analyze` | Analyse a batch of positions as one job |
| `GET /api/v1/analyze/position/<job_id>` | `analyze` | Its result, for a single position or a batch |

**The read fence.** A token reads a match, an analysis or a position job only if
your app submitted it (the match is stamped with your `client_id` at `/save`).
Everything else in the user's library, public matches included, answers
`404 not_found`, exactly as if it did not exist. An analysis the user later runs
on HedgeHog of a match your app submitted is readable by your app.

## 8. `GET /api/v1/oauth/me`

What your app may offer this user right now, read off the same tables and
counters the gates use. Call it before showing a strength picker or an
"Analyse" button, so you can grey out what would be refused.

A Free user:

```json
{
  "user_id": "5b0e3f5c-2a61-4c1e-9d0f-8f3b1a7e2c44",
  "username": "eran",
  "verified": true,
  "presets": {"match": ["1ply", "2ply"], "position": ["1ply", "2ply"]},
  "preset_labels": {"1ply": "2-ply", "2ply": "3-ply"},
  "allowance": {
    "match":    {"used": 1, "limit": 1, "credits": 0, "resets_at": "2026-09-28T00:00:00+00:00"},
    "position": {"used": 2, "limit": 5, "credits": 0, "resets_at": "2026-09-28T00:00:00+00:00"}
  },
  "fair_use": null,
  "saved_matches": {"used": 7, "cap": 10},
  "upgrade_url": "https://hedgehog-bg.com/upgrade?from=example.com"
}
```

A paid user:

```json
{
  "user_id": "5b0e3f5c-2a61-4c1e-9d0f-8f3b1a7e2c44",
  "username": "eran",
  "verified": true,
  "presets": {"match": ["1ply", "2ply", "3ply", "+", "++"], "position": ["1ply", "2ply", "3ply", "+", "++"]},
  "preset_labels": {"1ply": "2-ply", "2ply": "3-ply", "3ply": "4-ply", "+": "+", "++": "++"},
  "allowance": null,
  "fair_use": {"guideline": 50, "used": 3, "window_days": 7, "over_guideline": false},
  "saved_matches": {"used": 212, "cap": null},
  "upgrade_url": "https://hedgehog-bg.com/upgrade?from=example.com"
}
```

- `user_id` is a stable UUID string; key your records on it. `username` is the
  display name and can change.
- `preset_labels` is how HedgeHog shows each offered preset (section 10.4).
  Show these labels rather than deriving your own, so your app and HedgeHog
  name the same depth the same way.
- `verified: false` means every submission will answer `unverified`; point the
  user at HedgeHog to verify first.
- `allowance` is present on Free and `null` on a paid plan; `fair_use` is the
  reverse. What is left today is `limit - used + credits` (`credits` is
  campaign credit, spent once the day's `limit` is used). A `limit` or `cap` of
  `null` means unlimited.
- The plan itself is deliberately not reported: ask what the user may do, not
  what they pay.

## 9. Submitting work and reading results

### 9.1 Storing a match

`POST /api/v1/matches/save` with either:

- **OGXM JSON**, `Content-Type: application/json`: the match document of
  [`OGXM_JSON_SPEC.md`](OGXM_JSON_SPEC.md). Include `player_white` and
  `player_black`: the route recognises an OGXM document by `player_white`. You
  may add `"playerColor": "white"` or `"black"` to record which side your user
  played.
- **Binary OGXM**, `Content-Type: application/octet-stream`
  ([`OGXM_FORMAT_SPEC.md`](OGXM_FORMAT_SPEC.md)), with `?color=white|black`
  for the same purpose.

The match must replay: every checker play legal for its dice, every take or
drop answering a double. An illegal move is `422 invalid_match`, with `detail`
naming the game. The body may be at most 10 MiB (`413 too_large`).

`201` answers the stored match, of which `match_id` is what you need:

```json
{"match_id": "c1d2...", "player_white": "Alice", "player_black": "Bob",
 "match_length": 5, "result": "win", "player_score": 5, "opponent_score": 3,
 "player_is_white": true, "notes": null, "context": {...}}
```

A save counts toward the user's saved-match cap on every plan that has one: a
full library answers `403 library_full`, and your app can never delete or
archive a match to make room (the user does that on HedgeHog).

`/save` does not require a verified email; analysing does.

**Other formats.** `POST /api/v1/matches/import/mat`, `/xg`, `/bgf` and `/sgf`
take the raw file as `application/octet-stream` (or a multipart `file` field)
and answer `200 {"data": <OGXM JSON>, "report": {...}}`. They **store
nothing**: post `data` to `/save` to store it, adding `playerColor` if you know
which side your user played. A `.bgf` or `.sgf` keeps its engine's own
analysis, which appears as an imported analysis.

A `.mat` (JellyFish text, as most backgammon programs and play sites
export it) is read by the same importer HedgeHog's own site uses, so a file
imports identically on both. Its `data` carries the file's event header as
`context` (event, round, date, place), which `/save` stores with the match.
Its `report` is `{"games", "plies", "player_white", "player_black",
"warnings"}`, where `warnings` are the importer's notes on lines it skipped or
corrected, each a sentence you may show. A file with no readable game, or with a
move that cannot be replayed, is `422 invalid_match` with `detail` naming the
game and move.

### 9.2 Analysing a match

```
POST /api/v1/analyze
{"match_id": "c1d2...", "preset": "2ply", "notify": false}
```

| Field | |
|---|---|
| `match_id` | Required, from `/save` |
| `preset` | Required: `1ply`, `2ply`, `3ply`, `+` or `++` (section 10.4). The integers `1`, `2`, `3` are accepted for the three fixed-ply rungs |
| `notify` | Optional, default `true`: whether HedgeHog emails the user when a long analysis lands. Pass `false` if your app tells them |
| `model_id` | Optional. Omit it to use the user's preferred engine |

`202` answers:

```json
{"job_id": "9a8b...", "analysis_id": "4f5e...", "preset": "2ply", "model_id": null, "status": "queued"}
```

A match can have one analysis queued or running at a time: a second submission
answers `409 already_analysing` with the live `job_id`, `analysis_id` and
`preset`, so poll that one instead.

### 9.3 Reading the analysis

Poll `GET /api/v1/analysis/<analysis_id>` every 5 to 15 seconds. It answers
`200` throughout, with `status` one of `queued`, `running`, `completed`,
`failed` or `cancelled` (the user can cancel on HedgeHog):

```json
{
  "id": "4f5e...", "match_id": "c1d2...", "status": "completed",
  "preset": "2ply", "ply": 2, "model_id": null, "model_name": "HedgeHog v9",
  "player_is_white": true,
  "er_overall": 4.12, "er_checker": 3.90, "er_cube": 0.22, "er_player": 3.81,
  "dqi": 0.91, "dqi_player": 0.93,
  "xr": 5.3, "xr_player": 4.9, "xr_decisions": 184, "xr_decisions_player": 92,
  "total_equity_lost": 0.845, "total_decisions": 184,
  "total_blunders": 2, "total_errors": 5, "total_inaccuracies": 11,
  "worst_blunder": {...}, "er_by_position_type": {...},
  "has_ogxm": true,
  "started_at": "2026-09-27T10:02:11+00:00", "completed_at": "2026-09-27T10:02:40+00:00",
  "duration_ms": 29000
}
```

A failed analysis adds `error`, an object in the refusal shape
(`analysis_failed`, section 11.3). Its charge to the user has been refunded.

- `GET /api/v1/analysis/<id>/blunders?page=1&per_page=20` lists the mistakes,
  worst first. Filters: `classification`, `decision_type`, `color`.
  `per_page` is at most 100. Each row carries `game_num`, `ply_num`, `color`,
  `decision_type`, `position` (OGID), `equity_loss`, `classification`,
  `position_type` and `summary`; the answer adds `total`, `page` and `pages`.
- `GET /api/v1/analysis/<id>/ogxm` is the complete analysis as a binary OGXM
  file (`application/octet-stream`, [`OGXM_FORMAT_SPEC.md`](OGXM_FORMAT_SPEC.md)):
  every decision with its alternatives. Before it is written it answers
  `409 not_ready`.

**Decoding the analysis file.** The full analysis is served in binary only, to
keep the download small; there is no JSON variant of this route. The reference
decoder is open source in the public repository,
[`gitlab.com/eranlambooij/hedgehog-public`](https://gitlab.com/eranlambooij/hedgehog-public),
and it is the code HedgeHog itself decodes with. It turns the file into the
JSON document of [`OGXM_JSON_SPEC.md`](OGXM_JSON_SPEC.md), with the position
before and after every ply filled in. Use it in one of three ways:

- **Link it.** `make libogxm` builds `build/libogxm.so`, whose
  `ogxm_binary_to_json()` does the whole conversion;
  `python3 examples/ogxm_ctypes.py analysis.ogxm` prints the JSON of a
  downloaded file.
- **Run it in a browser or Node.** `wasm/` builds the same library to
  WebAssembly (`wasm/README.md`).
- **Port it.** The decoder is `src/match/ogxm2_*.cpp` (the binary codec) and
  `src/match/ogxm_json.cpp` (the JSON projection). The two specs are normative,
  so a port to your own language (by hand or with a coding agent) is checked
  against the reference by decoding the same file with both and comparing the
  JSON.

In a match analysis the equities are MWC, and the document says so: the
analysis records `currency` and `met_id` (`"rockwell-kazaross"`), each cube
decision carries its own `currency`, and the JSON projection adds the
normalized triple `no_double_norm_eq`, `double_take_norm_eq` and
`double_pass_norm_eq` (OGXM_JSON_SPEC.md).

### 9.4 Analysing a position

```
POST /api/v1/analyze/position
{"ogid": "<OGID>", "preset": "2ply"}
```

| Field | |
|---|---|
| `ogid` | Required. A position in [OGID](https://hedgehog-bg.com/community/ogid) form, at most 200 characters. With dice in the OGID it is a checker decision; without dice it is a cube decision |
| `preset` | Required, as for a match |
| `model_id` | Optional, as for a match |
| `jacoby` | Optional, default `false`. Analyse a money position under the Jacoby rule (gammons and backgammons count single while the cube is centred). An OGID cannot say which rule a money game is played under, so the request does. Ignored at a match score |

Beavers are not supported: a money position is analysed as if a double can
only be taken or passed.

`202` answers
`{"job_id": "...", "preset": "2ply", "model_id": null, "status": "queued"}`.

Poll `GET /api/v1/analyze/position/<job_id>`:

| Answer | Meaning |
|---|---|
| `202 {"status": "queued"}` | Not done yet |
| `200 {"status": "completed", "result": {...}}` | The engine's answer |
| `200 {"status": "failed", "error": {...}}` | `analysis_failed`, refunded; `message` says what to try |
| `404 not_found` | Unknown job, not yours, or expired |

A position job and its result live **one hour** in all; read the result within
it.

### 9.5 The position result

Every number is from the point of view of the player **to act**: the player on
roll, or at a pending double (game state `D`) the player deciding whether to
take. Probabilities are cumulative: `gammon_win` includes `bg_win`, and `win`
includes both. Fields not listed here may appear and may change; ignore what you
do not use.

**Every result** carries:

| Field | |
|---|---|
| `decision_type` | `"checker"` or `"cube"` |
| `ogid` | The position as the engine read it |
| `eval` | The position's own evaluation before any move: `win`, `gammon_win`, `bg_win`, `gammon_loss`, `bg_loss`, and `equity`, the cubeless equity of those five |
| `engine` | What the engine ran under, including `rules.jacoby` (whether the Jacoby rule was applied) and `rules.cube_limit` |

**A checker decision** (dice in the OGID) adds:

| Field | |
|---|---|
| `alternatives` | **Every legal move**, best first. Two move orders that reach the same position are one alternative |
| `alternatives[].move_notation` | The move, as `8/5 6/5` |
| `alternatives[].equity` | The move's equity, in the currency below |
| `alternatives[].is_best` | `true` on the first alternative only |
| `alternatives[].resulting_ogid` | The position after the move |
| `alternatives[].eval` | The position after the move, evaluated at the preset, in the same shape as the top-level `eval` and still from the mover's point of view |
| `alternatives[].rolled_out` | Under `+` and `++` only. `false` on a move the rollout budget did not reach, which keeps the fixed-ply equity it was ranked by. Rolled-out moves are listed first |
| `best_equity` | The first alternative's `equity` |
| `currency` | `"cubeful"` or `"cubeless"`, for every `equity` in `alternatives`. A dead cube (Crawford, or a cube that can no longer be turned) is `"cubeless"` |

In money play `equity` is in points per unit of cube. **In match play it is
normalized equity (EMG)**: the match winning chances mapped onto the money
scale, so a move list reads the same way at every score.

**A cube decision** (no dice in the OGID) adds `cube_decision`:

| Field | |
|---|---|
| `action` | One of `"No Double"`, `"Double/Take"`, `"Double/Pass"`, `"Too Good"` (too good to double: play on for the gammon), `"Redouble/Take"`, `"Redouble/Pass"`. With a double pending it is `"Double/Take"` or `"Double/Pass"`, the recipient's answer |
| `should_double` | Whether to double (`action` is a double). With a double pending: whether to take |
| `no_double_equity`, `double_take_equity`, `double_pass_equity` | The three cubeful equities. In money play they are in points per unit of the current cube, and `double_pass_equity` is `1.0`. **In match play they are match winning chances (MWC)** |
| `no_double_norm_eq`, `double_take_norm_eq`, `double_pass_norm_eq` | Match play only: the same three as normalized equity (EMG), with `double_pass_norm_eq` `1.0`. Omitted at a score where the cube cannot matter |
| `take_point`, `cash_point` | The doubling window: the recipient's minimum winning chance for a take, and the doubler's cash point (`1 - take_point`), at this score and cube |
| `take_action` | With a double pending only: `"take"` or `"pass"` |

A cube decision the engine cannot make answers `cube_decision: null` with
`cube_disabled: true`: the cube is dead (Crawford, or a match cube that cannot
be turned), or the chosen engine does not support cube decisions, which adds
`cube_unavailable: true`. `eval` is still present.

The match equity table is Rockwell-Kazaross, the one match analyses record as
`met_id`.

### 9.6 Analysing a batch of positions

For a set of positions asked together, such as one position at every score of
a match, send them as one job:

```
POST /api/v1/analyze/positions
{"ogids": ["<OGID>", "<OGID>", ...], "preset": "2ply"}
```

`preset`, `model_id` and `jacoby` are as for one position and apply to every
OGID in the batch. A batch holds **1 to 64 OGIDs** at `1ply`, `2ply` and
`3ply`, and **1 to 8** at `+` and `++`, whose positions take far longer; a
larger batch is `400 invalid_request`. Split a longer list into several
batches.

`202` answers as for one position, and you poll the same
`GET /api/v1/analyze/position/<job_id>`. The completed `result` is:

```json
{"decision_type": "batch", "jobs": 1, "elapsed_ms": 640,
 "results": [{"decision_type": "cube", "ogid": "...", ...}, ...]}
```

`results` has one entry per OGID, in the order you sent them, each a position
result exactly as section 9.5 describes. A position that could not be analysed
is `{"success": false, "ogid": "...", "error": {...}}` in its place, with an
`analysis_failed` error object (section 11.3), and the rest of the batch is
unaffected. Only when no position could be analysed does the job itself fail.

**What a batch counts as.** A batch whose positions all ran in **under one
second** of engine time counts as **one** position analysis, however many it
holds. From one second up it counts as one per position answered: 10 positions
in 0.7 s are 1 job, 3 positions in 2 s are 3 jobs, and a batch of one position
is 1 job however long it runs. `jobs` in the result is that count. Time spent
waiting in the queue is not counted.

The batch is charged one job when it is accepted, through every gate a single
position meets, so it needs one position analysis left on a Free plan. The
rest is charged when it completes. That later charge never refuses: on a Free
plan it takes at most what the user has left for the day, and your host's
budget (section 10.3) is charged for every position counted, even past its
limit, which your next submission then meets.

## 10. What it costs, and who pays

### 10.1 Charged to the user

Every submission is gated and charged exactly as the user's own would be on
HedgeHog. There is no partner-paid analysis, and a refused submission is refused
before anything is stored or charged.

**Free plan** (the numbers are defaults; `me` reports the user's actual ones):

- a daily allowance of **1 match analysis and 5 position analyses**, shared with
  what the user does on HedgeHog itself, plus any campaign credit. The day turns
  over at 00:00 UTC (`resets_at`);
- presets `1ply` and `2ply` only, on both surfaces;
- match analysis only for matches of 1 to 5 points (money games excluded);
- one match analysis queued or running at a time;
- 10 saved matches.

**Paid plans** (Standard and Pro): every preset, no daily allowance, unlimited
storage. Match analyses count toward a weekly fair-use guideline (by default 50
on Standard and 200 on Pro, reported as `fair_use`). **The guideline records
and never refuses**: there is no fair-use error.

**Every plan** has per-user rate limits, the backstop against a runaway client:

| Route | Limit per user |
|---|---|
| `POST /api/v1/analyze` | 1000 a day |
| `POST /api/v1/analyze/position` | 500 a day |
| `POST /api/v1/analyze/positions` | 500 batches a day |
| `GET /api/v1/analysis/<id>`, `.../blunders` | 300 a minute |
| `GET /api/v1/analysis/<id>/ogxm` | 120 a minute |

A plan change takes effect on the next request. A job that fails after it was
accepted refunds the user's allowance.

### 10.2 Telling the user first

The consent screen already tells the user the rule for their plan ("Uses your
free allowance" on Free, "Counts toward your fair-use guideline" on a paid
plan). Use `me` to repeat it at the point of use ("1 free match analysis left
today") rather than letting the submission fail.

### 10.3 Your application's daily budget

Separately from the user's plan, your **host** has a daily budget in **cost
units** (about one core-second each), shared by every `client_id` on that host
and by all your users together. The default is **100,000 units a day**; HedgeHog
can raise it for your app. It turns over at 00:00 UTC.

A job spends its preset's cost when it is accepted, after every check that
charges nothing and before the user's allowance. A batch spends one position's
cost then and the rest when it completes, by the count of section 9.6. If the user's allowance then
refuses, the units are given back; once a job is accepted they are never given
back, even if it fails. A spent budget answers `429 client_rate_limited`, whose
message tells the user it is not their limit.

### 10.4 Presets and their costs

HedgeHog displays depths one above the preset name.

| Preset | Shown as | Match: units | Position: units | Plans |
|---|---|---|---|---|
| `1ply` | 2-ply | 5 | 1 | all |
| `2ply` | 3-ply | 7 | 1 | all |
| `3ply` | 4-ply | 530 | 6 | paid |
| `+` | + (short rollout) | 360 | 4 | paid |
| `++` | ++ (deeper rollout) | 1360 | 15 | paid |

So the default budget is about 14,000 `2ply` matches or 73 `++` matches a day.

## 11. Errors

### 11.1 The shape

Every refusal from the API routes of section 7 is:

```json
{"error": "allowance_exhausted",
 "message": "You've used today's free match analysis (1 of 1). It resets in 6 hours, or upgrade for more.",
 "resource": "match", "used": 1, "limit": 1,
 "resets_at": "2026-09-28T00:00:00+00:00",
 "upgrade_url": "https://hedgehog-bg.com/upgrade?from=example.com"}
```

- **`error` is the stable code.** Branch on it, and key any localisation on it.
- **`message` is one plain sentence written for your end user.** Show it
  verbatim when you do not localise; do not rewrite it into something else
  (the Developer Terms require refusals be shown as returned).
- The remaining fields answer "what now": when it resets, what is allowed
  instead, where to go. `upgrade_url` carries `from=<your host>`.
- A `429` with a wait carries `Retry-After` in seconds.

### 11.2 Codes

| Code | Status | Detail fields | Meaning, and what to do |
|---|---|---|---|
| `invalid_request` | 400 | none (a framework-level 400 adds `detail`) | A missing field, a malformed id, a body that is not JSON. The message names the field. Fix the request |
| `invalid_preset` | 400 | `allowed_presets` | No such preset |
| `plan_required` | 403 | `preset`, `required_plan` (display name, e.g. `Standard`), `allowed_presets`, `upgrade_url` | The preset needs a higher plan. Offer `allowed_presets` or the upgrade |
| `preset_unavailable` | 403 | none; the message names the engine and its range | The chosen engine is not published at that depth. Pick another preset |
| `model_unavailable` | 403 | `detail` | The requested `model_id` is not open to the user's plan. Omit `model_id` |
| `match_too_long` | 402 | `max_match_length`, `upgrade_url` | Free analysis covers matches of up to 5 points |
| `analysis_in_progress` | 429 | `limit`, `upgrade_url` | Free runs one match analysis at a time. Wait for the running one |
| `already_analysing` | 409 | `job_id`, `analysis_id`, `preset` | This match already has an analysis queued or running. Poll `analysis_id` |
| `allowance_exhausted` | 429 | `resource` (`match` or `position`), `used`, `limit`, `resets_at`, `upgrade_url`; `Retry-After` | The Free daily allowance is spent |
| `rate_limited` | 429 | `resets_at`; `Retry-After` | The per-user rate limit (section 10.1) |
| `client_rate_limited` | 429 | `resets_at`; `Retry-After` | Your host's daily budget is spent. Not the user's fault, and the message says so |
| `library_full` | 403 | `used`, `cap`, `manage_url`, `upgrade_url` | The saved-match cap is reached. The user makes room on HedgeHog |
| `unverified` | 403 | `verify_url` | The user's email is not verified |
| `insufficient_scope` | 403 | `required_scope` (`null` on a route no token may reach) | The token lacks the scope. Reconnect asking for it |
| `invalid_token` | 401 | none | The access token is missing, unknown, expired or revoked. Refresh; if that fails, reconnect. The message differs when no token was sent |
| `not_found` | 404 | none | No such match, analysis or job for your app, including one another app submitted, and an expired position result |
| `not_ready` | 409 | none | The analysis file is not written yet. Keep polling |
| `too_large` | 413 | `limit_bytes` | The upload is over the size limit |
| `invalid_match` | 422 | `detail` (the parser's message, with the game when known) | The file does not parse or does not replay |
| `unauthorized`, `forbidden`, `unprocessable` | 401, 403, 422 | `unprocessable` adds `detail` | Framework catch-alls; not expected on a well-formed request |

### 11.3 A failure after acceptance

A job that fails in the worker reports `status: "failed"` and an `error` object
of the same shape on `GET /api/v1/analysis/<id>` and on the position result:

```json
{"error": "analysis_failed",
 "message": "The analysis failed and was not charged. Try again.",
 "retryable": true}
```

`retryable: false` means a guard stopped the engine and the same request would
meet it again; suggest a lower preset (the message says so). The user's charge
has been refunded either way.

### 11.4 OAuth protocol errors

The token and revocation endpoints answer in the RFC 6749 shape,
`{"error": "...", "error_description": "..."}`, with no `message`:

| `error` | When |
|---|---|
| `invalid_grant` | The code is unknown, expired, used or met a wrong verifier or `redirect_uri`; the refresh token is unknown, expired, revoked or reused (reuse also revokes the connection) |
| `invalid_client` | No `client_id`, or the client is blocked |
| `invalid_request` | A required parameter is missing |
| `unsupported_grant_type` | A `grant_type` other than `authorization_code` or `refresh_token` |

On `invalid_grant` from a refresh, discard the tokens and send the user through
authorize again.

## 12. Webhooks

Polling is always the source of truth. A client with a server that wants to
avoid polling can be given a webhook: **HedgeHog's admins configure it for an
approved client**, a URL and a shared secret on your `client_id` or on your
whole host. It is not self-service; ask when you apply. You receive events only
for jobs your app submitted.

| Event | Sent when |
|---|---|
| `analysis.completed` | A match analysis finished |
| `analysis.failed` | A match analysis failed |
| `position.completed` | A position job finished |
| `position.failed` | A position job failed |
| `ping` | An admin pressed "test" |

The request is `POST <your URL>` with `Content-Type: application/json`,
`User-Agent: HedgeHog-Webhooks/1` and:

| Header | Value |
|---|---|
| `HedgeHog-Event` | The event name |
| `HedgeHog-Delivery` | The delivery id, equal to the body's `id`, the same on every retry: deduplicate on it |
| `HedgeHog-Signature` | `t=<unix seconds>,v1=<hex HMAC-SHA256 of "<t>.<raw body>" under your secret>` |

The body names the job and where to read it, never the analysis itself; fetch
the result with your user's token.

```json
{"id": "0b7c...", "event": "analysis.completed", "created_at": "2026-09-27T10:02:40+00:00",
 "data": {"job_id": "9a8b...", "status": "completed", "match_id": "c1d2...",
          "analysis_id": "4f5e...", "result_url": "https://hedgehog-bg.com/api/v1/analysis/4f5e..."}}
```

A `position.*` body's `data` has `job_id`, `status` and a `result_url` of
`/api/v1/analyze/position/<job_id>` (remember the one-hour lifetime). A `ping`
body's `data` is `{"message": "Test delivery from https://hedgehog-bg.com"}`.

**Delivery.** Your URL must be `https` on a public address. Redirects are not
followed. Answer any `2xx` within **5 seconds**; do the work afterwards. A
failed attempt is retried after 30 s, 2 min, 10 min, 1 h and 6 h, six attempts
in all, and then dropped. Each attempt is signed afresh, so `t` changes between
retries while the body does not.

**Verifying.** Compute the MAC over the raw bytes you received, before any JSON
parsing, compare in constant time, and reject a timestamp more than five
minutes off:

```python
import hashlib
import hmac
import time


def verify(secret: str, body: bytes, header: str, tolerance_s: int = 300) -> bool:
    try:
        parts = dict(item.split("=", 1) for item in header.split(","))
        timestamp = int(parts["t"])
    except (KeyError, ValueError):
        return False
    if abs(time.time() - timestamp) > tolerance_s:
        return False
    signed = f"{timestamp}.".encode() + body
    expected = hmac.new(secret.encode(), signed, hashlib.sha256).hexdigest()
    return hmac.compare_digest(expected, parts.get("v1", ""))
```

## 13. A complete desktop client

[`hedgehog_partner_client.py`](https://hedgehog-bg.com/static/examples/hedgehog_partner_client.py)
is a working client in about 200 lines of standard-library Python, with a
metadata document to start from beside it,
[`client.json`](https://hedgehog-bg.com/static/examples/client.json). Both are
also in the public repository's `examples/`.

```
python3 hedgehog_partner_client.py --client-id https://example.com/oauth/client.json match.mat
```

It connects the user over a loopback redirect on the first run and keeps the
tokens for the next, refreshing an expired access token and repeating the call.
It converts a `.mat` through `/matches/import/mat` (or reads OGXM JSON), stores
the match, analyses it at the deepest preset up to `2ply` the user's plan
allows, polls until it lands, and prints a refusal's `message` as it is. Each
step is one method of `HedgehogClient`, named after the section it implements.
HedgeHog's own test suite runs it against the API, so it stays in step with
this document.

Things it leaves to you: keeping the tokens in the OS keychain rather than a
file, serializing refreshes across processes (section 6.1), a cancel button
while the browser is open (section 5.2), and decoding the full analysis from
`/ogxm` with the reference decoder (section 9.3) when the summary is not
enough.
