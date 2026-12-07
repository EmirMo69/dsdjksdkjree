# OGID - OpenGammon Position ID Format

The OGID (OpenGammon ID) is a string-based format for encoding complete backgammon game states. It captures board position, cube state, dice, game state, score, and match information in a compact, human-readable form.

**Licence:** this specification is licensed under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Anyone may implement
it, in software under any licence, commercial or not, without royalty or
permission: attribution is owed by a copy or adaptation of this document, never
by an implementation of the format.

## Format Overview

An OGID consists of up to 11 colon-separated fields:

```
white_positions:black_positions:cube:dice:color:game_state:score_w:score_b:match_length:move_id:nrof_checkers
```

**Example:**
```
11jjjjjhhhccccc:ooddddd88866666:N0N::W:IW:0:0:1:0
```

### Minimum Required Format

The minimum valid OGID must match this pattern:
```
^[0-9a-p]*:[0-9a-p]*:[BWND\?]\d+[OTPN]:\d{0,2}:[WB]
```

Fields 1–5 (positions, cube, dice, color) are required; the rest are optional.

---

## Field Definitions

### Field 1: White Positions

**Format:** String of base-26 characters (`0`–`9`, `a`–`p`).

Encodes the positions of all white checkers. Each character represents one checker, and the character's value indicates which pip the checker occupies.

**Character encoding:**

| Character | Pip | Location |
|-----------|-----|----------|
| `0` | 0 | White's bar |
| `1` | 1 | Point 1 (Black's home board) |
| `2`–`9` | 2–9 | Points 2–9 |
| `a`–`o` | 10–24 | Points 10–24 |
| `p` | 25 | Black's bar (invalid for white) |

**Example:** `11jjjjjhhhccccc`
- `11` - 2 checkers on pip 1
- `jjjjj` - 5 checkers on pip 19
- `hhh` - 3 checkers on pip 17
- `ccccc` - 5 checkers on pip 12

---

### Field 2: Black Positions

**Format:** String of base-26 characters (`0`–`9`, `a`–`p`).

Same encoding as white positions, but for black checkers. From black's perspective:
- Pip 25 (character `p`) is black's bar
- Pip 0 is not used for black (it's white's bar)

**Example:** `ooddddd88866666`
- `oo` - 2 checkers on pip 24
- `ddddd` - 5 checkers on pip 13
- `888` - 3 checkers on pip 8
- `66666` - 5 checkers on pip 6

---

### Field 3: Cube State

**Format:** `[owner][value][action]`

**Regex:** `([BWND\?])(\d+)([OTPN])`

#### Owner (1st character)

| Value | Meaning |
|-------|---------|
| `N` | Centered (neither player owns it) |
| `W` | White owns the cube |
| `B` | Black owns the cube |
| `D` | Dead cube (cannot be used) |
| `?` | Unknown / uninitialized |

#### Value (middle digits)

The cube value as an exponent of 2:

| Value | Actual Cube |
|-------|-------------|
| `0` | 1 (centered) |
| `1` | 2 |
| `2` | 4 |
| `3` | 8 |
| `4` | 16 |
| `5` | 32 |
| `6` | 64 |

#### Action (last character)

| Value | Meaning |
|-------|---------|
| `N` | Normal (no pending action) |
| `O` | Offered (double pending) |
| `T` | Taken (double was just taken) |
| `P` | Passed / dropped (game ends) |

**Examples:**
- `N0N` - Cube centered at 1, no action
- `W2N` - White owns cube at 4, no action
- `B1O` - Black owns cube at 2, has offered a double
- `W3T` - White owns cube at 8, just took a double
- `B2P` - Black owns cube at 4, dropped (game over)

---

### Field 4: Dice

**Format:** Two digits (1–6 each), or empty string.

Represents the current dice roll. Empty means no dice have been rolled yet.

**Examples:**
- *(empty)* - No dice rolled
- `31` - Dice showing 3 and 1
- `66` - Doubles (6-6)

---

### Field 5: Color (Player Who Reached Position)

**Format:** Single character (`W` or `B`).

Indicates which player reached this position (i.e., who made the last move). The **opponent** of this color is the player to move next.

| Value | Meaning |
|-------|---------|
| `W` | White reached this position (Black to move) |
| `B` | Black reached this position (White to move) |

**Note:** This field represents the player who just moved, not the player to move next. This lets the OGID fully capture whose turn created the position.

---

### Field 6: Game State (Optional)

**Format:** String code.

Models the backgammon turn state machine. The game state indicates where in the turn sequence the position is.

#### Turn-phase states

| Value | Meaning | Next states |
|-------|---------|-------------|
| `IW` | Initial position, white's opening roll | → `IW` (with dice) → `IB` |
| `IB` | Opening roll resolved, first player moves checkers | → `C` |
| `R` | Dice rolled, awaiting checker play | → `C` |
| `C` | Checker play complete, opponent's turn starts (can double or roll) | → `D`, `PR` |
| `A` | After take - like `C` but cube was just taken | → `D`, `PR` |
| `D` | Double offered, awaiting take/pass | → `A`, `P` |
| `P` | Passed/dropped cube, game ending | → `G`, `M` |
| `PR` | Pre-roll, dice being rolled | → `R` |

#### Terminal states

| Value | Meaning | Next states |
|-------|---------|-------------|
| `G` | Game over (not match) | → `IW` (new game) |
| `M` | Match over | → `F` |
| `F` | Finished (terminal) | - |
| `RG` | Resigned game | → apply win → `G` or `M` |
| `RM` | Resigned match | → apply win → `M` |
| `FF` | Forfeit | → apply win → `M` |

#### Normal turn flow

```
C → PR (roll dice) → R (move checkers) → C
C → D (offer double) → A (taken) → PR → R → C
C → D (offer double) → P (dropped) → G → IW (new game)
```

#### Opening sequence

```
IW (no dice) → IW (white rolls one die) → IB (both rolled, first player moves) → C
```

**Note:** An empty game state string is equivalent to `C` for backwards compatibility.

---

### Field 7: White Score (Optional)

**Format:** Integer. White player's current score in the match.

**Default:** `0`

---

### Field 8: Black Score (Optional)

**Format:** Integer. Black player's current score in the match.

**Default:** `0`

---

### Field 9: Match Length (Optional)

**Format:** `[length][modifier][max_games]`

**Regex:** `(\d+)([LCG]{0,1})(\d*)`

#### Length (digits)

The match length in points. `0` indicates a money game (unlimited).

#### Modifier (optional character)

| Value | Meaning |
|-------|---------|
| *(none)* | Normal match |
| `C` | Crawford game (no doubling allowed when one player is 1 point away from winning) |
| `L` | Last game of a money session |
| `G` | Fixed number of games (followed by count) |

#### Max Games (optional digits)

Only used with `G` modifier. Specifies the maximum number of games.

**Examples:**
- `1` - 1-point match
- `7` - 7-point match
- `7C` - 7-point match, Crawford game
- `0L` - Last game of a money session
- `0G5` - Money game with max 5 games
- `0` - Unlimited money game

**Default:** `0` (money game)

---

### Field 10: Move ID (Optional)

**Format:** Integer. A counter tracking the current move number in the game/match.

**Default:** `0`

---

### Field 11: Number of Checkers (Optional)

**Format:** Integer. The number of checkers each side has. Standard backgammon uses 15.

**Default:** `15`

This field allows variant games with different checker counts.

---

## Standard Starting Position

The default starting position in standard backgammon is:

```
11jjjjjhhhccccc:ooddddd88866666:N0N::W:IW:0:0:1:0
```

Breaking it down:
- **White:** 2 on point 1, 5 on point 19, 3 on point 17, 5 on point 12
- **Black:** 2 on point 24, 5 on point 13, 3 on point 8, 5 on point 6
- **Cube:** Centered at 1, no action
- **Dice:** Not rolled yet
- **To move:** White
- **Game state:** Initial (white starts)
- **Score:** 0–0
- **Match length:** 1 point

---

## Point Numbering Reference

```
Black's Home Board          Black's Outer Board
  24  23  22  21  20  19      18  17  16  15  14  13
 +---+---+---+---+---+---+  +---+---+---+---+---+---+
 | o |   |   |   |   | X |  |   | X |   |   |   | o | Black's bar (pip 25)
 | o |   |   |   |   | X |  |   | X |   |   |   | o |
 |   |   |   |   |   | X |  |   | X |   |   |   | o |
 |   |   |   |   |   | X |  |   |   |   |   |   | o |
 |   |   |   |   |   | X |  |   |   |   |   |   | o |
 +---+---+---+---+---+---+  +---+---+---+---+---+---+
 +---+---+---+---+---+---+  +---+---+---+---+---+---+
 |   |   |   |   |   | o |  |   | o |   |   |   | X |
 |   |   |   |   |   | o |  |   | o |   |   |   | X |
 |   |   |   |   |   | o |  |   | o |   |   |   | X |
 | X |   |   |   |   | o |  |   |   |   |   |   | X |
 | X |   |   |   |   | o |  |   |   |   |   |   | X | White's bar (pip 0)
 +---+---+---+---+---+---+  +---+---+---+---+---+---+
   1   2   3   4   5   6       7   8   9  10  11  12
White's Home Board          White's Outer Board

X = White checkers (15 total: 2 on 1, 5 on 12, 3 on 17, 5 on 19)
o = Black checkers (15 total: 5 on 6, 3 on 8, 5 on 13, 2 on 24)
```

---

## Character → Pip Mapping

| Char | Pip | Char | Pip | Char | Pip |
|------|-----|------|-----|------|-----|
| `0` | 0 | `9` | 9 | `i` | 18 |
| `1` | 1 | `a` | 10 | `j` | 19 |
| `2` | 2 | `b` | 11 | `k` | 20 |
| `3` | 3 | `c` | 12 | `l` | 21 |
| `4` | 4 | `d` | 13 | `m` | 22 |
| `5` | 5 | `e` | 14 | `n` | 23 |
| `6` | 6 | `f` | 15 | `o` | 24 |
| `7` | 7 | `g` | 16 | `p` | 25 |
| `8` | 8 | `h` | 17 |  |  |

---

## C API

The OGID parser/formatter is implemented in `src/ogid.cpp` with the public C ABI declared in `src/ogid.h`. Key entry points:

| Function | Purpose |
|----------|---------|
| `ogid_parse(str, *state, *color)` | Parse a position-only OGID (fields 1–5) into a `BoardState` |
| `ogid_parse_full(str, *state, *info)` | Parse the full 11-field OGID into `BoardState` + `OGIDInfo` (cube, dice, game state, score, match length, …) |
| `ogid_format(state, color, *buf)` | Format a position-only OGID |
| `ogid_format_full(state, *info, *buf)` | Format the full OGID |
| `ogid_format_position(state, *info, *buf)` | Format only fields 1–2 (positions) |
| `ogid_parse_cube` / `ogid_format_cube` | Cube field (field 3) round-trip |
| `ogid_parse_dice` / `ogid_format_dice` | Dice field (field 4) round-trip |
| `ogid_parse_match_length` / `ogid_format_match_length` | Match-length field (field 9) round-trip |
| `ogid_cube_actual_value(*cube)` | Decode the cube's exponent into its actual value (1, 2, 4, …) |
| `ogid_pip_to_char(pip)` / `ogid_char_to_pip(c)` | Single-character ↔ pip conversion |

All entry points are declared `extern "C"` and are safe to call from C as well as C++.
