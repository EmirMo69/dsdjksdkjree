// The default ladder at every boundary, from the fixture the server's ladder
// is held to as well (fixtures/error-ladder-fixture.json).
//
// Run:  node --test app/frontend/static/js/ogxm-view/tests/*.test.mjs
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

import {
    CLASSIFICATIONS, DEFAULT_LADDER, classifyError, dqiScore, dqiPercent, dqiRating, DQI_RATINGS,
    computeXr, isXrCubeNoDecision,
} from '../ladder.js';

const { probes } = JSON.parse(readFileSync(
    new URL('./fixtures/error-ladder-fixture.json', import.meta.url), 'utf8'));

test('every probe lands in its band with its DQI score', () => {
    for (const p of probes) {
        assert.equal(classifyError(p.equity_loss)?.key ?? null, p.band, `loss ${p.equity_loss}`);
        assert.equal(dqiScore(p.equity_loss), p.dqi, `loss ${p.equity_loss}`);
    }
});

test('DEFAULT_LADDER is the ladder classifyError uses without one', () => {
    assert.equal(DEFAULT_LADDER, CLASSIFICATIONS);
    for (const p of probes) {
        assert.deepEqual(classifyError(p.equity_loss, DEFAULT_LADDER), classifyError(p.equity_loss));
    }
});

test('a site\'s own ladder grades by its own bands', () => {
    const ladder = [{ threshold: 0.080, key: 'blunder' }, { threshold: 0.020, key: 'error' }];
    assert.equal(classifyError(0.019, ladder), null);
    assert.equal(classifyError(0.020, ladder).key, 'error');
    assert.equal(classifyError(-0.1, ladder).key, 'blunder', 'a loss is graded by its size');
    assert.equal(classifyError(null, ladder), null);
});

test('DQI is clamped to a percentage and named by the rating ladder', () => {
    assert.equal(dqiPercent(0, 0), null);
    assert.equal(dqiPercent(-5, 2), 0);
    assert.equal(dqiPercent(3, 3), 100);
    assert.equal(dqiRating(null), null);
    assert.equal(dqiRating(100).label, DQI_RATINGS[0].label);
    assert.equal(dqiRating(0).label, DQI_RATINGS.at(-1).label);
});

test('XR, and when a cube left alone is an XR decision', () => {
    assert.equal(computeXr(0.1, 0), null);
    assert.equal(computeXr(0.1, 2), 25);
    assert.equal(isXrCubeNoDecision(0.5, 0.5, 1.0), false, 'no gap');
    assert.equal(isXrCubeNoDecision(-0.8, -0.9, 1.0), false, 'both sides losing badly');
    assert.equal(isXrCubeNoDecision(0.4, 0.5, 1.0), true, 'close');
    assert.equal(isXrCubeNoDecision(0.2, 0.9, 1.0), true, 'doubling was right');
    assert.equal(isXrCubeNoDecision(0.9, 0.2, 1.0), false, 'a clear hold');
});
