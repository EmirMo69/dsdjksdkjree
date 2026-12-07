# OGXM v1 Format Specification

**Frozen.** OGXM v1.6 is superseded by v2
([`OGXM_FORMAT_SPEC.md`](OGXM_FORMAT_SPEC.md)), and a file meant to be stored
or exchanged is written as v2. The reference implementation still reads v1 and
converts a v1 file to v2 as that spec's 13.8 describes. This document is kept as the definition of what that
reader accepts.

**Licence:** this specification is licensed under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Anyone may implement
it, in software under any licence, commercial or not, without royalty or
permission: attribution is owed by a copy or adaptation of this document, never
by an implementation of the format.

## OpenGammon eXtensible Match (OGXM) — Version 1.6

A compact binary format for storing backgammon matches with optional analysis data, following the same TLV chunk pattern as OGXF.

**Version history:** 1.1 added the set-position ply; 1.2 added optional illegal-play dice on it; 1.3 allows **multiple analysis blocks** (one per model/engine) and a per-analysis **SIGN** chunk that lets an analyser cryptographically prove it generated an analysis; 1.4 adds the **VIDO** chunk, which records the recording a transcription was taken from and anchors plies to positions in it.

1.4 raises the writer's version only. VIDO is ancillary, so a file carrying one keeps whatever `min_reader_minor` its plies and analyses demand (usually 0) and an older reader skips the chunk and loads the match.

**1.5 adds the starting score** to MHDR: `white_score_start` / `black_score_start`,
the score the first recorded game began at, for a transcription joined part way
through a match. It takes the front of the old `reserved[8]` block, which every
writer zeroed, so a pre-1.5 file reads back as the 0-0 it always meant and no
`min_reader_minor` bump is needed - an old reader skipping the field sees the
score walk it has always seen. Everything that derives a running score from the
games seeds from it (`replay_match`, `analyze_match`, the browser's
`matchScoreWalk`), so it is what puts a joined match's decisions at the score its
players were at rather than two games behind. MHDR flags bit 2 belongs with it:
at a baseline that puts one side 1-away, "1-away" alone cannot say whether the
Crawford game is the next one or already behind us, and nothing in the recorded
games can - only the transcriber can, so the answer is recorded rather than
re-derived.

**1.6 adds a provenance stamp to ANAL**: `currency` (what the stored checker
equities are quoted in) and `cube_efficiency` (the Janowski `x` they were
produced with). Both take bytes from the old ANAL reserved block, which every
writer zeroed, so a pre-1.6 analysis reads back as the cubeless, x-unrecorded
analysis it always was and no `min_reader_minor` bump is needed. See the ANAL
section for why each is stored and what a reader must do with a value it does
not recognise.

Since 1.3, three **additive value extensions** were made without a version bump — old readers simply skip an unknown value: `source = 4` (`bgf_import`, BGBlitz `.bgf` matches), `source = 5` (`sgf_import`, `.sgf` matches) and cube `type = 4` (`live_checker`, a cube decision stacked on a checker ply). All fit existing struct fields, so no min-reader bump is required.

---

## Design Principles

1. **Sequential access**: Stream-friendly, no random access needed
2. **Moves, not positions**: Store compact ply records; reconstruct positions by replay
3. **Analysis is ancillary**: ANAL/EVAL/ALTS/CUBE chunks can be stripped without breaking match data
4. **Fixed-point compact**: Probabilities as uint16, equities as int16 — half the storage of float32
5. **Single C++ implementation**: Used from JS (WASM) and Python (ctypes) via JSON conversion
6. **Rewrite-on-update**: Files are small (< 1 MB); reanalysis rewrites the entire file
7. **DB-friendly**: Stored as PostgreSQL `bytea`; searchable metadata kept in separate DB columns

---

## File Structure

```
OGXM file:
  ├── File Header (20 bytes)
  ├── MHDR — Match header (players, length, date)              CRITICAL
  ├── GAME — Game 0 (compact ply records)                      CRITICAL
  ├── GAME — Game 1                                            CRITICAL
  ├── ...
  ├── ANAL — Analysis 0 header (ply, model, timestamp)         ANCILLARY
  ├── EVAL — Checker evaluations (analysis 0)                  ANCILLARY
  ├── ALTS — Alternative moves (analysis 0)                    ANCILLARY
  ├── CUBE — Cube analyses (analysis 0)                        ANCILLARY
  ├── SIGN — Signature (analysis 0)                            ANCILLARY
  ├── ANAL — Analysis 1 header (a second model)                ANCILLARY
  ├── ...   — EVAL/ALTS/CUBE/SIGN for analysis 1               ANCILLARY
  ├── CLCK — Clock data (delta-encoded timestamps)             ANCILLARY
  ├── VIDO — Video source + per-ply marks                      ANCILLARY
  ├── CSUM — Checksum                                          CRITICAL
  └── End Marker (8 bytes)
```

**Ordering rules:**
1. File Header always first
2. MHDR must be first chunk
3. GAME chunks in game order (0, 1, 2, ...)
4. **Zero or more analysis blocks**, each an ANAL followed by its EVAL, ALTS, CUBE, SIGN (each ancillary chunk may be omitted if empty). Each EVAL/ALTS/CUBE/SIGN binds to the most recent ANAL, so the blocks are independent. Order is significant: analysis 0 is the primary. Bounded by `MAX_ANALYSES` (16).
5. CLCK chunk (if present) after analysis chunks
6. VIDO chunk (if present) after CLCK. Its marks address plies, so it is written after the GAME chunks it points into
7. CSUM last chunk before End Marker

A file carrying **more than one** analysis sets `min_reader_minor = 3`: pre-1.3 readers reject the second ANAL outright, so they must fail as a clean version mismatch. A single analysis - even a signed one - stays readable by older readers, because SIGN is ancillary and simply skipped.

---

## Shared Infrastructure (reuse from OGXF)

### File Header (20 bytes) — same struct as OGXF, different magic

| Offset | Size | Type   | Description |
|--------|------|--------|-------------|
| 0      | 4    | uint32 | Magic: `"OGXM"` (0x4D58474F LE) |
| 4      | 2    | uint16 | Version major (1) |
| 6      | 2    | uint16 | Version minor (6) |
| 8      | 2    | uint16 | Min reader version major (1) |
| 10     | 2    | uint16 | Min reader version minor (0; 1 with a set-position ply, 2 if one carries dice, 3 if more than one analysis block) |
| 12     | 4    | uint32 | Total file size |
| 16     | 4    | uint32 | Flags: bit 0 = HAS_ANALYSIS |

### Chunk Header (12 bytes) — identical to OGXF

| Offset | Size | Type   | Description |
|--------|------|--------|-------------|
| 0      | 4    | uint32 | Chunk type code |
| 4      | 4    | uint32 | Data length (excludes this 12-byte header) |
| 8      | 2    | uint16 | Flags: bit 0 = CRITICAL |
| 10     | 2    | uint16 | Reserved (0) |

### End Marker (8 bytes) — identical to OGXF

| Offset | Size | Type   | Description |
|--------|------|--------|-------------|
| 0      | 4    | uint32 | `"END!"` (0x21444E45 LE) |
| 4      | 4    | uint32 | File size (must match header) |

### CSUM — identical to OGXF

Reuse chunk type `0x4D555343`, same CRC32/SHA-256 algorithms, same coverage (bytes 0 to CSUM chunk header start).

---

## Fixed-Point Encoding

All analysis chunks use fixed-point to halve storage vs float32:

| Type | Range | Encoding | Precision |
|------|-------|----------|-----------|
| **Probability** (uint16) | [0.0, 1.0] | `round(p * 10000)` → [0, 10000] | 0.0001 |
| **Equity** (int16) | [-3.0, +3.0] | `round(eq * 10000)` → [-30000, +30000] | 0.0001 |
| **Equity loss** (uint16) | [0.0, 6.0] | `min(60000, round(loss * 10000))` → [0, 60000] | 0.0001 |

---

## Chunk Type Codes

| Chunk | Chars  | uint32 LE      | Critical |
|-------|--------|----------------|----------|
| MHDR  | "MHDR" | `0x5244484D`   | Yes      |
| GAME  | "GAME" | `0x454D4147`   | Yes      |
| ANAL  | "ANAL" | `0x4C414E41`   | No       |
| EVAL  | "EVAL" | `0x4C415645`   | No       |
| ALTS  | "ALTS" | `0x53544C41`   | No       |
| CUBE  | "CUBE" | `0x45425543`   | No       |
| SIGN  | "SIGN" | `0x4E474953`   | No       |
| CLCK  | "CLCK" | `0x4B434C43`   | No       |
| VIDO  | "VIDO" | `0x4F444956`   | No       |
| CSUM  | "CSUM" | `0x4D555343`   | Yes      |

---

## MHDR — Match Header

**Chunk type:** `0x5244484D`, Critical

All match-level metadata. Also extracted to DB columns on ingest for searchability.

**Fixed part (24 bytes):**

| Offset | Size | Type     | Field |
|--------|------|----------|-------|
| 0      | 2    | uint16   | match_length (0 = money game) |
| 2      | 1    | uint8    | num_games |
| 3      | 1    | uint8    | flags: bit 0 = crawford, bit 1 = jacoby, bit 2 = the Crawford game was played before the first recorded game |
| 4      | 2    | uint16   | white_score_final |
| 6      | 2    | uint16   | black_score_final |
| 8      | 1    | uint8    | result: 0=incomplete, 1=white_won, 2=black_won |
| 9      | 1    | uint8    | source: 0=play, 1=mat_import, 2=xg_import, 3=transcribed, 4=bgf_import, 5=sgf_import |
| 10     | 4    | uint32   | timestamp (unix seconds) |
| 14     | 2    | uint16   | total_plies (across all games, for size hints) |
| 16     | 2    | uint16   | white_score_start (score before the first recorded game; 0 = recorded from the start) |
| 18     | 2    | uint16   | black_score_start |
| 20     | 1    | uint8    | cube_limit: the highest value the cube may reach, as log2(N) + 1 (0 = not recorded) |
| 21     | 3    | uint8[3] | reserved (0) |

`cube_limit` is the JellyFish/`.mat` `[Cubelimit "N"]` rule - a power of two in
[1, 64], where 1 is a cubeless match and no double is ever legal. OGX wrote that
header line hardcoded to `"64"` in both of its exporters and read it in neither,
so a cubeless match was analysed with a live cube: a cube panel on every checker
ply and a *missed double* charged against a player who was never allowed to
double.

Encoded as `log2(N) + 1` so that **0 is "not recorded"** rather than a real
limit: `1` is a perfectly good value and must not read as absent, which is the
same rule `CubeEntry`'s window flag bit follows. The byte came from the front of
the old reserved block, which every writer zeroed, so a file written before the
field existed reads as the "nothing recorded" it always meant - resolving to the
standard 64 - and no version moved. A value that is not a power of two in
[1, 64] is a malformed rule and reads as none at all rather than being
half-honoured.

The engine resolves it against its own `--cube-limit auto|1|...|64` dial
(`cube_limit_resolve()`, `src/cube/cube_types.h`) and reports the answer as
`summary.rules.cube_limit`. See [`../plans/archive/2026-08-09-cube/CUBE_LIMIT.md`](../plans/archive/2026-08-09-cube/CUBE_LIMIT.md).

**Variable part:**

| Field        | Encoding |
|--------------|----------|
| player_white | uint8 length + UTF-8 bytes |
| player_black | uint8 length + UTF-8 bytes |

Typical size: ~35 bytes.

---

## GAME — Game Data (Compact Ply Encoding)

One chunk per game. Stores an initial board position and a sequence of variable-length **ply records**. Positions are not stored — they are reconstructed by replaying plies from the initial position.

The ply encoding descends from an earlier Python match compressor; see *Provenance* at the end of this document.

**Chunk type:** `0x454D4147`, Critical

### Game Header (8 bytes)

| Offset | Size | Type   | Field |
|--------|------|--------|-------|
| 0      | 1    | uint8  | game_index (0-based) |
| 1      | 2    | uint16 | num_plies |
| 3      | 1    | uint8  | winner: 0=white, 1=black, 0xFF=incomplete |
| 4      | 1    | uint8  | points_won (base × cube, capped by the match length) |
| 5      | 1    | uint8  | flags: bit 0 = is_crawford, bit 1 = is_lastgame |
| 6      | 2    | uint16 | reserved (0) |

`points_won` is what the game actually banked, not what it was theoretically
worth: a match ends the moment somebody reaches the target, so a 4-point gammon
won at 6-1 of a 7-point match carries `points_won = 1` and the match ends 7-1.
Money play (`match_length = 0`) has no target and is never capped. Readers
accumulate the match score by summing this field, so a writer that stored the
uncapped value would push the score past the match length. The rule is stated
once per layer: `src/match/match_score.hpp`, `app/frontend/static/js/ogxm.js`
(`capPointsWon`), `app/api/services/match_score.py`.

### Initial Board (variable: 2 or 27 bytes)

The starting position for this game. Allows variants, study positions, and resumed games.

**Default position (2 bytes):**
If the board is the standard starting position, encode as:
```
[0xFF][0xFF]
```

**Custom position (27 bytes):**
Otherwise, encode the board as 26 signed bytes (one per point, index 0-25) plus a padding byte:
```
[point_0][point_1]...[point_25][0x00]
```
Each byte is a signed int8: positive = white checkers, negative = black checkers. Point 0 = white bar, point 25 = black bar, points 1-24 = board.

The reader distinguishes the two cases by checking if the first byte is `0xFF`.

### Ply Records (variable-length, 1-5 bytes each)

Each ply encodes one action: a checker move, a cube action, or a game-ending event.

**First byte (always present):**

| Bits | Width | Field |
|------|-------|-------|
| 0-4  | 5     | action_id (see Action ID Table) |
| 5    | 1     | color: 1=White, 0=Black |
| 6-7  | 2     | (part of first move byte, if checker move) |

**Action ID Table (5 bits, values 0-31):**

| ID | Meaning | Move Bytes |
|----|---------|------------|
| 0  | Dice 11 | 4 (doubles) |
| 1  | Dice 12 | 2 |
| 2  | Dice 13 | 2 |
| 3  | Dice 14 | 2 |
| 4  | Dice 15 | 2 |
| 5  | Dice 16 | 2 |
| 6  | Dice 22 | 4 (doubles) |
| 7  | Dice 23 | 2 |
| 8  | Dice 24 | 2 |
| 9  | Dice 25 | 2 |
| 10 | Dice 26 | 2 |
| 11 | Dice 33 | 4 (doubles) |
| 12 | Dice 34 | 2 |
| 13 | Dice 35 | 2 |
| 14 | Dice 36 | 2 |
| 15 | Dice 44 | 4 (doubles) |
| 16 | Dice 45 | 2 |
| 17 | Dice 46 | 2 |
| 18 | Dice 55 | 4 (doubles) |
| 19 | Dice 56 | 2 |
| 20 | Dice 66 | 4 (doubles) |
| 21 | Double  | 0 |
| 22 | Take    | 0 |
| 23 | Drop    | 0 |
| 24 | Game over (G) | 0 |
| 25 | Match over (M) | 0 |
| 26 | Final (F) | 0 |
| 27 | Resign game (RG) | 0 |
| 28 | Resign match (RM) | 0 |
| 29 | Force-forfeit (FF) | 0 |
| 30 | NULL (no dice) | 0 |
| 31 | Set position | 26 (board override), or 27 with dice |

> **Set position (action_id 31, added in v1.1):** mid-game position correction.
> The first byte is followed by a 26-byte signed board payload (`int8` per
> absolute pip, +white / -black, index 0=white bar … 25=black bar). On replay it
> overrides the reconstructed board in place. Files containing a set-position ply
> set `min_reader_minor = 1`; matches without one stay readable by v1.0 readers.
>
> **Illegal-play dice (v1.2):** when the correction stands in for an illegal play
> made in response to a roll, the rolled dice are kept so the move list can flag
> it. The first byte's bit 6 (`SET_POSITION_DICE_FLAG`, 0x40) is then set and a
> single dice byte (`d1` in the low nibble, `d2` in the high nibble) precedes the
> 26-byte board (payload = 27 bytes). Bit 5 is color and bits 0-4 the action_id,
> so the flag is self-describing: a clear bit 6 means the old 26-byte board-only
> payload. A file with a dice-carrying set-position ply sets `min_reader_minor =
> 2` so v1.1 readers reject the extra byte instead of misparsing the board.

**Move bytes (0, 2, or 4 bytes following the first byte):**

For checker moves (action_id 0-20), the first byte's bits 6-7 are the low bits of the first move byte. The remaining move bytes follow immediately.

Each move byte encodes one checker step:

| Bits | Width | Field |
|------|-------|-------|
| 0-4  | 5     | start_point (0-25 absolute: 0=white bar, 25=black bar, 1-24=board) |
| 5-7  | 3     | pips_moved (1-6; 0 = no move / padding) |

**Destination calculation:**
- White: `to = start - pips` (if ≤ 0: bearing off)
- Black: `to = start + pips` (if ≥ 25: bearing off)

Unused move slots are zero-filled (pips=0 means skip).

**Non-doubles (action_id 1-5, 7-10, 12-14, 16-17, 19):** 2 move bytes = up to 2 checker steps.

**Doubles (action_id 0, 6, 11, 15, 18, 20):** 4 move bytes = up to 4 checker steps.

**Cube/game actions (action_id 21-30):** 0 move bytes — the first byte is the entire ply.

**Set position (action_id 31):** the first byte is followed by a 26-byte signed board, optionally preceded by a 1-byte packed dice value when bit 6 is set (see the note in the Action ID Table above).

**A roll resigned on:** a checker ply with no moves whose next ply is a resignation (27/28) is an *unplayed roll*: the player rolled, then resigned instead of playing. It keeps the dice in the record at no format cost. Replay accepts it whether or not a legal play existed, leaves the board unchanged, and flags it (`ReplayPly::is_unplayed_roll`), and an analyser skips it because no play was made. Everywhere else a checker ply with no moves must be a genuine forced pass. `is_unplayed_roll()` in `src/match/ogxm_replay.cpp` and `isUnplayedRoll()` in `app/frontend/static/js/ogxm.js` are the two copies of the rule.

### Ply Byte Sizes

| Ply Type | Total Bytes |
|----------|-------------|
| Cube action (double/take/drop) | 1 |
| Game/match end | 1 |
| Non-double checker move | 3 |
| Double checker move | 5 |
| Set position (board override) | 27 |
| Set position with illegal-play dice | 28 |

### Size Analysis

Average ply: ~3 bytes (assuming ~5/6 non-doubles, ~1/6 doubles, plus cube actions).

| Match Size | Plies | GAME Data |
|------------|-------|-----------|
| 1 game, 60 plies | 60 | ~190 bytes |
| 5 games, 300 plies | 300 | ~950 bytes |
| 15 games, 800 plies | 800 | ~2.5 KB |

This is **25-35x more compact** than storing OGID strings.

### Position Reconstruction

On load, the reader replays plies from the initial position to reconstruct all board states. Each ply produces a (position_before, dice, move, position_after) tuple. Analysis chunks reference plies by `(game_index, ply_index)`.

The OGX C++ codebase provides all needed primitives:
- `bg_initial_state()` — starting position
- `bg_move_checker()` — apply a single checker move
- `ogid_format()` / `ogid_parse()` — OGID string conversion (for analysis display)
- Cube state tracking — maintained by `src/match/ogxm_replay.cpp` as it replays

---

## ANAL — Analysis Header

Declares one analysis block. A file may carry **several** ANAL chunks, one per model/engine (bounded by `MAX_ANALYSES = 16`); each is immediately followed by its own EVAL/ALTS/CUBE/SIGN. The blocks are independent and ordered, with analysis 0 the primary; the `model_id` field distinguishes them. On re-analysis, a block can be replaced in place (rewrite its ANAL/EVAL/ALTS/CUBE) or a new block appended for a different model.

Individual decisions can also be re-analyzed: update the relevant EVAL entry and its ALTS entries in-memory, then rewrite the file. The ANAL header's `ply` field reflects the base analysis ply; individual decisions may have been upgraded to higher ply (tracked per-decision in EVAL).

**Chunk type:** `0x4C414E41`, Ancillary

**Fixed part (24 bytes):**

| Offset | Size | Type     | Field |
|--------|------|----------|-------|
| 0      | 1    | uint8    | ply (base analysis depth) |
| 1      | 1    | uint8    | currency (v1.6; 0 = cubeless, 1 = cubeful) |
| 2      | 2    | uint16   | num_checker_evals (entries in following EVAL) |
| 4      | 2    | uint16   | num_cube_evals (entries in following CUBE) |
| 6      | 4    | uint32   | timestamp (unix seconds, when analysis ran) |
| 10     | 4    | uint32   | duration_ms (wall-clock time) |
| 14     | 2    | uint16   | reserved (0) |
| 16     | 4    | float32  | cube_efficiency (v1.6; Janowski x, 0 = not a single constant) |
| 20     | 4    | uint8[4] | reserved (0) |

**The provenance stamp (v1.6).** `currency` says what the block's stored checker
equities are quoted in, and `cube_efficiency` says which Janowski `x` produced
them. Both were carved out of bytes every earlier writer zeroed, so a pre-1.6
file reads back as the cubeless, x-unrecorded analysis it always was and no
`min_reader_minor` bump is needed.

`currency` exists because a currency change is otherwise undetectable after the
fact: two analyses of one match, one priced cubelessly and one cubefully, are
byte-indistinguishable without it, and a consumer that diffs them renders the
difference as a depth effect. **A reader that does not recognise a value must
treat it as "some other currency", never as cubeless** - the C++ reader keeps an
unknown value as `ANAL_CURRENCY_UNKNOWN` (`0xFF`) rather than letting a
binary -> JSON -> binary trip through an older build fabricate a cubeless claim.

| Value | Meaning |
|-------|---------|
| 0     | cubeless (the pre-1.6 default) |
| 1     | cubeful |
| 0xFF  | a currency this build does not recognise (reader-side sentinel) |

`cube_efficiency` is here because the cubeful checker column is *derived* on read
from the stored 5-tuple rather than stored per alternative (which would grow
`AltEntry`, a hard format break). That derivation is
`f(5-tuple, cube state, match score, cube efficiency x)`, and `x` is its one
input that nothing else in the file recovers: with no shipped model carrying an
OGXF `CUBE` chunk the global `DEFAULT_CUBE_EFFICIENCY` is universal today, and
that stops being true the day one ships. `0` means the analysis did not price
with a single constant (written before v1.6, or produced with a per-class `CUBE`
chunk), and a consumer must not read it as an efficiency of zero.

**Variable part:**

| Field    | Encoding |
|----------|----------|
| model_id | uint8 length + UTF-8 bytes (e.g. "ensemble_v4.ogxf") |

---

## EVAL — Checker Evaluations

Per-decision evaluation for checker moves. One entry per analyzed checker decision, in match order.

**Chunk type:** `0x4C415645`, Ancillary

Entry count comes from preceding ANAL's `num_checker_evals`.

**Each entry (20 bytes):**

| Offset | Size | Type   | Field |
|--------|------|--------|-------|
| 0      | 1    | uint8  | game_index |
| 1      | 2    | uint16 | ply_index (within game, 0-based) |
| 3      | 2    | uint16 | win [0-10000] |
| 5      | 2    | uint16 | gammon_win [0-10000] |
| 7      | 2    | uint16 | bg_win [0-10000] |
| 9      | 2    | uint16 | gammon_loss [0-10000] |
| 11     | 2    | uint16 | bg_loss [0-10000] |
| 13     | 2    | int16  | best_equity (/10000) |
| 15     | 2    | uint16 | equity_loss [0-60000] |
| 17     | 1    | uint8  | num_alts (pointer: next N entries in ALTS belong to this decision) |
| 18     | 1    | uint8  | ply (analysis ply for this decision; 0 = use ANAL header ply) |
| 19     | 1    | uint8  | flags: bit 0 = has_missed_double, bit 1 = shortlisted |

The `(game_index, ply_index)` pair maps each eval to a ply in the GAME chunks. The reader reconstructs the position by replaying to that ply.

The `num_alts` field links to ALTS: for each EVAL entry in order, consume `num_alts` entries sequentially from the ALTS chunk.

**The 5 probabilities are for the best move's resulting position.**

**Derived, not stored:** `played_equity` and the blunder `classification` are computed on read, never held in the binary — `played_equity = best_equity - equity_loss`, and `classification` is a threshold bucket over `equity_loss` (none / inaccuracy / error / blunder), applied by the JSON layer (`ogxm_json.cpp`). The per-decision `ply` lets a single decision be upgraded to a deeper search than the block's base ply (multi-level analysis); `0` means "use the ANAL header `ply`".

250 decisions × 20 bytes = **5.0 KB**.

---

## ALTS — Alternative Moves

Top-N alternative moves for each checker decision. Entries are **fixed size** (17 bytes), so the chunk is a self-delimiting array: for each EVAL entry, in order, read its `num_alts` `AltEntry` records sequentially. A reader should validate `chunk_len == (Σ num_alts) × 17`.

**Chunk type:** `0x53544C41`, Ancillary

**Each entry — `AltEntry` (17 bytes, fixed):**

| Offset | Size | Type   | Field |
|--------|------|--------|-------|
| 0      | 4    | uint8[4] | move: up to 4 packed checker steps (see below), 0-padded |
| 4      | 2    | int16  | equity (/10000) |
| 6      | 2    | uint16 | win [0-10000] |
| 8      | 2    | uint16 | gammon_win [0-10000] |
| 10     | 2    | uint16 | bg_win [0-10000] |
| 12     | 2    | uint16 | gammon_loss [0-10000] |
| 14     | 2    | uint16 | bg_loss [0-10000] |
| 16     | 1    | uint8  | flags: bit 0 = is_played_move, bit 1 = rolled_out, bits 2-5 = search ply (0 = not recorded), bits 6-7 spare |

**Move step packing** (identical to `GAME` played-ply move bytes): each of the 4 `move` bytes packs one checker step as `start_point` in the low 5 bits (0-25) and `pips` in the high 3 bits (1-6): `byte = (start & 0x1F) | ((pips & 0x07) << 5)`. A byte of `0` (pips == 0) is an absent step (bar entry has start 0 but pips ≥ 1, so it is never zero). Non-doubles use ≤ 2 steps; doubles up to 4.

The move is stored **structurally, not as a text notation string**. Notation (`"13/7 8/5"`, hit markers, `(2)` grouping) is a derived display view a consumer renders from the move + player color; the JSON layer (`to_json`) emits a derived `notation` alongside the structured `move` for convenience. `equity` is retained (authoritative; cubeless today, cubeful-capable — not recoverable from the probabilities alone).

Alternatives sorted by equity descending (best first). The played move is marked with `is_played`. Both the writer and the reader cap per decision at `MAX_ALTS_PER_DECISION` (50); `write_eval`'s `num_alts` and the `ALTS` record count MUST agree.

**`rolled_out` and the two-group sort.** A `+`/`++` decision given a per-decision
time budget rolls out the played move and then works down a cheap ranking until
the budget is gone, so the tail of the list carries search equities rather than
rollout equities (`src/eval/ply_preset.h`). `rolled_out` says which is
which, and every rolled-out alternative sorts ahead of every other one — so on
such a decision the equity column stops descending at the boundary, by design.

The bit is only meaningful when the decision's own `shortlisted` bit is set.
Both were spare bits in existing flag bytes, so nothing grew and no version
moved, and an analysis written before budgets existed reads back with
`shortlisted` clear — which is what stops its move list, every move of which
*was* rolled out, from reading as a list of estimates.

**The search ply, and the two-block sort it explains.** `--top-deep keep` ranks
every legal play at the ranking depth, searches the front of that ranking at the
requested depth and leaves the tail where it was; the list is then sorted
deep-block first and only then by equity. So on such a decision a shallow
estimate below the boundary can read numerically HIGHER than the deep best move
above it, and a reader with no per-move depth renders a move list whose tail
appears to beat its own head. Bits 2-5 carry the ply each alternative was
searched at, 1-15, `0` meaning no producer recorded one.

A ply rather than a bit, because a reader has to be able to say how much
shallower the tail is and not only that it is. A ply outside 1-15 is written as
`0`: clamping would record a depth the search did not run at, which is the exact
claim this field exists to prevent.

It needs no decision-level companion, and that is the one way it differs from
`rolled_out` above: `0` is already "not recorded", so a pre-shortlist analysis
reads back as the unrecorded thing it is with nothing else consulted. Spare bits
in an existing flag byte again, so nothing grew, no version moved, and an old
reader masks the two bits it knows and is unaffected.

250 decisions × 5 alts × 17 bytes = **~21 KB**.

---

## CUBE — Cube Decision Analyses

One entry per cube decision point (doubles, take/pass, missed doubles).

**Chunk type:** `0x45425543`, Ancillary

Entry count comes from preceding ANAL's `num_cube_evals`.

**Each entry (28 bytes):**

| Offset | Size | Type     | Field |
|--------|------|----------|-------|
| 0      | 1    | uint8    | game_index |
| 1      | 2    | uint16   | ply_index |
| 3      | 1    | uint8    | type: 0=double_decision, 1=take_pass, 2=missed_double, 3=resign, 4=live_checker |
| 4      | 2    | int16    | no_double_equity (/10000) |
| 6      | 2    | int16    | double_take_equity (/10000) |
| 8      | 2    | int16    | double_pass_equity (/10000) |
| 10     | 2    | uint16   | win [0-10000] |
| 12     | 2    | uint16   | gammon_win [0-10000] |
| 14     | 2    | uint16   | bg_win [0-10000] |
| 16     | 2    | uint16   | gammon_loss [0-10000] |
| 18     | 2    | uint16   | bg_loss [0-10000] |
| 20     | 2    | uint16   | equity_loss [0-60000] |
| 22     | 1    | uint8    | correct_action: 0=no_double, 1=double, 2=take, 3=pass |
| 23     | 1    | uint8    | played_action (same encoding) |
| 24     | 1    | uint8    | ply (analysis ply for this decision; 0 = use ANAL header ply) |
| 25     | 2    | uint16   | take_point [0-10000] (the doubling window; see below) |
| 27     | 1    | uint8    | window_flags: bit 0 = a window is recorded, bit 1 = the verdict searched |

As with EVAL, the blunder `classification` is **not stored** — the JSON layer derives it from `equity_loss`.

**The doubling window** is the pair of edges a book quotes: the *take point*, the taker's threshold in the taker's own winning chances, and the *cash point*, the same threshold seen as the doubler's. Only the take point is stored. `cube_window()` computes one and takes the complement (`cash_point == 1 - take_point`), so a second field could only ever hold a second answer to a question that has one, and the JSON layer derives the cash point on read exactly as the engine does on write.

It went into the three bytes the record already reserved, so nothing grew and no version moved. Presence is a **flag bit** rather than a sentinel value, because 0.0 is a perfectly good take point: an entry written before 2026-09-08 has all three bytes zero, reads as *no window recorded*, and emits no `take_point`/`cash_point`/`window_static` fields at all. Stored analyses are not back-filled — a number nobody produced must not be displayed as though somebody had, which is the rule the `currency` stamp and the normalized equity triple already follow.

`window_static` says the verdict **searched** (cube-ply >= 1), so the edges are a static-formula reading of a decision the cube tree took rather than the tree's own break-even point, and a panel marks them approximate. It is carried rather than derived because a stored analysis records no cube depth. See `docs/plans/archive/2026-08-09-cube/CUBE_CASH_POINT_INVARIANT.md`.

**Cube type=2 (missed_double):** References the checker-move ply where the player should have doubled. The equities show what would have happened had they doubled, and `probs` carry the evaluation behind them when the producer supplied one (all-zero = none). A checker ply holds **one** cube entry, so this type also stands in for the ply's live cube: the JSON layer emits both a `missed_double` and a `cube_decision` block from it, the latter derived exactly as for type=4. The derivation reads `correct_action`, so writers must use a spelling the reader maps to `CUBE_ACTION_DOUBLE` (`"double"`, `"double_take"` or `"double_pass"`); an unmapped one stores as `no_double` and the rebuilt block then contradicts the error record beside it.

**Cube type=3 (resign):** Attached to a resign-game/match ply (action 27/28). `equity_loss` holds the magnitude of the resignation error for classification; `no_double_equity` reuses the slot for the raw signed resign error and `double_take_equity` for the raw take-resign error; `probs` carry the final-position eval when available. Readers that predate this type emit no analysis for resign plies and ignore the entry.

**Cube type=4 (live_checker):** Attached to a **checker** (dice-action) ply rather than a cube ply, so the analysis view can stack the position's live double/take/pass decision above the moves even when doubling was *not* the play. Written only when the player was right to hold; a ply where they should have doubled is `type=2`, which carries the same decision plus the error. It reuses the record: the three equities + `probs` carry the decision, `correct_action` encodes whether the player should double (`double`/`no_double`), and `equity_loss` is `0` (the checker move, not the cube, is where any error is scored). Readers that predate this type ignore the entry.

20 cube decisions × 28 bytes = **560 bytes**.

---

## SIGN — Analysis Signature

**Chunk type:** `0x4E474953`, Ancillary

Optional per-analysis cryptographic signature. It lets an analyser prove it generated an analysis: the holder of a private key signs the canonical payload (below), and anyone with the matching public key can verify it. At most one SIGN per analysis block; it binds to the most recent ANAL.

The format only **carries** the signature. The actual signing and verification (asymmetric crypto, private keys) live with the caller that holds the keys - the API signs after the engine returns results; the frontend or a verifier checks against a trusted public key. SIGN is ancillary, so a reader that does not care about provenance can ignore it and a single signed analysis stays readable by pre-1.3 readers.

**Fixed part (4 bytes):**

| Offset | Size | Type   | Field |
|--------|------|--------|-------|
| 0      | 1    | uint8  | algorithm: 0=none, 1=Ed25519 |
| 1      | 1    | uint8  | key_id_len |
| 2      | 1    | uint8  | public_key_len (32 for Ed25519; 0 if the verifier resolves the key out-of-band) |
| 3      | 1    | uint8  | signature_len (64 for Ed25519) |

**Variable part:** `key_id` (UTF-8 signer identity or fingerprint), then `public_key`, then `signature` - raw bytes, each as long as its length field. All three are bounded by their uint8 length (≤ 255 bytes).

### Canonical signing payload

The exact bytes that get signed are defined by `ogxm::signing_payload(match, analysis_idx)` (see `src/match/ogxm_io.cpp`) - the single source of truth shared by every producer and verifier:

```
payload = "OGXM-ANAL-SIG-v1"
        || SHA-256( concatenated GAME chunk bodies, in order )
        || SHA-256( this analysis's ANAL + EVAL + ALTS + CUBE bytes )
```

This binds the signature to **(a)** the match's actual moves and **(b)** the analysis content, so a signature cannot be transplanted onto a different match nor survive an edit of the evals. The SIGN chunk itself is excluded (it carries the signature, never part of what it signs). MHDR metadata such as player names is excluded, so a rename does not invalidate the signature. The `v1` tag lets the canonicalisation evolve later without colliding with old signatures.

WASM/ctypes callers obtain the payload via `ogxm_signing_payload(json, len, analysis_index, &out_size)`.

Typical size: 4 + ~16 (key_id) + 32 (public_key) + 64 (signature) = **~116 bytes** per signed analysis.

---

## CLCK — Clock Data

Per-ply timestamps encoded with delta compression. Stores when each ply occurred, enabling time-per-move analysis and clock reconstruction.

**Chunk type:** `0x4B434C43`, Ancillary

### Clock Header (20 bytes)

| Offset | Size | Type   | Field |
|--------|------|--------|-------|
| 0      | 4    | uint32 | reserve_ms (initial reserve time per player, milliseconds) |
| 4      | 4    | uint32 | delay_ms (delay time per move) |
| 8      | 4    | uint32 | increment_ms (increment per decision) |
| 12     | 4    | uint32 | start_timestamp (unix seconds, match start) |
| 16     | 1    | uint8  | flags: bit 0 = white_berserk, bit 1 = black_berserk |
| 17     | 3    | uint8[3] | reserved (0) |

### Timestamp Series (delta-encoded)

Immediately after the clock header. One timestamp per ply across the entire match (all games concatenated).

**Encoding (TimeEncoder algorithm):**

The timestamps are delta-encoded and split into LSB/MSB streams for compact storage:

1. **Quantize**: Each timestamp divided by `precision` (stored in header below)
2. **Delta**: Store differences between consecutive quantized timestamps
3. **Split**: Each delta → LSB (bottom `small_bits` bits) + MSB (remaining upper bits)
4. **Pack LSB**: Small bit fields packed into 64-bit words (e.g., 6-bit fields → 10 per uint64)
5. **Pack MSB**: Unary-encoded (run of 1-bits terminated by 0-bit), packed into 64-bit words

**Timestamp series header (9 bytes):**

| Offset | Size | Type   | Field |
|--------|------|--------|-------|
| 0      | 4    | uint32 | length (number of deltas = total_plies - 1) |
| 4      | 1    | uint8  | small_bits (LSB width, typically 6) |
| 5      | 4    | uint32 | precision (quantization divisor, typically 10 for 10ms precision) |

**Followed by:**
- LSB blob: `ceil(length / (64 / small_bits)) × 8` bytes
- MSB blob: variable length (depends on delta magnitudes)

### Size Analysis

For a 300-ply match with 10ms precision and typical thinking times (1-30 seconds):
- Deltas in quantized units: 100-3000 (fits in ~12 bits)
- LSB (6 bits): 300 deltas / 10 per uint64 = 240 bytes
- MSB (unary, ~6 bits avg): ~250 bytes
- Total: 20 + 9 + 240 + 250 = **~520 bytes**

### Clock Reconstruction

To reconstruct the clock state at any ply:
1. Decode the timestamp series
2. Replay from the start using `GameClock` logic: deduct time from the active player based on elapsed time between plies, apply delay reset and increment on decision transitions

---

## VIDO — Video Source and Per-Ply Marks

**Chunk type:** `0x4F444956`, Ancillary

Where a transcription was taken from, and where in that recording each ply
happened. A transcriber watching a stream stamps every ply it enters with the
player clock, which turns the move list into a seek index: click a move to jump
to it, or let the video play and have the analysis follow along.

Written after CLCK, because its marks address plies by (game, ply) and are read
against the already-loaded GAME chunks.

### Header (22 bytes + URL)

| Offset | Size | Type | Field |
|--------|------|------|-------|
| 0 | 1 | uint8 | version (1) |
| 1 | 1 | uint8 | kind: 0=unknown, 1=youtube, 2=twitch, 3=local file |
| 2 | 2 | uint16 | flags: bit 0 = source was live when transcribed |
| 4 | 4 | int32 | offset_ms (see below) |
| 8 | 8 | uint64 | base_wall_ms: unix ms the per-mark wall deltas count from (0 = none) |
| 16 | 2 | uint16 | url_len (≤ 512) |
| 18 | 4 | uint32 | mark_count |
| 22 | url_len | uint8[] | url, UTF-8 |

A **local file** stores its basename only. A path leaks a home directory into a
shareable file, and a browser cannot reopen a video by path anyway. It is also
the one kind whose `url` carries no scheme.

`offset_ms` is the constant shift between the timeline the marks were taken on
(usually a live stream) and the one being played back (usually its archive,
which the broadcaster may have trimmed). It is user-correctable and applies to
every mark, which is why it is stored once here rather than folded into each
`video_ms`: re-syncing must not have to rewrite every mark.

### Marks (14 bytes each)

| Offset | Size | Type | Field |
|--------|------|------|-------|
| 0 | 1 | uint8 | game_index |
| 1 | 2 | uint16 | ply_index |
| 3 | 1 | uint8 | flags: bit 0 = hand-anchored (placed by the re-anchor key, not sampled) |
| 4 | 4 | uint32 | video_ms, player clock as recorded (offset **not** applied) |
| 8 | 4 | uint32 | wall_delta_ms since base_wall_ms (`0xFFFFFFFF` = unknown) |
| 12 | 2 | uint16 | behind_live_s (`0xFFFF` = absent, `0xFFFE` = saturated) |

Marks are **sparse and self-addressing**: only plies entered while a video was
attached carry one, and each names its own ply rather than relying on position,
so a mark cannot silently slide onto a different ply. Unlike CLCK, which must
stay dense.

Three quantities per mark rather than one, because live-stream time is not
durable. `video_ms` is right in the common case; `wall_ms` (as a delta from the
header base, since absolute unix ms does not fit a uint32) survives an encoder
reset that shifts the player clock; `behind_live_s` records the lag behind the
live edge as a drift check, in whole seconds because it is a diagnostic and
never a seek target.

### Writer requirements

Marks are canonical: **one per ply, in (game, ply) order**. A ply has one place
in the recording, and the JSON form (where marks ride inline on the ply they
address) can express nothing else, so a writer handed duplicates keeps the most
recent and sorts. A URL that fails the reader's rules above is dropped rather
than written, so a file's own reader never silently drops it.

### Reader requirements

- Reject and **drop the whole chunk** (loading the match without it) on: an
  unknown `version`, `url_len > 512`, `mark_count` past the match's ply total, a
  chunk length that is not exactly `22 + url_len + 14 × mark_count`, or a URL
  containing a control byte. Marks are a convenience; losing them must never
  cost the transcript.
- **Silently drop** an individual mark whose `(game_index, ply_index)` does not
  address a ply of the loaded match. Correcting or re-transcribing renumbers
  plies, and a stale mark is worth less than the load it would otherwise fail.
- **Drop the URL alone** (keeping the marks and the rest of the chunk) when it
  is not storable: a control byte anywhere in it, or - for any kind except
  `file` - a scheme that is not `https://`. The scheme rule is what makes
  `javascript:` and `data:` unrepresentable whatever wrote the file, and it
  matters because a server accepting OGXM JSON stores it for everyone. A
  transcript that lost the link to its recording is still worth more than one
  that lost its marks too.
- **Which hosts** to load is NOT decided by the format, deliberately: that list
  changes whenever a new source adapter ships, and baking it in would mean every
  deployed reader had to be updated before a new source could be stored. It
  lives with the client that renders (in this repo,
  `app/frontend/static/js/video-url.js`), which re-derives the kind from the host
  rather than believing the chunk's `kind` byte. Treat the URL as untrusted
  input there: the format promises only plain printable text with an https
  scheme.

`VIDO` is outside the SIGN canonical payload, which covers the GAME bodies and
the analysis chunks. Attaching or re-syncing a video therefore neither
invalidates an existing signature nor can be signed over.

---

## Size Budget (typical 7-point match, 300 plies)

| Component | Size |
|-----------|------|
| File Header + End Marker | 28 bytes |
| MHDR | ~47 bytes |
| GAME (5 games, 300 plies) | **~950 bytes** |
| ANAL header | ~45 bytes |
| EVAL (250 decisions) | 5.0 KB |
| ALTS (1250 entries) | ~35 KB |
| CUBE (20 entries) | 560 bytes |
| CLCK (300 plies) | ~520 bytes |
| VIDO (300 marks + URL) | ~4.3 KB |
| CSUM | 48 bytes |
| **Total** | **~42 KB** |

Compare: 42 KB total with compressed plies vs 64 KB with string tables vs 73 KB with inline OGIDs. The game data itself is under 1 KB.

---

## Reanalysis Workflow

Files are small; reanalysis rewrites the entire file. A match can hold multiple analyses (one per model) - re-analyzing with the **same** model replaces that block; analyzing with a **different** model appends a new block.

**Full re-analysis** (e.g., upgrading from 2-ply to 3-ply):
1. Load OGXM into `OgxmMatch`
2. Replace the matching entry in `analyses` (or append a new one) with the new results
3. Save back to binary

**Per-decision re-analysis** (e.g., upgrading a specific blunder to 3-ply):
1. Load OGXM into `OgxmMatch`
2. Update the relevant `OgxmCheckerEval` entry and its alternatives in-memory
3. Recompute `equity_loss` and `classification`
4. Save back to binary

No in-place binary patching needed — the whole file is rewritten.

---

## Security Limits

| Limit | Value |
|-------|-------|
| Max file size | 10 MB |
| Max chunk data | 5 MB |
| Max chunks | 200 |
| Max games | 100 |
| Max plies per game | 1500 |
| Max alts per decision | 50 |
| Max analyses (ANAL blocks) | 16 |
| Max player name | 255 bytes |

---

## In-Memory Representation (C++)

Runtime structs use `std::vector`/`std::string` (not packed). Packed structs are I/O only.

On load, the reader replays ply records to reconstruct positions. The in-memory representation stores both the compact ply data (for re-serialization) and the reconstructed positions (for analysis lookup).

```cpp
struct OgxmPly {
    uint8_t color;         // BG_WHITE or BG_BLACK
    uint8_t action_id;     // 0-31 (see Action ID Table)
    uint8_t moves[4][2];   // [i][0]=start_point, [i][1]=pips_moved (up to 4 steps)
    uint8_t num_moves;     // actual number of checker steps (0 for cube/game actions)
};

struct OgxmGame {
    uint8_t game_index, winner, points_won, flags;
    int8_t initial_board[26]; // signed: +white, -black (or all 0 for default)
    bool is_default_board;
    std::vector<OgxmPly> plies;
};

struct OgxmAlt {
    int16_t equity;
    uint16_t probs[5];   // win, g_win, bg_win, g_loss, bg_loss
    bool is_played;
    uint8_t moves[4][2]; // structured move ([i][0]=start, [i][1]=pips); notation derived
    uint8_t num_moves;
};

struct OgxmCheckerEval {
    uint8_t game_index;
    uint16_t ply_index;
    uint16_t probs[5];
    int16_t best_equity;
    uint16_t equity_loss;      // played_equity = best_equity - equity_loss (derived)
    bool has_missed_double;
    uint8_t expected_alts;     // from binary num_alts (used during load only)
    uint8_t ply = 0;           // per-decision analysis ply (0 = use header ply)
    std::vector<OgxmAlt> alternatives;
    // classification is derived from equity_loss on read, never stored
};

struct OgxmCubeEval {
    uint8_t game_index;
    uint16_t ply_index;
    uint8_t type;              // 0=double, 1=take_pass, 2=missed_double, 3=resign, 4=live_checker
    uint8_t correct_action, played_action;
    int16_t no_double_eq, double_take_eq, double_pass_eq;
    uint16_t probs[5];
    uint16_t equity_loss;
    uint8_t ply = 0;           // per-decision analysis ply (0 = use header ply)
};

struct OgxmSignature {
    uint8_t algorithm = 0;              // 0=none, 1=Ed25519
    std::string key_id;                 // signer identity / fingerprint (optional)
    std::vector<uint8_t> public_key;    // raw public key (32 for Ed25519; empty if out-of-band)
    std::vector<uint8_t> signature;     // raw signature (64 for Ed25519)
    bool has_value() const { return algorithm != 0 && !signature.empty(); }
};

struct OgxmAnalysis {
    uint8_t ply;
    uint32_t timestamp, duration_ms;
    std::string model_id;
    std::vector<OgxmCheckerEval> checker_evals;
    std::vector<OgxmCubeEval> cube_evals;
    OgxmSignature signature;            // optional; default algorithm 0 = unsigned
};

struct OgxmClock {
    uint32_t reserve_ms, delay_ms, increment_ms;
    uint32_t start_timestamp;
    uint8_t flags;  // bit 0 = white_berserk, bit 1 = black_berserk
    std::vector<uint32_t> timestamps;  // decoded absolute timestamps per ply
};

struct OgxmVideoMark {
    uint8_t game_index;
    uint16_t ply_index;
    uint32_t video_ms;             // player clock as recorded (offset_ms not applied)
    uint64_t wall_ms = 0;          // unix ms the ply was entered (0 = unknown)
    int32_t behind_live_ms = -1;   // lag behind the live edge (<0 = absent)
    bool hand_anchored = false;
};

struct OgxmVideo {
    std::string url;               // or a bare filename for kind = file
    uint8_t kind = 0;
    bool is_live = false;
    int32_t offset_ms = 0;
    std::vector<OgxmVideoMark> marks;   // sparse, in (game, ply) order
};

struct OgxmMatch {
    uint16_t match_length;
    uint8_t flags, result, source;
    uint16_t white_score_final, black_score_final;
    uint32_t timestamp;
    std::string player_white, player_black;
    std::vector<OgxmGame> games;
    std::vector<OgxmAnalysis> analyses;    // zero or more, one per model; [0] is primary
    std::optional<OgxmClock> clock;        // at most one
    std::optional<OgxmVideo> video;        // at most one
};
```

---

## C++ API

```cpp
namespace ogxm {

enum class IOResult { SUCCESS=0, /* error codes matching OGXF pattern */ };

// Binary I/O
IOResult load(OgxmMatch* match, const uint8_t* data, size_t size);
IOResult load_file(OgxmMatch* match, const char* path);
IOResult save(const OgxmMatch* match, std::vector<uint8_t>* out);
IOResult save_file(const OgxmMatch* match, const char* path);

// JSON conversion (single implementation for all consumers)
std::string to_json(const OgxmMatch* match);
IOResult from_json(OgxmMatch* match, const char* json, size_t len);

// Canonical bytes an analyser signs / a verifier checks for analyses[idx]
// (empty if idx is out of range). Single source of truth for SIGN.
std::vector<uint8_t> signing_payload(const OgxmMatch* match, size_t analysis_idx);

// WASM exports (extern "C")
const char* ogxm_parse(const uint8_t* data, uint32_t size);
uint8_t* ogxm_serialize(const char* json, uint32_t len, uint32_t* out_size);
uint8_t* ogxm_signing_payload(const char* json, uint32_t len,
                              uint32_t analysis_index, uint32_t* out_size);
void ogxm_free(void* ptr);
}
```

All consumers (JS via WASM, Python via ctypes) call `ogxm_parse()` to get JSON, work with JSON natively, then call `ogxm_serialize()` to get binary back. See [`OGXM_V1_JSON_SPEC.md`](OGXM_V1_JSON_SPEC.md) for the complete JSON schema.

---

## Provenance

The GAME chunk's ply encoding descends from an earlier Python match compressor (compressor id 2). The C++ implementation in `src/match/` is the canonical one, and is what the three surfaces above all run.

---

## Conformance checklist

An independent implementation should pass all of these:

1. **Binary round-trip:** match → binary → match, every field equal.
2. **JSON round-trip:** match → JSON → match, every field equal.
3. **Ply encoding:** encode and decode all 21 dice combinations and every cube action, verify each.
4. **Position reconstruction:** replay plies from the initial board, compare against known positions.
5. **Checksum:** corrupt one byte, confirm the reader rejects the file.
6. **Ancillary stripping:** remove the analysis chunks, confirm the GAME data still loads.
7. **Size:** a large match (15 games, 800 plies, full analysis) stays under 100 KB.
