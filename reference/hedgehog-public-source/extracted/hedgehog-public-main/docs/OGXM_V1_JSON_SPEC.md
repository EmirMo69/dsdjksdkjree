# OGXM v1 JSON Specification

**Frozen.** This is the projection of OGXM v1.6. The current projection,
[`OGXM_JSON_SPEC.md`](OGXM_JSON_SPEC.md), extends it key for key, and its
section 10 lists every inherited key whose value or presence changed.

**Licence:** this specification is licensed under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Anyone may implement
it, in software under any licence, commercial or not, without royalty or
permission: attribution is owed by a copy or adaptation of this document, never
by an implementation of the format.

JSON schema for the OGXM match format. This is the interchange format between the C++ engine (via WASM or ctypes) and all consumers (Vue frontend, Python API).

Produced by `ogxm::to_json()`, consumed by `ogxm::from_json()`. The frontend's `analysis.js` generates this JSON from live analysis; the WASM bridge converts it to/from OGXM binary.

**Key design principle:** Analysis and clock data live inline on each ply, producing a natural `match → game → ply → analysis` hierarchy. The binary format is unchanged — only the JSON conversion layer maps between flat binary chunks and hierarchical JSON.

---

## Top-Level Object

```json
{
  "match_length": 7,
  "player_white": "Alice",
  "player_black": "Bob",
  "white_score": 7,
  "black_score": 3,
  "result": 1,
  "source": 0,
  "timestamp": 1710500000,
  "crawford": false,
  "jacoby": false,
  "analysis_info": {...},
  "analyses_info": [...],
  "clock_info": {...},
  "video_info": {...},
  "games": [...]
}
```

| Field | Type | Description |
|-------|------|-------------|
| `match_length` | uint16 | Points to win (0 = money game) |
| `player_white` | string | White player name (max 255 bytes) |
| `player_black` | string | Black player name (max 255 bytes) |
| `white_score` | uint16 | White's final score |
| `black_score` | uint16 | Black's final score |
| `white_score_start` | uint16 | **Optional.** The score White had before the first recorded game (a transcription joined part way through a match). Omitted when 0; absent means 0. Every walk over `games[]` seeds from here, so a match joined at 3-2 is analysed at the scores its players were really at |
| `black_score_start` | uint16 | **Optional.** The same for Black |
| `result` | uint8 | 0=incomplete, 1=white_won, 2=black_won |
| `source` | uint8 | 0=play, 1=mat_import, 2=xg_import, 3=transcribed, 4=bgf_import, 5=sgf_import |
| `timestamp` | uint32 | Unix seconds |
| `crawford` | bool | Match has Crawford rule |
| `crawford_played_before_start` | bool | **Optional.** The Crawford game was played before the first recorded game. Omitted when false. Only meaningful beside a starting score that puts one side 1-away, where "1-away" otherwise reads as "the next game is the Crawford game" and would wrongly kill its cube |
| `jacoby` | bool | Match has Jacoby rule |
| `replay_complete` | bool | **Output only** (set by `to_json`, ignored by `from_json`). `false` when the move sequence could not be fully replayed (an illegal/corrupt ply); plies after the failure carry no `ogid_before`/`ogid_after`. Consumers should treat such a match as unanalysable. |
| `replay_failed_game` | uint | **Optional, output only.** 0-based index of the first game that failed to replay; present only when `replay_complete` is `false`. |
| `analysis_info` | AnalysisInfo | **Optional.** Metadata for the primary analysis (omitted if no analysis) |
| `analyses_info` | AnalysisInfo[] | **Optional.** Metadata for **every** analysis; present only when there is more than one (see [Multiple analyses](#multiple-analyses)) |
| `clock_info` | ClockInfo | **Optional.** Clock settings (omitted if no clock data) |
| `video_info` | VideoInfo | **Optional.** The recording this transcription was taken from (omitted if none). The per-ply marks ride inline on the plies, see [Video marks](#video-marks) |
| `games` | Game[] | **Required.** Array of games in play order |

### Multiple analyses

A match may be analyzed by several models (e.g. an ensemble plus a second engine's reference). Each analysis is one element of `analyses_info`; the index into that array is the **analysis_index**.

- **Single analysis (the common case):** the JSON keeps the legacy shape - `analysis_info` (one object) plus an inline `analysis` object on each analyzed ply. No `analyses_info`.
- **Multiple analyses:** `analyses_info` lists all of them. `analysis_info` still mirrors the **primary** (`analyses_info[0]`), and each ply still carries the primary's `analysis` object, so naive single-analysis consumers keep working. In addition, every analyzed ply carries an `analyses` array - one entry per analysis with an eval at that ply, each tagged with its `analysis_index`.

On parse, the presence of `analyses_info` selects multi mode (the per-ply `analyses` arrays are read and `analysis` is ignored); otherwise the single `analysis` object is read.

---

## AnalysisInfo

Metadata about the analysis run. Individual evaluation results are inline on each ply.

```json
{
  "ply": 2,
  "model_id": "ensemble_v4.ogxf",
  "currency": "cubeful",
  "cube_efficiency": 0.68,
  "timestamp": 1710500100,
  "duration_ms": 5000,
  "signature": {
    "algorithm": "ed25519",
    "key_id": "hedgehog-prod-2026",
    "public_key": "<base64>",
    "signature": "<base64>"
  }
}
```

| Field | Type | Description |
|-------|------|-------------|
| `ply` | uint8 | Base analysis depth |
| `model_id` | string | Model file used (max 255 bytes) |
| `currency` | string | **Optional.** What the stored checker equities are quoted in: `"cubeless"` or `"cubeful"`. **Omitted means cubeless**, which is what every analysis written before the field existed was |
| `cube_efficiency` | float | **Optional.** The Janowski `x` this analysis priced with. Omitted (or 0) means it did not price with a single constant, not that `x` was zero |
| `timestamp` | uint32 | Unix seconds when analysis ran |
| `duration_ms` | uint32 | Wall-clock analysis time |
| `signature` | Signature | **Optional.** Cryptographic proof of authorship (omitted if unsigned) |

**The two provenance fields are the JSON face of the OGXM v1.6 ANAL stamp**, and
both are omitted at their defaults so an analysis produced before the stamp
existed serializes byte-identically. `currency` matters because a currency change
is otherwise undetectable after the fact: two analyses of one match, one priced
cubelessly and one cubefully, are indistinguishable without it, and a consumer
that diffs them renders the difference as a depth effect. `cube_efficiency`
matters because the cubeful checker column is derived on read from the stored
5-tuple rather than stored per alternative, and `x` is the one input to that
derivation which nothing else in the file recovers.

The name set is closed. A parser that meets a `currency` it does not recognise
must **not** fall back to cubeless: the C++ reader keeps it as
`ANAL_CURRENCY_UNKNOWN` and writes it back out as `"unknown"`, so a
binary -> JSON -> binary trip through an older build cannot fabricate a cubeless
claim.

### Signature

Lets an analyser prove it generated this analysis. The producer signs the canonical payload with a private key; a verifier checks it against the public key. The payload is computed by the C++ engine (`ogxm::signing_payload` / the `ogxm_signing_payload` WASM export) and binds the match's moves and the analysis content - see the [format spec SIGN section](OGXM_V1_FORMAT_SPEC.md). The signing/verifying itself lives in the layer that holds the keys (the API signs; the frontend can verify).

```json
{
  "algorithm": "ed25519",
  "key_id": "hedgehog-prod-2026",
  "public_key": "<base64 of 32 raw bytes>",
  "signature": "<base64 of 64 raw bytes>"
}
```

| Field | Type | Description |
|-------|------|-------------|
| `algorithm` | string\|int | `"ed25519"`, or a numeric id for a future algorithm |
| `key_id` | string | **Optional.** Signer identity or key fingerprint |
| `public_key` | string | **Optional.** Base64 raw public key (omitted if the verifier resolves the key out-of-band) |
| `signature` | string | Base64 raw signature bytes |

---

## ClockInfo

Clock settings for the match. Per-ply timestamps are inline on each ply as `timestamp_ms`.

```json
{
  "reserve_ms": 300000,
  "delay_ms": 0,
  "increment_ms": 15000,
  "start_timestamp": 1710500000
}
```

| Field | Type | Description |
|-------|------|-------------|
| `reserve_ms` | uint32 | Initial reserve time per player (ms) |
| `delay_ms` | uint32 | Delay time per move (ms) |
| `increment_ms` | uint32 | Increment per decision (ms) |
| `start_timestamp` | uint32 | Match start (unix seconds) |

---

## VideoInfo

The recording a transcription was taken from. Like `clock_info`, this carries the
source settings only: the per-ply marks are inline on the plies they address.

```json
{
  "url": "https://www.youtube.com/live/abcdefghijk",
  "kind": "youtube",
  "is_live": true,
  "offset_ms": -4200
}
```

| Field | Type | Description |
|-------|------|-------------|
| `url` | string | Source URL (max 512 bytes), or a bare **filename** when `kind` is `file` |
| `kind` | string | `youtube`, `twitch`, `file`, or `unknown` (an unrecognised name reads back as `unknown`) |
| `is_live` | bool | The source was a live stream when it was transcribed |
| `offset_ms` | int32 | Shift from the timeline the marks were taken on to the one being played back |

### Video marks

A ply entered while a video was attached carries `video_ms`, the player clock at
that moment. That is what turns the move list into a seek index: clicking a move
seeks the recording, and a playing video can drive the move list in step.

- **Sparse.** Only plies entered with a video attached carry the keys; every
  other ply has none of them.
- `offset_ms` is **not** folded into `video_ms`. Marks stay on the timeline they
  were recorded on, and the offset maps them onto whatever is being played now,
  so re-syncing never has to rewrite them.
- `wall_ms` and `behind_live_ms` exist because live-stream time is not durable: a
  trimmed archive or an encoder reset shifts `video_ms`, and the wall clock is
  what survives it. `behind_live_ms` is a drift diagnostic, stored to whole
  seconds.
- Deliberately **not** the clock's `timestamp_ms`: consumers derive per-move
  think time from that field, so a video position there would render as a
  nonsense think time.

The URL is untrusted input on any shared or imported match. The format layer
guarantees only that it is plain printable text and, for anything but a `file`
source, an `https` scheme; a non-storable URL is dropped on read while the marks
are kept. **Which hosts** may be loaded is the client's list, not the format's
(in this repo `app/frontend/static/js/video-url.js`), and it re-derives the kind
from the host rather than believing the stored `kind`.

---

## Game

```json
{
  "game_index": 0,
  "winner": 0,
  "points_won": 2,
  "is_crawford": false,
  "plies": [...]
}
```

| Field | Type | Description |
|-------|------|-------------|
| `game_index` | uint8 | 0-based game number |
| `winner` | uint8 | 0=white, 1=black, 255=incomplete |
| `points_won` | uint8 | Base points x cube value, capped at what the winner needed to reach `match_length` (money play uncapped) |
| `is_crawford` | bool | This game is the Crawford game |
| `plies` | Ply[] | Sequence of actions in this game |

---

## Ply

Each ply is one action: a checker move, cube action, or game-ending event. Analysis and clock timestamps are inline.

### Checker move ply (action_id 0-20)

```json
{
  "color": 1,
  "action_id": 14,
  "d1": 3,
  "d2": 6,
  "moves": [
    {"from": 13, "pips": 3},
    {"from": 8, "pips": 6}
  ],
  "ogid_before": "...",
  "ogid_after": "...",
  "timestamp_ms": 5230,
  "analysis": {
    "eval": {"win": 0.52, ...},
    "best_equity": 0.15,
    "played_equity": 0.12,
    "equity_loss": 0.03,
    "classification": "inaccuracy",
    "alternatives": [...],
    "missed_double": {...}
  }
}
```

### Cube/game action ply (action_id 21-30)

```json
{
  "color": 1,
  "action_id": 21,
  "ogid_before": "...",
  "ogid_after": "...",
  "timestamp_ms": 8710,
  "analysis": {
    "correct_action": "double",
    "played_action": "double",
    "no_double_equity": 0.30,
    "double_take_equity": 0.55,
    "double_pass_equity": 1.00,
    "eval": {"win": 0.62, ...},
    "equity_loss": 0.0,
    "classification": null
  }
}
```

| Field | Type | Description |
|-------|------|-------------|
| `color` | uint8 | 0=black, 1=white |
| `action_id` | uint8 | See Action ID Table below |
| `d1` | uint8 | Die 1 (action_id 0-20; also optional on action_id 31 for an illegal play - see below) |
| `d2` | uint8 | Die 2 (action_id 0-20; also optional on action_id 31 for an illegal play - see below) |
| `moves` | Move[] | Checker steps (only for action_id 0-20, may be empty for forced pass) |
| `set_position` | int[26] | Board override (only for action_id 31); signed, +white/-black, index 0=white bar … 25=black bar |
| `ogid_before` | string | OGID before this ply (reconstructed, output only) |
| `ogid_after` | string | OGID after this ply (reconstructed, output only) |
| `timestamp_ms` | uint32 | **Optional.** Milliseconds from match start (from clock data) |
| `video_ms` | uint32 | **Optional.** Position in the attached recording when this ply was entered, before `video_info.offset_ms`. See [Video marks](#video-marks) |
| `wall_ms` | uint64 | **Optional.** Unix ms when this ply was entered |
| `behind_live_ms` | uint32 | **Optional.** How far behind the live edge the stream was, when it was live |
| `video_hand_anchored` | bool | **Optional.** The mark was placed by hand rather than sampled as the ply was entered |
| `analysis` | Analysis | **Optional.** Inline analysis for this ply (the primary analysis) |
| `analyses` | Analysis[] | **Optional.** Present only in multi-analysis mode: one entry per analysis with an eval here, each carrying an extra `analysis_index` (uint) into `analyses_info` |

### Move

| Field | Type | Description |
|-------|------|-------------|
| `from` | uint8 | Start point (0-25 absolute: 0=white bar, 25=black bar) |
| `pips` | uint8 | Pips moved (1-6) |

### Action ID Table

| ID | Meaning | ID | Meaning |
|----|---------|----|---------|
| 0 | Dice 11 | 15 | Dice 44 |
| 1 | Dice 12 | 16 | Dice 45 |
| 2 | Dice 13 | 17 | Dice 46 |
| 3 | Dice 14 | 18 | Dice 55 |
| 4 | Dice 15 | 19 | Dice 56 |
| 5 | Dice 16 | 20 | Dice 66 |
| 6 | Dice 22 | 21 | Double |
| 7 | Dice 23 | 22 | Take |
| 8 | Dice 24 | 23 | Drop |
| 9 | Dice 25 | 24 | Game over |
| 10 | Dice 26 | 25 | Match over |
| 11 | Dice 33 | 26 | Final |
| 12 | Dice 34 | 27 | Resign game |
| 13 | Dice 35 | 28 | Resign match |
| 14 | Dice 36 | 29 | Force-forfeit |
|    |         | 30 | NULL (no dice) |
|    |         | 31 | Set position |

### Set-position ply (action_id 31)

Mid-game position correction (illegal-play recovery). Carries a `set_position`
array of 26 signed ints (`+white` / `-black`, index 0=white bar … 25=black bar);
on replay it overrides the reconstructed board in place. `color` is the side on
roll in the corrected position.

```json
{
  "color": 0,
  "action_id": 31,
  "set_position": [0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -2, 0, 0, 0, 0, 0, 0],
  "ogid_before": "...",
  "ogid_after": "..."
}
```

Validation on parse: the array must have exactly 26 entries, each in `[-15, 15]`,
with no more than 15 checkers per side; otherwise the match is rejected as corrupt.

#### Illegal play (optional `d1`/`d2`)

When a set-position ply stands in for an OTB *illegal play* (the player on roll
made a move the engine would never generate), it additionally carries the rolled
dice `d1`/`d2`, and `color` is the side on roll **after** the play (i.e. the
opponent of the mover). The mover's actual checker movement is reconstructed from
the board change (`ogid_before` → `set_position`) for display and `.mat` export
(rendered as a real `dd: from/to` line, with an "illegal" marker in the UI move
list). It still replays as a plain board override - the engine sets the board
from `set_position` and emits no decision - so older readers that ignore `d1`/`d2`
treat it as an ordinary position correction. A set-position ply *without* dice is
a non-play board edit and shows as "Position set".

```json
{
  "color": 0,
  "action_id": 31,
  "d1": 5,
  "d2": 2,
  "set_position": [ ... ],
  "ogid_before": "...",
  "ogid_after": "..."
}
```

---

## Eval Object

Used throughout for 5-output NN probabilities. All values are floats in [0.0, 1.0].

```json
{
  "win": 0.52,
  "gammon_win": 0.12,
  "bg_win": 0.01,
  "gammon_loss": 0.10,
  "bg_loss": 0.005,
  "equity": 0.445
}
```

| Field | Type | Description |
|-------|------|-------------|
| `win` | float | P(win) |
| `gammon_win` | float | P(gammon win) |
| `bg_win` | float | P(backgammon win) |
| `gammon_loss` | float | P(gammon loss) |
| `bg_loss` | float | P(backgammon loss) |
| `equity` | float | Derived: `win + gammon_win + bg_win - gammon_loss - bg_loss` |

**Note:** `equity` is computed on output. On input, it is ignored (recomputed from the 5 probabilities). The 5 probabilities are for the **best move's resulting position**.

---

## Checker Analysis (inline on checker plies)

The `analysis` object on a checker move ply (action_id 0-20). The analysis type is inferred from the ply's `action_id` — no explicit type field needed.

```json
{
  "eval": { ... },
  "best_equity": 0.15,
  "played_equity": 0.12,
  "equity_loss": 0.03,
  "classification": "inaccuracy",
  "ply": 3,
  "alternatives": [...],
  "missed_double": {...},
  "cube_decision": {...}
}
```

| Field | Type | Description |
|-------|------|-------------|
| `eval` | Eval | NN evaluation of the best move's position |
| `best_equity` | float | Equity of the best move |
| `played_equity` | float | Equity of the move actually played (derived: `best_equity - equity_loss`) |
| `equity_loss` | float | `best_equity - played_equity` (>= 0, clamped to [0, 1]) |
| `classification` | string\|null | `"inaccuracy"`, `"error"`, `"blunder"`, or `null` (derived from `equity_loss`) |
| `ply` | uint8 | **Optional.** Per-decision analysis depth, emitted only when this decision was analyzed deeper than the block's base ply (multi-level analysis). Absent = use the analysis block's `ply`. |
| `alternatives` | Alt[] | Top-N alternative moves, sorted by equity descending (but see `shortlisted`) |
| `shortlisted` | bool | **Optional.** Present and `true` only on a `+`/`++` decision whose rollouts were bounded by a per-decision time budget, which is what makes the per-alternative `rolled_out` flag meaningful. Absent means the flag says nothing: either no rollouts ran, or the analysis predates budgets. Binary: `EvalEntry.flags` bit 1. |
| `rollouts_done` | int | **Optional.** With `shortlisted`: how many alternatives were rolled out, counted over the engine's full move list before the top-N cap. |
| `rollout_candidates` | int | **Optional.** With `shortlisted`: how many legal moves the decision had. |
| `deep_shortlisted` | bool | **Optional.** Present and `true` only on a decision a `--top-deep` shortlist ran on, which is what makes the per-alternative `ply` field below worth reading as a boundary. Unlike `shortlisted` it is a convenience: the per-alternative `ply` already says "not recorded" with a `0`. Not stored in the binary. |
| `deep_searched` | int | **Optional.** With `deep_shortlisted`: how many alternatives were searched at the full depth, counted over the engine's full move list before the top-N cap. Not stored in the binary. |
| `deep_candidates` | int | **Optional.** With `deep_shortlisted`: how many legal moves the decision had. Not stored in the binary. |
| `missed_double` | MissedDouble | **Optional.** Present when the player should have doubled before rolling (binary CUBE type=2) |
| `cube_decision` | CubeDecision | **Optional.** The double/take/pass decision the player faced before rolling. Present on every cube-live checker ply, *including* one carrying a `missed_double` — that is the same decision plus the error. |

### Classification thresholds

| Classification | Equity loss threshold |
|---|---|
| `null` | < 0.020 |
| `"inaccuracy"` | >= 0.020 |
| `"error"` | >= 0.040 |
| `"blunder"` | >= 0.080 |

---

## Alt (Alternative Move)

```json
{
  "move": [{ "from": 12, "pips": 3 }, { "from": 15, "pips": 1 }],
  "notation": "13/10 10/9",
  "equity": 0.15,
  "eval": { ... },
  "is_played": false,
  "diff": 0.0
}
```

| Field | Type | Description |
|-------|------|-------------|
| `move` | Step[] | The checker move, structured (source of truth). Each step is `{ "from": absolute point 0-25, "pips": 1-6 }`, same convention as a played ply's `moves`. This is what is stored in the binary. |
| `notation` | string | **Derived** display view of `move` (e.g. `"13/7 8/5"`, `"bar/20"`, `"(no move)"`). `to_json` renders it hit-less from `move` + player color; not stored in the binary. Consumers may re-render (with hit markers / `(2)` grouping) from `move` themselves. |
| `equity` | float | Equity of this move (authoritative; may be cubeful). |
| `eval` | Eval | NN evaluation after this move |
| `is_played` | bool | `true` if this is the move that was actually played |
| `rolled_out` | bool | **Optional.** Whether `equity` came from a rollout. Emitted only when the decision carries `shortlisted`. Binary: `AltEntry.flags` bit 1. |
| `ply` | uint8 | **Optional.** The ply this alternative was SEARCHED at, 1-15. Emitted only where a producer recorded one, which today is a `--top-deep` decision; absent means unrecorded, never "the decision's own ply". A value outside 1-15 is DROPPED on input rather than narrowed, the file still loading: "not recorded" is true of a depth nothing can store, where a narrowed one would claim a search that never ran. Binary: `AltEntry.flags` bits 2-5 (0 = absent). |
| `diff` | float | `this_equity - best_equity` (<= 0, output only) |

`from_json` reads `move`; `notation` is ignored on input (it is a derived view). The played move is always present in the alternatives list with `is_played: true`. Alternatives are sorted by equity descending (best first).

**Except on a shortlisted decision, where the sort has two groups.** A `+`/`++`
preset given a time budget rolls out the played move and then works down a cheap
ranking until the budget is gone, so the tail of the list carries search equities
rather than rollout equities. Those are not the same number, and ranking one
against the other is worse than not rolling out at all, so every `rolled_out`
alternative sorts ahead of every other one and each group is ordered within
itself. The equity column therefore stops descending at the boundary. A consumer
that shows the list should show the boundary too. `best_equity` and
`equity_loss` are always computed inside the rolled-out group, which is why the
played move is rolled out first and why at least two always are. See
`src/eval/ply_preset.h`.

**And on a deep-shortlisted decision, where the two groups are DEPTHS.**
`--top-deep keep` ranks every legal play at the ranking depth, searches the front
of that ranking at the requested depth and leaves the tail at the ranking one,
with the same two-group sort and for the same reason: a deep equity and a shallow
estimate are not the same number. So here too the equity column stops descending
at the boundary, and a shallow row below it can read numerically higher than the
best move above it. The per-alternative `ply` is what says where the boundary is,
and a consumer that shows the list should show it.

---

## MissedDouble (sub-object on checker analysis)

Present when the player should have doubled before rolling. Attached to the checker ply because that's the decision point where the player chose not to double. In the binary format, these are stored as CUBE entries with type=2.

```json
{
  "no_double_equity": 0.30,
  "double_take_equity": 0.55,
  "double_pass_equity": 1.00,
  "equity_loss": 0.08,
  "classification": "blunder",
  "correct_action": "double"
}
```

| Field | Type | Description |
|-------|------|-------------|
| `no_double_equity` | float | Equity if player doesn't double |
| `double_take_equity` | float | Equity if player doubles and opponent takes |
| `double_pass_equity` | float | Equity if player doubles and opponent passes |
| `equity_loss` | float | Equity lost by not doubling (>= 0) |
| `classification` | string\|null | Same as checker classification |
| `correct_action` | string | `"double"` (always, since it's a missed double) |
| `*_norm_eq` | float | **Output only, match play only.** See [Normalized equity](#normalized-equity-derived-output-only) |

**Accepted input spellings.** `analyze_match` names the response it expects and writes `"double_take"` or `"double_pass"`. Readers must map both to the same stored action as `"double"`: the binary enum has four values and no room for the suffix, and needs none, since the take/pass side is re-derived from the three equities wherever it is shown. Canonical *output* is the unsuffixed `"double"`, so a round trip normalises the spelling. Anything unrecognised falls back to `"no_double"` — a decision nobody can read must not become a cube the player is told they missed.

---

## CubeDecision (sub-object on checker analysis)

The live double/take/pass decision for the position a checker ply was played from, so the view can stack the cube decision above the moves even when doubling was *not* the play. It carries **no** `equity_loss`/`classification`: the decision is not itself an error, and any error made against it is scored on `missed_double` (cube) or the checker move.

It is present on every cube-live checker ply, a `missed_double` ply included: the two describe the same decision, and a consumer that renders the cube panel reads only `cube_decision`. Storage is where they differ. The binary carries **one** cube entry per checker ply, so a missed double is written as type=2 and the reader rebuilds this block from it (`action` and `should_double` from its `correct_action` and equities); only a ply with no cube error is stored as type=4 (`live_checker`).

That derivation is only as good as the `correct_action` mapping above, and it is load-bearing on the missed-double path: a spelling the reader does not know becomes `no_double`, and the panel then reports "No double" beside the record saying the player missed one. Any writer emitting a new spelling has to teach the reader it in the same change.

`eval` is optional here, and absent when no evaluation was stored — including every missed double written before the writer carried one, whose prob vector is all zeroes. Consumers fall back to the ply's checker `eval`; they must not read a zeroed vector as a real evaluation.

```json
{
  "should_double": false,
  "no_double_equity": 0.30,
  "double_take_equity": 0.55,
  "double_pass_equity": 1.00,
  "action": "no_double",
  "eval": {"win": 0.62, ...}
}
```

| Field | Type | Description |
|-------|------|-------------|
| `should_double` | bool | Whether doubling is the correct cube action here |
| `no_double_equity` | float | Equity if the player doesn't double |
| `double_take_equity` | float | Equity if the player doubles and opponent takes |
| `double_pass_equity` | float | Equity if the player doubles and opponent passes |
| `action` | string | Derived label: `"no_double"`, `"double/take"`, or `"double/pass"`. Take when `double_take_equity < double_pass_equity`, **strictly**: an exact tie is a pass, matching the engine's own rule (`cube_opponent_takes`). The tie is reachable here even though it is measure-zero in the engine, because these equities are quantised to 1e-4 on the way into the binary, so any pair within 5e-5 arrives as one value. |
| `eval` | Eval | NN evaluation of the position |
| `*_norm_eq` | float | **Output only, match play only.** See [Normalized equity](#normalized-equity-derived-output-only) |

---

## Normalized equity (derived, output only)

In **match play** the three cube equities are raw MWC, because that is the unit
the analyser decides in. Every cube panel also offers them as normalized equity -
giving up the cube is -1, cashing it is +1 - so `to_json` emits that view
alongside the raw values, on all three cube payloads:

| Field | Type | Description |
|-------|------|-------------|
| `no_double_norm_eq` | float | `no_double_equity` on the normalized scale |
| `double_take_norm_eq` | float | `double_take_equity` on the normalized scale |
| `double_pass_norm_eq` | float | `double_pass_equity` on the normalized scale, so ~ +1.000 by construction |

They are **derived on read, not stored**: `OgxmCubeEval` has no field for them,
and needs none. The map is affine and both anchors are the pre-decision stake at
this score, which the replayed OGID already carries:

```
mwc_lose = met_after_points_ex(my_away, opp_away, -cube_value, post_crawford)
mwc_win  = met_after_points_ex(my_away, opp_away, +cube_value, post_crawford)
norm_eq  = (mwc - mwc_lose) / (mwc_win - mwc_lose) * 2 - 1
```

`my_away` is the **doubler's** - on a take or a drop that is the opponent of the
ply's `color`, since the three equities are the doubler's throughout. `cube_value`
is the pre-double stake, which is what the OGID at a double or its answer shows
(the replay turns the cube on the take).

All three values go through the same increasing map, the pass included, so a
consumer that ranks take against pass reaches the same verdict in either unit.
Omitted entirely in money play, where the stored values are already equity, and
on any ply whose position could not be replayed.

`from_json` ignores these fields: they are re-derived on the next read.

---

## Cube Analysis (inline on cube plies)

The `analysis` object on a cube action ply (action_id 21-23). The analysis type is inferred from the ply's `action_id`.

### Double decision (action_id 21)

```json
{
  "correct_action": "double",
  "played_action": "double",
  "no_double_equity": 0.30,
  "double_take_equity": 0.55,
  "double_pass_equity": 1.00,
  "eval": {"win": 0.62, ...},
  "equity_loss": 0.0,
  "classification": null
}
```

### Take/pass decision (action_id 22-23)

```json
{
  "correct_action": "take",
  "played_action": "take",
  "no_double_equity": -0.30,
  "double_take_equity": -0.55,
  "double_pass_equity": -1.00,
  "eval": {"win": 0.38, ...},
  "equity_loss": 0.0,
  "classification": null
}
```

| Field | Type | Description |
|-------|------|-------------|
| `correct_action` | string | `"no_double"`, `"double"`, `"take"`, `"pass"` |
| `played_action` | string | Same values as `correct_action` |
| `no_double_equity` | float | Equity if player doesn't double |
| `double_take_equity` | float | Equity if player doubles and opponent takes |
| `double_pass_equity` | float | Equity if player doubles and opponent passes |
| `eval` | Eval | NN evaluation of the position |
| `equity_loss` | float | Equity lost by the decision (>= 0) |
| `classification` | string\|null | Same as checker classification |
| `*_norm_eq` | float | **Output only, match play only.** See [Normalized equity](#normalized-equity-derived-output-only) |

---

## Resign Analysis (inline on resign plies)

The `analysis` object on a resign ply (action_id 27 resign game / 28 resign
match). Stored in the binary as a CUBE entry with `type=3` (resign). Used by the
importers to carry the source program's resignation errors; other producers may omit it.

```json
{
  "played_action": "resign",
  "equity_loss": 0.0,
  "resign_error": 0.0,
  "take_resign_error": 0.0,
  "classification": null,
  "eval": { ... }
}
```

| Field | Type | Description |
|-------|------|-------------|
| `played_action` | string | Always `"resign"` |
| `equity_loss` | float | Magnitude of the resignation error (>= 0, drives classification) |
| `resign_error` | float | Raw signed error made by resigning (clamped to +/-3) |
| `take_resign_error` | float | Raw signed error accepting the resignation (clamped to +/-3) |
| `classification` | string\|null | Recomputed from `equity_loss` |
| `eval` | Eval | **Optional.** Final-position eval (omitted when unavailable) |

---

## Limits

| Limit | Value |
|-------|-------|
| Max games | 100 |
| Max plies per game | 1500 |
| Max alternatives per decision | 50 |
| Max player name | 255 bytes |
| Max video URL | 512 bytes |
| Max video marks | 150000 (games × plies per game) |

These limits are enforced by both `from_json()` and the binary loader.

---

## Example: Minimal Match (no analysis)

```json
{
  "match_length": 0,
  "player_white": "Player",
  "player_black": "Engine",
  "white_score": 0,
  "black_score": 0,
  "result": 0,
  "source": 0,
  "timestamp": 0,
  "crawford": false,
  "jacoby": false,
  "games": [
    {
      "game_index": 0,
      "winner": 255,
      "points_won": 0,
      "is_crawford": false,
      "plies": [
        {
          "color": 1,
          "action_id": 14,
          "d1": 3,
          "d2": 6,
          "moves": [
            {"from": 8, "pips": 3},
            {"from": 6, "pips": 6}
          ],
          "ogid_before": "...",
          "ogid_after": "..."
        }
      ]
    }
  ]
}
```

## Example: Match with Analysis

```json
{
  "match_length": 7,
  "player_white": "Alice",
  "player_black": "Bob",
  "white_score": 7,
  "black_score": 3,
  "result": 1,
  "source": 1,
  "timestamp": 1710500000,
  "crawford": false,
  "jacoby": false,
  "analysis_info": {
    "ply": 2,
    "model_id": "ensemble_v4.ogxf",
    "timestamp": 1710500100,
    "duration_ms": 5000
  },
  "games": [
    {
      "game_index": 0,
      "winner": 0,
      "points_won": 2,
      "is_crawford": false,
      "plies": [
        {
          "color": 1,
          "action_id": 2,
          "d1": 1,
          "d2": 3,
          "moves": [
            {"from": 8, "pips": 3},
            {"from": 6, "pips": 1}
          ],
          "ogid_before": "11jjjjjhhhccccc:ooddddd88866666:N0N::W:IW:0:0:7:0",
          "ogid_after": "11jjjjjhhe5cccc:ooddddd88866666:N0N::W:IW:0:0:7:0",
          "analysis": {
            "eval": {
              "win": 0.52, "gammon_win": 0.12, "bg_win": 0.01,
              "gammon_loss": 0.10, "bg_loss": 0.005, "equity": 0.445
            },
            "best_equity": 0.15,
            "played_equity": 0.12,
            "equity_loss": 0.03,
            "classification": "inaccuracy",
            "alternatives": [
              {
                "move": [{"from": 13, "pips": 3}, {"from": 6, "pips": 1}],
                "notation": "13/10 6/5",
                "equity": 0.15,
                "eval": {"win": 0.53, "gammon_win": 0.12, "bg_win": 0.01, "gammon_loss": 0.10, "bg_loss": 0.005, "equity": 0.455},
                "is_played": false,
                "diff": 0.0
              },
              {
                "move": [{"from": 8, "pips": 3}, {"from": 6, "pips": 1}],
                "notation": "8/5 6/5",
                "equity": 0.12,
                "eval": {"win": 0.52, "gammon_win": 0.11, "bg_win": 0.01, "gammon_loss": 0.10, "bg_loss": 0.005, "equity": 0.435},
                "is_played": true,
                "diff": -0.03
              }
            ]
          }
        },
        {
          "color": 1,
          "action_id": 21,
          "ogid_before": "...",
          "ogid_after": "...",
          "analysis": {
            "correct_action": "double",
            "played_action": "double",
            "no_double_equity": 0.30,
            "double_take_equity": 0.55,
            "double_pass_equity": 1.00,
            "eval": {"win": 0.62, "gammon_win": 0.15, "bg_win": 0.01, "gammon_loss": 0.08, "bg_loss": 0.003, "equity": 0.597},
            "equity_loss": 0.0,
            "classification": null
          }
        },
        {
          "color": 0,
          "action_id": 22,
          "ogid_before": "...",
          "ogid_after": "...",
          "analysis": {
            "correct_action": "take",
            "played_action": "take",
            "no_double_equity": -0.30,
            "double_take_equity": -0.55,
            "double_pass_equity": -1.00,
            "eval": {"win": 0.38, "gammon_win": 0.08, "bg_win": 0.003, "gammon_loss": 0.15, "bg_loss": 0.01, "equity": -0.397},
            "equity_loss": 0.0,
            "classification": null
          }
        }
      ]
    }
  ]
}
```

## Example: Ply with Missed Double

```json
{
  "color": 1,
  "action_id": 14,
  "d1": 3,
  "d2": 6,
  "moves": [{"from": 13, "pips": 3}, {"from": 8, "pips": 6}],
  "ogid_before": "...",
  "ogid_after": "...",
  "analysis": {
    "eval": {"win": 0.65, "gammon_win": 0.10, "bg_win": 0.01, "gammon_loss": 0.05, "bg_loss": 0.002, "equity": 0.708},
    "best_equity": 0.20,
    "played_equity": 0.20,
    "equity_loss": 0.0,
    "classification": null,
    "alternatives": [...],
    "missed_double": {
      "no_double_equity": 0.30,
      "double_take_equity": 0.55,
      "double_pass_equity": 1.00,
      "equity_loss": 0.08,
      "classification": "blunder",
      "correct_action": "double"
    }
  }
}
```

## Example: Match with Clock

```json
{
  "match_length": 7,
  "player_white": "Alice",
  "player_black": "Bob",
  "white_score": 0,
  "black_score": 0,
  "result": 0,
  "source": 0,
  "timestamp": 1710500000,
  "crawford": false,
  "jacoby": false,
  "clock_info": {
    "reserve_ms": 300000,
    "delay_ms": 0,
    "increment_ms": 15000,
    "start_timestamp": 1710500000
  },
  "games": [
    {
      "game_index": 0,
      "winner": 255,
      "points_won": 0,
      "is_crawford": false,
      "plies": [
        {
          "color": 1,
          "action_id": 14,
          "d1": 3,
          "d2": 6,
          "moves": [{"from": 13, "pips": 3}, {"from": 8, "pips": 6}],
          "ogid_before": "...",
          "ogid_after": "...",
          "timestamp_ms": 0
        },
        {
          "color": 0,
          "action_id": 18,
          "d1": 5,
          "d2": 5,
          "moves": [{"from": 13, "pips": 5}, {"from": 13, "pips": 5}, {"from": 24, "pips": 5}, {"from": 24, "pips": 5}],
          "ogid_before": "...",
          "ogid_after": "...",
          "timestamp_ms": 5230
        }
      ]
    }
  ]
}
```
