/**
 * One equity accessor and one row shape for a ranked move list.
 *
 * ## What "the equity of a move" means here
 *
 * The number read here is **the key the move was ranked by**, and that key is
 * the CUBEFUL one wherever the cube is live: the engine starts from the
 * cubeless EMG and overwrites it with the cubeful equity where the position can
 * be priced cubefully, declining at a dead cube and for a network that cannot
 * be priced. So it is not "the equity" in any currency-free sense, and a
 * consumer that pools it across producers can pool two scales. The per-move
 * `currency` stamp on the row shape is how a consumer tells them apart.
 *
 * Plain functions over plain objects: no framework, no store, no DOM.
 */
import { compactNotation, NO_MOVE_NOTATION } from './notation.js';
import { displayPly } from './ply-convention.js';

/**
 * The key a move was ranked by, or `null` when the move carries none.
 *
 * Precedence: the row's own top-level `equity`, then `equity_nply`, then
 * `eval.equity` (an `eval` that is a bare number is that number).
 *
 * - `equity` is the field of the NORMALISED row shape (`toMoveRow` below).
 *   Reading it first means a normalised row is answered by its own field rather
 *   than by whatever raw remnant survived the spread, so re-normalising a row
 *   is idempotent.
 * - RAW engine rows carry no top-level `equity`. The sharded move list sets
 *   `equity_nply` and `eval.equity` from the same value, and the ply-1 list sets
 *   only `eval.equity`, so preferring `equity_nply` names the searched value
 *   where there is one and costs nothing where there is not.
 * - A server position payload writes all three equal.
 *
 * `null`, not `0`, on a move with no equity: a cost computed from a missing
 * equity is a fabricated number, and a caller that wants a zero says `?? 0` at
 * the point where the zero is a rendering choice rather than a silent datum.
 */
export function moveEquity(m) {
    if (m == null) return null;
    if (m.equity != null) return m.equity;
    if (m.equity_nply != null) return m.equity_nply;
    if (m.eval == null) return null;
    return typeof m.eval === 'number' ? m.eval : (m.eval.equity ?? null);
}

/**
 * The CUBELESS equity underneath `moveEquity`'s key, or null where nobody wrote
 * one.
 *
 * It exists to break a tie, and the tie is not a rare one. Where the cube
 * decision is a cash, the cubeful key SATURATES: every legal play prices to the
 * same -1.0000, because whatever the mover does the opponent doubles and the
 * mover passes. That is correct, and what it removes is the ordering: a
 * comparator with nothing left to compare falls back to whatever order the
 * producer emitted, which for the engine is move-generation order. The cubeless
 * ranking underneath is the natural second key, and it is the one a move list
 * sorts on after the first.
 *
 * Producers: the engine's move lists write it top-level and inside `eval`, and a
 * match analysis writes it per alternative. A payload that arrives already
 * sorted needs none: its producer broke the same tie with the same key.
 */
export function moveCubelessEquity(m) {
    if (m == null) return null;
    if (m.cubeless_equity != null) return m.cubeless_equity;
    if (m.eval == null || typeof m.eval === 'number') return null;
    return m.eval.cubeless_equity ?? null;
}

/**
 * How many checkers the mover has borne off in the position this play leaves,
 * or null where nobody wrote one.
 *
 * It breaks the tie the two keys above cannot, and the tie is the end of a
 * decided game. On `mnooqqqqqqqqqqq:666666666666666:N0N:21:B:R:0:0:1:0` White
 * wins whatever it plays and gammons are not paid at a 1-point match, so every
 * play prices to +1.0000 in both currencies, and a list headed by `3/1 2/1`,
 * which bears none off, over `2/off 1/off`, which bears two, has the right
 * equities in the order a reader would call a bug.
 *
 * Producer: the engine's move lists write it top-level, from the same key the
 * native ranking sorts on. A payload that arrives already sorted carries none,
 * and a null here leaves that order alone because the sort is stable.
 */
export function moveCheckersOff(m) {
    if (m == null) return null;
    return m.checkers_off ?? null;
}

/**
 * An equity at the precision every surface PRINTS it at, as an integer.
 *
 * The comparator's first two keys are compared through this rather than raw,
 * which is what makes "the same equity" mean what a reader means by it. In the
 * endgame the last bits below 1e-4 stop carrying information: on
 * `jlmnoqqqqqqqqqq:666666666666666:N0N:31:B:R:0:0:1:0` eleven plays all print
 * +1.0000 and one of them, the one bearing two more checkers off than anything
 * else, holds a float one ULP lower. Ranked raw it goes last.
 *
 * Rounding rather than a tolerance is deliberate: `Math.abs(a - b) < eps` is
 * not transitive, and a comparator that is not a strict weak ordering gives an
 * implementation-defined result from `Array.prototype.sort`. The engine rounds
 * identically, so a browser list and a server list break the same tie the same
 * way.
 */
export function shownEquity(eq) {
    return Math.round(eq * 10000);
}

/**
 * The notation of a move, however its producer spelled it.
 *
 * The engine writes `move_notation` as the EMPTY STRING for a play with no
 * steps, and the OGXM format's own derivation writes `NO_MOVE_NOTATION` for the
 * same play (see its comment in notation.js). A row that kept the engine's
 * spelling would describe a DANCE as a decision with no play to name. This is
 * the one door that stops that; it is not a guard each caller repeats.
 *
 * The codec's `notation` is the format's derivation, one hop per die in play
 * order ("bar/22 22/16", "6/4 6/4 4/2 4/2"); a row shows the compact spelling
 * every other surface writes ("bar/22/16", "6/4/2(2)").
 */
function rowNotation(m) {
    if (m?.notation) return compactNotation(m.notation);
    return compactNotation(m?.move_notation) || NO_MOVE_NOTATION;
}

/**
 * One move, in the ONE row shape every alternatives consumer reads.
 *
 * `rank` is the 1-based display rank, so `rank === 1` is the best move; pass it
 * as `i + 1` when mapping a best-first list. Without a rank the row keeps
 * whatever `is_best` its producer already claimed.
 *
 * `equity_loss` is POSITIVE - what this play costs against the best one - and
 * `null` when either side of that subtraction is missing, for the same reason
 * `moveEquity` returns `null`. It is deliberately NOT clamped at zero: a
 * negative loss means the caller's `bestEquity` was not the best, which is a
 * fact worth seeing rather than one worth hiding.
 *
 * `currency` and `ply` are in the shape because the engine stamps them per
 * move. `ply` is also the other half of `estimateCutoff`'s divider, a depth
 * being what says how much shallower the tail of a deep shortlist was searched.
 *
 * ## The raw row is SPREAD first, and that is not laziness
 *
 * The named fields below are what every consumer is entitled to. They are not
 * everything a consumer reads, and a CLOSED shape drops the rest silently:
 *
 * - **`rolled_out`** is half of the divider `estimateCutoff` draws, written
 *   under a rollout preset only and tested with `!== undefined`, so dropping it
 *   removes the divider without erroring.
 * - **`move_notation`** is the engine's own spelling, which a board drawing
 *   arrows may want rather than the compacted `notation`.
 * - **`cubeless_equity`, `cubeful_equity_nply`, `shard_index`** and whatever the
 *   engine adds next: a normaliser that has to be edited every time the engine
 *   writes a new field is a normaliser that will be out of date.
 *
 * No raw input carries a `diff`, and it is deleted here anyway, so "no row out
 * of this function carries a `diff`" is a property of the function rather than
 * of its callers. A caller with a size-capped wire normalises through here and
 * then projects onto its own columns.
 */
export function toMoveRow(m, { bestEquity = null, isPlayed = false, rank = null } = {}) {
    const equity = moveEquity(m);
    const loss = (equity == null || bestEquity == null) ? null : bestEquity - equity;
    const { diff: _diff, ...raw } = (m && typeof m === 'object') ? m : {};
    return {
        ...raw,
        notation: rowNotation(m),
        equity,
        equity_loss: loss,
        is_best: rank == null ? !!m?.is_best : rank === 1,
        is_played: !!isPlayed,
        eval: m?.eval ?? null,
        resulting_ogid: m?.resulting_ogid ?? null,
        currency: m?.currency ?? null,
        ply: m?.ply ?? null,
        move: m?.move ?? null,
    };
}

/**
 * A server position payload's alternatives, in the same row shape.
 *
 * The server stamps `currency` and `ply` once for the whole decision rather
 * than per move, so they are copied down onto every row here: that is what makes
 * a server row and a browser row comparable field for field.
 *
 * `is_played` is false on every row: the payload answers a bare position, and
 * nothing was played from it.
 */
export function alternativesFromServer(result) {
    const alts = result?.alternatives;
    if (!Array.isArray(alts) || alts.length === 0) return [];
    const bestEquity = result?.best_equity ?? moveEquity(alts[0]);
    const currency = result?.currency ?? null;
    const ply = result?.ply ?? null;
    return alts.map((m, i) => ({
        ...toMoveRow(m, { bestEquity, isPlayed: false, rank: i + 1 }),
        currency: m?.currency ?? currency,
        ply: m?.ply ?? ply,
    }));
}

/**
 * Where a ranked move list stops being one kind of number, and what to call it.
 *
 * Two shortlists produce a list with two blocks in it, and both sort the good
 * block first and only then by equity - so in both cases the equity column
 * legitimately stops descending partway down, and a reader who is not told why
 * is looking at what appears to be a sorting bug. Worse than appears: a table
 * that prints every non-best row as `equity - best` can print a POSITIVE number
 * in a column where every value must be <= 0.
 *
 * - A rollout decision can run out of its time budget partway down, leaving the
 *   tail scored by the cheap ranking search. Marked `rolled_out` per row.
 * - A deep shortlist ranks every legal play at the ranking depth and searches
 *   only the front of that ranking at the requested one. Marked with the `ply`
 *   each row was searched at, a depth rather than a flag precisely so a reader
 *   can say HOW much shallower the tail is.
 *
 * Never both: the deep shortlist is inert under a rollout preset, which already
 * owns the shortlist. The rollout mark is checked first anyway, because it is
 * the one whose absence is ambiguous.
 *
 * @param {Array} moves ranked rows, best first
 * @param {(enginePly: number) => string} [formatPly] how the tail's depth is
 *        written; a site that isolates ply strings in RTL text passes its own
 * @returns {{index: number, label: string, depth: string|null}|null} null where
 *          there is no boundary to draw - which is every list no shortlist ran
 *          on. `depth` is the tail's depth, null for the rollout boundary, so an
 *          interface that words the label itself can tell the two apart.
 */
export function estimateCutoff(moves, formatPly = displayPly) {
    if (!Array.isArray(moves) || moves.length === 0) return null;

    // `rolled_out` is present only on a decision that ran a bounded rollout, so
    // its absence is "nothing to say" rather than "nothing was rolled out".
    if (moves.some(m => m?.rolled_out !== undefined)) {
        const first = moves.findIndex(m => !m?.rolled_out);
        return first > 0 && first < moves.length
            ? { index: first, label: 'not rolled out', depth: null } : null;
    }

    // The deep shortlist's boundary is a DEPTH, so it is read off the plies
    // rather than off a flag. A row with no ply is a row nobody recorded one
    // for, and a list holding one cannot be split honestly. A list whose plies
    // are all equal has no boundary either, which is both an unshortlisted
    // decision and the whole-decision ply a server row copies onto every move.
    const plies = moves.map(m => (typeof m?.ply === 'number' ? m.ply : null));
    if (plies.some(p => p === null)) return null;
    const deepest = Math.max(...plies);
    const first = plies.findIndex(p => p < deepest);
    if (first <= 0 || first >= moves.length) return null;
    const depth = formatPly(plies[first]);
    return { index: first, label: `searched ${depth} only`, depth };
}
