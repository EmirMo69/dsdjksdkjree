// analysisView over Combined documents OpenGammon's analysis writes.
//
// The fixtures are the codec's JSON projection of OpenGammon's graft test
// matches (fixtures/README.md): a 3-point match played out, one ended by a
// resignation, one by a forfeit with an unplayed roll, and a money session.
// Each match block is in MWC with `emg_anchors`, so every number here goes
// through the EMG conversion the view promises.
//
// Run:  node --test app/frontend/static/js/ogxm-view/tests/*.test.mjs
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

import { analysisView, analysisBlocks, highestBlock } from '../view.js';
import { DEFAULT_LADDER } from '../ladder.js';
import { emgLoss } from '../units.js';
import { ACTION_DOUBLE, ACTION_TAKE, ACTION_BEAVER, ACTION_RACCOON } from '../schema.js';

const load = (name) => JSON.parse(readFileSync(
    new URL(`./fixtures/${name}.json`, import.meta.url), 'utf8'));
const FIXTURES = ['opengammon_played3', 'opengammon_resign', 'opengammon_forfeit', 'opengammon_money'];
const plies = (doc) => doc.games.flatMap((g) => g.plies);

// A ladder with OpenGammon's two marks, worst first.
const TWO_MARKS = [
    { threshold: 0.080, key: 'blunder' },
    { threshold: 0.020, key: 'error' },
];

test('under the default ladder every mark is the codec\'s own classification', () => {
    // The codec classifies each decision's EMG loss with the same six bands, so
    // a view that converts and grades correctly agrees with it on every ply.
    let graded = 0;
    for (const name of FIXTURES) {
        const doc = load(name);
        const view = analysisView(doc);
        plies(doc).forEach((ply, ref) => {
            const v = view.plies[ref];
            const a = ply.analysis;
            if (v.checker) {
                assert.equal(v.checker.mark?.key ?? null, a.classification, `${name} ply ${ref} checker`);
                graded++;
            }
            if (v.cube && v.cube.loss != null) {
                const stored = v.kind === 'cube' ? a.classification : a.cube_decision.classification;
                assert.equal(v.cube.mark?.key ?? null, stored, `${name} ply ${ref} cube`);
                graded++;
            }
        });
    }
    assert.ok(graded > 150, `only ${graded} decisions graded`);
});

test('losses are EMG, and the ladder changes the marks and nothing else', () => {
    const doc = load('opengammon_played3');
    const byDefault = analysisView(doc);
    const byTwo = analysisView(doc, { ladder: TWO_MARKS });
    plies(doc).forEach((ply, ref) => {
        const a = byDefault.plies[ref].checker;
        const b = byTwo.plies[ref].checker;
        if (!a) return;
        assert.equal(a.loss, emgLoss(ply.analysis));
        assert.equal(b.loss, a.loss);
        const expect = a.loss >= 0.080 ? 'blunder' : a.loss >= 0.020 ? 'error' : null;
        assert.equal(b.mark?.key ?? null, expect, `ply ${ref}`);
    });
});

test('a checker decision lists the alternatives in EMG, the played one marked', () => {
    const doc = load('opengammon_played3');
    const view = analysisView(doc);
    for (const v of view.plies) {
        if (!v.checker) continue;
        const { alternatives, playedIndex, bestEquity, loss } = v.checker;
        const stored = v.decision.alternatives;
        assert.equal(alternatives.length, stored.length);
        assert.equal(playedIndex, stored.findIndex((a) => a.is_played));
        assert.equal(alternatives[0].equity, bestEquity);
        assert.equal(alternatives[0].equity_loss, 0);
        // The MWC each row was stored in stays beside its EMG.
        alternatives.forEach((row, i) => assert.equal(row.mwc, stored[i].equity));
        if (playedIndex >= 0) {
            assert.ok(Math.abs(alternatives[playedIndex].equity_loss - loss) < 1e-4,
                `ply ${v.ref}: the played row's loss is not the decision's`);
        }
    }
});

test('a money block has no anchors and is read as stored', () => {
    const doc = load('opengammon_money');
    const view = analysisView(doc);
    const v = view.plies.find((p) => p.checker && p.checker.loss > 0);
    assert.equal(v.checker.loss, v.decision.equity_loss);
    assert.equal(v.checker.alternatives[0].mwc, undefined);
});

test('the cube triple is EMG, a double ply carries the action it played', () => {
    const doc = load('opengammon_played3');
    const view = analysisView(doc);
    const double = view.plies.find((p) => p.actionId === ACTION_DOUBLE);
    assert.equal(double.cube.playedAction, 'double');
    assert.equal(double.cube.dp, 1, 'a pass is +1 in EMG');
    const take = view.plies.find((p) => p.actionId === ACTION_TAKE);
    assert.equal(take.cube.playedAction, 'take');
    assert.equal(take.notation, 'Takes');
});

test('the score each game opens at, and points capped at what the winner needed', () => {
    const view = analysisView(load('opengammon_forfeit'));
    assert.deepEqual(view.games.map((g) => [g.scoreBefore, g.winner, g.points, g.termination]), [
        [{ white: 0, black: 0 }, 'white', 2, 'dropped'],
        [{ white: 2, black: 0 }, 'white', 1, 'forfeited'],
    ]);
    assert.equal(view.games[1].firstRef, view.games[0].plyCount);
});

test('the cube value walks doubles and takes', () => {
    const view = analysisView(load('opengammon_money'));
    const cubePlies = view.plies.filter((p) => p.kind === 'cube' && p.game === 0)
        .map((p) => [p.notation, p.cubeValue]);
    assert.deepEqual(cubePlies.slice(0, 4), [['Doubles', 1], ['Takes', 1], ['Doubles', 2], ['Takes', 2]]);
    const after = view.plies.find((p) => p.game === 0 && p.ref > 34 && p.kind === 'roll');
    assert.equal(after.cubeValue, 4);
});

test('a beaver quadruples the cube and a raccoon doubles it again', () => {
    const doc = { match_length: 0, games: [{ plies: [
        { action_id: ACTION_DOUBLE, color: 1 },
        { action_id: ACTION_BEAVER, color: 0 },
        { action_id: ACTION_RACCOON, color: 1 },
        { action_id: 3, color: 0, d1: 1, d2: 4, moves: [] },
    ] }] };
    assert.deepEqual(analysisView(doc).plies.map((p) => p.cubeValue), [1, 1, 4, 8]);
});

test('an unplayed roll has no checker decision', () => {
    const view = analysisView(load('opengammon_forfeit'));
    const unplayed = view.plies.filter((p) => p.unplayedRoll);
    assert.equal(unplayed.length, 1);
    assert.equal(unplayed[0].checker, null);
    assert.equal(view.plies[unplayed[0].ref + 1].kind, 'resign');
});

test('a ply\'s seat is the player whose decision it holds', () => {
    const doc = load('opengammon_played3');
    const view = analysisView(doc);
    plies(doc).forEach((ply, ref) => {
        assert.equal(view.plies[ref].seat, ply.color === 1 ? 'white' : 'black');
    });
});

test('the view opens on the deeper block, and any block can be asked for', () => {
    const doc = load('opengammon_forfeit_two_blocks');
    const blocks = analysisBlocks(doc);
    assert.deepEqual(blocks.map((b) => [b.index, b.preset, b.checkerPly, b.complete]),
        [[0, '2ply', 3, true], [1, '3ply', 4, false]]);
    assert.equal(highestBlock(blocks), 1);

    const deep = analysisView(doc);
    assert.equal(deep.block, 1);
    const covered = new Set(blocks[1].coverage);
    for (const v of deep.plies) {
        if (covered.has(v.ref)) assert.ok(v.decision, `ply ${v.ref} is in block 1's coverage`);
        else assert.equal(v.decision, null, `ply ${v.ref} is not`);
    }

    const base = analysisView(doc, { block: 0 });
    assert.equal(base.block, 0);
    assert.ok(base.plies.every((v, ref) => v.decision || !plies(doc)[ref].analysis));
    assert.equal(analysisView(doc, { block: 7 }).block, 1, 'an unknown block falls back');
});

test('a Match document gives the replay with no blocks', () => {
    const doc = load('opengammon_played3');
    delete doc.analysis_info;
    for (const ply of plies(doc)) delete ply.analysis;
    const view = analysisView(doc);
    assert.deepEqual(view.blocks, []);
    assert.equal(view.block, null);
    assert.equal(view.plies.length, 75);
    assert.ok(view.plies.every((v) => v.decision === null && v.checker === null));
    assert.equal(view.plies[0].notation, '13/8 6/2');
    assert.deepEqual(view.plies[0].dice, [4, 5]);
});

test('DEFAULT_LADDER is the ladder a view grades by when given none', () => {
    const doc = load('opengammon_played3');
    assert.deepEqual(analysisView(doc).plies, analysisView(doc, { ladder: DEFAULT_LADDER }).plies);
});
