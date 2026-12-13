/**
 * analysisView: one Combined OGXM JSON document as the model an analysis page draws.
 *
 * The input is the codec's JSON projection of a Combined file (a match with one
 * or more analysis blocks); a Match document gives the same model with no
 * blocks. The output is plain data: per ply what was played and what it cost,
 * per game the score it opened at and how it ended, and the blocks a reader can
 * switch between.
 *
 * Decisions settled here, which a caller must not re-derive:
 *
 * - **Every loss and every equity is EMG.** A block quoted in MWC carries
 *   `emg_anchors` on each decision, and the conversion goes through units.js; a
 *   money block is already EMG. The raw stored value stays on `decision`.
 * - **Marks come from the caller's ladder**, never from the stored
 *   `classification`, which is the writer's ladder and not necessarily the
 *   page's.
 * - **The view opens on the highest block**: a rollout above any fixed depth,
 *   then the deeper checker ply, then a complete block over a partial one.
 *   `options.block` names another by its index in the document.
 */

import {
    ACTION_DOUBLE, ACTION_TAKE, ACTION_DROP, ACTION_BEAVER, ACTION_RACCOON,
    ACTION_CUBE_SET, ACTION_RESIGN_GAME, ACTION_RESIGN_MATCH, ACTION_FORFEIT,
    ACTION_SET_POSITION,
} from './schema.js';
import {
    isDiceAction, isIllegalPlay, isUnplayedRoll, decisionColor, plyNotation,
} from './plies.js';
import { classifyError, DEFAULT_LADDER, isAnalysedCheckerDecision } from './ladder.js';
import { matchScoreWalk, matchStartScores, capPointsWon } from './score.js';
import { emgLoss, emgValue, anchorsOf } from './units.js';
import { cubeTriple } from './cube.js';
import { toMoveRow } from './move-rows.js';

const CUBE_ACTIONS = new Set([ACTION_DOUBLE, ACTION_TAKE, ACTION_DROP, ACTION_BEAVER, ACTION_RACCOON]);
const RESIGN_ACTIONS = new Set([ACTION_RESIGN_GAME, ACTION_RESIGN_MATCH, ACTION_FORFEIT]);
// Spec 9.6: 0 is White. A ply's `color` has the other polarity, 1 is White.
const WINNER = { 0: 'white', 1: 'black' };
const PLAYED_CUBE = {
    [ACTION_DOUBLE]: 'double', [ACTION_TAKE]: 'take', [ACTION_DROP]: 'pass',
    [ACTION_BEAVER]: 'beaver', [ACTION_RACCOON]: 'raccoon',
};

/** The document's analysis blocks, in file order, as the view describes them. */
export function analysisBlocks(doc) {
    const infos = Array.isArray(doc?.analyses_info) ? doc.analyses_info
        : doc?.analysis_info ? [doc.analysis_info] : [];
    return infos.map((info, index) => ({
        index,
        id: info.analysis_id ?? null,
        preset: info.level?.preset ?? null,
        checkerPly: info.level?.checker_ply ?? null,
        cubePly: info.level?.cube_ply ?? null,
        rollout: !!info.level?.rollout,
        complete: !!info.complete,
        currency: info.currency ?? null,
        modelName: info.model_name ?? null,
        coverage: info.coverage ?? null,
    }));
}

/** The index of the block a view opens on, or null when the document has none. */
export function highestBlock(blocks) {
    let best = null;
    for (const b of blocks) {
        if (!best || compareBlocks(b, best) > 0) best = b;
    }
    return best ? best.index : null;
}

function compareBlocks(a, b) {
    return (Number(a.rollout) - Number(b.rollout))
        || ((a.checkerPly ?? -1) - (b.checkerPly ?? -1))
        || (Number(a.complete) - Number(b.complete));
}

/** The analysis object a ply holds for one block, or null. */
export function plyDecisions(ply, blockIndex) {
    if (blockIndex == null) return null;
    if (Array.isArray(ply.analyses)) {
        return ply.analyses.find((a) => (a.analysis_index ?? 0) === blockIndex) ?? null;
    }
    return blockIndex === 0 ? (ply.analysis ?? null) : null;
}

/** A loss in EMG with the caller's mark, or null when nothing was stored. */
function graded(rec, ladder) {
    const loss = emgLoss(rec);
    if (loss == null) return { loss: null, mark: null };
    return { loss, mark: classifyError(loss, ladder) };
}

function checkerView(a, ladder) {
    const alts = Array.isArray(a.alternatives) ? a.alternatives : null;
    if (!alts && a.equity_loss == null) return null;
    const emg = (v) => (v == null ? null : emgValue(a, v));
    const best = emg(a.best_equity ?? alts?.[0]?.equity);
    const mwc = anchorsOf(a) != null;
    const rows = (alts || []).map((alt, i) => {
        const row = toMoveRow({ ...alt, equity: emg(alt.equity) },
            { bestEquity: best, isPlayed: !!alt.is_played, rank: i + 1 });
        if (mwc) row.mwc = alt.equity;
        return row;
    });
    return {
        alternatives: rows,
        alternativesTotal: a.alternatives_total ?? rows.length,
        playedIndex: rows.findIndex((r) => r.is_played),
        bestEquity: best,
        isDecision: isAnalysedCheckerDecision(alts),
        ...graded(a, ladder),
    };
}

function cubeView(rec, ladder, playedAction) {
    if (!rec) return null;
    const anchors = anchorsOf(rec);
    const triple = anchors
        ? {
            nd: emgValue(rec, rec.no_double_equity ?? null),
            dt: emgValue(rec, rec.double_take_equity ?? null),
            dp: emgValue(rec, rec.double_pass_equity ?? null),
        }
        : cubeTriple(rec);
    return {
        ...triple,
        correctAction: rec.correct_action ?? null,
        playedAction,
        ...graded(rec, ladder),
    };
}

function resignView(a, ladder) {
    return {
        correctValue: a.correct_value ?? null,
        ...graded(a, ladder),
    };
}

/**
 * The cube value after a ply, given the value before it (spec 5.4.4, M6).
 * `pending` is the value a double put on offer, which the answer resolves.
 */
function cubeAfter(ply, value, pending) {
    switch (ply.action_id) {
    case ACTION_DOUBLE: return { value, pending: value };
    case ACTION_TAKE: return { value: (pending ?? value) * 2, pending: null };
    case ACTION_BEAVER: return { value: (pending ?? value) * 4, pending: null };
    case ACTION_RACCOON: return { value: value * 2, pending: null };
    case ACTION_CUBE_SET: return { value: ply.cube_value ?? value, pending: null };
    default: return { value, pending };
    }
}

function plyKind(ply) {
    if (isDiceAction(ply.action_id)) return 'roll';
    if (CUBE_ACTIONS.has(ply.action_id)) return 'cube';
    if (RESIGN_ACTIONS.has(ply.action_id)) return 'resign';
    if (ply.action_id === ACTION_SET_POSITION) return isIllegalPlay(ply) ? 'illegal' : 'set';
    if (ply.color == null) return 'marker';
    return 'other';
}

function plyView(ply, ctx) {
    const kind = plyKind(ply);
    const a = plyDecisions(ply, ctx.block);
    const view = {
        ref: ctx.ref,
        game: ctx.game,
        index: ctx.index,
        actionId: ply.action_id,
        kind,
        seat: ply.color == null ? null : (decisionColor(ply) === 1 ? 'white' : 'black'),
        before: ply.ogid_before ?? null,
        after: ply.ogid_after ?? null,
        dice: ply.d1 > 0 && ply.d2 > 0 ? [ply.d1, ply.d2] : null,
        notation: plyNotation(ply),
        cubeValue: ctx.cubeValue,
        timestampMs: typeof ply.timestamp_ms === 'number' ? ply.timestamp_ms : null,
        unplayedRoll: !!ply.unplayed_roll || isUnplayedRoll(ctx.plies, ctx.index),
        checker: null,
        cube: null,
        resign: null,
        luck: null,
        decision: a,
    };
    if (!a) return view;
    if (kind === 'roll' || kind === 'illegal') {
        if (!view.unplayedRoll) view.checker = checkerView(a, ctx.ladder);
        view.cube = cubeView(a.cube_decision, ctx.ladder, null);
        view.luck = a.roll?.luck ?? null;
    } else if (kind === 'cube') {
        view.cube = cubeView(a, ctx.ladder, PLAYED_CUBE[ply.action_id]);
    } else if (kind === 'resign') {
        view.resign = resignView(a, ctx.ladder);
    }
    return view;
}

/**
 * The view model of a Combined document.
 *
 * @param {Object} doc - the codec's JSON projection
 * @param {Object} [options]
 * @param {Array} [options.ladder] - the bands marks are graded by, worst first
 * @param {number} [options.block] - the block to show; the highest by default
 * @returns {{matchLength: number, players: {white: string|null, black: string|null},
 *            blocks: Array, block: number|null, games: Array, plies: Array}}
 */
export function analysisView(doc, { ladder = DEFAULT_LADDER, block = null } = {}) {
    const blocks = analysisBlocks(doc);
    const chosen = Number.isInteger(block) && block >= 0 && block < blocks.length
        ? block : highestBlock(blocks);
    const matchLength = doc?.match_length ?? 0;
    const games = doc?.games || [];
    const walk = matchScoreWalk(games, matchLength, matchStartScores(doc));

    const gameViews = [];
    const plyViews = [];
    let ref = 0;
    games.forEach((game, g) => {
        const plies = game.plies || [];
        const scoreBefore = walk.before[g];
        const winner = WINNER[game.winner] ?? null;
        const winnerScore = winner ? scoreBefore[winner] : null;
        gameViews.push({
            index: g,
            scoreBefore,
            winner,
            points: winnerScore == null ? 0 : capPointsWon(matchLength, winnerScore, game.points_won),
            termination: game.termination ?? null,
            isCrawford: !!game.is_crawford,
            firstRef: ref,
            plyCount: plies.length,
        });
        let cube = (game.initial_cube_value || 1) * 2 ** (game.auto_doubles || 0);
        let pending = null;
        plies.forEach((ply, index) => {
            plyViews.push(plyView(ply, {
                ref, game: g, index, plies, cubeValue: cube, block: chosen, ladder,
            }));
            ({ value: cube, pending } = cubeAfter(ply, cube, pending));
            ref++;
        });
    });

    return {
        matchLength,
        players: { white: doc?.player_white ?? null, black: doc?.player_black ?? null },
        blocks,
        block: chosen,
        games: gameViews,
        plies: plyViews,
    };
}
