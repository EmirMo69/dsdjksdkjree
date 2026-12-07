# OGXM v2 Format Specification

**Status:** Normative, version 2.3. Implemented in `src/match/ogxm2_*`, and
the format every OGXM writer in the reference implementation produces. It
supersedes v1.6 ([`OGXM_V1_FORMAT_SPEC.md`](OGXM_V1_FORMAT_SPEC.md)), which is
frozen: a v1 file is still read, through the conversion of 13.8, and never
written.

**Licence:** this specification is licensed under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Anyone may implement
it, in software under any licence, commercial or not, without royalty or
permission: attribution is owed by a copy or adaptation of this document, never
by an implementation of the format.

OGXM (OpenGammon eXtensible Match) stores a backgammon match as the moves that
were played, plus any number of engine analyses of those moves. This document
specifies the container, the record grammar, every section, enum and limit, and
the replay rules a reader needs to reconstruct positions. It does not assume
knowledge of OGXM v1.

The binary file is the interchange format: it is what is stored, sent and
exchanged. Sections 1-12 are everything a reader or writer needs. The JSON
projection the reference implementation uses internally is in Appendix A.

---

## Overview

A file is a header, a sequence of sections in a fixed order (2.4), and an end
marker:

```
+-------------------+
| File header  16 B |  magic, version, min reader version, file size   2.1
+-------------------+
| MTCH              |  match metadata                                  4
| GAME  x games     |  one per game: game record + its plies           5
| ANAL              |  \
| DECS              |   } analysis block, repeated per analysis        6-8.1
| SIGN  (optional)  |  /
| CLCK  VIDO  ANNO  |  clock, video, annotations (each optional)       8
| MSIG  (optional)  |  signatures over the match itself                8.6
| CSUM              |  checksum over everything before it              8.5
+-------------------+
| "END!"        4 B |                                                  2.3
+-------------------+
```

Every section is a 9-byte header (type, payload length, CRITICAL flag) followed
by its payload (2.2).

| Section | Critical | Count | Shapes | Contents | Spec |
|---|---|---|---|---|---|
| `MTCH` | yes | 0-1 | Match, Combined | match length, variant, player names, rules, cube limit, starting and final score, result, source, times | 4 |
| `GAME` | yes | 0-`MAX_GAMES` | Match, Combined | game record (winner, points, last-game flag, initial board and cube, termination), then the game's plies: dice rolls with checker steps, cube actions, resignations, edits | 5 |
| `ANAL` | Analysis shape only | 0-`MAX_ANALYSES` | Analysis, Combined | one analysis run: id, match digest, producer, engine and model, default search level, engine settings, coverage | 6 |
| `DECS` | Analysis shape only | 1 per `ANAL` | Analysis, Combined | the run's decisions by `ply_ref`: checker (ranked alternatives), cube, resign, roll (luck) | 7 |
| `SIGN` | no | 0-1 per `ANAL` | Analysis, Combined | a signature over the moves and that analysis | 8.1 |
| `CLCK` | no | 0-1 | Match, Combined | clock settings and elapsed time per ply | 8.2 |
| `VIDO` | no | 0-1 | Match, Combined | source video URL and the video time of each marked ply | 8.3 |
| `ANNO` | no | 0-1 | any | notes, key/value pairs and board drawings (arrows, highlights) on the match, a game, a ply, a decision or an alternative | 8.4 |
| `MSIG` | no | 0-`MAX_MATCH_SIGNATURES` | Match, Combined | a signature over `MTCH`, the moves and dice, and optionally the clock: attests that the match was not altered | 8.6 |
| `CSUM` | yes | 0-1 | any | CRC32 or SHA-256 of the file up to this section | 8.5 |

Inside the sections, records nest as follows (3.2 framing unless noted):

```
MTCH   match record
GAME   game record
       ply ...                      table-framed, 5.1
         extras                     optional
ANAL   analysis record
         level                      6.4
           rollout                  6.2
         dials                      6.3
DECS   decision ...                 one per (ply_ref, kind)
         CHECKER: alternative ...   7.2, each with an optional level
         CUBE | RESIGN | ROLL       optional level
SIGN   signature record
CLCK   fixed layout                 8.2
VIDO   fixed layout                 8.3
ANNO   annotation ...
         drawing ...                8.4.3
MSIG   match signature record
CSUM   checksum record
```

---

## 0. Conventions

- MUST, MUST NOT and MAY are used as in RFC 2119.
- **Hard error**: the reader rejects the whole file, and a writer refuses to
  produce it (I6).
- **Dropped**: the reader discards the named section, record or field and
  continues loading. Only `CLCK` and `VIDO` content is ever dropped: a whole
  body, or one `VIDO` mark or URL (8.2, 8.3).
- "Bit N" of a record means presence-mask bit N (3.2).
- References such as "5.4.1" are section numbers in this document.

---

## 1. Design invariants

These rules hold for every section except where X1 says otherwise. Section 13
lists a test for each.

**I1. A record frames itself.** A record's extent is determined by the record
alone. There are two framing conventions:

1. **Length-prefixed** (3.2): every record except the ply.
2. **Table-framed** (5.1): the ply, whose length follows from its action byte.

A section's length frames its payload, and walking the section's records MUST
end exactly at the payload end. A record count is never taken from another
section.

**I2. One ply address.** A ply is identified by `ply_ref`: its 0-based ordinal
among all recorded plies of the match, in file order, across all games. Every
section that refers to a ply uses `ply_ref`, except `VIDO` (X1).

**I3. One presence mechanism.** Optional fields are signalled by a presence
mask, and an absent field occupies zero bytes. There are no sentinel values. The
two exceptions:

- a **flag** (3.3) has no payload; its presence bit is its value, so absent
  means `false`;
- the ply's step array (5.1) is terminated by a zero byte, which can never be a
  valid step.

**I4. No derivable data.** A value computable from other values in the file is
not stored. The only exceptions are the verified values of section 11.

**I5. One encoding per quantity kind** (3.3).

**I6. Symmetric enforcement.** A writer enforces every rule its reader enforces
and never emits a file a conforming reader would reject.

**I7. Unknown content is preserved.** A reader that does not recognise a
presence bit, an enum value, an action id or a section skips it and, when
re-serialising, reproduces it byte for byte.

**X1. `CLCK` and `VIDO` have fixed-layout bodies.** They are ordinary sections
(framed by 2.2, ordered by 2.4), but their payloads use the fixed layouts of 8.2
and 8.3 instead of the record framing of 3.2. Within them:

- the body is sized by the section length, not walked as records (I1);
- `VIDO` addresses a ply by `(game_index, ply_index)` (I2);
- flag bytes, reserved bytes and the sentinels `0xFFFF`, `0xFFFE`, `0xFFFFFFFF`
  and `base_wall_ms = 0` are used (I3);
- `start_timestamp` is uint32 Unix seconds, `behind_live_s` whole seconds, and
  durations are fixed-width integers (I5);
- `CLCK`'s flags byte is carried whole; `VIDO`'s unassigned flag bits are
  written 0 and ignored (I7);
- `VIDO`'s URL has a uint16 length prefix (3.4);
- `VIDO` is extended through its `version` byte, `CLCK` only by defining a new
  section type (12).

An invalid `CLCK` or `VIDO` body is dropped; the match still loads.

---

## 2. Container

All integers are **little-endian**. Records are serialised field by field in
the order this document gives.

### 2.1 File header (16 bytes)

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 4 | magic | ASCII `"OGXM"` |
| 4 | 2 | version_major | 2 |
| 6 | 2 | version_minor | the lowest minor version that defines every field, rule and enum value the file uses: 3 when it holds a decision whose placement 2.3 adds (7: an illegal play's, a forfeit's `RESIGN`), `ANAL.met` (6.6), the `cubeless_match` currency (9.10) or a `CLCK` rule or grant (8.2); else 2 when a game ends on a pending double (5.4.5); else 1 when `MTCH` holds a field of 4 bits 12-25; else 0 |
| 8 | 2 | min_reader_major | 2 |
| 10 | 2 | min_reader_minor | the lowest minor whose reader loads the file: 3 when it holds a decision whose placement 2.3 adds (7), which a 2.2 reader refuses; else 2 when a game ends on a pending double (5.4.5), which a 2.1 reader refuses; else 0. The other 2.3 additions are skipped or preserved by a 2.2 reader and do not raise it |
| 12 | 4 | file_size | total bytes, including this header and the end marker |

A reader whose version is below `(min_reader_major, min_reader_minor)` MUST
reject the file before parsing further. v1 readers perform this check, so
`min_reader_major = 2` makes them fail cleanly.

### 2.2 Section header (9 bytes)

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | type: four ASCII characters, stored in order (e.g. `"MTCH"`) |
| 4 | 4 | payload length, excluding this header |
| 8 | 1 | flags: bit 0 = CRITICAL; bits 1-7 MUST be 0 |

An unknown section with CRITICAL set is a hard error. An unknown section without
it is skipped and preserved verbatim (I7).

Sections written CRITICAL: `MTCH`, `GAME`, `CSUM`, and in Analysis shape (2.5)
`ANAL` and `DECS`. All others are written ancillary. A section this document
defines whose CRITICAL bit differs from this rule is a hard error.

### 2.3 End marker (4 bytes)

ASCII `"END!"`, at offset `file_size - 4`.

### 2.4 Section order

1. `MTCH`, if present.
2. `GAME` sections, in game order.
3. Zero or more analysis blocks, each `ANAL` followed by its `DECS` and
   optionally its `SIGN`.
4. `CLCK`, `VIDO`, `ANNO`, in any order, except that `CLCK` precedes `VIDO`.
5. Zero or more `MSIG` sections.
6. `CSUM`, immediately before the end marker.

Hard errors: any other order; a second `MTCH`, `CLCK`, `VIDO`, `ANNO` or
`CSUM`; an `ANAL` not followed by its `DECS`; a `DECS` or `SIGN` with no `ANAL`
before it; a `GAME` in a file with no `MTCH`; an `MSIG` in a file with no
`MTCH` or no `GAME`. `DECS` and `SIGN` belong to the nearest preceding `ANAL`,
by adjacency, never by index.

### 2.5 File shapes

| Shape | Sections | Use |
|---|---|---|
| **Match** | `MTCH` + `GAME`... | a match with no analysis |
| **Analysis** | `ANAL` + `DECS` (+ `SIGN`), with `match_digest` set | an analysis stored apart from its match |
| **Combined** | both | the normal stored and exported form |

An Analysis-shape file identifies its match by `match_digest` (6.1). `CLCK`,
`VIDO` or `MSIG` in an Analysis-shape file is a hard error.

A file with no CRITICAL `MTCH`, `GAME`, `ANAL` or `DECS` section is a hard
error. This is why `ANAL` and `DECS` are CRITICAL in Analysis shape: a reader
without analysis support must fail rather than report an empty match. The
CRITICAL bit is in the section header, which no digest covers (8.1.1).

### 2.6 Streams

An **OGXM stream** holds many files in one: zero or more complete v2 files back
to back, with no stream header, index or padding. Each member delimits itself
by its `file_size` (2.1) and `END!` (2.3), so `cat a.ogxm b.ogxm > s.ogxms`
writes a valid stream, and a well-formed one (S3) when every input carries
`CSUM`. The extension is `.ogxms`, and `.ogxms.zst` for a zstd-compressed stream
(any level, `--long` allowed). The media types `application/vnd.ogx.ogxm` for a
file and `application/vnd.ogx.ogxm-stream` for a stream are informal.

- **S1. Each member is a whole, valid file,** read and verified exactly as it
  would be standalone. Members are independent: none refers to another by its
  position in the stream.
- **S2. Members may be of any shape (2.5).** A producer SHOULD keep one shape
  per stream. An Analysis-shape member binds to its match by `match_digest`
  (6.1), never by stream position.
- **S3. A stream writer MUST include `CSUM` in every member.** A stream has no
  outer checksum, so a member's own is what tells a corrupt member from a valid
  one. A reader still accepts a member without it, as it would the same file
  standalone (S1).
- **S4. Truncation is not corruption.** A member is *framed* when its 16-byte
  header is whole, its magic is `OGXM`, its `version_major` is at least 2, and
  `20 <= file_size <= MAX_FILE_SIZE`; a member that is not framed, or whose
  `END!` is not at `file_size - 4`, is corrupt. A trailing member that is
  framed but shorter than its `file_size`, or trailing bytes fewer than the
  16-byte header, make a truncated stream: the reader reports it and yields
  every complete member before it, so a cancelled download still reads. A
  corrupted `file_size` that stays in bounds cannot be told from truncation in
  the last member; in any other member it shows as a bad `END!` or `CSUM`, or
  as a verified member further on (S5).
- **S5. Resynchronisation is optional for readers.** After a member fails, a
  reader MAY scan forward for the next `OGXM` magic whose member is framed and
  loads with a verified `CSUM` of a known algorithm, and resume there,
  reporting the byte range it skipped. A candidate without `CSUM` is never
  resumed at, since the magic can occur inside a string. A strict reader stops
  at the first failure instead.

Member limits are those of a single file (10). A stream has no size limit. A v1
file is not a stream member: its end marker is not where S4 looks for one.

---

## 3. Primitives

### 3.1 Varint

Unsigned LEB128: seven bits per byte, least significant group first, high bit
set on every byte but the last.

- **V1.** A varint is at most 32 bits (5 bytes) unless stated otherwise. The
  64-bit exceptions (at most 10 bytes) are `presence_mask` (3.2) and the
  `Instant` kind (3.3).
- A varint whose value exceeds its width, or whose last byte is `0x00` after a
  continuation byte (an overlong encoding), is a hard error.
- **V2.** A presence mask has at most 64 bits. A record that runs out of bits is
  extended by a nested record at its last free bit.

No v2.0 field is a signed varint. A future one uses zigzag encoding,
`(n << 1) ^ (n >> 31)`, then LEB128.

### 3.2 Record framing

Every record except the ply, including every nested record, is:

```
varint  record_length      bytes that follow, excluding this varint
varint  presence_mask      bit i set = optional field i present
        <mandatory fields, in the order the record defines>
        <present optional fields, in ascending bit order>
```

A reader decodes the fields it knows, then continues at the byte after
`record_length`. Decoding a known field past the record's end is a hard error.
If every set mask bit is known, the fields MUST end exactly at the record end.

**Defaults are not written.** Where this document gives an absent field a value
in the field's own domain (`initial_cube_value` "Absent = 1",
`initial_cube_owner` "Absent = centred", `initial_board`, `score_start`), a
field holding that value MUST NOT be written, and a reader rejects it. The byte
round trip of 13.4 depends on each value having one encoding. The same holds
for `auto_doubles = 0`, `covers = 0`, a `CUBE` `currency` equal to the block's,
and any count-prefixed list written empty (`alternatives`, `sources`,
`drawings`, `extras.steps`).

**Unknown fields.** Presence bits are assigned in ascending order (12), so the
fields of bits a reader does not know form one contiguous run at the end of the
record. A reader MUST keep that run and those mask bits and write both back
when re-serialising.

**Unknown `DECS` kind.** A decision record (7) whose `kind` the reader does not
know is preserved whole: everything after `kind` is the unknown run, and the
record is written back unchanged.

### 3.3 Scalar encodings

| Kind | Encoding | Range | Precision |
|---|---|---|---|
| Flag | no payload; the presence bit is the value | absent = false | |
| Probability | uint16 | [0, 10000] | 1e-4 |
| Probabilities | five Probability values: win, gammon win, backgammon win, gammon loss, backgammon loss | | |
| Equity | int32, 1e-6 units | [-2147.483648, +2147.483647] | 1e-6 |
| Equity loss | uint32, 1e-6 units | [0, 4294.967295] | 1e-6 |
| Duration | varint (32-bit), milliseconds | [0, 4294967295] | 1 ms |
| Instant | varint (64-bit), Unix milliseconds | | 1 ms |
| Point | uint8, 0-25 (5.4.1) | | |
| Drawing point | uint8, 0-27: a Point, or 26 = White's borne-off tray, 27 = Black's. Used only in drawings (8.4.3) | | |
| Match points | varint (32-bit) | | |
| String | varint byte length, then UTF-8 bytes | at most `MAX_STRING` bytes | |
| Identifier | 16 raw bytes (UUID) | | |
| Digest | 32 raw bytes (SHA-256) | | |
| Board | 26 × int8 (5.4.1) | | |
| Rating | varint (32-bit), hundredths of a rating point: 1523.47 is 152347 | [0, 42949672.95] | 0.01 |

"Probability" covers any value on [0, 1]: a win probability, a take point, a
cube-efficiency ratio. The probabilities in `Probabilities` are cumulative:
gammon win includes backgammon win, and likewise for losses.

### 3.4 Strings

Every string is varint-length-prefixed UTF-8, except `VIDO`'s URL (X1). Invalid
UTF-8 in a varint-prefixed string is a hard error on read and on write; `VIDO`'s
URL follows 8.3.

### 3.5 JSON

The binary format is the interchange format. The JSON projection used inside
the reference implementation is specified in Appendix A; an implementation that
only reads and writes files does not need it.

---

## 4. `MTCH` (critical, at most one)

One record. Mandatory fields, in order: `match_length` (varint, 0 = money
session), `variant` (varint, 9.1).

<!-- ogxm-schema:fields:Mtch -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `white_name` | string |
| 1 | `black_name` | string |
| 2 | `rules` | varint bitfield, 9.2 |
| 3 | `cube_limit` | varint: the highest cube value allowed, as the value itself. Absent = no limit |
| 4 | `score_start` | two varints, White then Black: the score before the first recorded game |
| 5 | `score_final` | two varints, White then Black. Verified (section 11) |
| 6 | `result` | varint, 9.3. Present only when the score does not decide it: in a match, a player whose final score (M8) reaches `match_length` has won, and that result is never stored. Absent otherwise = unfinished |
| 7 | `source` | varint, 9.4 |
| 8 | `started_at` | instant |
| 9 | `completed_at` | instant |
| 10 | `player_seat` | varint, 9.5: the seat a human occupied |
| 11 | `crawford_before_start` | flag: the Crawford game was played before the first recorded game |
| 12 | `event` | string, at most 120 bytes: the event's name without its year (`Nordic Open`, `Daily Arena`) |
| 13 | `event_year` | varint: the event's year. Only with `event` |
| 14 | `date_precision` | varint, 9.27: `started_at` is known only to the day, month or year, and holds that period's first instant, 00:00 UTC. Only with `started_at` |
| 15 | `stage` | string, at most 60 bytes: the stage within the event, free text (`Final`, `Swiss round 5`) |
| 16 | `round` | varint, 1-99: the round as an ordinal, beside the stage's prose |
| 17 | `table` | string, at most 24 bytes: the table within the event |
| 18 | `city` | string, at most 80 bytes: where the match was played |
| 19 | `country` | string: an ISO 3166-1 alpha-2 code, two upper-case ASCII letters |
| 20 | `event_url` | string, at most 512 printable ASCII bytes beginning `https://`: the event's own page |
| 21 | `site` | string, at most 253 bytes of `a-z`, `0-9`, `-` and `.`: the host name of the platform the match was played on (`opengammon.com`). Scopes `match_ref` and every `user_id` |
| 22 | `match_ref` | string, at most 64 bytes of `A-Z`, `a-z`, `0-9`, `.`, `_` and `-`, and neither `.` nor `..`: the platform's own id for the match. Only with `site` |
| 23 | `white_profile` | nested record, 4.1: White beyond the name |
| 24 | `black_profile` | nested record, 4.1: Black beyond the name |
| 25 | `rated` | flag: the match counted for the platform's rating. Absent = not rated, or not known |

<!-- /ogxm-schema -->

The number of games and plies is not stored (I4).

Bits 12-25 are the **match context**, new in 2.1: the event (12-20), the
platform the match was played on (21, 22), the players beyond their names (23,
24) and whether it was rated (25). Each is a hard error on read and on write
when:

- a string among them is empty or longer than its cap, or has a byte outside
  its stated set;
- `country` (here or in a `player` record) is not two upper-case ASCII letters;
- `event_url` does not begin `https://`;
- `round` is outside 1-99;
- `match_ref` is `.` or `..`. With `site`'s own set, this is what makes
  `<site>_<match_ref>` safe as a file name;
- `match_ref`, or a `player` record's `user_id`, is present without `site`. A
  platform id without its platform means nothing; a `player` record holding
  only `country`, `kind` or a rating needs no `site`, since a transcribed match
  has players but no platform;
- `event_year` is present without `event`;
- `date_precision` is present without `started_at`, or `started_at` is not the
  first instant (UTC) of its day, month or year. An unknown `date_precision`
  value is not checked (I7);
- `player_seat` names a seat whose `player` record has a `kind` other than
  human.

The player's name stays in `white_name` and `black_name`; a `player` record
never repeats it. `description`, a moderated prose field edited after the fact,
is not a match fact: it belongs in `ANNO` at match scope.

### 4.1 `player` nested record

<!-- ogxm-schema:fields:Player -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `user_id` | string, at most 64 bytes: the platform's stable user id, scoped by `MTCH.site`. Never an email address or a login name that can change |
| 1 | `rating` | rating: the player's rating before the match (4.2) |
| 2 | `rating_system` | string, at most 32 bytes of `a-z`, `0-9` and `-`: the system `rating` is on (`opengammon`, `fibs`, `elo`). Present exactly when `rating` is |
| 3 | `country` | string: an ISO 3166-1 alpha-2 code, two upper-case ASCII letters |
| 4 | `kind` | varint, 9.28 |

<!-- /ogxm-schema -->

A `player` record with no field is a hard error (3.2), as is `rating` without
`rating_system` or the reverse. A player has one typed rating: a platform
keeping two (a house rating and an Elo) picks one, and the other is an `ANNO`
`x-` key. A claimed rating in a transcribed match is an `ANNO` key as well.

### 4.2 Match facts

A field of `MTCH` records a fact about the match, fixed by the time the match
is complete. `match_digest` (6.1) covers every `MTCH` field and an analysis
binds to it, so a value learned after the match would change the digest under
an analysis that already exists. `rating` is therefore the rating **before** the
match. A post-match rating or a rating change is not a match fact and is not
typed; a consumer derives it from the player's next match or reads it from the
platform.

---

## 5. `GAME` (critical, one per game)

The payload is one game record, followed by the game's ply records up to the
end of the payload. The game record has no mandatory fields.

<!-- ogxm-schema:fields:Game -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `winner` | varint, 9.6. Absent = the game has no winner: unfinished, or settled at zero |
| 1 | `points_won` | varint. Present exactly when `winner` is, except for a money-session settlement (5.4.5) |
| 2 | `is_last_game` | flag: the game was announced as the last of the session or match, so no game follows it |
| 3 | `initial_board` | board. Absent = the variant's opening position (5.2) |
| 4 | `initial_cube_value` | varint. Absent = 1 |
| 5 | `initial_cube_owner` | varint, 9.5. Absent = centred |
| 6 | `auto_doubles` | varint: automatic doubles applied before the first ply (5.3) |
| 7 | `termination` | varint, 9.7. Absent = not recorded, or unfinished |

<!-- /ogxm-schema -->

The game's index is its `GAME` section's ordinal. Its ply count and the seat
that moved first follow from the plies.

**The Crawford game is derived, not stored.** In a match whose `rules` has the
Crawford bit, it is the first game at whose start one player's score (M8) is
`match_length - 1`, unless `crawford_before_start` says that game was played
before the first recorded one. Every later game is post-Crawford.

### 5.1 Ply record

```
ply    := b0
          steps[ move_bytes(action) ]
          [ extras ]                     present iff b0.has_extras

extras := varint  length                 bytes that follow, excluding this varint
          varint  presence_mask
                  <present optional fields, in ascending bit order>
```

#### The first byte

```
  bit   7            6      5  4  3  2  1  0
      +------------+------+-----------------+
  b0  | has_extras | seat |     action      |
      +------------+------+-----------------+
```

| Bits | Field | Values |
|---|---|---|
| 0-5 | `action` | 0-63, table in 9.14. 63 means the real action id is `extras` bit 7, which is then required and at least 64 |
| 6 | `seat` | who acted: 0 White, 1 Black (the Seat enum, 9.5); on `set position` and `cube set`, the side on roll (M2); on a marker (24, 25, 26, 30), always 0 |
| 7 | `has_extras` | 1 if an `extras` block follows the steps |

#### The steps

`move_bytes(action)` is 2 for a non-double roll (actions 0-20 that are not
doubles), 4 for doubles, and 0 for every other action.

A **step** is one byte and moves one checker:

```
  bit   7  6  5   4  3  2  1  0
      +---------+---------------+
      |  pips   |     from      |
      +---------+---------------+
```

`from` is a Point (0-25, 5.4.1) and `pips` the die value used (1-6). This is the
only place a Point is packed into 5 bits. A non-zero step with `from` above 25
or `pips` of 7 is a hard error.

Since `pips` is never 0, a zero byte is never a step. The steps of a dice action
are **zero-terminated within `move_bytes`**: a reader reads step bytes until it
has read `move_bytes` of them or has read a zero byte. So a full move has no
terminator, a one-die play of a non-double is one step plus the terminator, and
a dance (no legal move) is the terminator alone. Steps are applied in stored
order (M3).

#### The `extras` block

Record framing as in 3.2, with no mandatory fields:

<!-- ogxm-schema:fields:Extras -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `dice` | two uint8, each 1-6, first die then second: the roll behind an illegal play (5.4.7) |
| 1 | `resign_value` | varint, 9.8 |
| 2 | `cube_value` | varint: the cube value set by `cube set` |
| 3 | `illegal` | flag: the recorded play was illegal and `board` holds the correction (5.4.7) |
| 4 | `settle_value` | equity: the settlement in points, cube included, from the ply's seat's view; positive means that seat receives it |
| 5 | `steps` | varint count, then that many step bytes, for an action with `move_bytes = 0` |
| 6 | `board` | board, e.g. the position set by `set position` |
| 7 | `action_ext` | varint: the real action id when `action = 63` |
| 8 | `cube_owner` | varint, 9.5: the cube's owner after `cube set`. Absent = centred |

<!-- /ogxm-schema -->

Each field belongs to the actions of 9.14 that name it: `resign_value` is
required on `resign game` and `resign match`, `cube_value` on `cube set`,
`settle_value` on `settle`, `board` on `set position`, and `action_ext` on
action 63. `cube_owner` is allowed only on `cube set`. `dice` and `illegal` are
allowed only on `set position`, and `illegal` requires both `dice` and `board`.
Any of these fields on another assigned action (9.14) is a hard error, as is
`steps` on a dice action (0-20) and `has_extras` with an empty presence mask. A
ply carries no annotation; `ANNO` addresses it by `ply_ref` (8.4).

Two step-array encodings exist, and they MUST NOT be confused:

| Where | Encoding |
|---|---|
| the steps of a dice action | zero-terminated within `move_bytes` |
| `extras` bit 5, alternative record (7.2) | varint count, then that many step bytes |

#### Unknown actions

- **P1.** An action id added after v2.0 has `move_bytes = 0` and carries any
  payload in `extras`, unless `min_reader_minor` rises with it (12).
- **P2.** A reader treats an action id it does not recognise as having
  `move_bytes = 0`.

An unknown action is therefore always one byte plus its `extras` block, if any.

#### Worked examples

Points are absolute (5.4.1): White's 8-point is 17 and its 6-point 19; Black's
N-point is N. A step byte is `pips << 5 | from`.

| Ply | Bytes | Reading |
|---|---|---|
| White opens 31, 8/5 6/5 | `02 71 33` | action 2 (roll 1-3), White. Steps `3<<5 \| 17` (17 to 20) and `1<<5 \| 19` (19 to 20) |
| Black rolls 66, 24/18(2) 13/7(2) | `54 D8 D8 CD CD` | action 20 (6-6) with seat bit `0x40`. Four steps, no terminator |
| White rolls 66 and dances | `14 00` | action 20, White. The terminator alone |
| White, on the bar, enters with the 2 of 5-2 and cannot play the 5 | `09 40 00` | action 9 (roll 2-5), White. Step `2<<5 \| 0` (bar to point 2), then the terminator |
| Black doubles | `55` | action 21, Black |
| White takes | `16` | action 22, White |
| White's illegal 31 corrected by a set-position | `DF 1D 49 03 01`, then 26 board bytes | action 31 with `has_extras`, seat Black: the side on roll in the board it sets (M2). `extras` length 29, mask `0x49` (bits 0, 3, 6): dice 3-1, `illegal`, the corrected board |

### 5.2 The opening position

An absent `initial_board` means the opening position of `MTCH.variant`. As a
board (5.4.1), listing only non-zero entries:

<!-- ogxm-schema:opening -->

| Variant | White (+) | Black (−) |
|---|---|---|
| 0 backgammon | 1: 2, 12: 5, 17: 3, 19: 5 | 24: 2, 13: 5, 8: 3, 6: 5 |
| 1 nackgammon | 1: 2, 2: 2, 12: 4, 17: 3, 19: 4 | 24: 2, 23: 2, 13: 4, 8: 3, 6: 4 |
| 2 hypergammon | 1: 1, 2: 1, 3: 1 | 24: 1, 23: 1, 22: 1 |
| 3 longgammon | 1: 15 | 24: 15 |

<!-- /ogxm-schema -->

Black's entries are stored negated. Every file with a `GAME` also has `MTCH`
before it (2.4), so the variant is always known.

### 5.3 Auto-doubles

An automatic double on a tied opening roll is recorded only by `GAME` bit 6. It
is not a ply and consumes no `ply_ref`. The tied rolls are not stored.

The game's starting cube value is `initial_cube_value` doubled once per
auto-double: both fields absent is a centred 1, `auto_doubles = 2` alone a
centred 4. A writer MUST record auto-doubles in bit 6, not fold them into
`initial_cube_value`. `initial_cube_owner` is the owner after auto-doubles.

### 5.4 Replay

The format stores moves, not positions, so the replay rules are normative.
The `score_final` check (11), A4 and A5 (7.3) and `match_digest`
(6.1) all depend on them.

#### 5.4.1 The board

- **M1.** A board is 26 signed bytes indexed by absolute point: positive counts
  are White's checkers, negative counts Black's. Index 0 is White's bar, 25
  Black's bar, 1-24 the points. A side whose entries sum to `n` in magnitude has
  `N - n` checkers borne off, where `N` is the variant's checkers per side (15;
  3 for hypergammon).

This is the board of `GAME` bit 3 and `extras` bit 6, and the numbering
of the Point kind.

| | White | Black |
|---|---|---|
| Bar | 0 | 25 |
| Moves toward | 25 (increasing) | 0 (decreasing) |
| Home board | 19-24 | 1-6 |
| Enters from the bar on | 1-6 | 19-24 |
| Destination of a step | `from + pips` | `from - pips` |
| Bears off when | `from + pips >= 25` | `from - pips <= 0` |

This table governs where any other document in this repository disagrees.

#### 5.4.2 Turn order

- **M2.** A ply's seat is the player who acted, except on the two edits: a
  `set position` or `cube set` ply's seat is the side on roll in the position it
  leaves. So an illegal play (5.4.7) is made by the other seat. A marker's seat
  bit is 0, and 1 is a hard error.

  | After | On roll next |
  |---|---|
  | a dice action, or `pass` | the opponent, except after an unplayed roll (5.4.5), which the game's ending follows |
  | `double` | the opponent, to respond |
  | `take` | the doubler |
  | `beaver` | the doubler, who may `raccoon` before rolling |
  | `raccoon` | the doubler |
  | `set position` | the ply's seat |
  | `cube set` | the ply's seat |
  | an ending of M7 | nobody: the game is over |

  `take`, `drop` and `beaver` are legal only while a double is pending, and
  answer it; `raccoon` is legal only directly after a `beaver`, from the
  doubler. `beaver` and `raccoon` also need their `MTCH.rules` bit (9.2). No
  other action may occur while a double is pending, except a resignation or a
  forfeit, which ends the game with the double unanswered (5.4.5). `double` is legal only from
  the player on roll, outside a Crawford game, and only from the cube's owner or
  with the cube centred. A violation is a hard error.

The first dice action of a game is the opening roll; no cube action precedes it.

#### 5.4.3 Applying a checker play

- **M3.** A step moves one checker `pips` points in its seat's direction
  (5.4.1). Steps apply in stored order, and each intermediate position must be
  legal.
- **M4.** A recorded play is legal exactly when the position it produces is in
  the set of legal successor positions for the rolled dice under the standard
  rules: checkers on the bar enter first; both dice are used when possible;
  when only one can be used, the larger is used if possible; doubles move up to
  four times; checkers bear off only when all are home.
- **M5.** Two step arrays are the same move when they produce the same position
  from the same position (`13/8 24/23` equals `24/23 13/8`).

A **dance** is a dice action with zero steps; M4 accepts it exactly when the
only legal successor is the unchanged position. An **unplayed roll** (5.4.5) is
also a dice action with zero steps, and M4 is not applied to it. Action 37
(`pass`) is a turn whose roll was not recorded; a writer that knows the roll
MUST use the dice action instead.

#### 5.4.4 The cube

- **M6.** The cube starts at the game's initial cube with auto-doubles applied
  (5.3) and changes only on these actions:

  | Action | Value | Owner |
  |---|---|---|
  | `double` | unchanged until answered | unchanged |
  | `take` | doubled | the taker |
  | `drop` | unchanged | unchanged; the game ends (M7) |
  | `beaver` | doubled again (4× the value before `double`) | the beaverer (the taker) |
  | `raccoon` | doubled again (8× the value before `double`) | the raccooner (the original doubler) |
  | `cube set` | `extras.cube_value` | `extras.cube_owner`, centred when absent |

  A cube value that is not a power of two, or is above `MTCH.cube_limit`, is a
  hard error. This applies equally to `cube_limit`, `initial_cube_value` and
  `cube_value`.

A `beaver` or `raccoon` answers the pending double; no separate `take` follows.
`cube set` is an edit that states the cube the game continues from.

#### 5.4.5 Game end and resignation

- **M7.** A game ends at the first of these, and is worth the cube value at
  that moment times the factor:

  | Ending | Factor |
  |---|---|
  | `drop` | 1, to the doubler |
  | a side bears off all its checkers, opponent has borne off at least one | 1 |
  | as above, opponent has borne off none | 2 (gammon) |
  | as above, and the opponent has a checker on the bar or in the winner's home board | 3 (backgammon) |
  | a resignation | the ply's `resign_value` (9.8) |
  | `settle` | none: `settle_value` is already in points, cube included |
  | `forfeit` | as recorded in `GAME` |

  `GAME.winner` and `GAME.points_won` are **primary**: a reader MUST NOT
  recompute or check them, because a settlement, forfeit, the Jacoby rule or an
  imported game may record a value this table would not produce. The one check
  on `winner` is the resigning seat's, below.

**Settlement.** In a match a settlement is a whole number of points, and
`winner` and `points_won` state it; a fractional `settle_value` is a hard error.
In a money session `winner` is the side receiving it, `points_won` is absent,
and a settlement of zero has no `winner`.

**Resignation.** A `resign game` (27) or `resign match` (28) ply records an
accepted resignation and ends the game; a declined one is not recorded. Its
seat is the resigning side, so `winner` is the other seat. A resign ply whose
seat equals `winner`, or followed in its game by anything but a marker, is a
hard error. Acceptance is not a ply.

**Ending on a pending double.** A resignation or a forfeit, by either seat, may
end the game while a double is pending. The double stays unanswered: the cube
keeps the value and owner it had before the double (M6), so a resignation is
worth that value times its `resign_value`. This is new in 2.2 and a 2.1 reader
refuses it, so a file holding it has `version_minor` and `min_reader_minor` 2
(2.1).

**Unplayed roll.** A game may end on a roll nobody played: the roller resigns
or forfeits instead of playing, or the opponent resigns or forfeits before the
roll is played. This is recorded as a dice action with zero steps whose next
ply is a resignation or a forfeit, by either seat. Replay
accepts it whether or not a legal play existed, leaves the board unchanged, and
flags the ply. It is not a checker decision: a `CHECKER` record at its
`ply_ref` is a hard error (7). Any other dice action with zero steps is a dance
under M4. (A genuine dance followed by a resignation or a forfeit has the same
shape, which is harmless.) A 2.1 reader knows only the roller's own
resignation; to it the other endings are a dance, so where a legal play existed
it flags the game (M9) instead of refusing the file.

#### 5.4.6 The score

- **M8.** The score starts at `MTCH.score_start` (0-0 if absent). In a match,
  each game adds `min(points_won, match_length - winner_score_before)` to the
  winner; in a money session (`match_length = 0`) the full `points_won`. A game
  whose `winner` is absent adds nothing. A money-session settlement adds the
  magnitude of `settle_value` to the side receiving it; `score_final` is written
  only when the resulting score is whole.

Example: a 4-point gammon won at 6-1 in a 7-point match makes the score 7-1.

#### 5.4.7 When replay fails

- **M9.** A game that does not replay is kept and flagged, never dropped or
  renumbered. If M4 rejects a play on a ply not marked `illegal`, that ply and
  the rest of its game have no reconstructed position; every ply and every
  `ply_ref` is kept as stored and the file loads. The same holds when M3 fails
  (a step from a point the seat does not hold) or a `set position` board gives
  a side more than `N` checkers (M1). A4, which needs positions, is not checked
  on those plies.

**An illegal play recorded deliberately** is a `set position` ply with
`illegal` (`extras` bit 3), the rolled dice (bit 0) and the corrected board
(bit 6). Replay continues from that board. M4 is not applied to it. The ply's
seat is the side on roll in the board it sets (M2), so the play was made by the
other seat, the roller, and the decisions on the ply are the roller's (7).

---

## 6. `ANAL` (critical in Analysis shape, otherwise ancillary; at most `MAX_ANALYSES`)

One record, opening an analysis block (2.4). Mandatory: `analysis_id`
(identifier). Two blocks in one file with the same `analysis_id` are a hard
error, since `ANNO` addresses a block by it (8.4).

<!-- ogxm-schema:fields:Anal -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `match_digest` | digest, 6.1. Required in Analysis shape, optional in Combined |
| 1 | `producer` | varint, 9.9 |
| 2 | `level` | nested record, 6.4: the default level for every decision in the block |
| 3 | `complete` | flag: a full-match analysis was intended, as opposed to an incremental partial one |
| 4 | `coverage` | ply list (below): the plies whose decisions this block attempted (6.5). Absent = every ply of the match |
| 5 | `model_id` | string |
| 6 | `model_name` | string |
| 7 | `model_digest` | digest of the model file used |
| 8 | `engine_build` | string |
| 9 | `currency` | varint, 9.10: the equity currency of the block. Absent = not recorded |
| 10 | `cube_efficiency` | probability: the Janowski cube-efficiency parameter x |
| 11 | `met_id` | string: the match equity table used |
| 12 | `tables` | string: the endgame-table provisioning fingerprint |
| 13 | `dials` | nested record, 6.3 |
| 14 | `started_at` | instant |
| 15 | `completed_at` | instant |
| 16 | `duration_ms` | duration |
| 17 | `sources` | varint count, then that many identifiers: the `analysis_id`s of the runs this block was merged from, indexed by `producer_ref` (7.1 bit 8). Absent = one run |
| 18 | `met` | nested record, 6.6: the match equity table the block's match-play numbers were computed on, cut at the match length. Absent = not stored |

<!-- /ogxm-schema -->

`producer_ref` indexes the block's own `sources`, never the file's `ANAL`
sections, so concatenating analysis blocks changes no signed byte.

**Ply list encoding** (bit 4): varint count, then that many varints. The first
is a `ply_ref`; each later one is the difference from the previous `ply_ref`
minus 1. The list is therefore strictly ascending. At most `MAX_COVERAGE`
entries.

### 6.1 `match_digest`

`match_digest` is SHA-256 over the `MTCH` payload and then every `GAME`
section's payload, in file order, each preceded by its payload length as a
uint32. The lengths are what keep a section boundary from moving without
changing the digest: a two-byte game record and a two-byte dance ply can have
the same bytes.

It covers the whole match: every `MTCH` field (names, length, variant, rules,
scores, result, source, dates, `player_seat`, and any field this version does
not know) and every move and roll. A renamed player or a changed result is a
different match, so any signature over the digest stops verifying; the signer
re-signs after a legitimate edit.

The digest is of the `MTCH` in hand, never of an upstream copy. A producer that
rewrites `MTCH` on export (to add context, or to rename a player) computes
`match_digest` over the `MTCH` it writes and stamps that into every
Analysis-shape file it emits beside it.

In a Combined file it is optional, and if present is verified against the
`MTCH` and `GAME` sections (11). It is allowed there so that attaching a match to an
Analysis-shape file changes none of the analysis's signed bytes.

### 6.2 `rollout` nested record

<!-- ogxm-schema:fields:Rollout -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `trials` | varint, at least 1 |
| 1 | `truncation_depth` | varint, plies; 0 = played to completion |
| 2 | `move_ply` | varint: search depth for moves inside the rollout |
| 3 | `variance_reduction` | varint, 9.11 |
| 4 | `seed` | uint64: the seed the run drew from OS entropy |
| 5 | `budget_ms` | duration: the time cap the run ran under |
| 6 | `match_policy` | varint, 9.23 |

<!-- /ogxm-schema -->

`seed` reproduces a single-threaded rerun. With several worker threads, the
assignment of decisions to threads is not recorded, so it is provenance only.

### 6.3 `dials` nested record

The resolved engine settings that affect results. A `_resolved` field is the
setting in effect, and its `_mode` says what decided it.

<!-- ogxm-schema:fields:Dials -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `jacoby_resolved` | flag: the Jacoby rule was in force |
| 1 | `jacoby_mode` | varint, 9.21 |
| 2 | `cube_limit_resolved` | varint, the value itself |
| 3 | `cube_limit_mode` | varint, 9.21 |
| 4 | `exact_bearoff` | flag |
| 5 | `race_order` | flag: the one-sided bearoff overlay was enabled |
| 6 | `top_deep` | flag |
| 7 | `top_deep_threshold` | equity loss: past `top_deep_accept`, a play is searched deep while within this gap of the best |
| 8 | `rollout_budget_on` | flag |
| 9 | `cube_rule` | varint, 9.22: the cube model used |
| 10 | `top_deep_keep` | varint: the most plays searched deep, before the played one is added |
| 11 | `top_deep_accept` | varint: the plays searched deep whatever their gap |

<!-- /ogxm-schema -->

### 6.4 `level` nested record

The search effort behind a result. A level can be given at three tiers, each
overriding the one above:

| Tier | Carried by | Absent means |
|---|---|---|
| block | `ANAL` bit 2 | no level recorded |
| decision | checker bit 4 (7.1), cube bit 7 (7.4), resign bit 5 (7.5), roll bit 0 (7.6) | the block's level |
| alternative | alternative bit 1 (7.2) | the decision's level |

<!-- ogxm-schema:fields:Level -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `preset` | string: the preset name as the producer called it (`1ply`, `+`, `++`, ...) |
| 1 | `checker_ply` | varint |
| 2 | `cube_ply` | varint |
| 3 | `rollout` | nested record, 6.2 |
| 4 | `no_rollout` | flag: this tier has no rollout, clearing one inherited from the tier above. Not together with bit 3 |

<!-- /ogxm-schema -->

The **effective level** at a tier is computed field by field: each field takes
the value from the innermost tier that carries it. `no_rollout` removes the
inherited `rollout` whole, so a rollout at a tier below it inherits nothing
from above it.

- **L1.** An override carries only fields that differ from the effective level
  of the tier above. A writer MUST NOT emit a field equal to the inherited
  value, and MUST NOT emit a `level` with no fields. A reader rejects a
  redundant field.
- **L2.** L1 applies inside `rollout` too: a decision that changes only `trials`
  emits a `rollout` carrying only `trials`. `no_rollout` where the inherited
  level has no rollout is redundant in the same way.
- **L3.** `preset` is a label. Nothing is derived from it or checked against it;
  a decision may override `checker_ply` while inheriting a `preset` that names
  a different depth.

### 6.5 `coverage` and `DECS`

`coverage` lists the decisions the block attempted; `DECS` holds those it
stored. The difference is decisions that could not be stored (a rollout out of
budget, a timeout, a refused position). A `DECS` record whose `ply_ref` is not
in a present `coverage` is a hard error. No other consistency between the two is
required.

### 6.6 `met` nested record

The match equity table a match block's numbers were computed on. Every
match-play number depends on it, and `met_id` only names it, so a block that
stores it is self-describing: a reader converts between the two units of 9.10
on the block's own table, where without it a reader can only assume one. It is
the producer's assumption, not a fact of the match, so two blocks from
different engines may carry different tables. `met_id` stays the table's name.

The table is cut at the match length. A decision at `(a, b)` away with cube `c`
reads it at the scores one game away (`a - c`, `b - c`), at twice the cube for
the cube decision and at two and three times for gammons, so taking every row
and column through every score the match can visit covers every decision. Let
`K` be the most points either side needed at the start, `match_length -
min(score_start)`, which a reader computes. `P(i, j)` is the match winning
chance of the side `i` away against the side `j` away, and only the leader's,
`i < j`, is stored: `P(j, i) = 1 - P(i, j)` and `P(i, i) = 1/2` are derivable
(R1).

Mandatory: `pre_crawford` (varint count, then that many varints, match winning
chances in 1e-6 units).

<!-- ogxm-schema:fields:Met -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `post_crawford` | varint count, then that many varints, match winning chances in 1e-6 units: `P(1, j)` after the Crawford game for `2 <= j <= K`, `j` ascending. Present exactly when the match plays the Crawford rule |

<!-- /ogxm-schema -->

`pre_crawford` is mandatory and holds `K(K-1)/2` values, `P(1, 2)`, then
`P(1, 3)`, `P(2, 3)`, and so on to `P(K-1, K)`; for `1 <= i < j <= K` the value
`P(i, j)` is at index `(j-1)(j-2)/2 + i - 1`. `P(1, j)` there is the Crawford
game's (or, without the rule, any game's). `post_crawford` holds `K - 1` values,
`P(1, j)` for `j = 2` to `K` in a game after the Crawford game. Each value is
in 1e-6 units: the probability scalar's 1e-4 is too coarse, at 25-away 25-away
`win - lose` being about 0.04, where 1e-4 of MWC is 0.005 of EMG. A 7-point
match stores 27 values, about 80 bytes, and a 25-point match about 1 KB.

Hard errors (`MET`): `met` in a money block, or in a match with `K < 2`, where
there is nothing to store; a value count other than `K`'s; a value below 1/2;
`post_crawford` present in a match without the Crawford rule, or absent in one
with it. A value above 1 is out of its kind's range (`VALUE`). In Analysis
shape there is no match to size the table by and only the range is checked.

**Optional.** A match block without `met` is valid, and a reader converts it on
OGX's table (Rockwell-Kazaross), as before 2.3. With `met`, a reader converts on
the stored one. The block's `currency` keeps saying the unit (9.10): a producer
stores the unit it computed in, and the table makes the other derivable in
either direction over each decision's anchors.

---

## 7. `DECS` (critical in Analysis shape, otherwise ancillary; one per analysis block)

A sequence of decision records up to the end of the payload. Each is framed by
3.2 and begins:

```
varint  record_length
varint  presence_mask
varint  ply_ref              mandatory
varint  kind                 mandatory, 9.12
        <the kind's own mandatory fields>
        <present optional fields, in ascending bit order>
```

Presence bits are numbered separately for each `kind`.

Records MUST be in ascending `(ply_ref, kind)` order; a duplicate pair is a hard
error.

**The decision's player.** A decision belongs to the seat of its ply, except
on an illegal `set position` ply, where it belongs to the other seat: the ply's
seat is the side on roll in the board it sets (M2), and the decision is the
roller's. The table below says it per row. Every reader that counts errors by
player reads the decision's player, never the ply's seat.

**Placement.** In Match and Combined shape a decision of a known kind sits only
on a ply this table gives it a row for; any other placement is a hard error. A
row matches only the modifier it names, so an unplayed roll (5.4.5) is not "a
dice action" here. A decision of unknown `kind` may sit on any ply (I7).

<!-- ogxm-schema:placement -->

| Ply | Decision | Belongs to | Cube role |
|---|---|---|---|
| a dice action | `CHECKER` | the ply's seat | |
| a dice action | `CUBE` | the ply's seat | offer |
| a dice action | `ROLL` | the ply's seat | |
| a dice action that is an unplayed roll (5.4.5) | `CUBE` | the ply's seat | offer |
| a dice action that is an unplayed roll (5.4.5) | `ROLL` | the ply's seat | |
| `double` | `CUBE` | the ply's seat | offer |
| `take` | `CUBE` | the ply's seat | response |
| `drop` | `CUBE` | the ply's seat | response |
| `beaver` | `CUBE` | the ply's seat | response |
| `raccoon` | `CUBE` | the ply's seat | response |
| `resign_game` | `RESIGN` | the ply's seat | |
| `resign_match` | `RESIGN` | the ply's seat | |
| `forfeit` | `RESIGN` | the ply's seat | |
| `set_position` with `illegal` (5.4.7) | `CHECKER` | the other seat | |
| `set_position` with `illegal` (5.4.7) | `CUBE` | the other seat | offer |
| `set_position` with `illegal` (5.4.7) | `ROLL` | the other seat | |

<!-- /ogxm-schema -->

**`ply_ref` bound.** In Match and Combined shape, `ply_ref` MUST be below the
file's ply count. In Analysis shape it MUST be below `MAX_TOTAL_PLIES`.

- **R1.** A field that this document marks as derivable in some case MAY be
  present only when it is not derivable. A writer MUST NOT store a derivable
  value, and a reader MUST reject a record that carries one. Every field not so
  marked, and not listed in section 11, is primary.

### 7.1 Checker decision (`kind = 0`, `CHECKER`)

No kind-specific mandatory fields. A `CHECKER` record carries at least one
field; an empty presence mask is a hard error.

<!-- ogxm-schema:fields:Checker -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `alternatives` | varint count, 1 to `MAX_ALTS_PER_DECISION`, then that many alternative records (7.2) |
| 1 | `alternatives_total` | varint: the number of legal plays before the list was truncated. Present only when it was truncated, and then greater than the `alternatives` count |
| 2 | `best_equity` | equity. Present only when `alternatives` is absent; otherwise derived as `alternatives[0].equity` |
| 3 | `equity_loss` | equity loss. Present only when no alternative has `is_played`; otherwise derived as `best_equity` minus the played alternative's `equity` |
| 4 | `level` | 6.4 |
| 5 | `rollouts_done` | varint: alternatives rolled out. Present only when the list was truncated; otherwise derived as the number of alternatives whose effective level has a `rollout` |
| 6 | `deep_searched` | varint: alternatives searched at the leading level. Present only when the list was truncated; otherwise derived as the length of the first level block (A1) |
| 7 | `position_tags` | varint bitfield, opaque to this format (section 11) |
| 8 | `producer_ref` | varint, 0-based index into the block's `sources` (6 bit 17). Absent = the block's own `analysis_id`. A hard error if the block has no `sources` or the index is past its end |
| 9 | `source_band` | varint: the producing engine's own skill rating, opaque to this format |

<!-- /ogxm-schema -->

### 7.2 Alternative record

```
varint  record_length
varint  presence_mask
varint  step_count           mandatory
        step_count step bytes (5.1)
int32   equity               mandatory, equity kind
```

<!-- ogxm-schema:fields:Alternative -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `probs` | probabilities |
| 1 | `level` | 6.4 |
| 2 | `is_played` | flag: this is the move that was played |
| 3 | `rollout_se` | equity: standard error of a rolled-out `equity` |
| 4 | `cubeless_equity` | equity, when the block currency is `cubeful` or `cubeful_match` and the producer also computed the cubeless value |

<!-- /ogxm-schema -->

An alternative was rolled out exactly when its effective level has a
`rollout`.

`equity` is always stored, in the block's currency. It is not derived from
`probs`.

### 7.3 Checker decision invariants

- **A1.** Alternatives form contiguous blocks of equal effective level (every
  field of 6.4 compared, `preset` and the whole `rollout` included):
  alternatives with the same level are adjacent, and the list never returns to
  a level it has left. Within a block, `equity` is non-increasing. Across blocks
  equity need not be ordered (a shallow result may exceed a deeper one ranked
  above it).
- **A2.** `alternatives[0]` is the producer's best play and the baseline of the
  decision's `equity_loss`.
- **A3.** At most one alternative has `is_played`.
- **A4.** If the played move is in the list (compared under M5), it has
  `is_played`.
- **A5.** The played alternative's effective level equals `alternatives[0]`'s.
  A writer that cannot evaluate the played move at that level MUST NOT emit the
  decision.
- **A6.** On an illegal `set position` ply (5.4.7) the alternatives are legal
  plays of the ply's `dice` from the position before the ply, the roller's. None
  has `is_played`: the play made is not legal and is not among them, and A4 does
  not apply. `equity_loss` is mandatory when `alternatives` is present: it is
  `best_equity` minus the value of the position the ply sets, from the roller's
  side, and without it a reader would see a list with nothing played and count
  no loss on the one ply where a checker error is certain.

### 7.4 Cube decision (`kind = 1`, `CUBE`)

Mandatory: `verdict` (varint, 9.13).

The doubler's decision is on the ply where they doubled or could have (a dice
action, an illegal play's `set position`, or `double`); the responder's
decision is on the `take`, `drop`, `beaver` or `raccoon` ply. What the player
did is that ply's action and is not stored: a dice action is no double,
`double` a double, and a response ply names its whole chain (a `raccoon`
implies the take and the beaver before it). The placement table (7) gives each
ply's role.

| Role | Allowed `verdict` |
|---|---|
| offer | no double, double, too good |
| response | take, pass, beaver, raccoon |

A known value outside its role is a hard error; an unknown value is preserved
(I7).

<!-- ogxm-schema:fields:Cube -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `no_double_equity` | equity |
| 1 | `double_take_equity` | equity |
| 2 | `double_pass_equity` | equity |
| 3 | `probs` | probabilities |
| 4 | `equity_loss` | equity loss |
| 5 | `take_point` | probability |
| 6 | `window_searched` | flag: the verdict came from a search, so the take point is a static estimate |
| 7 | `level` | 6.4 |
| 8 | `is_optional` | flag: either action is acceptable |
| 9 | `is_free_cube` | flag |
| 10 | `cubeful_take_value` | equity |
| 11 | `currency` | varint, 9.10: overrides the block's currency for this decision. Absent = the block's |
| 12 | `producer_ref` | varint, as 7.1 bit 8 |

<!-- /ogxm-schema -->

A missed double is `verdict = double` on a dice action. The cash point is
`1 - take_point` and is not stored.

### 7.5 Resign decision (`kind = 2`, `RESIGN`)

On a resign ply (5.4.5) or a `forfeit`. No kind-specific mandatory fields;
like `CHECKER`, a `RESIGN` record carries at least one field. The value offered
is the ply's `resign_value` and is not stored.

**On a forfeit** the record prices giving up, in the same units as a
resignation: `resign_error` is the signed error of forfeiting and `equity_loss`
its positive part. The value given up is the game's `points_won` over the cube,
since a forfeit has no `resign_value`. Nobody offered or accepted anything, so
`correct_value` and `take_resign_error` there are a hard error (`RESIGN`). A
2.2 reader refuses the placement, so a file holding one has `min_reader_minor`
3 (2.1).

<!-- ogxm-schema:fields:Resign -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `correct_value` | varint, 9.8 |
| 1 | `resign_error` | equity: the signed error of resigning |
| 2 | `take_resign_error` | equity: the signed error of accepting |
| 3 | `probs` | probabilities of the position resigned in |
| 4 | `equity_loss` | equity loss: the magnitude used for `classification` |
| 5 | `level` | 6.4 |
| 6 | `producer_ref` | varint, as 7.1 bit 8 |

<!-- /ogxm-schema -->

### 7.6 Roll decision (`kind = 3`, `ROLL`)

On any dice action, dances and unplayed rolls included, and on an illegal
play's `set position`. Mandatory: `luck` (equity).

`luck` is the equity after the best play of the rolled dice minus the average
of that quantity over all 36 rolls, from the point of view of the decision's
player (7), at the record's effective level and in the block's currency.
Positive means lucky. On an illegal play it is the roll's luck as on any dice
action.

<!-- ogxm-schema:fields:Roll -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `level` | 6.4 |
| 1 | `producer_ref` | varint, as 7.1 bit 8 |

<!-- /ogxm-schema -->

---

## 8. Other sections

All are ancillary except `CSUM`. All except `CLCK` and `VIDO` (X1) use the
record framing of 3.2.

### 8.1 `SIGN` (ancillary, at most one per analysis block)

One record, belonging to the preceding `ANAL`. Mandatory, in order:
`algorithm` (varint, 9.16), `signature` (varint byte length, then the bytes).

<!-- ogxm-schema:fields:Sign -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `key_id` | string: signer identity or key fingerprint |
| 1 | `public_key` | varint byte length, then the bytes. Absent when the key is obtained out of band |
| 2 | `signed_at` | instant |

<!-- /ogxm-schema -->

For Ed25519, `signature` is 64 bytes and `public_key` 32 bytes (RFC 8032),
signing the payload of 8.1.1 directly (not pre-hashed).

**Verification** (`SIGN` and `MSIG`). A reader is not required to verify
signatures, and a signature that does not verify is not a load error. A
verifier reports each signature as **valid**, **invalid** (the signature does
not match the payload), or **unverifiable** (unknown algorithm, or no public key
available). Which keys to trust is decided outside the format: `key_id` and
`public_key` identify a key, they do not make it trustworthy.

#### 8.1.1 The signing payload

```
payload := "OGXM-ANAL-SIG-v2"        16 ASCII bytes, no terminator
        || match_digest              32 bytes
        || analysis_digest           32 bytes
```

- **`match_digest`**: 6.1. In Analysis shape, the value in `ANAL` bit 0; in
  Combined shape, computed from the `MTCH` and `GAME` sections.
- **`analysis_digest`**: SHA-256 over the `ANAL` payload followed by its `DECS`
  payload, without section headers.

Both digests are over the bytes as stored in the file, never over a
re-serialisation. This is why unknown fields must be preserved (3.2): losing
one would invalidate a valid signature.

**Write order.** A writer computes the digests over the bytes it has just
emitted:

1. write the file header with `file_size` zero, then `MTCH` and the `GAME`
   sections, digesting their payloads;
2. for each analysis block, write `ANAL` then `DECS`, digest them, then write
   the block's `SIGN` if any;
3. write `CLCK`, `VIDO`, `ANNO` as present;
4. write each `MSIG`, computed over the `match_digest` of step 1 and the
   `CLCK` payload of step 3 (8.6.1);
5. write `file_size` (which includes the `CSUM` section and end marker still to
   come);
6. compute `CSUM` over `[0, offset of CSUM's section header)`, write it, then the
   end marker.

The signature covers the match (`MTCH` and the moves) and the analysis. It
does not cover the file header, `CLCK`, `VIDO`, `ANNO`, `MSIG` or `CSUM`. To
sign the match without an analysis, use `MSIG` (8.6).

**When to sign.** `MTCH.result`, `score_final` and `completed_at` change until
the match ends, and each change invalidates the signature, so an analysis is
signed once the match is complete, or re-signed after any change to `MTCH`.

### 8.2 `CLCK` (ancillary, at most one)

The player clock: settings, then one elapsed-time reading per ply. Match and
Combined shape only. Fixed-layout body (X1):

```
payload := clock_header    20 bytes
           series_header    9 bytes
           lsb_blob         8 * ceil(length / floor(64 / small_bits)) bytes
           msb_blob         the rest of the payload
```

**Clock header (20 bytes).**

| Offset | Size | Type | Field |
|---|---|---|---|
| 0 | 4 | uint32 | `reserve_ms`: initial time reserve per player |
| 4 | 4 | uint32 | `delay_ms`: delay per move |
| 8 | 4 | uint32 | `increment_ms`: increment per decision |
| 12 | 4 | uint32 | `start_timestamp`: Unix seconds |
| 16 | 1 | uint8 | `flags`: bit 0 `white_berserk`, bit 1 `black_berserk`, bits 2-7 unassigned and carried whole (I7) |
| 17 | 1 | uint8 | `rule`, 9.29: the clock rule the series is charged by. 0 `unspecified` |
| 18 | 1 | uint8 | `white_grants`: extra-time grants White received |
| 19 | 1 | uint8 | `black_grants`: the same for Black |

**Series header (9 bytes).**

| Offset | Size | Type | Field |
|---|---|---|---|
| 0 | 4 | uint32 | `length`: number of stored deltas |
| 4 | 1 | uint8 | `small_bits`: width of each delta's low part, 1-31 |
| 5 | 4 | uint32 | `precision`: quantisation step in ms (10 in canonical output) |

**Meaning.** The series is timestamps `t[0]` to `t[length]`: time on the clock
in milliseconds as the header's `rule` charges it, where `t[i]` belongs to the
ply with `ply_ref = i`. `t[0] = 0` and is not stored. The series may end before
the last ply. The clock owner of a reading is the seat of its ply, and a ply's
think time is `t[i] - t[i - 1]`. Time the rule does not charge (before a player
first connects, between games) is left out of the series; `MTCH` keeps the wall
times. With `reserve_ms = 0` the match was untimed and the series is elapsed
time only.

What the remaining clock was after each ply is derived by replaying the series
under the named rule (8.2.1), the grants included. Under `unspecified` a reader
may show only think times, or a generic Bronstein delay and Fischer increment per
ply labelled approximate. A rule a reader does not know is read as
`unspecified`. The size of an extra-time grant belongs to the rule.

**Decoding.** Let `F = floor(64 / small_bits)`.

1. The LSB blob is `ceil(length / F)` uint64 words. Delta `i`'s low part
   `low[i]` is in word `floor(i / F)`, at bits `(i mod F) * small_bits` up to,
   not including, `((i mod F) + 1) * small_bits`.
2. The MSB blob is a bit stream read byte by byte, least significant bit first.
   Delta `i`'s high part `m[i]` is the number of 1 bits before the next 0 bit
   (unary); the 0 bit is consumed.
3. `q[i] = (m[i] << small_bits) | low[i]` (64-bit), and
   `t[i + 1] = t[i] + q[i] * precision`.

**Validity.** If `length = 0`, the payload is exactly 29 bytes and
`small_bits` and `precision` are ignored. Otherwise the section is **invalid**
when:

- the payload is shorter than 29 bytes or than the LSB blob requires;
- `small_bits` is outside 1-31, or `precision` is 0;
- `length + 1` exceeds the file's ply count;
- an LSB word has a set bit above its last field;
- the MSB stream ends before the terminating 0 of delta `length - 1`;
- any bit after that terminating 0 in its byte is set, or any byte follows it;
- any `t[i]` exceeds 2^32 - 1.

An invalid `CLCK` is dropped and the match loads without it.

**Writing.** Given `t[0]` to `t[n - 1]` for a file of `P` plies, a writer:

1. refuses to write the section if `t[0] != 0`, `n > P`, a timestamp decreases,
   or a rounded timestamp would exceed 2^32 - 1;
2. writes `length = max(0, n - 1)`;
3. sets `precision = 10`, rounds the absolute timestamps and then takes
   differences: `r[i] = floor((t[i] + 5) / 10)`, `q[i] = r[i + 1] - r[i]`
   (every decoded timestamp is then within 5 ms of its input);
4. chooses `small_bits` as the `b` in 1-31 minimising the body size

   ```
   8 * ceil(length / floor(64 / b))  +  ceil( (sum over i of ((q[i] >> b) + 1)) / 8 )
   ```

   taking the smallest `b` on a tie, and `b = 1` when `length = 0`;
5. writes `flags` as held, reserved bytes as 0, unused LSB bits as 0, and pads
   the MSB stream with 0 bits to a byte boundary.

#### 8.2.1 The `opengammon` rule

OpenGammon's clock (its `gameclock.py`), with `reserve_ms`, `delay_ms` and
`increment_ms` from the header:

- **Decisions.** A checker play, a double, a take and a pass are decision plies.
  The player completing one gains `increment_ms`, unless their opponent is a
  berserker.
- **Delay.** The delay is reset to `delay_ms` on every decision ply, on each
  opening roll and at the opening of each game, for the player who takes over
  the clock; a berserker's delay is 2000 ms. Time spent comes out of the delay
  first and then out of the owner's reserve.
- **Berserk** (`flags` bits 0 and 1). A berserker's reserve starts at half of
  `reserve_ms`.
- **Grants.** Each extra-time grant adds 15000 ms to its player's reserve from
  the start. A berserker gets none.
- A player whose reserve reaches 0 has flagged.

### 8.3 `VIDO` (ancillary, at most one)

The video a match was transcribed from, and where in it each ply occurs. Match
and Combined shape only, after `CLCK`. Fixed-layout body (X1):

```
payload := header   22 bytes
           url      url_len bytes, UTF-8
           marks    mark_count * 14 bytes
```

**Header (22 bytes).**

| Offset | Size | Type | Field |
|---|---|---|---|
| 0 | 1 | uint8 | `version`: 1 |
| 1 | 1 | uint8 | `kind`: 9.18 |
| 2 | 2 | uint16 | `flags`: bit 0 `is_live`, the match was recorded live; bits 1-15 unassigned |
| 4 | 4 | int32 | `offset_ms`: sync correction added to every mark's `video_ms` on read |
| 8 | 8 | uint64 | `base_wall_ms`: Unix ms that `wall_delta_ms` counts from; 0 = none |
| 16 | 2 | uint16 | `url_len`: at most `MAX_VIDEO_URL` |
| 18 | 4 | uint32 | `mark_count` |

For `kind = file`, `url` is the file's basename only, without a scheme.

**Mark (14 bytes).**

| Offset | Size | Type | Field |
|---|---|---|---|
| 0 | 1 | uint8 | `game_index`: 0-based ordinal of the `GAME` section |
| 1 | 2 | uint16 | `ply_index`: 0-based ply within that game |
| 3 | 1 | uint8 | `flags`: bit 0 `hand_anchored`; bits 1-7 unassigned |
| 4 | 4 | uint32 | `video_ms`: position in the recording, before `offset_ms` |
| 8 | 4 | uint32 | `wall_delta_ms`: ms since `base_wall_ms`; `0xFFFFFFFF` = unknown |
| 12 | 2 | uint16 | `behind_live_s`: whole seconds behind live; `0xFFFF` = absent, `0xFFFE` = saturated |

A mark addresses its ply by `(game_index, ply_index)` rather than `ply_ref`, so
editing an earlier game does not move it. Only the first 256 games can be
marked. Marks are sparse. A mark's wall-clock time is
`base_wall_ms + wall_delta_ms` when both are known; its lag is
`behind_live_s * 1000` ms when present.

**Validity.** The section is invalid, and dropped, when: the payload is under 22
bytes; `version` is not 1; `url_len` exceeds `MAX_VIDEO_URL`; `mark_count`
exceeds `MAX_TOTAL_PLIES`; the payload is not exactly
`22 + url_len + 14 * mark_count` bytes; or the marks are not strictly ascending
by `(game_index, ply_index)`.

A mark addressing no existing ply is dropped by itself. An unstorable URL is
dropped by itself (read as empty), keeping the marks. A URL is storable when it
is valid UTF-8 containing no byte below 0x20 and no 0x7F, and, for every kind
except `file`, is empty or begins with `https://`.

**Writing.** A writer:

- sorts marks stably by `(game_index, ply_index)` and keeps the later of two on
  the same ply;
- refuses a mark in game 256 or later, or addressing no ply;
- writes an unstorable URL as empty;
- sets `base_wall_ms` to the smallest known wall time (0 if none) and writes an
  unknown or overflowing delta as `0xFFFFFFFF`;
- writes the lag rounded down to whole seconds and capped at `0xFFFE`, or
  `0xFFFF` if absent;
- writes `version = 1` and all unassigned bits as 0.

### 8.4 `ANNO` (ancillary, at most one)

Free-form annotations at any scope: a note on the match, a game, a move, a
decision or one alternative, as prose or as key/value pairs, optionally with
arrows and highlights drawn on the board. A sequence of records:

```
varint  record_length
varint  presence_mask
varint  scope                mandatory, 9.20
varint  ref                  mandatory: the target within that scope
string  value                mandatory
```

`ref` is 0 at match scope, the `GAME` ordinal at game scope, and a `ply_ref` at
ply, decision and alternative scope.

<!-- ogxm-schema:fields:Anno -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `key` | string. Absent = prose; present = a key/value pair with value `value` |
| 1 | `kind` | varint, 9.12: which decision at `ref`. Required at decision and alternative scope, forbidden otherwise |
| 2 | `alt_index` | varint, 0-based into that decision's alternatives. Required at alternative scope, forbidden otherwise |
| 3 | `lang` | string: a BCP 47 language tag |
| 4 | `author` | string: display name or opaque producer identity |
| 5 | `at` | instant |
| 6 | `drawings` | varint count, then that many drawing records (8.4.3), at most `MAX_DRAWINGS` |
| 7 | `analysis` | identifier: the `analysis_id` of the block holding the decision. Required at decision and alternative scope, forbidden otherwise |

<!-- /ogxm-schema -->

A target may have any number of records. A record that only carries drawings
has an empty `value`.

#### 8.4.1 Ordering and uniqueness

- **N1.** Records are grouped by target. Groups are ascending by
  `(scope, ref, analysis, kind, alt_index)`, where an absent field sorts before
  any present value and `analysis` compares as bytes.
- **N2.** Within a group, keyed records come first, ascending by `(key, lang)`
  compared as bytes (absent `lang` first), then prose records. A duplicate
  `(key, lang)` within a group is a hard error.
- **N3.** Prose records keep the order the writer gave them, and a reader MUST
  preserve it.
- **N4.** `ref`, `analysis`, `kind` and `alt_index` MUST name an existing
  target: `analysis` a block in the file, and `kind` and `alt_index` a decision
  and alternative in that block. In Analysis shape `ref` need only be below
  `MAX_TOTAL_PLIES`. A writer that removes an analysis block removes the
  annotations naming it. A `kind` or
  `scope` the reader does not recognise is not checked.
- **N5.** The payload is at most `MAX_ANNO_TOTAL` bytes and at most
  `MAX_ANNOTATIONS` records.

#### 8.4.2 Keys

A writer MUST refuse a `key` equal to the name of a field this document
defines: `ANNO` holds only what the format does not otherwise type. A reader
does not check it, since a later version may define a field whose name an
older file already uses as a key.

- **N6.** Keys beginning `x-` are reserved for producers outside this
  specification. No field name will ever start with `x-`, and a writer MUST
  accept such keys.

Keys are otherwise opaque. `ANNO` is outside the signing payload (8.1.1), so
adding a note does not invalidate a signature.

#### 8.4.3 Drawings

A drawing is an arrow or a highlighted point on the board, for example a
commentator's illustration of a plan. Each is a record framed by 3.2:

```
varint  record_length
varint  presence_mask
varint  shape                mandatory, 9.25
uint8   at                   mandatory, drawing point: the highlighted point, or the arrow's tail
```

<!-- ogxm-schema:fields:Drawing -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `to` | uint8, drawing point: the arrow's head |
| 1 | `color` | varint, 9.24. Absent = the renderer's default colour |

<!-- /ogxm-schema -->

Rules, each a hard error when violated:

- **D1.** An arrow carries `to`, and `to != at`. A highlight does not carry
  `to`. For an unrecognised `shape` neither rule is checked, and the record is
  preserved (I7).
- **D2.** `at` and `to` are in 0-27.
- **D3.** Drawings are not allowed at match scope, which has no board.

**Which board.** A drawing is on the position the annotation's target is decided
in: at ply, decision and alternative scope, the position **before** the ply at
`ref`; at game scope, the game's starting position (5.2, 5.3). Points are
absolute (5.4.1), so a drawing does not depend on which side is shown at the
bottom.

**Colour** is a named colour, not RGB: a renderer maps each name to a shade that
suits its theme, which keeps drawings legible on light and dark boards. An
unrecognised colour is preserved and rendered in the default colour.

Drawing order is significant: later drawings are rendered on top. Two identical
drawings in one record are allowed and carry no extra meaning.

### 8.5 `CSUM` (critical, at most one, last)

One record. Mandatory, in order: `algorithm` (varint, 9.15), `digest` (varint
byte length, then the bytes). No optional fields are defined.

The digest covers bytes `[0, offset of CSUM's section header)`. A reader MUST
recompute it and reject the file on mismatch. A reader that does not support
the algorithm skips the check.

- **CRC32**: the ISO-HDLC / zlib CRC (reflected polynomial `0xEDB88320`,
  initial value and final XOR `0xFFFFFFFF`), stored as 4 bytes little-endian.
- **SHA-256**: 32 bytes.

A `digest` whose length is not the known algorithm's is a hard error.

### 8.6 `MSIG` (ancillary, at most `MAX_MATCH_SIGNATURES`)

A signature over the match itself: its metadata, every move and roll, and
optionally its clock. A platform signs a completed match so that anyone holding
the platform's public key (a rating body, for example) can check that the match
was not altered after it was recorded. Several `MSIG` sections may be present,
for example the platform's and each player's.

One record. Mandatory, in order: `algorithm` (varint, 9.16), `signature`
(varint byte length, then the bytes).

<!-- ogxm-schema:fields:Msig -->

| Bit | Field | Encoding and meaning |
|---|---|---|
| 0 | `key_id` | string: signer identity and key version, e.g. the platform's domain and a key label |
| 1 | `public_key` | varint byte length, then the bytes. Absent when the key is obtained out of band |
| 2 | `signed_at` | instant |
| 3 | `covers` | varint bitfield, 9.26: the optional sections included in the payload. Absent = none |

<!-- /ogxm-schema -->

Key sizes and verification are as for `SIGN` (8.1).

#### 8.6.1 The signing payload

```
payload := "OGXM-MTCH-SIG-v2"        16 ASCII bytes, no terminator
        || match_digest              32 bytes
        || clck_digest               32 bytes, present iff covers bit 0
```

- **`match_digest`**: 6.1, computed from the file's `MTCH` and `GAME`
  sections.
- **`clck_digest`**: SHA-256 over the `CLCK` payload, without its section
  header. If `covers` bit 0 is set and the file has no `CLCK`, the signature is
  invalid.

As with `SIGN`, the digests are over the bytes as stored. A `CLCK` body that is
dropped as invalid (8.2) is still digested as stored.

**Covered and not covered.** Any change to `MTCH` (names, length, variant,
rules, scores, result, source, dates), to any move, roll or game record, or to
a covered `CLCK` invalidates the signature. Adding, removing or changing an
analysis block, `ANNO`, an uncovered `CLCK`, `VIDO` or another `MSIG`
does not, so a signed match can be analysed and annotated afterwards.

**When to sign.** `MTCH.result`, `score_final` and `completed_at` change until
the match ends, so a platform signs a completed match. A signature made earlier
stops verifying when a ply is added, which is intended.

**What it attests.** A valid signature shows that the key holder issued exactly
these bytes. It does not show that the dice were random or who sat at the
board; those are the signer's claims.

---

## 9. Enums

Each enum is a varint. An unknown value is preserved (I7), never mapped to a
default.

<!-- ogxm-schema:enums:Variant-Verdict -->

**9.1 Variant.** 0 backgammon, 1 nackgammon, 2 hypergammon, 3 longgammon.

**9.2 Rules bitfield.** Bit 0 Crawford, bit 1 Jacoby, bit 2 beavers allowed, bit
3 raccoons allowed, bit 4 automatic doubles allowed.

**9.3 Result.** 1 White won, 2 Black won, 3 abandoned. 0 is invalid and a hard
error: an unfinished match has no `result`.

**9.4 Source.** 0 play, 1 mat import, 2 xg import, 3 transcribed, 4 bgf import,
5 sgf import.

**9.5 Seat.** 0 White, 1 Black, 2 neither (centred). The ply's seat bit (5.1)
uses values 0 and 1.

**9.6 Winner.** 0 White, 1 Black. A game with no winner has no `winner` field.

**9.7 Termination.** 0 played out, 1 dropped, 2 resigned, 3 settled, 4
forfeited. An unfinished game has no `termination`.

**9.8 Resign value.** 0 none, 1 single, 2 gammon, 3 backgammon. The value is the
factor of M7.

**9.9 Producer.** 0 OGX, 1 eXtreme Gammon, 2 external engine, 3 BGBlitz, 4 human
annotation.

**9.10 Currency.** 0 cubeless equity, 1 cubeful equity, 2 cubeful match winning
chance, 3 cubeless match winning chance.

**9.11 Variance reduction.** 0 none, 1 standard, 2 extended.

**9.12 Decision kind.** 0 checker, 1 cube, 2 resign, 3 roll.

**9.13 Cube verdict / action.** 0 no double, 1 double, 2 take, 3 pass, 4 too
good, 5 beaver, 6 raccoon.

<!-- /ogxm-schema -->

**Currency and unit (9.10).** The currency names the ranking (cubeless or
cubeful) and the unit every equity-kind field of the block is quoted in:
`equity`, `cubeless_equity`, `rollout_se`, `best_equity`, `equity_loss`, the
cube triple, `luck`.

- `cubeless` and `cubeful` quote equity: money equity in a money game, and in a
  match block written before 2.3 the normalized equity (EMG) the writer derived
  from its MWC.
- `cubeful_match` and `cubeless_match` quote match winning chance, in [0, 1],
  from the side the record is quoted for: the player on roll on a checker
  decision and a missed double, the doubler on a double and on a take or pass.
  A loss is a difference of MWC. `cubeless_match` is new in 2.3.

A writer SHOULD quote a match analysis in MWC. Its EMG is derived by a reader,
and is `(mwc - lose) / (win - lose) * 2 - 1` over the pair `lose`, `win`: the
MWC of losing and of winning one game at the decision's pre-decision cube,
from the same side, read from the match equity table named by `met_id`. On a
double and on a take or pass that cube is the one before the double. A loss
converts by `2 / (win - lose)`. Where `win - lose` is below 1e-4 the EMG is the
MWC unchanged.

**9.14 Action id.**

<!-- ogxm-schema:actions -->

| Id | Action | `move_bytes` | Effect on replay |
|---|---|---|---|
| 0-20 | dice roll, table below | 2, or 4 for doubles | checker play (5.4.3) |
| 21 | double | 0 | offers the cube (M6) |
| 22 | take | 0 | accepts (M6) |
| 23 | drop | 0 | refuses; the game ends (M7) |
| 24 | game over | 0 | marker; no effect |
| 25 | match over | 0 | marker; no effect |
| 26 | final | 0 | marker; no effect |
| 27 | resign game | 0 | 5.4.5; uses `resign_value` |
| 28 | resign match | 0 | 5.4.5; uses `resign_value` |
| 29 | forfeit | 0 | the seat forfeits; the game ends (M7) |
| 30 | null | 0 | marker; no effect |
| 31 | set position | 0 | replaces the board with `extras.board` (required); may carry `dice` and `illegal` (5.4.7) |
| 32 | beaver | 0 | M6 |
| 33 | raccoon | 0 | M6 |
| 34 | settle | 0 | the game ends by agreement at `extras.settle_value` (M7) |
| 35 | reserved | 0 | MUST NOT be written; a hard error on read |
| 36 | cube set | 0 | sets the cube to `extras.cube_value`, owned by `extras.cube_owner` (M6) |
| 37 | pass | 0 | a turn whose roll was not recorded (5.4.3) |
| 38-62 | unassigned | 0 (P2) | |
| 63 | escape | 0 | the real id is `extras.action_ext` |

<!-- /ogxm-schema -->

Dice actions, as `id: dice`:

<!-- ogxm-schema:dice -->

| | | | | | |
|---|---|---|---|---|---|
| 0: 1-1 | 1: 1-2 | 2: 1-3 | 3: 1-4 | 4: 1-5 | 5: 1-6 |
| 6: 2-2 | 7: 2-3 | 8: 2-4 | 9: 2-5 | 10: 2-6 | |
| 11: 3-3 | 12: 3-4 | 13: 3-5 | 14: 3-6 | | |
| 15: 4-4 | 16: 4-5 | 17: 4-6 | | | |
| 18: 5-5 | 19: 5-6 | | | | |
| 20: 6-6 | | | | | |

<!-- /ogxm-schema -->

For dice `a <= b`, the id is `offset[a] + (b - a)` with
`offset = [0, 6, 11, 15, 18, 20]` for `a = 1..6`. The order of the two dice is
not recorded. Doubles are ids 0, 6, 11, 15, 18 and 20.

Ids 0-31 have the same meaning as in v1, but the byte layout differs; a v1 ply
converts by decoding and re-encoding (13.8).

<!-- ogxm-schema:enums:ChecksumAlgorithm-SignatureAlgorithm -->

**9.15 Checksum algorithm.** 0 CRC32, 3 SHA-256. Values 1 and 2 are unassigned.

**9.16 Signature algorithm (`SIGN`, `MSIG`).** 1 Ed25519. 0 is invalid and a
hard error.

<!-- /ogxm-schema -->

**9.17 Classification.** Never stored. A display label computed from a
decision's equity loss, stored or derived (7.1), as the 1e-6 integer; the JSON
projection emits it as `classification` (J10):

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

<!-- ogxm-schema:enums:VideoKind-ClockRule -->

**9.18 Video kind.** 0 unknown, 1 YouTube, 2 Twitch, 3 file.

**9.19** Unused; never to be assigned.

**9.20 Annotation scope.** 0 match, 1 game, 2 ply, 3 decision, 4 alternative.

**9.21 Resolution mode.** 0 auto, 1 forced on, 2 forced off.

**9.22 Cube rule.** 0 unavailable, 1 Janowski, 2 scalar equity.

**9.23 Match policy.** 0 money, 1 match-aware.

**9.24 Drawing colour.** 0 green, 1 red, 2 blue, 3 yellow.

**9.25 Drawing shape.** 0 highlight, 1 arrow.

**9.26 Match signature coverage bitfield.** Bit 0 `CLCK`. Unknown bits are
preserved; a verifier that does not know a set bit reports the signature as
unverifiable.

**9.27 Date precision.** 0 day, 1 month, 2 year. Absent = `started_at` is an
exact instant.

**9.28 Player kind.** 0 human, 1 bot, 2 engine. Absent = not stated.

**9.29 Clock rule (`CLCK`).** 0 unspecified, 1 OpenGammon (8.2.1). An unknown
value is preserved, and a reader shows that clock as it shows `unspecified`.

<!-- /ogxm-schema -->

---

## 10. Limits

Readers and writers enforce every limit (I6). Exceeding one is a hard error,
except inside `CLCK` and `VIDO`, where 8.2 and 8.3 drop instead.

<!-- ogxm-schema:limits -->

| Constant | Value | Applies to |
|---|---|---|
| `MAX_FILE_SIZE` | 64 MiB | `file_size` |
| `MAX_SECTION_SIZE` | 16 MiB | any section payload |
| `MAX_SECTIONS` | 4096 | sections in a file |
| `MAX_GAMES` | 1000 | `GAME` sections |
| `MAX_PLIES_PER_GAME` | 1500 | plies in one `GAME` |
| `MAX_TOTAL_PLIES` | 100000 | plies in the file |
| `MAX_ALTS_PER_DECISION` | 1024 | alternatives in one checker decision |
| `MAX_ANALYSES` | 64 | `ANAL` sections |
| `MAX_STRING` | 4096 | bytes in any varint-prefixed string |
| `MAX_VIDEO_URL` | 512 | `VIDO`'s `url_len` |
| `MAX_ANNO_TOTAL` | 256 KiB | the `ANNO` payload |
| `MAX_ANNOTATIONS` | 4096 | records in `ANNO` |
| `MAX_DRAWINGS` | 256 | drawings in one `ANNO` record |
| `MAX_DECISIONS` | 300000 | records in one `DECS` (3 × `MAX_TOTAL_PLIES`) |
| `MAX_COVERAGE` | 100000 | entries in `ANAL` bit 4 |
| `MAX_MATCH_SIGNATURES` | 16 | `MSIG` sections |

<!-- /ogxm-schema -->

MiB and KiB are powers of two. `CLCK`'s `length` is bounded by the file's ply
count (8.2).

- **Z1.** The limits are consistent: any match within the ply limits can be
  fully analysed. `MAX_SECTION_SIZE` holds one `DECS` for `MAX_TOTAL_PLIES`
  plies at the density of 10.1 (about 9 MB), and `MAX_FILE_SIZE` holds four.

### 10.1 Size reference

Reference scenario: a 7-point match, 5 games, 300 plies, 250 analysed checker
decisions with 5 alternatives each, 20 cube decisions.

| Record | Bytes |
|---|---:|
| ply: non-double checker move | 3 |
| ply: doubles checker move | 5 |
| ply: cube action, game or match end | 1 |
| ply: dance or unplayed roll | 2 |
| checker decision header | 5-7 |
| alternative, non-double, with `probs` | 19 |
| alternative, non-double, without `probs` | 9 |
| cube decision | 35 |
| roll decision | 8-10 |
| annotation: prose on a move, no attribution | 6 + text |
| annotation: `x-` key/value on the match | 6 + key + value |
| annotation: prose on one alternative, with `author` and `at` | 32 + text + name |
| drawing: highlight, default colour | 4 |
| drawing: arrow with a colour | 6 |
| `MSIG`, Ed25519, with `key_id` and `signed_at` | about 75 + key_id, plus the 9-byte section header |

The unanalysed match is 1100 bytes (ply stream 930). The analysed match is
about 28 KB, or 15.8 KB without per-alternative `probs`. A `level` override
costs nothing when unused (L1) and about 4 bytes per overridden alternative.

---

## 11. Verified values

The complete list of stored values that are derivable. Each MUST be verified on
read; a mismatch is a hard error except where noted.

| Value | Verified against |
|---|---|
| `file_size` | the actual byte count and the end marker's position |
| `CSUM` | 8.5 |
| `MTCH.score_final` | the score computed under M8 |
| `ANAL.match_digest` in Combined shape | 6.1 |
| record and section lengths | the exact walk (I1) |
| `VIDO` `mark_count` | the payload length (8.3); a mismatch drops the section |

**Exemption:** `position_tags` (7.1 bit 7) is a function of the position, but
its definition is outside this format. A reader MUST NOT verify it or prefer it
over its own computation, and MUST carry it through unchanged.

Everything else derivable is not stored, including game and ply counts,
`game_index`, the first player, the Crawford game, a match result the score
decides, decision counts, the cash point, a rolled-out
flag and any `level` field equal to its inherited value.

---

## 12. Extension policy

A new field takes the next free presence bit of a length-prefixed record, so an
older reader can skip it.

1. **Bits are assigned in ascending order**, so an older reader finds every
   unknown field in one run at the record's end.
2. **A bit or action id is never reused or renumbered.** A retired one stays
   reserved.
3. **`min_reader_minor` increases only for a non-additive change**: a new
   mandatory field, a changed encoding, a new CRITICAL section, or a shape an
   older reader refuses, such as a decision placement it does not know (7).
4. **A new action id has `move_bytes = 0`** (P1) and carries its payload in
   `extras`. A non-zero `move_bytes` for a new or existing action increases
   `min_reader_minor`.

An unknown ancillary section is skipped and preserved (I7). An older reader
that cannot see a new `level` field inherits the value from the tier above. A
change to `CLCK`'s layout requires a new section type; a change to `VIDO` a new
`version`. A new clock rule is not a layout change: header bytes 17-19 were
reserved for the rule and the grants, which 2.3 assigned, and a reader that does
not know a rule reads it as `unspecified`.

The section type `CHKP` is reserved and MUST NOT be written.

---

## 13. Conformance

In the reference implementation these gates are `make test_ogxm2`,
`make test_ogxm2_json` and `make test_ogxm_spec_fresh`.

### 13.1 Reference implementation schema

In this repository every structure is declared once, in
`src/match/ogxm_schema.def` (X-macro rows): the records of sections 4-8 and
the enums of section 9 and the limits of section 10. The C++ records and
serialisers, varint widths, the JSON key table, enum tables, the action table,
the opening boards, the classification table, the JS and Python constant
modules, and the tables in this document are generated from it.

### 13.2 Spec freshness

`make test_ogxm_spec_fresh` regenerates the tables and diffs them against this
document and `OGXM_JSON_SPEC.md`.

### 13.3 One test per rule

Each rejection test builds a file violating exactly one rule and checks the
specific error:

- I1, I2, I3; A1-A5; R1; L1, L2; a field holding its default (3.2);
- M2 (a `take` with no pending `double`, a `double` from the wrong seat), M6 (a
  value above `cube_limit`), M8 (`score_final` against the computed score);
- section 2: sections out of order, `DECS` or `SIGN` with no `ANAL`, a second
  single-instance section, `CSUM` not last, no CRITICAL content section, `CLCK`
  or `VIDO` in Analysis shape;
- section 7: a `ply_ref` missing from `coverage` or past the shape's bound; a
  `CHECKER` record on a non-dice ply or an unplayed roll; a `ROLL` record on a
  non-dice ply; a `CHECKER` or `RESIGN` record with no field;
- a resign ply followed in its game by a non-marker ply (5.4.5);
- `MSIG` in Analysis shape, without `MTCH` or `GAME`, out of order, or more
  than `MAX_MATCH_SIGNATURES`;
- two `SIGN`s in one block, `algorithm = 0`, a `verdict` outside its role, a `CSUM` mismatch;
- `ANNO`: N1, N2, N4 (including an `analysis` naming no block), N5, and two
  blocks sharing an `analysis_id`;
- a `result` the score already decides, or of 0; a marker with seat bit 1; a
  fractional settlement in a match; `level` with both `rollout` and
  `no_rollout`;
- drawings: D1 (an arrow without `to`, an arrow with `to = at`, a highlight
  with `to`), D2 (a point of 28), D3 (a drawing at match scope), and more than
  `MAX_DRAWINGS`;
- the match context (4, 4.1): each bullet of section 4, an empty `player`
  record, and a `rating` without its `rating_system`.

Tests that must **pass**:

- **A1**: a deep level block followed by a shallow one, with a shallow entry
  above a deep one in equity;
- **L3**: a `preset` that disagrees with its resolved plies; a decision whose
  `no_rollout` clears the block's rollout, and an alternative below it that
  adds one back;
- **`ANNO` across blocks**: two blocks analysing one ply, each with a note on
  its own alternative, keep them apart through a round trip;
- **N6**: an `x-` key; **N3**: two prose records on one move keep their order
  through a round trip;
- **drawings**: an arrow to each borne-off tray (26, 27) and from each bar
  (0, 25); a record with drawings and an empty `value`; an unknown `shape` and
  an unknown `color`, both preserved byte for byte;
- **M9**: a ply M4 rejects, not marked `illegal`, loads; its game is flagged
  from that ply, other games replay, every `ply_ref` is unchanged, and the
  `GAME` bytes round-trip unchanged;
- **`SIGN`**: becomes invalid after a player is renamed or `result` changes;
  still verifies after an Analysis-shape file is combined with its match;
- **`MSIG`**: a signature still verifies after an analysis block and `ANNO`
  are added and after an uncovered `CLCK` changes; it becomes invalid
  after a player is renamed, a ply is changed, or a covered `CLCK` changes; a
  covered `CLCK` whose body is dropped as invalid still verifies against its
  stored bytes; an invalid signature does not stop the file loading;
- **unplayed roll**: a dice action with zero steps and a legal play available,
  followed by a resignation or a forfeit of either seat, loads, is flagged,
  leaves the board unchanged and has no checker decision; the same ply followed
  by anything else is a dance that M4 rejects, so its game is flagged (M9);
- **ending on a pending double**: a resignation or a forfeit of either seat
  right after a `double` loads, keeps the cube from before the double, and is
  written with `version_minor` and `min_reader_minor` 2; any other action but
  an answer after a `double` is still a hard error (M2).

Decode tests: M1, M3 and M4 (bar entry and bear-off for each seat, a combined
move that may not pass through a blocked point, a dance), M5, M6 (beaver and
raccoon value and owner), M8 (6-1 of 7 plus a gammon gives 7-1), and a
resignation's seat against `winner`.

Writer tests: L1, L2 and R1 (no redundant override or derivable field is
written); P1 (an id above 37 with non-zero `move_bytes` is refused); an `ANNO`
key equal to a field name is refused (8.4.2); `CLCK` rounding (deltas 9 ms past
a multiple of the precision decode within 5 ms).

`CLCK` and `VIDO`: each validity rule of 8.2 and 8.3 loads the match without the
section (or mark, or URL), and the writer refuses the same input.

**P2**: an unknown action id with `has_extras` and an `extras` payload loads
with the surrounding plies intact and re-serialises byte for byte.

**2.3**, one test per row of the version table: a decision on an illegal play
loads with nothing played and the loss stored, is refused with a play flagged
(A6) or without the loss, takes only the offer role, and writes
`version_minor` and `min_reader_minor` 3; a `RESIGN` on a forfeit loads, and
`correct_value` or `take_resign_error` on it is `RESIGN`; `ANAL.met` round
trips with minor 3 and `min_reader_minor` unchanged, and each `MET` rule of 6.6
refuses it; the `CLCK` rule and grants round trip, an unknown rule whole, with
minor 3 and `min_reader_minor` unchanged.

**Placement across routes**: every action and modifier of the placement table
(7) against every decision kind, written through the binary and through the
JSON projection at each place the projection could lay the decision, gets the
same answer from both: a round trip to the same bytes, or `PLACEMENT`. An
`analyses` entry naming no block is refused (`JSON`), not skipped.

### 13.4 Round trip over presence permutations

A property test builds matches in which every optional field of every record is
independently present or absent, converts binary → JSON → binary, and asserts
byte equality. It seeds from OS entropy and prints the seed on failure. It
covers:

- the ply: every `extras` bit, and every step count from 0 to `move_bytes` for a
  non-double and a doubles action;
- `level`: every field independently overridden at each tier, asserting byte
  equality and the resolved level of every alternative;
- unknown fields (`_ext`, A.2): an unknown presence bit with its tail, and a
  `DECS` record of unknown `kind`;
- `SIGN` and `MSIG` with the key out of band, `MSIG` with and without
  `covers`; `ANNO` at each scope, keyed and prose, with
  and without `lang`, `author`, `at` and `drawings`, each drawing with and
  without `color`;
- `CLCK` and `VIDO` in canonical form (as their writers emit them), permuting
  `CLCK.flags` over all 256 values, deltas over several `small_bits` including
  an MSB stream ending mid-byte, and each mark field present and absent. A
  second test canonicalises a non-canonical instance and checks that a second
  pass changes nothing.

### 13.5 No derivable data

Over a corpus covering every record type, no field marked derived appears in
the bytes, and every primary field is read by at least one consumer.

### 13.6 Size ratchet

The unanalysed match of 10.1 is encoded and its size compared against a pinned
number; any increase fails. A second pin holds the same match with a typical
platform context (`site`, `match_ref`, `rated`, and each player's `user_id`,
rating and `country`). A third holds an analysis block carrying only a
25-point match's stored table (6.6). The pins are updated deliberately, never to
make a failing run pass.

### 13.7 Fuzz

No crash on any input; every proper prefix of a valid file fails cleanly; a
flipped byte is detected in a file carrying `CSUM`.

### 13.8 Conversion equivalence

Every v1.6 file converts by composition: the frozen v1 reader, its JSON
projection, and the v2 writer. The two JSON projections differ only by the rows
of [`OGXM_JSON_SPEC.md`](OGXM_JSON_SPEC.md) section 10. Converting the
result again (v2 to v2) is byte-identical.

### 13.9 Streams

A stream cut at every byte of its last member yields exactly its complete
members and reports truncation; a corrupt middle member stops a strict reader,
and a resyncing one recovers every member after it, declining the magic inside
a player name and any member without `CSUM`.

---

## 14. Out of scope

- Account and lifecycle state: ownership, visibility, archive status, share
  tokens, job identity, worker, host, thread count. These belong in the
  database.
- Studies (trees of authored positions) and transcription drafts
  (half-entered turns). Neither is a sequence of plies.
- Live broadcast state: arrows being drawn, a pending cube, the alternatives of
  a roll not yet played. Drawings saved with a note are `ANNO` content (8.4.3).
- Proof that the dice were random. `MSIG` attests who recorded a match, not
  how its dice were generated.
- Position tags as data in their own right. `position_tags` (7.1 bit 7) is
  the single exemption from I4 (section 11).

---

## Appendix A. JSON projection

The JSON projection is the in-memory representation the reference
implementation's JS and Python layers work with. It is not an interchange
format, and an implementation that only reads and writes OGXM files does not
need it. Within the reference implementation, binary → JSON → binary MUST
reproduce the input bytes exactly (13.4), so the projection is lossless. The
per-field key names are generated from the schema (13.1) into
[`OGXM_JSON_SPEC.md`](OGXM_JSON_SPEC.md), which also settles how each
rule below applies record by record.

### A.1 Rules

The projection extends the v1 projection
([`OGXM_V1_JSON_SPEC.md`](OGXM_V1_JSON_SPEC.md)): a key
v1 had keeps its meaning to a v1 consumer, and v2's new fields add keys beside
it. J0 states that, and J2, J3 and J5 govern the keys v2 adds.

- **J0.** A field v1's projection carried keeps v1's key, its place in the
  document and v1's encoding of its value, including the values v1 wrote for
  "nothing" (`result` 0, `winner` 255, an explicit `false`). Where v2 refines
  what a v1 key held (a finer unit, a value derived rather than stored), the
  refined field takes a new key and the v1 key stays as a derived key (J10).
- **J1.** Every document has a top-level `"ogxm": {"major": 2, "minor": N}`,
  mirroring the file header. A document without it is a v1 projection, which
  the parser reads as the v2 document it converts to.
- **J2.** An absent field is an omitted key, never `null` and never zero,
  except where J0 keeps v1's value for it.
- **J3.** An enum v2 adds is written as its string name. A value with no known
  name is written as its integer and MUST be carried through unchanged. A key
  never accepts both spellings of the same value. An inherited enum keeps v1's
  spelling (J0).
- **J4.** A fixed-point quantity is a JSON number with exactly the decimal
  places of its encoding (six for equity and equity loss, four for a
  probability). A parser recovers the integer by rounding `value * 10^scale` to
  nearest.
- **J5.** Durations and instants v2 adds are integer milliseconds, never
  ISO-8601. The inherited `clock_info.start_timestamp` is Unix seconds, and
  `behind_live_ms` is a multiple of 1000 (A.3).
- **J6.** Byte fields: a digest is 64 lowercase hex characters; an identifier
  the hyphenated UUID form; a signature, a public key and `_ext.bytes` padded
  base64; a board an array of 26 integers; `_ext.mask` 16 lowercase hex
  characters.
- **J7.** Array order is significant. A consumer MUST NOT re-sort games, plies,
  decisions, alternatives or annotations.
- **J8.** A key that is neither `_ext` nor in the key table MUST be carried
  through, not dropped and not rejected. A parser rejects only a document whose
  `ogxm.major` exceeds its own.
- **J9.** A `level` (6.4) is projected fully resolved at every tier. The writer
  converts resolved levels back into minimal overrides.
- **J10.** A derived key is computed from the records or from replay and
  written by `to_json`. A parser reads one from a v2 document only as an edit,
  where it disagrees with what the document's own fields derive
  (`OGXM_JSON_SPEC.md` section 7), since that is how a v1 consumer changes a
  v2 document. `classification` is one,
  computed from the stored integer equity loss using the table of 9.17; the
  others are the v1 keys J0 keeps and the replay view, listed in
  `OGXM_JSON_SPEC.md` section 7. A field derivable in some case (R1) is
  written under its key either way and stored only when it is not derivable.

### A.2 Unknown fields

The unknown tail of a record (3.2) is carried on the record's object as

```
"_ext": {"mask": "<16 lowercase hex digits>", "bytes": "<base64>"}
```

where `mask` holds only the unknown bits. A producer never writes `_ext` for a
field it understands, and a consumer never interprets it.

A `DECS` record of unknown `kind` projects as

```
{"ply_ref": N, "kind": <integer>, "_ext": {"mask": <stored mask>, "bytes": <payload after kind>}}
```

The integer `kind` (J3) identifies this case.

### A.3 `CLCK` and `VIDO`

`clock_info` is `{reserve_ms, delay_ms, increment_ms, start_timestamp, flags,
rule, grants}`, with `flags` an integer, omitted when 0, `rule` a name from 9.29
(J3), omitted when `unspecified`, and `grants` the two counts `[white, black]`,
omitted when both are 0. Each ply with `ply_ref <= length`
carries `timestamp_ms`. A JSON reader rebuilds the series densely: a ply without
`timestamp_ms` takes its predecessor's value (0 before the first).

`video_info` is `{url, kind, is_live, offset_ms}`. A mark appears on its ply as
`video_ms`, `wall_ms`, `behind_live_ms` (a multiple of 1000) and
`video_hand_anchored` (`true`, omitted when false), each omitted when absent.
