/**
 * Move notation over OGXM moves and OGID boards.
 *
 * OGXM stores a play as `{from, pips}` steps in absolute OGID pips and no
 * notation; everything here turns those steps into the player-relative strings a
 * move list shows ("13/7 8/5", "bar/22*", "6/off"), and back. Boards are 26-slot
 * signed arrays: index 0 = White's bar, 25 = Black's bar, White positive.
 */

// ── Coordinate conversion ───────────────────────────────────────────
//
// OGID absolute pips: 0=white bar, 25=black bar, 1-24=board
// Player-relative: 24..1 = board (24 is farthest), bar=25, off=0
//
// White: relative point X → absolute pip (25 - X)
//   bar → 0, point 24 → pip 1, point 1 → pip 24
// Black: relative point X → absolute pip X
//   bar → 25, point 24 → pip 24, point 1 → pip 1

function relativeToAbsolute(point, isWhite) {
    if (point === 'bar') return isWhite ? 0 : 25;
    const p = parseInt(point, 10);
    return isWhite ? 25 - p : p;
}

function absoluteToRelative(pip, isWhite) {
    return isWhite ? 25 - pip : pip;
}

function isBar(pip, isWhite) {
    return isWhite ? pip === 0 : pip === 25;
}

function isBearOff(fromPip, pips, isWhite) {
    const dest = isWhite ? fromPip + pips : fromPip - pips;
    return isWhite ? dest > 24 : dest < 1;
}

// ── Notation parsing ────────────────────────────────────────────────

/**
 * How a play with no steps is spelled, and it is the FORMAT's spelling.
 *
 * `move_notation()` in `src/match/ogxm_json.cpp` answers `(no move)` for a
 * zero-step alternative, and OGXM stores no notation at all - the string is
 * derived from the structured move on the way out - so this is what a binary
 * round trip produces for such a play no matter what its producer wrote. The
 * engine itself writes neither spelling: `format_movelist` leaves `move_notation`
 * the EMPTY STRING, on the browser and in `analyze_match` alike, so a producer
 * that stores that field raw stores a play with no name at all.
 *
 * That difference is not cosmetic. The one class of decision it covers is the
 * DANCE - the mover is on the bar against a board they cannot enter, 7.5% of
 * real decisions - and a reader can tell a play with a name (forced) from a play
 * with no name at all (never described). Two producers that spell it differently
 * describe the same match differently.
 *
 * So every producer of a stored notation writes this constant, and the
 * agreement is declared here rather than left to a `|| '(no move)'` each caller
 * has to remember.
 */
export const NO_MOVE_NOTATION = '(no move)';

/**
 * Parse OGX move notation into from/to steps.
 * Examples: "13/7 8/5", "bar/22", "6/off", "(no move)"
 * @returns {Array<{from: string|number, to: string|number}>}
 */
export function parseNotation(notation) {
    if (!notation || notation === '(no move)') return [];
    const parts = notation.split(/\s+/);
    const steps = [];
    for (const part of parts) {
        // Strip hit marker (trailing *)
        const clean = part.replace(/\*$/, '');
        const match = clean.match(/^(bar|\d+)\/(off|\d+)$/i);
        if (match) {
            const from = match[1].toLowerCase() === 'bar' ? 'bar' : parseInt(match[1], 10);
            const to = match[2].toLowerCase() === 'off' ? 'off' : parseInt(match[2], 10);
            steps.push({ from, to });
        }
    }
    return steps;
}

/**
 * Convert notation + dice to OGXM moves array [{from, pips}].
 * Uses absolute OGID pip numbers for "from", die value for "pips".
 */
export function notationToMoves(notation, isWhite, d1, d2) {
    const steps = parseNotation(notation);
    if (steps.length === 0) return [];

    const isDoubles = d1 === d2;
    const available = isDoubles ? [d1, d1, d1, d1] : [d1, d2];
    const moves = [];

    for (const step of steps) {
        const absFrom = relativeToAbsolute(step.from, isWhite);

        if (step.to === 'off') {
            // Bearing off — match against available dice
            const relFrom = typeof step.from === 'number' ? step.from : 0;
            let dieIdx = available.indexOf(relFrom);
            if (dieIdx === -1) {
                // Find smallest available die >= relFrom
                let bestIdx = -1, bestVal = 7;
                for (let i = 0; i < available.length; i++) {
                    if (available[i] >= relFrom && available[i] < bestVal) {
                        bestIdx = i;
                        bestVal = available[i];
                    }
                }
                dieIdx = bestIdx;
            }
            const pips = dieIdx >= 0 ? available[dieIdx] : relFrom;
            moves.push({ from: absFrom, pips });
            if (dieIdx >= 0) available.splice(dieIdx, 1);
        } else {
            // Normal move. `total` is the full hop distance. A single checker
            // played with two or more dice ("24/14", "bar/9") lands in one hop
            // but must be stored as one OGXM step PER DIE: the wire `pips` field
            // is 3 bits (max 7) and replay applies each step as a single die
            // (dest = from ± pips). Storing the combined distance (e.g. 10) as one
            // step overflows that field and makes from_json reject the whole match
            // (CORRUPT_DATA / -7). Split it into single-die hops, advancing the
            // intermediate `from` by each die consumed.
            const absTo = relativeToAbsolute(step.to, isWhite);
            const dir = isWhite ? 1 : -1;
            let cur = absFrom;
            let remaining = isWhite ? absTo - absFrom : absFrom - absTo;
            while (remaining > 0) {
                // Prefer a die matching the exact remainder, else the largest die
                // that fits without overshooting.
                let dieIdx = available.indexOf(remaining);
                if (dieIdx === -1) {
                    let bestVal = 0;
                    for (let i = 0; i < available.length; i++) {
                        if (available[i] <= remaining && available[i] > bestVal) {
                            bestVal = available[i];
                            dieIdx = i;
                        }
                    }
                }
                if (dieIdx === -1) {
                    // No die fits (corrupt input). Emit the remainder clamped so
                    // the wire format stays valid; replay validation rejects it if
                    // the play is genuinely illegal.
                    moves.push({ from: cur, pips: Math.min(remaining, 6) });
                    break;
                }
                const die = available[dieIdx];
                moves.push({ from: cur, pips: die });
                available.splice(dieIdx, 1);
                cur += dir * die;
                remaining -= die;
            }
        }
    }

    return moves;
}

/**
 * Apply a move written in standard notation to a board, WITHOUT enforcing dice
 * or legality - the basis for recording an OTB *illegal play* typed by hand.
 * Each `from/to` step lifts one of the mover's checkers from `from` and lands it
 * on `to` (hitting a lone opponent blot → its bar; `to === 'off'` bears off, so
 * the checker simply leaves the board). Boards are 26-slot signed arrays in
 * OGID-absolute convention (index 0 = white bar … 25 = black bar; white +,
 * black −) and `notation` is player-relative ("24/18 13/11", "bar/20", "6/off").
 *
 * Returns a NEW board, or `null` when the notation is empty/unparseable, a step
 * has no mover checker at its source, or a step lands on a point held by 2+
 * opponents (a board the signed representation can't hold).
 *
 * @param {number[]} board
 * @param {string} notation
 * @param {boolean} isWhite - mover is White
 * @returns {number[]|null}
 */
export function applyNotationToBoard(board, notation, isWhite) {
    if (!Array.isArray(board)) return null;
    const tokens = String(notation || '').trim().split(/\s+/).filter(Boolean);
    const steps = parseNotation(notation);
    // Reject if empty or any token failed to parse (no silent partial moves).
    if (!steps.length || steps.length !== tokens.length) return null;

    const sign = isWhite ? 1 : -1;
    const oppBar = isWhite ? 25 : 0;
    const next = board.slice();
    for (const step of steps) {
        const from = relativeToAbsolute(step.from, isWhite);
        // The source must hold one of the mover's checkers.
        if (sign > 0 ? next[from] <= 0 : next[from] >= 0) return null;
        next[from] -= sign;
        if (step.to === 'off') continue;       // borne off - leaves the board
        const to = relativeToAbsolute(step.to, isWhite);
        if (to < 1 || to > 24) return null;    // off-board "to" that isn't /off
        const occ = next[to];
        if (sign > 0 ? occ < -1 : occ > 1) return null;   // blocked by 2+ opponents
        if ((sign > 0 && occ === -1) || (sign < 0 && occ === 1)) {
            next[to] = 0;                      // hit the blot …
            next[oppBar] -= sign;              // … opponent checker to its bar
        }
        next[to] += sign;                      // land the mover's checker
    }
    return next;
}

/**
 * Convert OGXM moves array [{from, pips}] to OGX notation string.
 *
 * A hit is not recoverable from the move: OGXM records `{from, pips}` and no hit
 * bit, so `*` has to be replayed out of the position the move starts from. Pass
 * `ogidBefore` and the steps are walked in play order, marking the hop that
 * landed on a lone opponent checker - so "8/5* 5/2" marks the hop that hit, and a
 * second checker crossing the point it cleared does not. Without it the notation
 * comes back unmarked.
 *
 * The stored order is not the play order: an engine writes an alternative's
 * steps sorted, so "enter on 22, continue to 16" arrives as {22,6},{25,3}.
 * Replayed as stored, the first hop lifts a checker that is not on 22 yet and
 * the entry reads as a hit on an empty point. Each hop is therefore the first
 * remaining step playable now: from the bar while the mover has a checker
 * there, else from a point holding one. `move_notation()` in
 * `src/match/ogxm_json_util.cpp` replays the same way.
 *
 * @param {Array<{from:number, pips:number}>} moves
 * @param {boolean} isWhite - mover is White
 * @param {string} [ogidBefore] - position the move is played from
 */
export function movesToNotation(moves, isWhite, ogidBefore = null) {
    if (!moves || moves.length === 0) return NO_MOVE_NOTATION;

    const board = ogidBefore ? ogidToBoardArray(ogidBefore) : null;
    const sign = isWhite ? 1 : -1;
    const oppBar = isWhite ? 25 : 0;

    const parts = [];
    for (const m of board ? playOrder(moves, board, isWhite) : moves) {
        const fromStr = isBar(m.from, isWhite)
            ? 'bar'
            : String(absoluteToRelative(m.from, isWhite));

        if (isBearOff(m.from, m.pips, isWhite)) {
            parts.push(`${fromStr}/off`);
            if (board && m.from >= 0 && m.from <= 25) board[m.from] -= sign;
            continue;
        }
        const dest = isWhite ? m.from + m.pips : m.from - m.pips;
        const hit = !!board && dest >= 1 && dest <= 24 && board[dest] === -sign;
        parts.push(`${fromStr}/${absoluteToRelative(dest, isWhite)}${hit ? '*' : ''}`);
        if (!board) continue;
        if (m.from >= 0 && m.from <= 25) board[m.from] -= sign;
        if (dest >= 1 && dest <= 24) {
            if (hit) { board[dest] = 0; board[oppBar] -= sign; }
            board[dest] += sign;
        }
    }
    return compactNotation(parts.join(' '));
}

/**
 * `moves` in an order they can be played from `board`: each hop the first
 * remaining step whose source holds one of the mover's checkers, and from the
 * bar while the mover has a checker there. A step no order makes playable (a
 * corrupt move) keeps its stored place. Does not modify `board`.
 */
function playOrder(moves, board, isWhite) {
    const b = board.slice();
    const sign = isWhite ? 1 : -1;
    const ownBar = isWhite ? 0 : 25;
    const oppBar = isWhite ? 25 : 0;
    const rest = moves.slice();
    const out = [];
    while (rest.length) {
        const onBar = sign * b[ownBar] > 0;
        let i = rest.findIndex((m) => m.from >= 0 && m.from <= 25 && sign * b[m.from] > 0
            && (!onBar || m.from === ownBar));
        if (i < 0) i = 0;
        const [m] = rest.splice(i, 1);
        out.push(m);
        if (m.from >= 0 && m.from <= 25) b[m.from] -= sign;
        const dest = isWhite ? m.from + m.pips : m.from - m.pips;
        if (dest >= 1 && dest <= 24) {
            if (b[dest] === -sign) { b[dest] = 0; b[oppBar] -= sign; }
            b[dest] += sign;
        }
    }
    return out;
}

/**
 * Decompose a board change into a dice-consistent sequence of single-die
 * checker moves for the mover — the basis for recording an OTB *illegal play*
 * faithfully (as real `{from, pips}` move tokens) rather than as an opaque
 * position jump.
 *
 * Boards are 26-slot signed arrays in OGID-absolute convention: index 0 = white
 * bar, 25 = black bar, 1-24 = board points; white checkers positive, black
 * negative. `d1`/`d2` are the rolled dice.
 *
 * Returns an array of `{from, pips}` (absolute from-pip, die value) if the exact
 * change from `before` to `after` is reproducible by moving the mover's checkers
 * one die at a time (handling hits → opponent bar, and bear-off), using a subset
 * of the available dice. Returns `null` when the change is NOT expressible that
 * way (checkers appeared/removed, a hop is not a die distance, etc.) — the
 * caller then falls back to a position correction.
 *
 * @param {number[]} before
 * @param {number[]} after
 * @param {boolean} isWhite - true if the mover is White
 * @param {number} d1
 * @param {number} d2
 * @returns {Array<{from:number, pips:number}>|null}
 */
export function extractMovesFromBoards(before, after, isWhite, d1, d2) {
    if (!Array.isArray(before) || !Array.isArray(after)) return null;
    if (!(d1 >= 1 && d1 <= 6 && d2 >= 1 && d2 <= 6)) return null;

    const sign = isWhite ? 1 : -1;
    const oppBar = isWhite ? 25 : 0;        // where a hit opponent checker lands
    const available = (d1 === d2) ? [d1, d1, d1, d1] : [d1, d2];

    const equal = (a, b) => {
        for (let i = 0; i <= 25; i++) if ((a[i] | 0) !== (b[i] | 0)) return false;
        return true;
    };

    // Apply one die move for the mover from `from`; returns {board, move} or null
    // if illegal in the structural sense (no checker, blocked by ≥2 opponents,
    // wrong-direction). Bearing off any checker is allowed (the caller validates
    // game legality elsewhere) so a real illegal play can still be captured.
    const applyDie = (board, from, die) => {
        if (sign > 0 ? board[from] <= 0 : board[from] >= 0) return null; // no mover checker here
        // Entering from the bar must come from the bar point first is not enforced
        // (illegal plays may violate it); we only require a checker to be present.
        const dest = isWhite ? from + die : from - die;
        const next = board.slice();
        next[from] -= sign;                 // lift the mover's checker
        const bearingOff = isWhite ? dest > 24 : dest < 1;
        if (bearingOff) {
            return { board: next, move: { from, pips: die } };
        }
        if (dest < 1 || dest > 24) return null;
        const occ = next[dest];
        if (sign > 0 ? occ < -1 : occ > 1) return null;   // blocked: ≥2 opponents
        if ((sign > 0 && occ === -1) || (sign < 0 && occ === 1)) {
            next[dest] = 0;                 // hit the blot
            next[oppBar] -= sign;           // opponent to their bar
        }
        next[dest] += sign;                 // land
        return { board: next, move: { from, pips: die } };
    };

    // Depth-first search over move orderings. `dice` is the remaining multiset.
    const search = (board, dice, acc) => {
        if (equal(board, after)) return acc.slice();
        if (!dice.length) return null;
        const tried = new Set();
        for (let di = 0; di < dice.length; di++) {
            const die = dice[di];
            if (tried.has(die)) continue;   // identical dice → one branch
            tried.add(die);
            const restDice = dice.slice(0, di).concat(dice.slice(di + 1));
            // Sources to consider: the mover's bar first, then any point holding
            // a mover checker.
            for (let from = 0; from <= 25; from++) {
                if (sign > 0 ? board[from] <= 0 : board[from] >= 0) continue;
                const step = applyDie(board, from, die);
                if (!step) continue;
                acc.push(step.move);
                const res = search(step.board, restDice, acc);
                if (res) return res;
                acc.pop();
            }
        }
        return null;
    };

    // No change at all → an empty (no-move) play, which IS dice-consistent.
    if (equal(before, after)) return [];
    return search(before.slice(), available, []);
}

/**
 * Best-effort decomposition of a board change into the mover's actual checker
 * movements, WITHOUT requiring the hops to match the rolled dice. Used to show
 * what was physically played for an illegal play that `extractMovesFromBoards`
 * can't express (e.g. a checker moved a non-die distance, or backward).
 *
 * Pairs each mover arrival with the nearest mover departure behind it (a forward
 * play). When an arrival has no source behind it the checker moved BACKWARD — an
 * illegal play that still happened OTB — so it is paired with the nearest source
 * ahead and recorded with negative pips, which `movesToNotation` renders as a
 * real move (e.g. 8/7). Leftover departures are treated as bear-offs, and the
 * opponent's change must be explained purely by hits (blots sent to the bar).
 * Returns `[{from, pips}]` (pips = signed hop distance; negative = backward) or
 * `null` when the change isn't a pure relocation of the mover's checkers
 * (checkers added or removed, or an unexplained opponent change) — i.e. a
 * genuine position edit with no move interpretation.
 *
 * @param {number[]} before
 * @param {number[]} after
 * @param {boolean} isWhite
 * @returns {Array<{from:number, pips:number}>|null}
 */
export function deriveMovesFromBoards(before, after, isWhite) {
    if (!Array.isArray(before) || !Array.isArray(after)) return null;
    const sign = isWhite ? 1 : -1;
    const oppBar = isWhite ? 25 : 0;
    const mv = (b, p) => Math.max(0, sign * b[p]);     // mover checkers at p
    const opp = (b, p) => Math.max(0, -sign * b[p]);   // opponent checkers at p

    // The opponent may only LOSE checkers from board points (blots hit) and gain
    // exactly that many on its bar. Anything else isn't a play.
    let oppHits = 0;
    for (let p = 0; p <= 25; p++) {
        if (p === oppBar) continue;
        const d = opp(after, p) - opp(before, p);
        if (d > 0) return null;
        oppHits += -d;
    }
    if (opp(after, oppBar) - opp(before, oppBar) !== oppHits) return null;

    // Mover departures (sources) and arrivals (sinks), with multiplicity.
    const sources = [];
    const sinks = [];
    for (let p = 0; p <= 25; p++) {
        const d = mv(after, p) - mv(before, p);
        if (d < 0) for (let k = 0; k < -d; k++) sources.push(p);
        else if (d > 0) for (let k = 0; k < d; k++) sinks.push(p);
    }
    if (sources.length < sinks.length) return null;   // checkers appeared

    const fwd = (a, b) => (isWhite ? a - b : b - a);  // mover's forward direction
    sources.sort(fwd);
    sinks.sort(fwd);

    const used = new Array(sources.length).fill(false);
    const moves = [];
    for (const sink of sinks) {
        // Prefer the nearest unused source BEHIND the sink (a forward play). If
        // there is none the checker moved backward — still a real (illegal) play
        // OTB — so fall back to the nearest source AHEAD so it shows as a move
        // (e.g. 8/7) instead of an opaque position edit.
        let pick = -1;          // nearest forward (behind) source
        let pickBack = -1;      // nearest backward (ahead) source
        for (let i = 0; i < sources.length; i++) {
            if (used[i]) continue;
            const behind = isWhite ? sources[i] < sink : sources[i] > sink;
            if (behind) pick = i;                      // sorted forward → later i = closer behind
            else if (pickBack < 0) pickBack = i;       // first ahead = nearest ahead
        }
        if (pick < 0) pick = pickBack;
        if (pick < 0) return null;                     // no source for this arrival → not a play
        used[pick] = true;
        const from = sources[pick];
        // Signed pips: forward keeps the prior positive magnitude; backward is
        // negative so movesToNotation's dest = from + pips lands on the sink.
        moves.push({ from, pips: isWhite ? sink - from : from - sink });
    }
    // Leftover departures bore off (pips = any distance that crosses the edge).
    for (let i = 0; i < sources.length; i++) {
        if (used[i]) continue;
        const from = sources[i];
        moves.push({ from, pips: isWhite ? (25 - from) : from });
    }
    return moves.length ? moves : null;
}

/**
 * Compact move notation in the standard spelling: one checker's hops collapse
 * into one, an intermediate point is kept only where that hop hit, and a play
 * made more than once is grouped. "6/4 4/3" -> "6/3", "6/4 6/4" -> "6/4(2)",
 * "22/16 22/16 16/10 16/10" -> "22/10(2)", "bar/22 22/16" -> "bar/16".
 *
 * Steps are a multiset, not a sequence: each chain starts at the highest
 * remaining step and extends with ANY remaining step leaving its destination.
 * Linking only to the previous chain would split one play made twice into
 * "22/16 22/16/10 16/10". Identical chains then group wherever they sit.
 */
export function compactNotation(notation) {
    if (!notation || notation === '(no move)') return notation;
    const tokens = notation.trim().split(/\s+/);

    // Each hop -> { segments: ['6','4'], hits: [false] }. Input that is already
    // compact ("13/7/1", "6/4(2)") is taken apart into its hops first, so
    // compacting is idempotent and safe on any producer's spelling.
    const parsed = [];
    for (let token of tokens) {
        let count = 1;
        const m = token.match(/^(.+)\((\d+)\)$/);
        if (m) { token = m[1]; count = parseInt(m[2], 10) || 1; }
        const segs = token.split('/');
        for (let c = 0; c < count; c++) {
            for (let i = 0; i + 1 < segs.length; i++) {
                const to = segs[i + 1];
                parsed.push({
                    segments: [segs[i].replace(/\*$/, ''), to.replace(/\*$/, '')],
                    hits: [to.endsWith('*')],
                });
            }
        }
    }
    if (parsed.length <= 1) return notation;

    // Highest start first, then highest destination
    const pointVal = (s) => s === 'bar' ? 25 : s === 'off' ? 0 : parseInt(s, 10) || 0;
    const last = (c) => c.segments[c.segments.length - 1];
    parsed.sort((a, b) =>
        (pointVal(b.segments[0]) - pointVal(a.segments[0])) || (pointVal(last(b)) - pointVal(last(a))));

    const pool = parsed.slice();
    const chains = [];
    while (pool.length) {
        const chain = pool.shift();
        for (let i; (i = pool.findIndex(p => p.segments[0] === last(chain))) >= 0;) {
            const [next] = pool.splice(i, 1);
            chain.segments.push(...next.segments.slice(1));
            chain.hits.push(...next.hits);
        }
        chains.push(chain);
    }

    // A point the checker only passed through is not written ("24/18/13" is
    // "24/13"); one it hit on is ("24/18*/13"), because the hit is the play.
    for (const chain of chains) {
        const n = chain.hits.length;
        const segments = [chain.segments[0]];
        const hits = [];
        for (let i = 0; i < n; i++) {
            if (i < n - 1 && !chain.hits[i]) continue;
            segments.push(chain.segments[i + 1]);
            hits.push(chain.hits[i]);
        }
        chain.segments = segments;
        chain.hits = hits;
    }

    // Group chains that are the same play, ignoring hit markers: "6/2* 6/2" is
    // "6/2*(2)". A point can only be hit once, so OR-merging never over-marks.
    const groups = new Map();
    for (const chain of chains) {
        const sig = chain.segments.join('/');
        const g = groups.get(sig);
        if (!g) { groups.set(sig, { chain, count: 1 }); continue; }
        g.count++;
        chain.hits.forEach((h, i) => { if (h) g.chain.hits[i] = true; });
    }

    return [...groups.values()].map(({ chain: { segments, hits }, count }) => {
        const str = segments.map((seg, i) => i && hits[i - 1] ? seg + '*' : seg).join('/');
        return count > 1 ? `${str}(${count})` : str;
    }).join(' ');
}

/**
 * Canonical, format-independent key for a move's IDENTITY (not its display).
 *
 * OGXM's OgxmAlt stores only the raw notation STRING each engine chose to write -
 * there is no structured move or resulting position per alternative - and engines
 * render the same play differently: chains ("24/18/13") vs expanded
 * ("24/18 18/13"), "(N)" multipliers ("13/11(2)"), and hit markers
 * ("24/23/20*" is the same MOVE as "24/23/20"; the hit is a property of the
 * position both analyses share, not of the move choice). Display formatting
 * (compactNotation) preserves those differences, so it must NOT be used to match
 * moves across analyses.
 *
 * This normalizes to the sorted multiset of atomic `from>to` steps, so every
 * rendering of one play collapses to a single key. Use it to dedupe/join
 * alternatives across analyses; use compactNotation only for the human label.
 */
export function normalizeMoveKey(notation) {
    if (!notation || notation === '(no move)') return '';
    const steps = [];
    for (let token of notation.trim().split(/\s+/)) {
        if (!token) continue;
        let mult = 1;
        const m = token.match(/\((\d+)\)$/);           // "13/11(2)" -> x2
        if (m) { mult = parseInt(m[1], 10) || 1; token = token.slice(0, m.index); }
        const pts = token.split('/').map(p => p.replace(/\*/g, '').trim());  // drop hit markers
        for (let i = 0; i + 1 < pts.length; i++) {
            if (!pts[i] || !pts[i + 1]) continue;
            for (let k = 0; k < mult; k++) steps.push(`${pts[i]}>${pts[i + 1]}`);
        }
    }
    return steps.sort().join(',');
}

/**
 * Expand compact notation into its atomic hops, keeping the chain structure.
 * "6/4/3" → [{from:'6',to:'4',...}, {from:'4',to:'3',chained:true}]
 * "6/4(2)" → the same hop twice, neither of them chained.
 *
 * `chained` marks a hop that continues the SAME checker's journey, which is the
 * one thing the flat "6/4 4/3" string cannot say: the intermediate point holds
 * no checker of its own, so a board drawing the move has to put a ghost there
 * and run both arrows through it rather than start the second hop from whatever
 * real checker happens to be sitting on that point.
 *
 * Points are returned as written ('bar', 'off', a number as a string), in the
 * mover's own numbering - callers convert.
 */
export function expandNotationSteps(notation) {
    if (!notation || notation === '(no move)') return [];
    const steps = [];

    for (let token of notation.split(' ')) {
        // Handle (N) suffix
        let count = 1;
        const parenMatch = token.match(/^(.+)\((\d+)\)$/);
        if (parenMatch) {
            token = parenMatch[1];
            count = parseInt(parenMatch[2], 10);
        }

        // Split compound: "6/4*/2" → segments ["6","4*","2"]
        const segs = token.split('/');
        for (let c = 0; c < count; c++) {
            for (let i = 0; i + 1 < segs.length; i++) {
                steps.push({
                    from: segs[i].replace(/\*$/, ''), // the * belongs to the previous hop's dest
                    to: segs[i + 1].replace(/\*$/, ''),
                    hit: segs[i + 1].endsWith('*'),
                    chained: i > 0,
                });
            }
        }
    }

    return steps;
}

/**
 * The hops of a move in absolute (OGID) pips, from the mover's point of view.
 *
 * Notation is written in the mover's own numbering (white: absolute = 25 -
 * relative, black: absolute = relative), "bar" is that mover's bar point and
 * "off" is -1. Each step keeps the `hit` and `chained` flags of the hop it came
 * from.
 *
 * @param {string} notation - e.g. "13/8 6/3", "8/7/5", "13/11(2)"
 * @param {string} moverColor - 'white' or 'black'
 * @returns {Array<{from:number,to:number,hit:boolean,chained:boolean}>}
 */
export function moveStepsForColor(notation, moverColor) {
    const isWhiteMover = moverColor === 'white';
    const absolute = (point) => {
        if (point.toLowerCase() === 'bar') return isWhiteMover ? 0 : 25;
        if (point.toLowerCase() === 'off') return -1;
        if (!/^\d+$/.test(point)) return null;
        const relative = parseInt(point, 10);
        return isWhiteMover ? 25 - relative : relative;
    };

    const steps = [];
    for (const hop of expandNotationSteps(notation)) {
        const from = absolute(hop.from);
        const to = absolute(hop.to);
        if (from === null || to === null || from === -1) continue;
        steps.push({ from, to, hit: hop.hit, chained: hop.chained });
    }
    return steps;
}

/**
 * Decode an OGID's checker fields into a 26-slot signed board (+white/-black,
 * index 0 = white bar … 25 = black bar), the convention of
 * deriveMovesFromBoards and of a position correction's `set_position`.
 */
export function ogidToBoardArray(ogid) {
    const board = new Array(26).fill(0);
    if (!ogid) return board;
    const fields = String(ogid).split(':');
    const toPip = (c) => (c >= '0' && c <= '9') ? c.charCodeAt(0) - 48 : c.charCodeAt(0) - 87;
    for (const c of (fields[0] || '')) board[toPip(c)] += 1;
    for (const c of (fields[1] || '')) board[toPip(c)] -= 1;
    return board;
}
