#ifndef CUBE_DECISION_H
#define CUBE_DECISION_H

#include "cube_types.h"
#include "cubeful_equity.h"
#include "met.h"
#include "../eval/eval_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Match score context for cube decisions.
 */
typedef struct {
    int match_length;    /* Points needed to win match (0 = money game) */
    int my_score;        /* My current score */
    int opp_score;       /* Opponent's current score */
    int is_crawford;     /* 1 if this is the Crawford game (no cube allowed) */
    int post_crawford;   /* Which MET column a RESULT of this game lands in: 1
                          * for the post-Crawford vector, 0 for the plain table.
                          * Set it from cube_score_met_post_crawford(), and read
                          * the comment there before assuming it means "this
                          * game is post-Crawford" - during the Crawford game it
                          * is 1, because the game after the Crawford game is
                          * post-Crawford. Never gate cube availability on it;
                          * that is cube_can_double_at_score(). */
} CubeMatchScore;

/*
 * Which MET column a RESULT of this game lands in.
 *
 * This is the flag met_get_ex() / met_after_points_ex() want, and it is NOT the
 * same question as "is this game post-Crawford". Every OGX MET lookup prices an
 * OUTCOME - the score you reach by winning or losing this game - so what
 * matters is whether that outcome is a post-Crawford score, not whether the
 * game being played is.
 *
 * Reaching 1-away forces the Crawford game immediately, so a score with a side
 * 1-away is either the Crawford game or a post-Crawford game, and in BOTH the
 * outcome lands post-Crawford:
 *   - post-Crawford play: the leader stays 1-away, so any surviving score is
 *     post-Crawford;
 *   - the Crawford game itself: the leader stays 1-away and the Crawford game
 *     is over, so the next game is post-Crawford - with a live cube, which is
 *     worth a great deal (4-away/1-away is 0.3100 post-Crawford against 0.1862
 *     in the Crawford column).
 * Pricing the Crawford game's outcomes in the Crawford column - which is what
 * excluding is_crawford here used to do - undervalued the trailer by up to
 * ~5 MWC points and mis-ranked their checker play. The rule is
 * `crawford || one side 1-away` exactly; a lookup that asks about the CURRENT
 * score rather than an outcome is the one that excludes the Crawford game, and
 * OGX has no caller for that question.
 */
static inline int cube_score_met_post_crawford(int match_length, int my_score,
                                               int opp_score) {
    if (match_length <= 1) return 0;
    int my_away = match_length - my_score;
    int opp_away = match_length - opp_score;
    return (my_away == 1 || opp_away == 1) ? 1 : 0;
}

/*
 * A CubeMatchScore reproducing a pair of aways.
 *
 * Every MET lookup reads the aways (via met_calc_away) and post_crawford, never
 * the absolute scores, so any match_length >= max(away) that recovers the aways
 * is exact. post_crawford is DERIVED here rather than passed, by the same rule
 * cube_score_met_post_crawford() applies, so a synthesized score and a real one
 * cannot land in different MET columns.
 *
 * The length is the SHORTEST that holds the pair, not `a + b + 1`, and that is
 * not a cosmetic choice. Not everything downstream reads only the aways: the
 * exact cubeful bearoff solver refuses a match it cannot price, and `a + b + 1`
 * crosses MET_MAX_AWAY from a 13-away axis upward - so a synthesized 13-away
 * score used to get a Janowski estimate where an in-window bearoff had an exact
 * answer available, silently and only past that threshold. Pinned by
 * test_synthesized_score_reaches_the_exact_solver.
 *
 * The floor of 2 is for 1-away/1-away alone. At a match length of 1 the aways
 * are recovered from a score of 0-0, but cube_score_met_post_crawford() reads
 * a 1-point match as having no Crawford game to be past, so the pair would
 * land in a different MET column than every other spelling of DMP.
 *
 * is_crawford is 0: the Crawford flag is not recoverable from aways alone. The
 * callers are the ones holding an EquityMatchContext, which does not carry it
 * either; a Crawford game reaches this with a centered cube, where the missing
 * flag changes nothing.
 */
static inline CubeMatchScore cube_score_from_aways(int my_away, int opp_away) {
    CubeMatchScore s;
    int ml = (my_away > opp_away) ? my_away : opp_away;
    if (ml < 2) ml = 2;
    s.match_length = ml;
    s.my_score = ml - my_away;
    s.opp_score = ml - opp_away;
    s.is_crawford = 0;
    s.post_crawford = cube_score_met_post_crawford(ml, s.my_score, s.opp_score);
    return s;
}

/*
 * Flip a match score to the opponent's perspective (swap the two scores).
 *
 * match_length, is_crawford and post_crawford are perspective-invariant, so
 * only my_score/opp_score swap. This is the score counterpart to eval_flip():
 * together they satisfy the invariant
 *     cube_position_to_mwc(flip(e), flip(score), cube)
 *         == 1 - cube_position_to_mwc(e, score, cube)
 * which holds exactly because met_get_ex(a,b) == 1 - met_get_ex(b,a) (including
 * the post-Crawford branch). Pinned by test_mwc_currency.
 */
static inline CubeMatchScore cube_score_flip(const CubeMatchScore* score) {
    CubeMatchScore flipped = *score;
    flipped.my_score = score->opp_score;
    flipped.opp_score = score->my_score;
    return flipped;
}

// Evaluate whether to double and whether opponent should take/pass
// Returns a CubeDecision with the recommended action and equity comparisons
//
// Parameters:
//   e: Evaluation result from position (from perspective of player considering double)
//   cube_efficiency: The x parameter (0-1), use DEFAULT_CUBE_EFFICIENCY if unknown
//   cube: Current cube state
//   player: Player considering the double (BG_WHITE or BG_BLACK)
//
// The decision is based on comparing three equities:
//   1. No-double equity: keep playing with current cube state
//   2. Double/take equity: double and opponent takes (they own cube at 2x value)
//   3. Double/pass equity: always +1 (opponent passes, we win current cube value)
CubeDecision cube_evaluate_double(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player
);

/*
 * Jacoby-aware money cube decision. Equivalent to cube_evaluate_double() with
 * jacoby = 0. See cubeful_money_equity_jacoby() for what the rule changes and
 * why OGX's own surfaces all run with it off.
 */
CubeDecision cube_evaluate_double_jacoby(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player,
    int jacoby
);

/*
 * The same money decision under a CUBE LIMIT, which is what makes the doubled
 * branch a second question rather than a doubling of the first.
 *
 * cube_evaluate_double_jacoby() prices the take as 2 * eq_opp_own on the live
 * curve, which assumes the cube it lands on can itself be turned again. At the
 * cap it cannot: that cube is DEAD, and pricing it live over-values the taker
 * and so under-values the double. Both branches are therefore priced at their
 * own cube's efficiency, through cube_limit_efficiency() - the no-double branch
 * at the cube as it stands, the take branch at twice it.
 *
 * This is the ladder's decision wrapper at depth 0, and deliberately so:
 * cube_tree_decide() reads its doubled branch from rung 1 of CubeMoneyLadder,
 * whose leaf prices that rung with the same helper, so the static formula and a
 * depth-0 search agree under a cap exactly as they already did without one.
 *
 * cube_limit = CUBE_LIMIT_UNSET (or 64) reproduces cube_evaluate_double_jacoby()
 * byte for byte, which is how that function is now defined.
 *
 * What it still does NOT do: a LIVE branch is Janowski's continuous model,
 * which assumes the cube can be turned indefinitely. With two doublings left
 * the no-double branch is still that approximation, and only the branch at the
 * cap is exact by construction. See docs/plans/archive/2026-08-09-cube/CUBE_LIMIT.md stage C.
 */
CubeDecision cube_evaluate_double_capped(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player,
    int jacoby,
    int cube_limit
);

// Evaluate whether to take or pass when doubled
// Returns 1 if should take, 0 if should pass
//
// Parameters:
//   e: Evaluation result from perspective of player being doubled
//   cube_efficiency: The x parameter
//   cube: Current cube state (before the double)
int cube_should_take(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube
);

/*
 * The taker's side of cube_evaluate_double_capped(), and the same correction:
 * after taking, the taker owns a cube at 2 * cube->value, and under the cap
 * that cube may never be turned again. Priced at its own efficiency, so the
 * take point rises to the dead-cube one rather than staying on the blend.
 *
 * `cube` is the PRE-double cube, as in cube_should_take().
 * cube_limit = CUBE_LIMIT_UNSET (or 64) reproduces cube_should_take() exactly.
 */
int cube_should_take_capped(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    int cube_limit
);

// Get the take point for current position
// Returns the winning probability threshold below which we should pass
float cube_get_take_point(const EvalResult* e, float cube_efficiency);

// Get the double point for current position
// Returns the winning probability threshold above which we should double
float cube_get_double_point(const EvalResult* e, float cube_efficiency);

// Convenience function: full cube analysis for a position
// Returns both the doubling decision and take/pass recommendation
typedef struct {
    CubeDecision double_decision;   // Should we double?
    int opponent_should_take;        // If we double, should opponent take?
    float take_point;                // Winning prob where take/pass is indifferent
    float double_point;              // Winning prob where double/no-double is indifferent
    float current_win_prob;          // Our winning probability
} CubeAnalysis;

CubeAnalysis cube_analyze_position(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player_on_roll
);

// String representation of cube action (for display)
const char* cube_action_str(CubeAction action);

/*
 * Match-aware cube decision functions.
 * These use the Match Equity Table for proper match play cube handling.
 */

/*
 * Is there any cube decision at all at this score and cube value?
 *
 * Returns 1 when the cube can influence the result for NEITHER player, so no
 * double is available to anyone and no cube panel should be offered:
 *   - a 1-point match;
 *   - the Crawford game;
 *   - the current cube already decides the match for both players
 *     (my_away <= cube_value and opp_away <= cube_value).
 *
 * This is the display predicate. It deliberately excludes 2-away/2-away, where
 * the cube is valued cubelessly but a double is still a real decision.
 */
int cube_is_dead_for_both(const CubeMatchScore* score, int cube_value);

/*
 * VALUATION predicate: should this position be valued at its cubeless MWC?
 *
 * Returns 1 when the cube carries no leverage at this value, which is
 * cube_is_dead_for_both() plus 2-away/2-away (where a game won undoubled is
 * worth the same MWC as one won on a 2-cube).
 *
 * This is NOT "there is no cube decision", and it never was safe to read it
 * that way: at 2-away/2-away a double is available and taking or passing it
 * changes the match. Use cube_is_dead_for_both() for availability display and
 * cube_can_double_at_score() for whether the player on roll may offer.
 * match_cubeful_mwc() applies this internally, so the static decision and the
 * take side cannot disagree about a dead cube.
 */
int cube_should_skip_for_score(const CubeMatchScore* score, int cube_value);

/*
 * May the player on roll actually offer a double at this score?
 *
 * Extends cube_can_double() (which knows only the cube cap and ownership) with the
 * match-play rules:
 *   - no doubling in the Crawford game;
 *   - no doubling once the current cube already wins the match for the doubler
 *     (cube_value >= my_away), since the extra points cannot be used;
 *   - the post-Crawford leader (1-away) never doubles: they gain nothing and
 *     hand the trailer a live cube.
 *
 * `score` is doubler-relative, matching CubeMatchScore's convention elsewhere.
 * A NULL or money `score` reduces to plain cube_can_double().
 *
 * `limit` is the match's cube limit (CUBE_LIMIT_UNSET for the standard 64).
 * It is a rule about the cube rather than about the score, so unlike Crawford
 * and the away counts it applies at every match length, money included.
 */
int cube_can_double_at_score(const CubeState* cube, uint8_t player,
                             const CubeMatchScore* score, int limit);

/*
 * Is the cube FREE for the player on roll - no risk in turning it?
 *
 * Post-Crawford, the 1-away leader wins the match on any win, whatever the cube
 * says. So turning it cannot increase what the trailer loses, only what they
 * win: doubling is right at every opportunity and at every winning percentage,
 * from the first roll of the game to the last.
 *
 * That does NOT make a deferred double free. Waiting still risks the market:
 * the leader's pass point here is MET[n-1]/MET[n-2], which is 97.6% at 3-away
 * (no realistic market) but 66.1% at 4-away, where the free drop is reachable
 * from any decent position and a good roll can cost the doubler a taken cube.
 * The two regimes alternate: odd away-counts sit above 94%, even ones below
 * 67%. What "not doubling" costs is
 * that market, NOT the value of a cube never turned. An analyser must therefore
 * price the alternative as "double at the next opportunity", which needs a
 * search deep enough to contain that later double. A static formula cannot
 * represent it and must not charge for it.
 *
 * `score` is doubler-relative. Returns 0 for money play and whenever no double
 * is available at all.
 */
int cube_double_is_free(const CubeState* cube, uint8_t player,
                        const CubeMatchScore* score, int limit);

// Calculate Match Winning Chance from position evaluation and match score.
// Converts position equity to MWC considering gammon values at this score.
float cube_position_to_mwc(
    const EvalResult* e,
    const CubeMatchScore* score,
    const CubeState* cube
);

// Cubeful MWC for a position under a given cube ownership at cube value `cv`,
// using Janowski's dead/live blend (the MWC analogue of
// cubeful_equity_by_ownership).
float match_cubeful_mwc(
    const EvalResult* e,
    float cube_efficiency,
    const CubeMatchScore* score,
    int cv,
    CubeOwnership ownership
);

// Evaluate whether to double in match play using MET.
// Returns a CubeDecision with MWC-based analysis.
CubeDecision cube_evaluate_double_match(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player,
    const CubeMatchScore* score
);

/*
 * The same match decision under a CUBE LIMIT. See
 * cube_evaluate_double_capped() for the argument; the MWC side spells it the
 * same way, because match_cubeful_mwc() is Janowski's blend over MET-priced
 * outcomes and its x = 0 IS the dead-cube MWC it already returns at a score
 * where the cube carries no leverage. So the cap needs no new branch here
 * either: each branch is valued at its own cube's efficiency.
 *
 * cube_limit = CUBE_LIMIT_UNSET (or 64) reproduces cube_evaluate_double_match()
 * exactly.
 */
CubeDecision cube_evaluate_double_match_capped(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player,
    const CubeMatchScore* score,
    int cube_limit
);

// Evaluate whether to take or pass in match play using MET.
// Returns 1 if should take, 0 if should pass.
int cube_should_take_match(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    const CubeMatchScore* score
);

/*
 * The taker's side of cube_evaluate_double_match_capped(): the cube the taker
 * would own is at 2 * cube->value, and under the cap it may be dead.
 * cube_limit = CUBE_LIMIT_UNSET (or 64) reproduces cube_should_take_match().
 */
int cube_should_take_match_capped(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    const CubeMatchScore* score,
    int cube_limit
);

// Get the match-adjusted take point.
float cube_get_take_point_match(
    const EvalResult* e,
    float cube_efficiency,
    const CubeMatchScore* score,
    const CubeState* cube
);

// Get the match-adjusted double point.
float cube_get_double_point_match(
    const EvalResult* e,
    float cube_efficiency,
    const CubeMatchScore* score,
    const CubeState* cube
);

/*
 * The doubling window of ONE cube decision, for display beside its verdict.
 *
 * Both edges are computed by the engine, at the cube efficiency the decision
 * used and (in match play) through the MET, because the alternative is a
 * consumer re-deriving them from a probability vector and answering a different
 * question from the verdict printed next to it. That is exactly what the
 * analyze panel did until 2026-09-04: a money, fully-live (x = 1) formula
 * evaluated at every match score, so a correct post-Crawford Double/Take at 97%
 * was displayed under a "Cash point 80%" that belongs to a money game nobody
 * was playing. See docs/plans/archive/2026-08-09-cube/CUBE_CASH_POINT_INVARIANT.md.
 *
 * `take_point` is the TAKER's threshold in the TAKER's winning chances, which
 * is how a take point is quoted ("he needs 22% to take"), and the convention
 * both WASM surfaces already use.
 *
 * `cash_point` is the same threshold seen from the other side: the DOUBLER's
 * winning chances above which the taker must pass. It is the number that is
 * directly checkable against the win probability shown in the panel, and
 * therefore the one that has to be right. `cash_point == 1 - take_point` by
 * construction.
 *
 * Gammonless money gives the classical (0.20, 0.80) window at x = 1 and
 * (0.216, 0.784) at the shipped x = 0.68.
 *
 * ADVISORY when the decision searched. At cube-ply >= 1 the verdict comes from
 * the cube tree and these two numbers are a static-formula reading of it, not
 * its exact break-even point; `static_only` says so. The WASM cube panel has
 * carried that caveat in a comment since the tree shipped, and it now travels
 * with the numbers instead.
 *
 * `valid` is 0 when the position has no win/gammon split to derive W and L
 * from (SCALAR_EQUITY networks), in which case both edges are 0 and no consumer
 * may display them.
 *
 * UNDER A CUBE LIMIT the money take point is the DEAD-cube one wherever the
 * offer would land on the cap, because the threshold a taker is measured
 * against is a property of the cube they would own and that cube can never be
 * turned again. Spelled as the same cube_limit_efficiency() the decision uses,
 * so the window and the verdict cannot disagree about which cube is dead. The
 * MATCH take point needs nothing: cube_get_take_point_match() solves
 * E[take] = E[pass] over MET outcome values with no redouble leverage in it at
 * all, so it is already the dead-cube threshold at every cap.
 *
 *   doubler_eval  the position from the DOUBLER's point of view
 *   score         the DOUBLER's match score, or NULL for money
 *   pre_double_cube  the cube as it stands BEFORE the offer
 *   cube_limit    the match's resolved cube limit, CUBE_LIMIT_UNSET for none
 */
typedef struct {
    float take_point;
    float cash_point;
    int   valid;
    int   static_only;
} CubeWindow;

CubeWindow cube_window(
    const EvalResult* doubler_eval,
    float cube_efficiency,
    const CubeMatchScore* score,
    const CubeState* pre_double_cube,
    int cube_limit,
    int decision_searched
);

#ifdef __cplusplus
}
#endif

#endif // CUBE_DECISION_H
