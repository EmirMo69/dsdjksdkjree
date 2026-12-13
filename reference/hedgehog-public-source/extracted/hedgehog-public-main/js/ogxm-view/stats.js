/**
 * Per-seat and per-match statistics from the decisions of one analysis.
 *
 * Counting rules, each one shared with a server that stores these figures, so a
 * match list and the analysis page that recomputes them agree:
 *
 * - **A decision** is every analysed record except a checker play with fewer
 *   than two legal moves and a roll nobody played: a cube action always, a
 *   missed double as a record of its own, a priced resignation (unless
 *   `resignInXr`, below).
 * - **The equity total, ER and DQI** are over those decisions, every loss in EMG.
 * - **XR** is the equity total over the XR decisions: a checker play whose
 *   alternatives spread over 0.001, a cube action always, and a cube left alone
 *   where the cube question was close or doubling was right.
 * - **`resignInXr`** counts a priced resignation as OpenGammon does instead: its
 *   loss is added to XR's numerator and to nothing else.
 *
 * Marks are graded by the caller's ladder over the EMG loss, or read from the
 * stored `classification` when `classification: 'stored'` is asked for. The
 * named tallies (`inaccuracies`, `errors`, `blunders`) are the default ladder's
 * keys; `marks` counts every key whatever the ladder.
 */

import { ACTION_DOUBLE, ACTION_TAKE, ACTION_DROP, ACTION_FORFEIT } from './schema.js';
import {
    isDiceAction, isCubeAction, isIllegalPlay, isResignAction, isUnplayedRoll, decisionColor,
} from './plies.js';
import {
    classifyError, DEFAULT_LADDER, dqiScore, dqiPercent, isAnalysedCheckerDecision,
    isXrCheckerDecision, isXrCubeNoDecision, computeXr,
} from './ladder.js';
import { emgLoss } from './units.js';
import { cubeTriple } from './cube.js';
import { analysisBlocks, highestBlock, plyDecisions } from './view.js';
import { matchPlies, thinkTimes } from './clock.js';

const BLUNDER_KEYS = new Set(['blunder', 'whopper', 'double_whopper']);

/** An empty seat. */
export function newSeatStats() {
    return {
        checkerErrors: 0,
        checkerBlunders: 0,
        cubeErrors: 0,
        cubeBlunders: 0,
        inaccuracies: 0,
        errors: 0,
        blunders: 0,
        marks: {},
        eqLostChecker: 0,
        eqLostCube: 0,
        eqLostMissed: 0,
        eqLostTotal: 0,
        eqLostResign: 0,
        correctMoves: 0,
        totalMoves: 0,
        gamesPlayed: 0,
        doublesSent: 0,
        takes: 0,
        passes: 0,
        missedDoubles: 0,
        illegalPlays: 0,
        dqiSum: 0,
        dqiCount: 0,
        xrDecisions: 0,
        // Plies with a measured think time, which need not be analysed ones.
        timeTotalMs: 0,
        timeMaxMs: 0,
        timeDecisions: 0,
    };
}

/** The seat a ply's decisions belong to. A marker ply has no colour and reads as Black. */
function seatOf(ply) {
    return decisionColor(ply) === 1 ? 'white' : 'black';
}

function count(key, seat) {
    if (!key) return;
    seat.marks[key] = (seat.marks[key] || 0) + 1;
    if (key === 'inaccuracy') seat.inaccuracies++;
    else if (key === 'error') seat.errors++;
    else if (BLUNDER_KEYS.has(key)) seat.blunders++;
}

function finish(seat, resignInXr) {
    seat.dqi = dqiPercent(seat.dqiSum, seat.dqiCount);
    seat.errorRate = seat.dqiCount > 0 ? seat.eqLostTotal / seat.dqiCount : null;
    const xrLost = seat.eqLostTotal + (resignInXr ? seat.eqLostResign : 0);
    seat.xr = computeXr(xrLost, seat.xrDecisions);
    seat.decisions = seat.dqiCount;
    seat.timeAvgMs = seat.timeDecisions > 0 ? seat.timeTotalMs / seat.timeDecisions : null;
    return seat;
}

/**
 * Statistics of one analysis of a match.
 *
 * @param {Object} doc - the codec's JSON projection, or a match in the same shape
 * @param {Object} [options]
 * @param {Array} [options.ladder] - bands a loss is graded by, worst first
 * @param {'ladder'|'stored'} [options.classification] - grade by the ladder, or
 *        read each record's stored `classification`
 * @param {boolean} [options.resignInXr] - a priced resignation counts in XR alone
 * @param {(ply: Object) => Object|null} [options.decisionsOf] - a ply's analysis
 *        object; the highest block's by default
 * @returns {{seats: {white: Object, black: Object}, inaccuracies: number,
 *            errors: number, blunders: number, missedDoubles: number,
 *            illegalPlays: number, totalEquityLost: number, decisions: number,
 *            totalXrDecisions: number, totalTimeMs: number, timeAvgMs: number|null,
 *            timeMaxMs: number, timeDecisions: number}}
 */
export function matchStats(doc, {
    ladder = DEFAULT_LADDER, classification = 'ladder', resignInXr = false, decisionsOf = null,
} = {}) {
    const block = decisionsOf ? null : (highestBlock(analysisBlocks(doc)) ?? 0);
    const decisions = decisionsOf || ((ply) => plyDecisions(ply, block));
    const grade = (rec, loss) => (classification === 'stored'
        ? rec.classification ?? null
        : classifyError(loss, ladder)?.key ?? null);
    const seats = { white: newSeatStats(), black: newSeatStats() };
    let missedDoubles = 0, illegalPlays = 0, totalEquityLost = 0, decisionCount = 0;

    for (const game of doc?.games || []) {
        seats.white.gamesPlayed++;
        seats.black.gamesPlayed++;
    }

    const times = thinkTimes(doc);
    const all = matchPlies(doc);
    all.forEach((ply, ref) => {
        const seat = seats[seatOf(ply)];
        const dt = times[ref];
        if (dt != null) {
            seat.timeTotalMs += dt;
            seat.timeDecisions++;
            if (dt > seat.timeMaxMs) seat.timeMaxMs = dt;
        }
        if (isIllegalPlay(ply)) {
            illegalPlays++;
            seat.illegalPlays++;
        }

        const a = decisions(ply);
        if (!a) return;
        const loss = emgLoss(a) || 0;
        const resign = isResignAction(ply.action_id) || ply.action_id === ACTION_FORFEIT;

        if (resign && resignInXr) {
            seat.eqLostResign += loss;
            return;
        }

        const key = grade(a, loss);
        const unplayed = !!ply.unplayed_roll || isUnplayedRoll(all, ref);
        const isDecision = isCubeAction(ply.action_id)
            || (!unplayed && isAnalysedCheckerDecision(a.alternatives));
        if (isDecision) {
            decisionCount++;
            totalEquityLost += loss;
            seat.eqLostTotal += loss;
            seat.dqiSum += dqiScore(loss);
            seat.dqiCount++;
            count(key, seat);
        }

        if (isCubeAction(ply.action_id)) {
            if (ply.action_id === ACTION_DOUBLE) seat.doublesSent++;
            else if (ply.action_id === ACTION_TAKE) seat.takes++;
            else if (ply.action_id === ACTION_DROP) seat.passes++;
            seat.xrDecisions++;
            if (key && key !== 'minor') {
                seat.cubeErrors++;
                if (BLUNDER_KEYS.has(key)) seat.cubeBlunders++;
                seat.eqLostCube += loss;
            }
            return;
        }
        if (!isDiceAction(ply.action_id) && !isIllegalPlay(ply)) return;

        if (!unplayed) {
            seat.totalMoves++;
            if (isXrCheckerDecision(a.alternatives, a)) seat.xrDecisions++;
            if (key && key !== 'minor') {
                seat.checkerErrors++;
                if (BLUNDER_KEYS.has(key)) seat.checkerBlunders++;
                seat.eqLostChecker += loss;
            } else {
                seat.correctMoves++;
            }
        }

        const md = a.missed_double ?? null;
        if (a.cube_decision && !md) {
            const { nd, dt: dtEq, dp } = cubeTriple(a.cube_decision);
            if (isXrCubeNoDecision(nd, dtEq, dp)) seat.xrDecisions++;
        }
        if (md) {
            const mdLoss = emgLoss(md) || 0;
            seat.missedDoubles++;
            missedDoubles++;
            totalEquityLost += mdLoss;
            seat.eqLostTotal += mdLoss;
            seat.eqLostMissed += mdLoss;
            decisionCount++;
            seat.dqiSum += dqiScore(mdLoss);
            seat.dqiCount++;
            count(grade(md, mdLoss), seat);
            const t = cubeTriple(md);
            if (isXrCubeNoDecision(t.nd, t.dt, t.dp)) seat.xrDecisions++;
        }
    });

    finish(seats.white, resignInXr);
    finish(seats.black, resignInXr);
    const w = seats.white, b = seats.black;
    const timeDecisions = w.timeDecisions + b.timeDecisions;
    const totalTimeMs = w.timeTotalMs + b.timeTotalMs;
    return {
        seats,
        inaccuracies: w.inaccuracies + b.inaccuracies,
        errors: w.errors + b.errors,
        blunders: w.blunders + b.blunders,
        missedDoubles,
        illegalPlays,
        totalEquityLost,
        decisions: decisionCount,
        totalXrDecisions: w.xrDecisions + b.xrDecisions,
        totalTimeMs,
        timeAvgMs: timeDecisions > 0 ? totalTimeMs / timeDecisions : null,
        timeMaxMs: Math.max(w.timeMaxMs, b.timeMaxMs),
        timeDecisions,
    };
}
