# OGXM v2 JSON projection

**Status:** Normative, the projection of OGXM 2.3. Implemented in
`src/match/ogxm2_json.cpp`; every JSON consumer reads it, whatever version the
bytes behind it are. It extends the v1 projection
([`OGXM_V1_JSON_SPEC.md`](OGXM_V1_JSON_SPEC.md)), which is frozen.

**Licence:** this specification is licensed under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Anyone may implement
it, in software under any licence, commercial or not, without royalty or
permission: attribution is owed by a copy or adaptation of this document, never
by an implementation of the format.

This is the JSON document the reference implementation's JS and Python layers
work with: what `to_json` emits and `from_json` accepts, key by key. The binary
format is [`OGXM_FORMAT_SPEC.md`](OGXM_FORMAT_SPEC.md); its Appendix A states the rules
J0 to J10 this document applies, and binary to JSON to binary reproduces the
input bytes exactly (spec 13.4).

**It extends the v1 projection.** Every key a v1 consumer reads keeps its name,
its place and its encoding (J0), and v2's new fields add keys beside them. A v1
consumer reads a v2 document unchanged except for the list in section 10, and
the parser reads a v1 document as the v2 document it converts to (J1).

**The key tables are generated** from `src/match/ogxm_schema.def`, between the
`ogxm-schema` markers, by `make ogxm_schema`. `make test_ogxm_spec_fresh` fails
when one is stale. Edit the schema, never a table.

---

## 1. How the rules apply

J0 to J10 are spec Appendix A. The points below are where applying them to a
particular record needs a decision, and this document is where it is made.

- **J0, inherited keys.** A key is inherited when
  `documentation/OGXM_JSON_SPEC.md` names it. An inherited key keeps v1's
  spelling of its value, which is an integer for `result`, `source`, `winner`,
  `color` and `action_id`, and a name for `currency`, `correct_action`, the
  video `kind` and the signature `algorithm`. It keeps v1's presence too where
  v1 wrote a value for "nothing": `result` 0, `winner` 255, and an explicit
  `false` for `crawford`, `jacoby`, `is_lastgame` and `is_played`. Every other
  absent field is an omitted key (J2), inherited or not.
- **J1, v1 documents.** A document without `ogxm` is a v1 projection. The
  parser reads it by the same key tables, and reads the keys that v1 stored and
  v2 derives (section 7) as the v1 fields they were. That is the v1 ingest path
  (spec 13.8) and the reading of every stored JSON fallback, so no JSON document needs a
  shape of its own to be told apart. Its numbers are read at v2's scales (J4),
  so an equity a browser wrote to six places keeps them. A v1 producer ranked
  a move list on equities printed to four places and stored the floats under
  that order, so outside an MWC block (9.10) an alternative that sits above
  the one ranked before it, in the same level and by at most 1e-4, is read at
  that one's equity: the rank stands and A1 holds. An MWC block was ranked at
  six places and is read as stored.
- **J2, absent is omitted.** A field whose default the spec forbids writing
  (3.2) is never emitted with that value. The parser reads a `0, 0` score start,
  which v1 consumers write, as absent; `initial_cube_value: 1` and
  `auto_doubles: 0` it keeps, and the writer refuses them as it refuses their
  binary encodings.
- **J3, new enums as names.** An enum key v2 adds is the value's name, and an
  unknown value its integer. A bitfield v2 adds is an array of the set bits'
  names in ascending bit order, an unknown bit written as its integer index; a
  present bitfield with no bit set is `[]`, distinct from the absent key.
  `rules` is inherited and projects as booleans (3.1).
- **J4, fixed point.** Every number key, inherited ones included, carries
  exactly its encoding's decimal places. The parser rounds `value * 10^scale`
  to nearest and rejects a result outside the kind's range (spec 3.3).
- **J6, bytes.** A `uint64` (`rollout.seed`) is a decimal string, since it
  exceeds the integers JSON carries exactly.
- **J9, levels.** Every decision and alternative carries its **resolved**
  `level`, omitted only when it resolves to no field. The parser reads an
  omitted `level` as the tier above's, which is the same thing in a document
  `to_json` wrote and is what a v1-era producer's decision means. `no_rollout` never
  appears: the writer emits it when a tier's resolved level has no `rollout`
  and the tier above has one. Because a tier can override a field but never
  clear one, a resolved level missing a field its parent has is rejected, as is
  a resolved `rollout` missing a field of the parent's `rollout` (spec 6.4, L2).
- **J10, derived keys.** Section 7 lists them. In a v2 document the parser
  reads one only as an **edit**, by the rule of section 7. A field the spec
  marks derivable in a case (checker bits 2, 3, 5 and 6) is written under its
  v1 key whether it is stored or derived, and the parser stores it only when it
  is not derivable (R1). Where it is derivable the derivation wins, even over a
  value that disagrees with it: a producer that rounds a difference and its
  two operands separately is one unit out, and that is not an edit.
- **Leniency.** v1-era code still writes into v2 documents, so the parser reads
  what v1's did: a `null` is an absent key, a value of the wrong type is
  ignored, a probability or an equity loss out of range is clamped, and
  `correct_action` also accepts v1's `double_take` and `double_pass` (both
  `double`) and reads an unknown name as `no_double`. It rejects a document
  that is not an object, whose `ogxm.major` exceeds 2, or whose records it
  cannot frame (a board of the wrong length, a step outside 5.1's packing, a
  malformed `_ext`).

---

## 2. The document

One JSON object per file. Its own keys are the `MTCH` record's (section 3.1)
plus:

| Key | Present | Contents |
|---|---|---|
| `ogxm` | always | `{"major": 2, "minor": N}`, the file header's version (J1) |
| `games` | the file has `GAME` sections | array of game objects, in file order (3.2) |
| `analysis_info` | the file has analysis blocks | the first block's info object (4.1) |
| `analyses_info` | the file has more than one analysis block | every block's info object, in file order |
| `clock_info` | a valid `CLCK` | spec A.3 |
| `video_info` | a valid `VIDO` | spec A.3 |
| `annotations` | `ANNO` | array of annotation objects, in file order (5) |
| `match_signatures` | `MSIG` sections | array of match-signature objects, in file order (6) |
| `checksum` | `CSUM` | the algorithm's name (9.15); the digest is verified, not projected |
| `_sections` | unknown ancillary sections | array of `{"index", "type", "bytes"}` (8) |
| `_ext` | unknown `MTCH` fields | spec A.2 |

`match_length` and `variant`, `MTCH`'s mandatory fields, are present exactly
when the file has `MTCH`. So the three file shapes (spec 2.5) are told apart by
key: a Match document has `match_length` and no `analysis_info`, an Analysis
document has `analysis_info` and no `match_length`, and a Combined document has
both.

---

## 3. The match

### 3.1 `MTCH`: the top-level keys

<!-- ogxm-schema:json:Mtch -->

| Key | Field | JSON value |
|---|---|---|
| `match_length` | mandatory `match_length` | integer |
| `variant` | mandatory `variant` | name from 9.1 Variant (J3) |
| `player_white` | bit 0 `white_name` | string |
| `player_black` | bit 1 `black_name` | string |
| `crawford`, `jacoby`, `beavers`, `raccoons`, `auto_doubles`, `rules_unknown` | bit 2 `rules` | booleans: `crawford` and `jacoby` both written when the field is present, `false` included (J0); the other three `true`, omitted when clear; unknown set bits as `rules_unknown`, an array of bit indices |
| `cube_limit` | bit 3 `cube_limit` | integer |
| `white_score_start`, `black_score_start` | bit 4 `score_start` | two integers, both present or both absent |
| `white_score`, `black_score` | bit 5 `score_final` | two integers, both present or both absent |
| `result` | bit 6 `result` | integer, 9.3, always written: 0 when absent (J0), and derived from the score when the score decides it (J10) |
| `source` | bit 7 `source` | integer, 9.4 (J0) |
| `started_at` | bit 8 `started_at` | integer Unix milliseconds (J5) |
| `completed_at` | bit 9 `completed_at` | integer Unix milliseconds (J5) |
| `player_seat` | bit 10 `player_seat` | name from 9.5 Seat (J3) |
| `crawford_played_before_start` | bit 11 `crawford_before_start` | `true`; omitted when absent (J2) |
| `event` | bit 12 `event` | string |
| `event_year` | bit 13 `event_year` | integer |
| `date_precision` | bit 14 `date_precision` | name from 9.27 Date precision (J3) |
| `stage` | bit 15 `stage` | string |
| `round` | bit 16 `round` | integer |
| `table` | bit 17 `table` | string |
| `city` | bit 18 `city` | string |
| `country` | bit 19 `country` | string |
| `event_url` | bit 20 `event_url` | string |
| `site` | bit 21 `site` | string |
| `match_ref` | bit 22 `match_ref` | string |
| `white_profile` | bit 23 `white_profile` | `player` object |
| `black_profile` | bit 24 `black_profile` | `player` object |
| `rated` | bit 25 `rated` | `true`; omitted when absent (J2) |

<!-- /ogxm-schema -->

- **`rules`** is five booleans. `crawford` and `jacoby` are written whenever
  the field is present, as v1 wrote them; `beavers`, `raccoons` and
  `auto_doubles` only when set. The field is absent exactly when neither
  `crawford` nor `jacoby` is in the document.
- **`result`** is always written. Where the final score decides the match
  (spec 4) it is derived, and the parser ignores it; otherwise 0 means absent.
- **`score_final`** projects as the v1 keys `white_score` and `black_score`, and
  `score_start` as `white_score_start` and `black_score_start`.
- **The match context** (spec 4 bits 12-25) is new in 2.1 and takes the
  field names as keys. `white_profile` and `black_profile` sit beside the
  inherited `player_white` and `player_black` and never repeat the name. A 2.0
  parser carries these keys through (J8); only its binary writer cannot encode
  them.

#### `player`: a profile object

<!-- ogxm-schema:json:Player -->

| Key | Field | JSON value |
|---|---|---|
| `user_id` | bit 0 `user_id` | string |
| `rating` | bit 1 `rating` | number, 2 decimal places (J4) |
| `rating_system` | bit 2 `rating_system` | string |
| `country` | bit 3 `country` | string |
| `kind` | bit 4 `kind` | name from 9.28 Player kind (J3) |

<!-- /ogxm-schema -->

### 3.2 `GAME`: a game object

<!-- ogxm-schema:json:Game -->

| Key | Field | JSON value |
|---|---|---|
| `winner` | bit 0 `winner` | integer, 9.6; 255 when absent (J0) |
| `points_won` | bit 1 `points_won` | integer |
| `is_lastgame` | bit 2 `is_last_game` | boolean, `false` when absent (J0) |
| `initial_board` | bit 3 `initial_board` | array of 26 integers (J6) |
| `initial_cube_value` | bit 4 `initial_cube_value` | integer |
| `initial_cube_owner` | bit 5 `initial_cube_owner` | name from 9.5 Seat (J3) |
| `auto_doubles` | bit 6 `auto_doubles` | integer |
| `termination` | bit 7 `termination` | name from 9.7 Termination (J3) |

<!-- /ogxm-schema -->

Plus `plies`, the game's ply objects in file order, `_ext`, and the derived
keys of section 7 (`game_index`, `is_crawford`, `first_to_move`,
`is_default_board`, `replay_failed_at`). A game's index is its position in
`games` (spec 11).

### 3.3 A ply object

The first byte and the steps:

<!-- ogxm-schema:json:Ply -->

| Key | Field | JSON value |
|---|---|---|
| `action_id` | mandatory `action` | integer id, 9.14; an escaped action's real id (J0) |
| `color` | mandatory `seat` | integer in v1's polarity, 1 = White, 0 = Black; omitted on a marker (J0) |
| `moves` | mandatory `steps` | array of `{"from": 0-25, "pips": 1-6}` |

<!-- /ogxm-schema -->

The `extras` block's fields sit on the ply object itself:

<!-- ogxm-schema:json:Extras -->

| Key | Field | JSON value |
|---|---|---|
| `d1`, `d2` | bit 0 `dice` | two integers, each 1-6, in stored order (J0) |
| `resign_value` | bit 1 `resign_value` | name from 9.8 Resign value (J3) |
| `cube_value` | bit 2 `cube_value` | integer |
| `illegal` | bit 3 `illegal` | `true`; omitted when absent (J2) |
| `settle_value` | bit 4 `settle_value` | number, 6 decimal places (J4) |
| `moves` | bit 5 `steps` | array of `{"from": 0-25, "pips": 1-6}` |
| `set_position` | bit 6 `board` | array of 26 integers (J6) |
| (none) | bit 7 `action_ext` | folded into the ply's `action_id` |
| `cube_owner` | bit 8 `cube_owner` | name from 9.5 Seat (J3) |

<!-- /ogxm-schema -->

- **`action_id`** is the real id whatever its size: the writer stores an id of
  63 or more as action 63 with `action_ext`, and anything below directly, so
  the integer has one encoding. `reserved` (35) cannot appear.
- **`d1`, `d2`** are the dice on a roll ply, derived from `action_id` in
  ascending order (section 7), and on a `set_position` ply that recorded an
  illegal play (`extras` bit 0, in stored order). A parser tells the two apart
  by `action_id`.
- **`moves`** is mandatory on a dice action: `[]` is a dance or an unplayed
  roll. On any other action it is `extras` bit 5, present only when non-empty.
  A step is `{"from": Point, "pips": 1-6}`, in stored order (M3).
- **`color`** is omitted on the four markers (24, 25, 26, 30), whose seat bit
  is always 0 (M2), and present on every other ply, including an unassigned
  action. Its polarity is v1's, the opposite of the Seat enum: `1` is White.
- **`_ext`** on a ply is its `extras` block's unknown tail. A ply without
  `extras` has none.
- A ply also carries its `CLCK` and `VIDO` keys (spec A.3), its decisions
  (4.2) and its replay view (7).

---

## 4. Analyses

### 4.1 An analysis block: the info object

`analysis_info` is the first block; `analyses_info` lists every block when there
is more than one, and its index is the block's `analysis_index`.

<!-- ogxm-schema:json:Anal -->

| Key | Field | JSON value |
|---|---|---|
| `analysis_id` | mandatory `analysis_id` | hyphenated UUID (J6) |
| `match_digest` | bit 0 `match_digest` | 64 lowercase hex characters (J6) |
| `producer` | bit 1 `producer` | name from 9.9 Producer (J3) |
| `level` | bit 2 `level` | `level` object, resolved (J9) |
| `complete` | bit 3 `complete` | `true`; omitted when absent (J2) |
| `coverage` | bit 4 `coverage` | array of `ply_ref` integers, strictly ascending |
| `model_id` | bit 5 `model_id` | string |
| `model_name` | bit 6 `model_name` | string |
| `model_digest` | bit 7 `model_digest` | 64 lowercase hex characters (J6) |
| `engine_build` | bit 8 `engine_build` | string |
| `currency` | bit 9 `currency` | name from 9.10 Currency (J3) |
| `cube_efficiency` | bit 10 `cube_efficiency` | number, 4 decimal places (J4) |
| `met_id` | bit 11 `met_id` | string |
| `tables` | bit 12 `tables` | string |
| `dials` | bit 13 `dials` | `dials` object |
| `started_at` | bit 14 `started_at` | integer Unix milliseconds (J5) |
| `completed_at` | bit 15 `completed_at` | integer Unix milliseconds (J5) |
| `duration_ms` | bit 16 `duration_ms` | integer milliseconds (J5) |
| `sources` | bit 17 `sources` | array of hyphenated UUIDs (J6) |
| `met` | bit 18 `met` | `met` object |

<!-- /ogxm-schema -->

Plus `signature`, the block's `SIGN` (4.4), `_ext`, `decisions` in Analysis
shape (4.2), and the derived `ply` and `timestamp` (7). `coverage` is the list
of `ply_ref`s itself; the delta encoding is the binary's (spec 6).

The nested records:

<!-- ogxm-schema:json:Level -->

| Key | Field | JSON value |
|---|---|---|
| `preset` | bit 0 `preset` | string |
| `checker_ply` | bit 1 `checker_ply` | integer |
| `cube_ply` | bit 2 `cube_ply` | integer |
| `rollout` | bit 3 `rollout` | `rollout` object |
| (none) | bit 4 `no_rollout` | not projected |

<!-- /ogxm-schema -->

<!-- ogxm-schema:json:Rollout -->

| Key | Field | JSON value |
|---|---|---|
| `trials` | bit 0 `trials` | integer |
| `truncation_depth` | bit 1 `truncation_depth` | integer |
| `move_ply` | bit 2 `move_ply` | integer |
| `variance_reduction` | bit 3 `variance_reduction` | name from 9.11 Variance reduction (J3) |
| `seed` | bit 4 `seed` | decimal string (exceeds a JSON-safe integer) |
| `budget_ms` | bit 5 `budget_ms` | integer milliseconds (J5) |
| `match_policy` | bit 6 `match_policy` | name from 9.23 Match policy (J3) |

<!-- /ogxm-schema -->

The block's stored match equity table (spec 6.6), as `met`:

<!-- ogxm-schema:json:Met -->

| Key | Field | JSON value |
|---|---|---|
| `pre_crawford` | mandatory `pre_crawford` | array of numbers in [0, 1], 6 decimal places (J4) |
| `post_crawford` | bit 0 `post_crawford` | array of numbers in [0, 1], 6 decimal places (J4) |

<!-- /ogxm-schema -->

<!-- ogxm-schema:json:Dials -->

| Key | Field | JSON value |
|---|---|---|
| `jacoby_resolved` | bit 0 `jacoby_resolved` | `true`; omitted when absent (J2) |
| `jacoby_mode` | bit 1 `jacoby_mode` | name from 9.21 Resolution mode (J3) |
| `cube_limit_resolved` | bit 2 `cube_limit_resolved` | integer |
| `cube_limit_mode` | bit 3 `cube_limit_mode` | name from 9.21 Resolution mode (J3) |
| `exact_bearoff` | bit 4 `exact_bearoff` | `true`; omitted when absent (J2) |
| `race_order` | bit 5 `race_order` | `true`; omitted when absent (J2) |
| `top_deep` | bit 6 `top_deep` | `true`; omitted when absent (J2) |
| `top_deep_threshold` | bit 7 `top_deep_threshold` | number >= 0, 6 decimal places (J4) |
| `rollout_budget_on` | bit 8 `rollout_budget_on` | `true`; omitted when absent (J2) |
| `cube_rule` | bit 9 `cube_rule` | name from 9.22 Cube rule (J3) |
| `top_deep_keep` | bit 10 `top_deep_keep` | integer |
| `top_deep_accept` | bit 11 `top_deep_accept` | integer |

<!-- /ogxm-schema -->

### 4.2 Where a decision sits

`DECS` is flat, one record per `(ply_ref, kind)`. The projection groups it by
ply and block, as v1 did.

- **Combined shape:** a ply's `analysis` holds the first block's decisions at
  that ply. When the file has more than one block, the ply also carries
  `analyses`, one object per block holding a decision there, in block order,
  each with its `analysis_index`.
- **Analysis shape** has no plies, so each info object carries `decisions`: one
  object per `ply_ref` holding a decision, in ascending `ply_ref`, each
  `{"ply_ref": N, "checker": {...}, "cube": {...}, "resign": {...},
  "roll": {...}}` with the kinds it has.

An analysis object in Combined shape lays its decisions out by spec 7's
placement table, which gives each row's place:

<!-- ogxm-schema:json-placement -->

| Ply | `CHECKER` | `CUBE` | `RESIGN` | `ROLL` |
|---|---|---|---|---|
| a dice action | keys on the object | `cube_decision` | | `roll` |
| a dice action that is an unplayed roll (5.4.5) | | `cube_decision` | | `roll` |
| `double`, `take`, `drop`, `beaver`, `raccoon` | | keys on the object | | |
| `resign_game`, `resign_match`, `forfeit` | | | keys on the object | |
| `set_position` with `illegal` (5.4.7) | keys on the object | `cube_decision` | | `roll` |

<!-- /ogxm-schema -->

In a v2 document a decision key with no place on its ply is a hard error
(`PLACEMENT`), as the binary placement is: a nested decision object the table
does not give the ply, any decision's key on a ply with no decision on the
object, and where one kind sits on the object, a key that only another kind's
record has. A key two kinds share (`eval`, `equity_loss`, `level`,
`producer_ref`, `_ext`) is read as the kind on the object's. A v1 document (J1)
is read as v1 always was: a key with no place is ignored. An `analyses` entry
that is not an object, or whose `analysis_index` is not an integer naming one of
the document's blocks, is a hard error (`JSON`).

A decision is present exactly when one of its keys is. Every kind carries at
least one field: `CUBE` its `verdict` and `ROLL` its `luck`, which are
mandatory, and `CHECKER` and `RESIGN` by spec 7.1 and 7.5. A record of unknown
`kind` goes in the object's `unknown` array as `{"kind": <integer>, "_ext":
{...}}` (spec A.2), in stored order. The binary's `(ply_ref, kind)` order is
recovered from the ply order and the kind's value, so the grouping loses
nothing.

The two mandatory fields every decision opens with are implicit in that
placement:

<!-- ogxm-schema:json:Decision -->

| Key | Field | JSON value |
|---|---|---|
| `ply_ref` | mandatory `ply_ref` | integer |
| `kind` | mandatory `kind` | name from 9.12 Decision kind (J3) |

<!-- /ogxm-schema -->

### 4.3 The decision objects

The checker decision:

<!-- ogxm-schema:json:Checker -->

| Key | Field | JSON value |
|---|---|---|
| `alternatives` | bit 0 `alternatives` | array of `alternative` objects |
| `alternatives_total` | bit 1 `alternatives_total` | integer |
| `best_equity` | bit 2 `best_equity` | number, 6 decimal places (J4); also written, derived, when `alternatives` is present (J10) |
| `equity_loss` | bit 3 `equity_loss` | number >= 0, 6 decimal places (J4); also written, derived, when an alternative is played (J10) |
| `level` | bit 4 `level` | `level` object, resolved (J9) |
| `rollouts_done` | bit 5 `rollouts_done` | integer |
| `deep_searched` | bit 6 `deep_searched` | integer |
| `position_tags` | bit 7 `position_tags` | integer |
| `producer_ref` | bit 8 `producer_ref` | integer |
| `source_band` | bit 9 `source_band` | integer |

<!-- /ogxm-schema -->

An alternative:

<!-- ogxm-schema:json:Alternative -->

| Key | Field | JSON value |
|---|---|---|
| `move` | mandatory `steps` | array of `{"from": 0-25, "pips": 1-6}` |
| `equity` | mandatory `equity` | number, 6 decimal places (J4) |
| `eval` | bit 0 `probs` | `eval` object: the five probabilities, 4 decimal places (J4), and a derived `equity` (7) |
| `level` | bit 1 `level` | `level` object, resolved (J9) |
| `is_played` | bit 2 `is_played` | boolean, `false` when absent (J0) |
| `rollout_se` | bit 3 `rollout_se` | number, 6 decimal places (J4) |
| `cubeless_equity` | bit 4 `cubeless_equity` | number, 6 decimal places (J4) |

<!-- /ogxm-schema -->

The cube decision:

<!-- ogxm-schema:json:Cube -->

| Key | Field | JSON value |
|---|---|---|
| `correct_action` | mandatory `verdict` | name from 9.13 Cube verdict / action (J3) |
| `no_double_equity` | bit 0 `no_double_equity` | number, 6 decimal places (J4) |
| `double_take_equity` | bit 1 `double_take_equity` | number, 6 decimal places (J4) |
| `double_pass_equity` | bit 2 `double_pass_equity` | number, 6 decimal places (J4) |
| `eval` | bit 3 `probs` | `eval` object, as the alternative's |
| `equity_loss` | bit 4 `equity_loss` | number >= 0, 6 decimal places (J4) |
| `take_point` | bit 5 `take_point` | number, 4 decimal places (J4) |
| `window_static` | bit 6 `window_searched` | `true`; omitted when absent (J2) |
| `level` | bit 7 `level` | `level` object, resolved (J9) |
| `is_optional` | bit 8 `is_optional` | `true`; omitted when absent (J2) |
| `is_free_cube` | bit 9 `is_free_cube` | `true`; omitted when absent (J2) |
| `cubeful_take_value` | bit 10 `cubeful_take_value` | number, 6 decimal places (J4) |
| `currency` | bit 11 `currency` | name from 9.10 Currency (J3) |
| `producer_ref` | bit 12 `producer_ref` | integer |

<!-- /ogxm-schema -->

The resign decision:

<!-- ogxm-schema:json:Resign -->

| Key | Field | JSON value |
|---|---|---|
| `correct_value` | bit 0 `correct_value` | name from 9.8 Resign value (J3) |
| `resign_error` | bit 1 `resign_error` | number, 6 decimal places (J4) |
| `take_resign_error` | bit 2 `take_resign_error` | number, 6 decimal places (J4) |
| `eval` | bit 3 `probs` | `eval` object, as the alternative's |
| `equity_loss` | bit 4 `equity_loss` | number >= 0, 6 decimal places (J4) |
| `level` | bit 5 `level` | `level` object, resolved (J9) |
| `producer_ref` | bit 6 `producer_ref` | integer |

<!-- /ogxm-schema -->

The roll decision:

<!-- ogxm-schema:json:Roll -->

| Key | Field | JSON value |
|---|---|---|
| `luck` | mandatory `luck` | number, 6 decimal places (J4) |
| `level` | bit 0 `level` | `level` object, resolved (J9) |
| `producer_ref` | bit 1 `producer_ref` | integer |

<!-- /ogxm-schema -->

An `eval` object is `{"win", "gammon_win", "bg_win", "gammon_loss",
"bg_loss"}`, all five always present, each with four decimal places, plus the
derived `equity`, cubeless money equity `2*win - 1 + gammon_win + bg_win -
gammon_loss - bg_loss` (section 7). The stored equity of a play is `equity` on
the alternative (spec 7.2), not this one.

The checker, cube and resign decisions also carry `classification` (J10),
computed from their equity loss, stored or derived (7.1). In a block quoted in
MWC (spec 9.10) the bands apply to the loss's EMG over the decision's
`emg_anchors`, and without anchors the classification is `null`:

<!-- ogxm-schema:classification -->

| Equity loss (1e-6 units) | `classification` |
|---:|---|
| >= 200000 | `double_whopper` |
| >= 120000 | `whopper` |
| >= 80000 | `blunder` |
| >= 50000 | `error` |
| >= 20000 | `inaccuracy` |
| >= 10000 | `minor` |
| < 10000 | `null` |

<!-- /ogxm-schema -->

### 4.4 `SIGN`: a block's `signature`

<!-- ogxm-schema:json:Sign -->

| Key | Field | JSON value |
|---|---|---|
| `algorithm` | mandatory `algorithm` | name from 9.16 Signature algorithm (`SIGN`, `MSIG`) (J3) |
| `signature` | mandatory `signature` | padded base64 (J6) |
| `key_id` | bit 0 `key_id` | string |
| `public_key` | bit 1 `public_key` | padded base64 (J6) |
| `signed_at` | bit 2 `signed_at` | integer Unix milliseconds (J5) |

<!-- /ogxm-schema -->

---

## 5. `ANNO`: `annotations`

<!-- ogxm-schema:json:Anno -->

| Key | Field | JSON value |
|---|---|---|
| `scope` | mandatory `scope` | name from 9.20 Annotation scope (J3) |
| `ref` | mandatory `ref` | integer |
| `value` | mandatory `value` | string |
| `key` | bit 0 `key` | string |
| `kind` | bit 1 `kind` | name from 9.12 Decision kind (J3) |
| `alt_index` | bit 2 `alt_index` | integer |
| `lang` | bit 3 `lang` | string |
| `author` | bit 4 `author` | string |
| `at` | bit 5 `at` | integer Unix milliseconds (J5) |
| `drawings` | bit 6 `drawings` | array of `drawing` objects |
| `analysis` | bit 7 `analysis` | hyphenated UUID (J6) |

<!-- /ogxm-schema -->

A drawing:

<!-- ogxm-schema:json:Drawing -->

| Key | Field | JSON value |
|---|---|---|
| `shape` | mandatory `shape` | name from 9.25 Drawing shape (J3) |
| `at` | mandatory `at` | integer 0-27 |
| `to` | bit 0 `to` | integer 0-27 |
| `color` | bit 1 `color` | name from 9.24 Drawing colour (J3) |

<!-- /ogxm-schema -->

Annotations stay in file order (J7), which N1 to N3 already fix.

---

## 6. `MSIG` and `CSUM`

`match_signatures[i]`:

<!-- ogxm-schema:json:Msig -->

| Key | Field | JSON value |
|---|---|---|
| `algorithm` | mandatory `algorithm` | name from 9.16 Signature algorithm (`SIGN`, `MSIG`) (J3) |
| `signature` | mandatory `signature` | padded base64 (J6) |
| `key_id` | bit 0 `key_id` | string |
| `public_key` | bit 1 `public_key` | padded base64 (J6) |
| `signed_at` | bit 2 `signed_at` | integer Unix milliseconds (J5) |
| `covers` | bit 3 `covers` | array of the set bits' names from 9.26 Match signature coverage bitfield (J3); `[]` when present and zero |

<!-- /ogxm-schema -->

`CSUM` projects as the top-level `checksum`, its algorithm's name. The digest is
recomputed by the writer (spec 8.1.1, step 6), so it has no key:

<!-- ogxm-schema:json:Csum -->

| Key | Field | JSON value |
|---|---|---|
| `checksum` | mandatory `algorithm` | name from 9.15 Checksum algorithm (J3) |
| (none) | mandatory `digest` | not projected |

<!-- /ogxm-schema -->

---

## 7. Derived keys

`to_json` also writes keys computed from the records, or from replaying the
whole match (spec 5.4), rather than read from one field. They change no byte,
and most exist because v1 consumers read them; the parser reads a few of them
only as edits (the end of this section).

**The replay view.** A ply at or after its game's `replay_failed_at` has no
`ogid_before` or `ogid_after`.

| Key | On | Value |
|---|---|---|
| `ogid_before`, `ogid_after` | ply | the OGID before and after the ply |
| `unplayed_roll` | ply | `true` on an unplayed roll (spec 5.4.5), omitted otherwise |
| `decision_color` | ply | the `color` of the player the ply's decisions belong to (spec 7), on a ply holding a decision whose player is not the ply's seat (an illegal play's `set position`); omitted elsewhere. A reader counting errors by player reads it before `color` |
| `replay_failed_at` | game | the index within `plies` of the first ply with no reconstructed position (M9), omitted when the game replays |
| `replay_complete` | document | no game has `replay_failed_at` |
| `replay_failed_game` | document | the index of the first game with `replay_failed_at`, omitted when there is none |
| `is_crawford` | game | the game is the Crawford game, read from the replayed OGID |

**The v1 view.**

| Key | On | Value |
|---|---|---|
| `timestamp` | document, info object | `started_at` in Unix seconds, floored; omitted without `started_at` |
| `game_index` | game | its position in `games` |
| `first_to_move` | game | the `color` of the game's first ply that has one; omitted when none has |
| `is_default_board` | game | `true` when `initial_board` is absent |
| `d1`, `d2` | a roll ply | the dice of `action_id`, ascending |
| `ply` | info object | the level's `checker_ply` |
| `ply` | decision | the resolved `checker_ply` (a cube or resign decision's `cube_ply`), only where it differs from the block's |
| `ply` | alternative | with `deep_shortlisted`: the resolved `checker_ply` of every alternative, as v1 wrote it |
| `eval` | checker decision | `alternatives[0].eval` |
| `played_equity` | checker decision | `best_equity - equity_loss` |
| `shortlisted` | checker decision | `true` when some alternatives' levels have a `rollout` and others do not |
| `rolled_out` | alternative | with `shortlisted`: whether the alternative's level has a `rollout` |
| `rollout_candidates` | checker decision | with `shortlisted`: `alternatives_total`, else the `alternatives` count |
| `deep_shortlisted` | checker decision | `true` when the alternatives' levels differ in `checker_ply` |
| `deep_candidates` | checker decision | with `deep_shortlisted`: as `rollout_candidates` |
| `notation` | alternative | the move in display notation, hits marked from `ogid_before` |
| `diff` | alternative | `equity - best_equity` |
| `equity` | `eval` | cubeless money equity of the five probabilities (4.3) |
| `missed_double` | a dice ply's analysis | when `cube_decision` has `equity_loss`: its three equities, `equity_loss`, `classification`, `correct_action`, window and normalized keys |
| `should_double` | cube decision | `correct_action` is `double` |
| `action` | `cube_decision` | `"no_double"`, `"double/take"` or `"double/pass"`, the take read from the equities by `cube_opponent_takes` |
| `played_action` | cube decision on a cube ply | the ply's action: `double`, `take`, `pass`, `beaver`, `raccoon` |
| `played_action` | resign decision | `"resign"` |
| `cash_point` | cube decision | `1 - take_point` |
| `no_double_norm_eq`, `double_take_norm_eq`, `double_pass_norm_eq` | cube decision | match play only: the three equities on the normalized scale, as v1 derives them |
| `emg_anchors` | checker, cube and resign decisions, `cube_decision`, `missed_double` | a decision quoted in MWC only (spec 9.10), so its presence says the decision's numbers are MWC: `[lose, win]`, the MWC of losing and of winning one game at the decision's pre-decision cube, from the side its equities are quoted for, read off the block's `met` (spec 6.6) when it has one and OGX's table otherwise. The EMG of an MWC value `v` is `(v - lose) / (win - lose) * 2 - 1` |
| `classification` | checker, cube, resign | the band of 4.3, `null` below the lowest |

**Edits.** A v1 consumer that changes a v2 document changes the v1 key: the
product's upgrade path sets `analysis_info.ply`, the transcriber sets
`timestamp` and `is_crawford`, the browser's analysis writes each decision's
`ply` and `missed_double`. So the parser treats a derived key whose value
**differs** from what the document's own fields derive as an edit, and applies
it as the field it stands for:

| Key | Applied as |
|---|---|
| `timestamp` (document, info object) | `started_at` = the seconds x 1000; 0 clears it |
| `ply` (info object, decision, alternative) | that tier's resolved `checker_ply` (a cube or resign decision's `cube_ply`); 0 edits nothing |
| `rolled_out` (alternative) | the alternative's resolved level gains the decision's `rollout` (or an empty one), or loses it |
| `should_double` (cube decision) | the verdict, `double` or `no_double`, when `correct_action` is absent |
| `missed_double` (dice ply) | each key it carries over `cube_decision`'s |
| `is_crawford` (game) | `true` on the game the score would make the Crawford game sets the Crawford bit of `rules` |

A derived key that agrees with the fields changes nothing, which is every key
of a document nobody edited, so the rule costs `to_json` output nothing. Every
other derived key, and a decided `result`, is never read. A v1 document (J1)
is read by the same parser, which reads all of them as the v1 fields they were
and then applies the correction list a v1 file converts by (spec 13.8).

---

## 8. Unknown content

- An unknown presence bit and its tail: `_ext` on the record's object (spec A.2).
- A `DECS` record of unknown kind: the analysis object's `unknown` array (4.2).
- An unknown bit of `rules`: `rules_unknown` (3.1).
- An unknown ancillary section: `_sections[i] = {"index": N, "type": "ABCD",
  "bytes": "<base64 payload>"}`, where `index` is the section's 0-based
  position among all sections of the file. The writer emits it at that position;
  where the document has since gained or lost sections, before the section that
  now holds that position, or before `CSUM` if none does.
- An unknown key: carried through (J8).

---

## 9. Names

Enums (J3). `result`, `source` and `winner` are inherited and written as the
integer (J0), so their names below are the constants' and never appear in a
document; `color` is the Seat bit in v1's polarity (3.3).

<!-- ogxm-schema:json-enums -->

| Enum | Names |
|---|---|
| 9.1 Variant | 0 `backgammon`, 1 `nackgammon`, 2 `hypergammon`, 3 `longgammon` |
| 9.2 Rules bitfield | bit 0 `crawford`, bit 1 `jacoby`, bit 2 `beavers`, bit 3 `raccoons`, bit 4 `auto_doubles` |
| 9.3 Result | 1 `white_won`, 2 `black_won`, 3 `abandoned` |
| 9.4 Source | 0 `play`, 1 `mat_import`, 2 `xg_import`, 3 `transcribed`, 4 `bgf_import`, 5 `sgf_import` |
| 9.5 Seat | 0 `white`, 1 `black`, 2 `centred` |
| 9.6 Winner | 0 `white`, 1 `black` |
| 9.7 Termination | 0 `played_out`, 1 `dropped`, 2 `resigned`, 3 `settled`, 4 `forfeited` |
| 9.8 Resign value | 0 `none`, 1 `single`, 2 `gammon`, 3 `backgammon` |
| 9.9 Producer | 0 `ogx`, 1 `xg`, 2 `external`, 3 `bgblitz`, 4 `human` |
| 9.10 Currency | 0 `cubeless`, 1 `cubeful`, 2 `cubeful_match`, 3 `cubeless_match` |
| 9.11 Variance reduction | 0 `none`, 1 `standard`, 2 `extended` |
| 9.12 Decision kind | 0 `checker`, 1 `cube`, 2 `resign`, 3 `roll` |
| 9.13 Cube verdict / action | 0 `no_double`, 1 `double`, 2 `take`, 3 `pass`, 4 `too_good`, 5 `beaver`, 6 `raccoon` |
| 9.15 Checksum algorithm | 0 `crc32`, 3 `sha256` |
| 9.16 Signature algorithm (`SIGN`, `MSIG`) | 1 `ed25519` |
| 9.18 Video kind | 0 `unknown`, 1 `youtube`, 2 `twitch`, 3 `file` |
| 9.20 Annotation scope | 0 `match`, 1 `game`, 2 `ply`, 3 `decision`, 4 `alternative` |
| 9.21 Resolution mode | 0 `auto`, 1 `forced_on`, 2 `forced_off` |
| 9.22 Cube rule | 0 `unavailable`, 1 `janowski`, 2 `scalar_equity` |
| 9.23 Match policy | 0 `money`, 1 `match_aware` |
| 9.24 Drawing colour | 0 `green`, 1 `red`, 2 `blue`, 3 `yellow` |
| 9.25 Drawing shape | 0 `highlight`, 1 `arrow` |
| 9.26 Match signature coverage bitfield | bit 0 `clck` |
| 9.27 Date precision | 0 `day`, 1 `month`, 2 `year` |
| 9.28 Player kind | 0 `human`, 1 `bot`, 2 `engine` |
| 9.29 Clock rule (`CLCK`) | 0 `unspecified`, 1 `opengammon` |

<!-- /ogxm-schema -->

---

## 10. Against the v1 projection

The v1 projection is [`OGXM_V1_JSON_SPEC.md`](OGXM_V1_JSON_SPEC.md). This is
every inherited key whose value or presence changes; nothing outside this
table moves. New keys are in the tables above.

| v1 | v2 | Why |
|---|---|---|
| `timestamp`, stored | derived from `started_at` (ms); `completed_at` beside it | J5 |
| `result` 0, 1, 2 | also 3, abandoned | spec 9.3 |
| `currency` absent = cubeless | absent = not recorded; `"cubeful_match"` and `"cubeless_match"` added | spec 9.10 |
| `white_score`, `black_score` as stored in the header | the games' score (spec M8); an overshooting game's `points_won` is kept as recorded | a header left at 0-0 by a match saved before its games were scored |
| `points_won` 0 on a game with no winner | omitted | J2 |
| `color` on a marker | omitted | M2 |
| `eval.equity` = `win + gammon_win + bg_win - gammon_loss - bg_loss` | `2*win - 1 + gammon_win + bg_win - gammon_loss - bg_loss` | the v1 formula overstates cubeless equity by `1 - win` |
| a checker's `eval`, stored | derived from `alternatives[0]` | the analyser never wrote one, and the importers wrote `alternatives[0]`'s |
| an alternative's, cube's or resign's `eval` as zeroes | omitted when not stored | J2 |
| `equity_loss`, `resign_error`, `take_resign_error` written as 0 | omitted when not stored | J2 |
| `window_static: false` | omitted | J2 |
| `ply`, `rolled_out`, `shortlisted`, `deep_searched` stored | derived from `level` (7), which is new | J9 |
| `missed_double` beside `cube_decision` | derived; `cube_decision` carries the `equity_loss` | spec 7.4: one record |
| `correct_action` `"double_take"`, `"double_pass"` accepted | still accepted, never written | J3: one spelling out; v1-era producers still write them in |
| `player_white`, `player_black`, `model_id` as `""`; `duration_ms`, `timestamp` as 0 | omitted | J2 |
| `currency` `"unknown"` | the integer 255 | J3: an unnamed value is its integer |
| `game_index`, `first_to_move`, `is_crawford`, stored | derived: the game's position, its first ply's colour, the score and the Crawford rule | spec 5; a v1 file holding other values is corrected on conversion |
| a decision's `ply` equal to `analysis_info.ply` | omitted | J9: the decision inherits it |
| `shortlisted` and `rolled_out` on a rollout decision that rolled out all or none of its list | omitted | derived from the alternatives' levels (7) |
| no `ogid_before`, `ogid_after` anywhere after the first game that does not replay | the later games replay | spec M9 |
