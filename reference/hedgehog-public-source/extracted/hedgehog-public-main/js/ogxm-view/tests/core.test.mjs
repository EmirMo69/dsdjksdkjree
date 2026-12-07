// The lifted modules: notation, plies, the score walk, units, the cube math,
// move rows and the ply convention. Hedgehog's own suite covers them in depth
// through its re-exports; these are the cases a reader of the module alone
// needs to trust it.
//
// Run:  node --test app/frontend/static/js/ogxm-view/tests/*.test.mjs
import { test } from 'node:test';
import { readFileSync, readdirSync } from 'node:fs';
import assert from 'node:assert/strict';

import {
    movesToNotation, notationToMoves, compactNotation, normalizeMoveKey, expandNotationSteps,
    moveStepsForColor, ogidToBoardArray, parseNotation, NO_MOVE_NOTATION,
} from '../notation.js';
import { plyNotation, plyRef, plyAt, isUnplayedRoll, decisionColor } from '../plies.js';
import { isCrawfordGame, capPointsWon, matchScoreWalk, clampScore } from '../score.js';
import { emgValue, emgLoss } from '../units.js';
import { cubeTriple, shouldTake, shouldDouble, cubeActionLoss } from '../cube.js';
import { estimateCutoff, toMoveRow } from '../move-rows.js';
import { displayPly, displayPreset, presetRank } from '../ply-convention.js';
import * as index from '../index.js';

const OPENING = '11ccccchhhjjjjj:66666888dddddoo:N0N:31:B:IB:0:0:5:0';

test('moves and notation, both ways', () => {
    const moves = [{ from: 17, pips: 3 }, { from: 19, pips: 1 }];
    assert.equal(movesToNotation(moves, true, OPENING), '8/5 6/5');
    assert.deepEqual(notationToMoves('8/5 6/5', true, 3, 1), moves);
    assert.equal(movesToNotation([], true), NO_MOVE_NOTATION);
    assert.deepEqual(parseNotation('bar/22* 6/off'), [{ from: 'bar', to: 22 }, { from: 6, to: 'off' }]);
});

test('compact notation collapses, groups and keeps hits', () => {
    assert.equal(compactNotation('6/4 4/3'), '6/3');
    assert.equal(compactNotation('22/16 22/16 16/10 16/10'), '22/10(2)');
    assert.equal(compactNotation('8/5* 5/2'), '8/5*/2');
    assert.equal(compactNotation('6/2* 6/2'), '6/2*(2)');
});

test('compacting compact notation changes nothing', () => {
    for (const n of ['6/2(2)', '13/7*', 'bar/18*', '24/20*/18', '22/10(2)', '24/18 13/9', '6/2*(2)']) {
        assert.equal(compactNotation(n), n);
    }
    assert.equal(compactNotation('13/11 bar/20'), 'bar/20 13/11');
    assert.equal(compactNotation('6/4 6/4 4/2 4/2'), '6/2(2)');
});

// An alternative's steps are stored sorted, not in play order. Replayed as
// stored, the hop from 22 lifted a checker that was not there yet and the entry
// read as a hit on an empty point: "22/16 bar/22*".
test('hits are replayed in play order, not stored order', () => {
    const before = '1119ccchhjjjjll:66666888ddddiop:N0N:36:W:R:0:0:5:8';
    const stored = [{ from: 22, pips: 6 }, { from: 25, pips: 3 }];
    assert.equal(movesToNotation(stored, false, before), 'bar/16');
    // A real hit is still marked, whichever order the steps arrive in.
    const hit = '1119ccchhjjjjll:66666888ddddiop:N0N:36:W:R:0:0:5:8'.replace('ll:', 'lm:');
    assert.equal(movesToNotation(stored, false, hit), 'bar/22*/16');
});

test('a row shows the codec\'s notation compacted', () => {
    const row = toMoveRow({ notation: 'bar/22 22/16', equity: 0 }, { bestEquity: 0, rank: 1 });
    assert.equal(row.notation, 'bar/16');
});

test('a move\'s identity ignores how it was written', () => {
    assert.equal(normalizeMoveKey('24/18/13'), normalizeMoveKey('24/18 18/13'));
    assert.equal(normalizeMoveKey('24/23/20*'), normalizeMoveKey('24/23/20'));
    assert.equal(normalizeMoveKey('13/11(2)'), normalizeMoveKey('13/11 13/11'));
});

test('hops keep the chain and the hit, in absolute pips', () => {
    assert.deepEqual(expandNotationSteps('6/4*/2'), [
        { from: '6', to: '4', hit: true, chained: false },
        { from: '4', to: '2', hit: false, chained: true },
    ]);
    assert.deepEqual(moveStepsForColor('13/8 6/off', 'black'), [
        { from: 13, to: 8, hit: false, chained: false },
        { from: 6, to: -1, hit: false, chained: false },
    ]);
});

test('an OGID decodes to the signed 26-slot board', () => {
    const board = ogidToBoardArray(OPENING);
    assert.equal(board.reduce((a, v) => a + Math.max(0, v), 0), 15);
    assert.equal(board.reduce((a, v) => a + Math.max(0, -v), 0), 15);
    assert.equal(board[1], 2);
    assert.equal(board[24], -2);
});

test('plies: notation, address, unplayed rolls and whose decision it is', () => {
    assert.equal(plyNotation({ action_id: 21 }), 'Doubles');
    const match = { games: [{ plies: [{}, {}] }, { plies: [{}] }] };
    assert.equal(plyRef(match, 1, 0), 2);
    assert.deepEqual(plyAt(match, 2), { gameOrdinal: 1, plyIndex: 0 });
    assert.equal(plyAt(match, 3), null);
    assert.equal(isUnplayedRoll([{ action_id: 3, moves: [] }, { action_id: 27 }], 0), true);
    // An illegal play's colour is the side on roll after it; the move is the other's.
    assert.equal(decisionColor({ action_id: 31, d1: 3, d2: 1, color: 1 }), 0);
});

test('the score: Crawford, the cap and the walk', () => {
    assert.equal(isCrawfordGame(5, 4, 2, false), true);
    assert.equal(isCrawfordGame(5, 4, 2, true), false);
    assert.equal(capPointsWon(7, 6, 4), 1);
    assert.equal(capPointsWon(0, 6, 4), 4);
    assert.deepEqual(
        matchScoreWalk([{ winner: 0, points_won: 4 }, { winner: 1, points_won: 2 }], 5, { white: 3, black: 0 }),
        { white: 5, black: 2, before: [{ white: 3, black: 0 }, { white: 5, black: 0 }] });
    assert.equal(clampScore(9, 7), 7);
});

test('EMG over anchors, and money as it is', () => {
    const rec = { emg_anchors: [0.4, 0.6], equity_loss: 0.01 };
    assert.equal(emgValue(rec, 0.5), 0);
    assert.ok(Math.abs(emgLoss(rec) - 0.1) < 1e-12);
    assert.equal(emgLoss({ equity_loss: 0.03 }), 0.03);
});

test('the cube triple and its verdicts', () => {
    const r = { no_double_equity: 0.5, double_take_equity: 0.6, double_pass_equity: 1 };
    assert.deepEqual(cubeTriple(r), { nd: 0.5, dt: 0.6, dp: 1 });
    assert.equal(shouldTake(r), true);
    assert.equal(shouldDouble(r), true);
    assert.ok(Math.abs(cubeActionLoss(r, 'no_double') - 0.1) < 1e-12);
    const tooGood = { no_double_equity: 0.5, double_take_equity: 1.2, double_pass_equity: 1 };
    assert.ok(Math.abs(cubeActionLoss(tooGood, 'take') - 0.2) < 1e-12);
});

test('move rows and the shortlist cutoff, with a site\'s ply formatter', () => {
    const row = toMoveRow({ move_notation: '', eval: { equity: 0.1 } }, { bestEquity: 0.3, rank: 2 });
    assert.equal(row.notation, NO_MOVE_NOTATION);
    assert.ok(Math.abs(row.equity_loss - 0.2) < 1e-12);
    assert.equal(row.is_best, false);
    assert.deepEqual(estimateCutoff([{ ply: 2 }, { ply: 2 }, { ply: 1 }]),
        { index: 2, label: 'searched 2-ply only', depth: '2-ply' });
    assert.equal(estimateCutoff([{ ply: 2 }, { ply: 1 }], (p) => `<${p}>`).depth, '<1>');
});

test('the ply convention reads one above the engine', () => {
    assert.equal(displayPly(1), '2-ply');
    assert.equal(displayPreset('++'), '++ rollout');
    assert.equal(displayPreset('2ply'), '3-ply');
    assert.equal(displayPreset('import'), 'import', 'an unknown preset comes back as written');
    assert.equal(presetRank('3ply'), 3);
    assert.equal(presetRank('import'), 0);
});

test('index.js exports one binding per name', () => {
    // `export *` silently drops a name two modules both export; each public
    // function must still be reachable through the index.
    for (const name of ['analysisView', 'matchStats', 'clockSeries', 'thinkTimes', 'classifyError',
        'DEFAULT_LADDER', 'movesToNotation', 'matchScoreWalk', 'emgLoss', 'cubeTriple', 'toMoveRow',
        'displayPly', 'plyNotation', 'diceToActionId', 'ACTION_DOUBLE']) {
        assert.ok(name in index, `${name} is not exported by index.js`);
    }
});

test('the module imports nothing from outside its directory', () => {
    // It is published on its own, so a sibling path or an absolute one would
    // resolve in Hedgehog's tree and nowhere else.
    const dir = new URL('../', import.meta.url);
    for (const name of readdirSync(dir).filter((f) => f.endsWith('.js'))) {
        const text = readFileSync(new URL(name, dir), 'utf8');
        for (const [, spec] of text.matchAll(/(?:^|\n)\s*(?:import|export)\b[^'"]*?from\s+['"]([^'"]+)['"]/g)) {
            assert.match(spec, /^\.\/[\w-]+\.js$/, `${name} imports ${spec}`);
        }
    }
});
