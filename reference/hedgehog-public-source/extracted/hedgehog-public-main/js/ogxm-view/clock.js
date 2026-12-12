/**
 * Time on a match: how long each ply took, and the clock that left each player.
 *
 * A ply's `timestamp_ms` is time on the clock when the ply completed (spec 8.2,
 * A.3), and its owner is the ply's seat. A ply's think time is the gap since
 * the previous timed ply, over the whole match: a game's first ply carries the
 * time from the last ply of the game before, which is how long that gap was on
 * the clock.
 */

import { ACTION_DOUBLE, ACTION_TAKE, ACTION_DROP } from './schema.js';
import { isDiceAction } from './plies.js';

/** Every ply of a document, in `ply_ref` order. */
export function matchPlies(doc) {
    return (doc?.games || []).flatMap((game) => game.plies || []);
}

/**
 * Think time per ply, in milliseconds, indexed by `ply_ref`; null on a ply with
 * no timestamp. The first timed ply's time is its own timestamp.
 */
export function thinkTimes(doc) {
    let prev = null;
    return matchPlies(doc).map((ply) => {
        if (typeof ply.timestamp_ms !== 'number') return null;
        const dt = prev == null ? Math.max(0, ply.timestamp_ms) : Math.max(0, ply.timestamp_ms - prev);
        prev = ply.timestamp_ms;
        return dt;
    });
}

// ── The remaining clock ─────────────────────────────────────────────

/** The size of one extra-time grant under the `opengammon` rule (spec 8.2.1). */
export const OPENGAMMON_GRANT_MS = 15000;
const OPENGAMMON_BERSERK_DELAY_MS = 2000;

const DECISION_ACTIONS = new Set([ACTION_DOUBLE, ACTION_TAKE, ACTION_DROP]);
const seatOf = (ply) => (ply.color === 1 ? 'white' : 'black');
const other = (seat) => (seat === 'white' ? 'black' : 'white');

/**
 * The generic clock: a Fischer increment and a Bronstein delay on every timed
 * ply. It is what a reader may show under `unspecified`, labelled approximate.
 */
function unspecifiedClock(plies, times, ci) {
    const reserve = { white: ci.reserve_ms || 0, black: ci.reserve_ms || 0 };
    const delay = ci.delay_ms || 0;
    const increment = ci.increment_ms || 0;
    const initial = { ...reserve };
    const rows = plies.map((ply, ref) => {
        const seat = seatOf(ply);
        const dt = times[ref];
        if (dt != null) {
            reserve[seat] += increment;
            reserve[seat] = Math.max(0, reserve[seat] - Math.max(0, dt - delay));
        }
        return { ref, seat, thinkMs: dt, white: reserve.white, black: reserve.black, flagged: null };
    });
    return { initial, rows };
}

/**
 * The `opengammon` rule (spec 8.2.1). One delay is running at a time: time
 * comes out of it first and then out of the owner's reserve, and it is reset
 * for the player taking over after every decision ply and at each game's
 * opening. The series is dense: a ply without a timestamp took no time.
 */
function opengammonClock(doc, plies, ci) {
    const berserk = { white: !!(ci.flags & 1), black: !!(ci.flags & 2) };
    const grants = { white: ci.grants?.[0] || 0, black: ci.grants?.[1] || 0 };
    const reserve = {};
    for (const seat of ['white', 'black']) {
        reserve[seat] = berserk[seat] ? ci.reserve_ms / 2
            : ci.reserve_ms + grants[seat] * OPENGAMMON_GRANT_MS;
    }
    const initial = { ...reserve };
    const delayFor = (seat) => (berserk[seat] ? OPENGAMMON_BERSERK_DELAY_MS : ci.delay_ms || 0);
    const openings = new Set();
    let n = 0;
    for (const game of doc.games || []) {
        openings.add(n);
        n += (game.plies || []).length;
    }

    let prevT = 0, delay = 0, reset = true, flagged = null;
    const rows = plies.map((ply, ref) => {
        const seat = seatOf(ply);
        const t = typeof ply.timestamp_ms === 'number' ? ply.timestamp_ms : prevT;
        const dt = Math.max(0, t - prevT);
        prevT = t;
        if (openings.has(ref) || reset) delay = delayFor(seat);
        const decision = isDiceAction(ply.action_id) || DECISION_ACTIONS.has(ply.action_id);
        if (!flagged) {
            if (decision && !berserk[other(seat)]) reserve[seat] += ci.increment_ms || 0;
            delay -= dt;
            if (delay < 0) {
                reserve[seat] += delay;
                delay = 0;
            }
            if (reserve[seat] <= 0) {
                reserve[seat] = 0;
                flagged = seat;
            }
        }
        reset = decision;
        return { ref, seat, thinkMs: dt, white: reserve.white, black: reserve.black, flagged };
    });
    return { initial, rows };
}

/**
 * The remaining clock after every ply, replayed under the document's clock rule.
 *
 * `rule` is the rule replayed: `opengammon`, or `unspecified` for a document
 * that names none or one this module does not know, which is `approximate`.
 * `initial` is each seat's reserve before the first ply, and `plies[ref]` the
 * reserves after that ply, `thinkMs` its think time and `flagged` the seat whose
 * reserve has run out, if one has. Null when the document has no clock and no
 * timestamps. An untimed match (`reserve_ms` 0) under a named rule has think
 * times only: its reserves are null.
 */
export function clockSeries(doc) {
    const ci = doc?.clock_info || {};
    const plies = matchPlies(doc);
    const times = thinkTimes(doc);
    if (!ci.reserve_ms && !times.some((t) => t != null)) return null;

    if (ci.rule === 'opengammon') {
        if (!ci.reserve_ms) {
            return {
                rule: 'opengammon', approximate: false, initial: null,
                plies: plies.map((ply, ref) => ({
                    ref, seat: seatOf(ply), thinkMs: times[ref], white: null, black: null, flagged: null,
                })),
            };
        }
        const { initial, rows } = opengammonClock(doc, plies, ci);
        return { rule: 'opengammon', approximate: false, initial, plies: rows };
    }
    const { initial, rows } = unspecifiedClock(plies, times, ci);
    return { rule: 'unspecified', approximate: true, initial, plies: rows };
}
