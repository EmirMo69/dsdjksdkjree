#ifndef OGX_MATCH_SCORE_HPP
#define OGX_MATCH_SCORE_HPP

/**
 * The one rule about a match score: it stops at the match length.
 *
 * A match ends the instant somebody reaches the target, so the game that decides
 * it banks only what its winner still needed. A 4-point gammon won at 6-1 of 7
 * makes the match 7-1, not 10-1. Files written by other engines record the
 * game's full value, so anything that accumulates a running score from
 * `points_won` runs it through here.
 *
 * Money play (match_length <= 0) is never capped: there is no target to stop at.
 * The same rule lives in `app/frontend/static/js/ogxm.js` (`capPointsWon`) for
 * the browser and `app/api/services/match_score.py` for the API.
 */

namespace ogxm {

/** Points a game actually awards, given what its winner had going in. */
inline int cap_points_won(int match_length, int winner_score_before, int raw_points) {
    if (raw_points < 0) raw_points = 0;
    if (match_length > 0) {
        int needed = match_length - winner_score_before;
        if (needed < 0) needed = 0;
        return raw_points < needed ? raw_points : needed;
    }
    return raw_points;
}

/** Clamp one side's recorded total to the match length. */
inline int clamp_match_score(int score, int match_length) {
    if (match_length > 0 && score > match_length) return match_length;
    return score;
}

}  // namespace ogxm

#endif  // OGX_MATCH_SCORE_HPP
