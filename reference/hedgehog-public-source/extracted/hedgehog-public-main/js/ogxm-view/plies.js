/**
 * What a ply is: its action, whose decision it holds, how it reads, and its
 * address in the match (`ply_ref`, OGXM v2 spec I2).
 */

import {
    ACTION_DOUBLE, ACTION_TAKE, ACTION_DROP, ACTION_RESIGN_GAME, ACTION_RESIGN_MATCH,
    ACTION_FORFEIT, ACTION_SET_POSITION,
} from './schema.js';
import { movesToNotation, ogidToBoardArray, deriveMovesFromBoards } from './notation.js';

// ── Actions ─────────────────────────────────────────────────────────

export function isDiceAction(actionId) {
    return actionId <= 20;
}

export function isCubeAction(actionId) {
    return actionId >= 21 && actionId <= 23;
}

/**
 * Actions the engine can produce a decision for: a checker play (a dice roll)
 * or a cube action. A game-over marker, a resignation and a position correction
 * all sit above ACTION_DROP and never yield one.
 */
export function isDecisionAction(actionId) {
    return actionId >= 0 && actionId <= ACTION_DROP;
}

export function isResignAction(actionId) {
    return actionId === ACTION_RESIGN_GAME || actionId === ACTION_RESIGN_MATCH;
}

/**
 * A roll the game ended on before anyone played it: a dice ply with no moves
 * whose next ply is a resignation or a forfeit, by either seat (spec 5.4.5).
 * It keeps the dice in the record, but it is no checker decision, so analysis
 * and the legality walk skip it, and replay (`is_unplayed_roll()` in
 * src/match/ogxm2_validate.cpp) exempts it from the legal-play check. A genuine
 * dance followed by a resignation or a forfeit matches too, harmlessly: it has
 * nothing to play either.
 */
export function isUnplayedRoll(plies, index) {
    const ply = plies?.[index];
    const next = plies?.[index + 1];
    return !!ply && !!next && isDiceAction(ply.action_id) &&
        !(ply.moves || []).length &&
        (isResignAction(next.action_id) || next.action_id === ACTION_FORFEIT);
}

/**
 * For a position-correction ply that recorded an (illegal) play — one carrying
 * the rolled dice — reconstruct the actual checker move from the board change
 * (`ogid_before` → `set_position`). Returns `{ d1, d2, isWhite, moves }` when the
 * change is expressible as the mover's checker moves, or `null` for a non-play
 * board edit (or a ply with no dice). The mover is the opposite of the side on
 * roll after the correction (`ply.color`).
 */
export function setPositionPlay(ply) {
    if (!ply || ply.action_id !== ACTION_SET_POSITION) return null;
    if (!(ply.d1 >= 1 && ply.d1 <= 6 && ply.d2 >= 1 && ply.d2 <= 6)) return null;
    if (!Array.isArray(ply.set_position)) return null;
    const before = ogidToBoardArray(ply.ogid_before);
    const isWhite = decisionColor(ply) === 1;
    const moves = deriveMovesFromBoards(before, ply.set_position, isWhite);
    if (!moves) return null;
    return { d1: ply.d1, d2: ply.d2, isWhite, moves };
}

// ── Ply display helpers ─────────────────────────────────────────────

/**
 * The `color` of the player a ply's move and decisions belong to (OGXM spec 7):
 * the ply's own, except on an illegal play, a position correction carrying the
 * roll, whose `color` is the side on roll after it and whose move is the
 * roller's. `decision_color` says so on a ply with analysis; a ply without
 * any is read from its dice.
 */
export function decisionColor(ply) {
    if (typeof ply.decision_color === 'number') return ply.decision_color;
    if (isIllegalPlay(ply)) return 1 - ply.color;
    return ply.color;
}

/** An illegal play: a position correction carrying the roll (OGXM spec 7). */
export function isIllegalPlay(ply) {
    return ply.action_id === ACTION_SET_POSITION && ply.d1 > 0;
}

/**
 * Display notation for a ply. A double reads "Doubles", without the value the
 * cube reached, which only a walk over the game knows.
 */
export function plyNotation(ply) {
    if (ply.action_id === ACTION_DOUBLE) return 'Doubles';
    if (ply.action_id === ACTION_TAKE) return 'Takes';
    if (ply.action_id === ACTION_DROP) return 'Pass';
    if (ply.action_id === ACTION_RESIGN_GAME) return 'Resigns';
    if (ply.action_id === ACTION_RESIGN_MATCH) return 'Resigns match';
    if (ply.action_id === ACTION_FORFEIT) return 'Out of time';
    if (ply.action_id === ACTION_SET_POSITION) {
        const play = setPositionPlay(ply);
        return play ? movesToNotation(play.moves, play.isWhite, ply.ogid_before) : 'Position set';
    }
    if (!isDiceAction(ply.action_id)) return '';
    return movesToNotation(ply.moves, ply.color === 1, ply.ogid_before);
}

/**
 * The `ply_ref` of a ply (OGXM v2 spec I2): its 0-based ordinal among every
 * recorded ply of the match, in file order, across all games. `gameOrdinal` is
 * the game's position in `match.games`, not its `game_index`, because the
 * format numbers games by order too. Every surface that addresses a ply to the
 * server (an annotation's `ref`) goes through this and `plyAt`, never a count
 * of its own. Null when the address names no ply.
 */
export function plyRef(match, gameOrdinal, plyIndex) {
    const games = match?.games || [];
    if (!(gameOrdinal >= 0 && gameOrdinal < games.length)) return null;
    if (!(plyIndex >= 0 && plyIndex < (games[gameOrdinal].plies || []).length)) return null;
    let ref = plyIndex;
    for (let g = 0; g < gameOrdinal; g++) ref += (games[g].plies || []).length;
    return ref;
}

/** The inverse of `plyRef`: `{ gameOrdinal, plyIndex }`, or null past the match's last ply. */
export function plyAt(match, ref) {
    if (!Number.isInteger(ref) || ref < 0) return null;
    const games = match?.games || [];
    let rest = ref;
    for (let g = 0; g < games.length; g++) {
        const n = (games[g].plies || []).length;
        if (rest < n) return { gameOrdinal: g, plyIndex: rest };
        rest -= n;
    }
    return null;
}

/**
 * True if any ply of the match carries inline analysis (a singular `.analysis`
 * or a non-empty compare `.analyses[]`). Used to distinguish a real analysed
 * match from one whose analysis chunks were dropped on read - e.g. a stored
 * OGXM in a binary layout the current engine no longer parses, which loads with
 * the match intact but every ply blank. Callers treat "no analysis" as "needs
 * (re-)analysis" rather than rendering an empty per-move panel.
 */
export function matchHasAnyAnalysis(match) {
    if (!match?.games) return false;
    for (const game of match.games) {
        for (const ply of (game.plies || [])) {
            if (ply.analysis != null) return true;
            if (Array.isArray(ply.analyses) && ply.analyses.length) return true;
        }
    }
    return false;
}
