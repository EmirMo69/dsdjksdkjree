/**
 * The match score, walked from the games the way the match was played.
 */

/**
 * Whether the game starting at a given score is the Crawford game: match play
 * (length > 1), Crawford not yet used this match, and one side is exactly one
 * point from winning. Scores are the running totals BEFORE this game.
 */
export function isCrawfordGame(matchLength, whiteScoreBefore, blackScoreBefore, crawfordUsed) {
    if (matchLength <= 1 || crawfordUsed) return false;
    const oneAway = matchLength - 1;
    return whiteScoreBefore === oneAway || blackScoreBefore === oneAway;
}

/**
 * Cap the points a game awards at what the winner still needed. A match stops
 * the moment somebody reaches the target, so a 4-point gammon at 6-1 in a 7pt
 * match is worth 1 point, not 4: without this the score reads 10-1 instead of
 * 7-1. Money play (matchLength <= 0) is never capped.
 *
 * @param {number} matchLength - Match target, 0 for money play
 * @param {number} winnerScoreBefore - Winner's score BEFORE this game
 * @param {number} rawPoints - Points the game is worth (cube * multiplier)
 * @returns {number} Points to actually award (<= rawPoints)
 */
export function capPointsWon(matchLength, winnerScoreBefore, rawPoints) {
    const raw = rawPoints || 0;
    if (matchLength > 0) {
        return Math.min(raw, Math.max(0, matchLength - winnerScoreBefore));
    }
    return raw;
}

/**
 * The score the first recorded game started from. 0-0 for a match recorded from
 * its start; the joined-at score for a transcription begun mid-match, which is
 * what `white_score_start` / `black_score_start` carry (OGXM 1.5). Every walk
 * over `games[]` seeds from here rather than from 0-0 - otherwise a match joined
 * at 3-2 prices every decision in it at a score the players were never at.
 *
 * @param {Object} match - OGXM match
 * @returns {{white: number, black: number}}
 */
export function matchStartScores(match) {
    const ml = match?.match_length || 0;
    const clean = (v) => {
        const n = Math.max(0, Math.round(Number(v) || 0));
        return ml > 0 ? Math.min(n, ml) : n;
    };
    return { white: clean(match?.white_score_start), black: clean(match?.black_score_start) };
}

/**
 * Walk a match's games, accumulating the score the way the match was actually
 * played: every game's points capped by what its winner needed. This is the one
 * place a running match score is derived from `games[]`; anything that sums
 * `points_won` itself will reproduce the overshoot on data written before the
 * cap existed (or by an importer whose source file recorded the raw value).
 *
 * @param {Array} games - OGXM games (winner 0=white, 1=black, 255=unfinished)
 * @param {number} matchLength - Match target, 0 for money play
 * @param {{white: number, black: number}} [start] - score the first game starts
 *        from (`matchStartScores(match)`); omitted means 0-0
 * @returns {{white: number, black: number, before: Array<{white: number, black: number}>}}
 *          Final totals plus, per game, the score entering it.
 */
export function matchScoreWalk(games, matchLength, start = null) {
    const before = [];
    let white = start?.white || 0;
    let black = start?.black || 0;
    for (const game of games || []) {
        before.push({ white, black });
        if (game.winner === 0) white += capPointsWon(matchLength, white, game.points_won);
        else if (game.winner === 1) black += capPointsWon(matchLength, black, game.points_won);
    }
    return { white, black, before };
}

/**
 * Final white/black score of a match, derived from its games.
 */
export function matchScores(match) {
    const { white, black } = matchScoreWalk(
        match?.games, match?.match_length || 0, matchStartScores(match));
    return { white, black };
}

/**
 * Clamp an already-recorded score for display. Matches stored before the points
 * cap existed carry the overshoot in their totals, so every surface that shows a
 * final score passes it through here rather than trusting the stored number.
 */
export function clampScore(score, matchLength) {
    if (!Number.isFinite(score)) return score;
    if (matchLength > 0) return Math.min(score, matchLength);
    return score;
}
