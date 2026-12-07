// matchStats against the two references it must agree with.
//
// fixtures/analysis-parity-fixture.json is the match Hedgehog's server is held
// to as well: one analysed match, and the per-seat counts every implementation
// must produce from it. The OpenGammon files are checked against the figures
// OpenGammon's own server computes from the same documents
// (analysis/decs_stats.py, match_statistics), copied below.
//
// Run:  node --test app/frontend/static/js/ogxm-view/tests/*.test.mjs
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

import { matchStats } from '../stats.js';

const load = (name) => JSON.parse(readFileSync(
    new URL(`./fixtures/${name}.json`, import.meta.url), 'utf8'));
const close = (actual, want, what) =>
    assert.ok(Math.abs(actual - want) < 1e-9, `${what}: ${actual} != ${want}`);

const parity = load('analysis-parity-fixture');

for (const classification of ['ladder', 'stored']) {
    test(`the parity match gives the fixture's numbers (classification: ${classification})`, () => {
        const stats = matchStats(parity.match, { classification });
        const mine = parity.player_color;
        const theirs = mine === 'white' ? 'black' : 'white';
        for (const [seat, want] of [[mine, parity.expected.player], [theirs, parity.expected.opponent]]) {
            const s = stats.seats[seat];
            assert.equal(s.decisions, want.decisions, `${seat} decisions`);
            assert.equal(s.xrDecisions, want.xr_decisions, `${seat} XR decisions`);
            assert.equal(s.inaccuracies, want.inaccuracies, `${seat} inaccuracies`);
            assert.equal(s.errors, want.errors, `${seat} errors`);
            assert.equal(s.blunders, want.blunders, `${seat} blunders`);
            close(s.eqLostTotal, want.equity_lost, `${seat} equity lost`);
            close(s.errorRate * 1000, want.er, `${seat} ER`);
            close(s.dqi, want.dqi, `${seat} DQI`);
            close(s.xr, want.xr, `${seat} XR`);
        }
        const pooled = parity.expected.pooled;
        assert.equal(stats.decisions, pooled.decisions);
        assert.equal(stats.totalXrDecisions, pooled.xr_decisions);
        assert.equal(stats.missedDoubles, pooled.missed_doubles);
        close(stats.totalEquityLost, pooled.equity_lost, 'pooled equity lost');
    });
}

// OpenGammon's match_statistics: XR, EQ and "NR unforced" (the XR decisions)
// per colour, W and B.
const OPENGAMMON = {
    opengammon_played3: {
        white: [160.07588115870908, 15.047132828918652, 47],
        black: [215.7336719078547, 14.23842234591841, 33],
    },
    opengammon_forfeit: {
        white: [205.97254096945272, 9.88668196653373, 24],
        black: [245.88620526441974, 8.85190338951911, 18],
    },
    opengammon_money: {
        white: [214.1413113207548, 22.69897900000001, 53],
        black: [242.54958333333332, 26.195355, 54],
    },
};

test('XR, the equity lost and the XR decisions are OpenGammon\'s own', () => {
    for (const [name, seats] of Object.entries(OPENGAMMON)) {
        const stats = matchStats(load(name));
        for (const [seat, [xr, eq, decisions]] of Object.entries(seats)) {
            const s = stats.seats[seat];
            assert.equal(s.xrDecisions, decisions, `${name} ${seat} XR decisions`);
            close(s.eqLostTotal, eq, `${name} ${seat} equity lost`);
            close(s.xr, xr, `${name} ${seat} XR`);
        }
    }
});

test('an unplayed roll is no checker decision', () => {
    const doc = load('opengammon_forfeit');
    const plies = doc.games.flatMap((g) => g.plies);
    const ref = plies.findIndex((p) => p.unplayed_roll);
    const seat = plies[ref].color === 1 ? 'white' : 'black';
    const without = matchStats(doc).seats[seat];
    // A writer that put a move list on it anyway still adds no decision.
    plies[ref].analysis = {
        alternatives: [{ equity: 0, move: [] }, { equity: -0.5, move: [] }],
        equity_loss: 0.5,
    };
    const withList = matchStats(doc).seats[seat];
    assert.equal(withList.totalMoves, without.totalMoves);
    assert.equal(withList.decisions, without.decisions);
    assert.equal(withList.eqLostTotal, without.eqLostTotal);
});

test('a priced resignation is a decision, or XR alone with resignInXr', () => {
    const doc = { match_length: 0, games: [{ plies: [
        { action_id: 3, color: 1, d1: 1, d2: 4, moves: [{ from: 1, pips: 4 }], analysis: {
            alternatives: [{ equity: 0.10 }, { equity: 0.05, is_played: true }],
            equity_loss: 0.05,
        } },
        { action_id: 27, color: 1, analysis: { equity_loss: 0.10 } },
    ] }] };
    const plain = matchStats(doc).seats.white;
    assert.equal(plain.decisions, 2);
    close(plain.eqLostTotal, 0.15, 'equity lost');
    close(plain.xr, 500 * 0.15 / 1, 'XR');

    const og = matchStats(doc, { resignInXr: true }).seats.white;
    assert.equal(og.decisions, 1);
    close(og.eqLostTotal, 0.05, 'equity lost');
    close(og.eqLostResign, 0.10, 'resign loss');
    close(og.xr, 500 * 0.15 / 1, 'XR');
});

test('marks count every key of a site\'s ladder', () => {
    const ladder = [{ threshold: 0.080, key: 'blunder' }, { threshold: 0.020, key: 'error' }];
    const stats = matchStats(load('opengammon_played3'), { ladder });
    for (const seat of ['white', 'black']) {
        const { marks, blunders, errors, inaccuracies } = stats.seats[seat];
        assert.deepEqual(Object.keys(marks).sort(), ['blunder', 'error']);
        assert.equal(marks.blunder, blunders);
        assert.equal(marks.error, errors);
        assert.equal(inaccuracies, 0);
    }
});
