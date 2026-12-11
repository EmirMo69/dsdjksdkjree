// Think times and the remaining clock (spec 8.2, 8.2.1).
//
// The generic rule is held to the replay Hedgehog's analysis page ran before
// it read clockSeries (genericReference below), over every fixture. The
// `opengammon` rule is held to cases worked by hand from spec 8.2.1, which is
// OpenGammon's gameclock.py written down.
//
// Run:  node --test app/frontend/static/js/ogxm-view/tests/*.test.mjs
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

import { thinkTimes, clockSeries, OPENGAMMON_GRANT_MS } from '../clock.js';

const load = (name) => JSON.parse(readFileSync(
    new URL(`./fixtures/${name}.json`, import.meta.url), 'utf8'));
const FIXTURES = ['opengammon_played3', 'opengammon_resign', 'opengammon_forfeit', 'opengammon_money'];

// The replay as Hedgehog wrote it: per timed ply, the mover's increment first,
// then the think time beyond the delay out of the reserve, floored at 0.
function genericReference(doc) {
    const ci = doc.clock_info || {};
    const reserve = { white: ci.reserve_ms || 0, black: ci.reserve_ms || 0 };
    const out = [];
    let prev = null;
    for (const ply of doc.games.flatMap((g) => g.plies)) {
        if (typeof ply.timestamp_ms === 'number') {
            const dt = prev == null ? Math.max(0, ply.timestamp_ms) : Math.max(0, ply.timestamp_ms - prev);
            prev = ply.timestamp_ms;
            const seat = ply.color === 1 ? 'white' : 'black';
            reserve[seat] += ci.increment_ms || 0;
            reserve[seat] = Math.max(0, reserve[seat] - Math.max(0, dt - (ci.delay_ms || 0)));
        }
        out.push({ white: reserve.white, black: reserve.black });
    }
    return out;
}

const play = (color, t, action = 3) => ({ action_id: action, color, timestamp_ms: t });

test('think time is the gap since the previous timed ply, across games', () => {
    const doc = { games: [
        { plies: [play(1, 0), play(0, 4000), { action_id: 3, color: 1 }] },
        { plies: [play(1, 9000)] },
    ] };
    assert.deepEqual(thinkTimes(doc), [0, 4000, null, 5000]);
});

test('a match that names no rule replays the generic clock, labelled approximate', () => {
    for (const name of FIXTURES) {
        const doc = load(name);
        const series = clockSeries(doc);
        assert.equal(series.rule, 'unspecified', name);
        assert.equal(series.approximate, true);
        const want = genericReference(doc);
        series.plies.forEach((row, ref) => {
            assert.equal(row.white, want[ref].white, `${name} ply ${ref} white`);
            assert.equal(row.black, want[ref].black, `${name} ply ${ref} black`);
        });
    }
});

test('the generic clock adds the increment on every timed ply', () => {
    const doc = {
        clock_info: { reserve_ms: 60000, delay_ms: 5000, increment_ms: 1000 },
        games: [{ plies: [play(1, 0), play(0, 8000), play(1, 9000)] }],
    };
    const rows = clockSeries(doc).plies;
    assert.deepEqual(rows.map((r) => [r.white, r.black]),
        [[61000, 60000], [61000, 58000], [62000, 58000]]);
});

test('an unknown rule is read as unspecified', () => {
    const doc = load('opengammon_resign');
    doc.clock_info.rule = 'some_future_platform';
    assert.equal(clockSeries(doc).rule, 'unspecified');
});

test('no clock and no timestamps: nothing to replay', () => {
    assert.equal(clockSeries({ games: [{ plies: [{ action_id: 3, color: 1 }] }] }), null);
});

test('opengammon: berserk, grants, increments, the delay and the flag', () => {
    // White is a berserker: half the reserve, a 2 s delay and no grants, and
    // Black gets no increment. Black has two grants of 15 s.
    const doc = {
        clock_info: {
            rule: 'opengammon', reserve_ms: 60000, delay_ms: 10000, increment_ms: 2000,
            flags: 1, grants: [3, 2],
        },
        games: [{ plies: [
            play(1, 4000),          // W 30000 + 2000, then 4000 - 2000 delay: 30000
            play(0, 16000),         // B 90000, no increment, 12000 - 10000: 88000
            play(1, 17000, 21),     // W double: + 2000, 1000 inside the delay: 32000
            play(0, 28000, 22),     // B take: 11000 - 10000: 87000
            play(1, 68000),         // W + 2000, 40000 - 2000: 34000 - 38000, flagged
            play(0, 70000),         // nothing is charged after a flag
        ] }],
    };
    const series = clockSeries(doc);
    assert.equal(series.rule, 'opengammon');
    assert.equal(series.approximate, false);
    assert.deepEqual(series.initial, { white: 30000, black: 60000 + 2 * OPENGAMMON_GRANT_MS });
    assert.deepEqual(series.plies.map((r) => [r.white, r.black, r.flagged]), [
        [30000, 90000, null],
        [30000, 88000, null],
        [32000, 88000, null],
        [32000, 87000, null],
        [0, 87000, 'white'],
        [0, 87000, 'white'],
    ]);
});

test('opengammon: only a decision ply resets the delay, and each game opens with one', () => {
    const doc = {
        clock_info: { rule: 'opengammon', reserve_ms: 60000, delay_ms: 10000, increment_ms: 0 },
        games: [
            { plies: [
                play(1, 3000),                         // W: 3000 of the delay
                play(0, 7000, 31),                     // B corrects the position: 4000 of a fresh delay
                play(1, 14000),                        // W: the 6000 left, then 1000 of reserve
            ] },
            { plies: [play(1, 26000)] },               // a new game: a fresh delay, 12000 - 10000
        ],
    };
    assert.deepEqual(clockSeries(doc).plies.map((r) => [r.white, r.black]), [
        [60000, 60000],
        [60000, 60000],
        [59000, 60000],
        [57000, 60000],
    ]);
});

test('opengammon untimed: think times only', () => {
    const doc = {
        clock_info: { rule: 'opengammon', reserve_ms: 0 },
        games: [{ plies: [play(1, 0), play(0, 5000)] }],
    };
    const series = clockSeries(doc);
    assert.equal(series.initial, null);
    assert.deepEqual(series.plies.map((r) => [r.thinkMs, r.white, r.black]),
        [[0, null, null], [5000, null, null]]);
});
