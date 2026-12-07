#ifndef CUBEFUL_EQUITY_H
#define CUBEFUL_EQUITY_H

#include "../eval/eval_types.h"
#include "cube_types.h"

#ifdef __cplusplus
extern "C" {
#endif

// Default Janowski cube efficiency.
#define DEFAULT_CUBE_EFFICIENCY 0.68f

// Minimum probability to avoid division by zero
#define MIN_PROB_EPSILON 0.001f

/*
 * Clamp a COPY of an evaluation to the nested-probability invariants every
 * cube formula assumes:
 *   0 <= win <= 1, 0 <= bg_win <= gammon_win <= win,
 *   0 <= bg_loss <= gammon_loss <= (1 - win).
 *
 * NESTED outputs satisfy these by construction and INDEPENDENT outputs are
 * clamped at inference, so for those this is a no-op copy. RAW outputs violate
 * them on a few percent of positions, which drives W and L outside [1,3] and
 * moves the take and cash points. SCALAR_EQUITY carries a per-unit equity in
 * the win field and is returned untouched.
 *
 * The caller's own outputs are never modified, so move selection and the
 * cubeless equity reported to the user are unaffected: this is the cube math's
 * private view of the position.
 */
EvalResult cubeful_sanitize_outputs(const EvalResult* e);

// Compute average win value (W) from evaluation result
// W = weighted average of win values: (1×p_win + 2×p_gwin + 3×p_bgwin) / p_total_win
// For gammon-free positions, W = 1.0
float cubeful_avg_win_value(const EvalResult* e);

// Compute average loss value (L) from evaluation result
// L = weighted average of loss values: (1×p_loss + 2×p_gloss + 3×p_bgloss) / p_total_loss
// For gammon-free positions, L = 1.0
float cubeful_avg_loss_value(const EvalResult* e);

// Compute live cube take point
// TP = (L - 0.5) / (W + L + 0.5)
// For gammon-free: TP = 0.5 / 2.5 = 0.20 (20%)
float cubeful_live_take_point(float W, float L);

// Compute live cube cash point (1 - opponent's take point)
// CP = 1 - TP_opponent = (L + 1) / (W + L + 0.5)
float cubeful_live_cash_point(float W, float L);

// Compute live cube equity using piecewise linear interpolation
// p < TP:  E = -L + p × (L-1)/TP           (losing zone)
// p > CP:  E = 1 + (p-CP) × (W-1)/(1-CP)   (winning zone)
// else:    E = -1 + (p-TP) × 2/(CP-TP)     (middle zone)
float cubeful_live_equity(float win_prob, float W, float L);

// Compute cubeless (dead cube) equity from evaluation result
// This is the standard equity formula: 2p-1 + gammon adjustments
float cubeful_dead_equity(const EvalResult* e);

// Compute cubeful equity for money game using Janowski's formula
// E(cubeful) = E(dead) × (1-x) + E(live) × x
// where x is the cube efficiency parameter.
// Equivalent to cubeful_money_equity_jacoby(e, x, 0): the Jacoby rule OFF.
float cubeful_money_equity(const EvalResult* e, float cube_efficiency);

/*
 * Jacoby-aware money cubeful equity.
 *
 * Under the Jacoby rule, gammons and backgammons score as plain wins until the
 * cube has been turned. With `jacoby` set and the cube still CENTERED that
 * changes both halves of Janowski's blend:
 *   - the dead-cube equity collapses to 2p - 1;
 *   - the centered live curve's outer segments flatten from -L and +W to
 *     exactly -1 and +1, since below the take point and above the cash point
 *     the game ends without the cube ever moving.
 * The take and cash points themselves are unchanged: they price a cube that is
 * about to be turned, and gammons do count once it is.
 *
 * Applying Jacoby to only one half of the blend interpolates between two
 * different games, so the two must always move together.
 *
 * OGX plays money games with Jacoby OFF end to end (the scorer in
 * src/game/match.h counts gammons unconditionally, and both the MAT export and
 * the frontend declare Jacoby off), so every in-tree caller passes 0. This
 * entry point exists so the rule is modelled correctly wherever a caller does
 * want it, rather than being silently ignored.
 */
float cubeful_money_equity_jacoby(const EvalResult* e, float cube_efficiency,
                                  int jacoby);

// Convenience function using default cube efficiency
static inline float cubeful_money_equity_default(const EvalResult* e) {
    return cubeful_money_equity(e, DEFAULT_CUBE_EFFICIENCY);
}

// Compute cubeful equity for a specific cube ownership situation
// This accounts for who can double next
typedef enum {
    EQUITY_CENTERED_CUBE,    // Either player can double
    EQUITY_WE_OWN_CUBE,      // We own the cube (we can redouble)
    EQUITY_OPPONENT_OWNS     // Opponent owns cube (only they can redouble)
} CubeOwnership;

/*
 * Read a cube state as an ownership from one player's point of view.
 *
 * Every site that values a position under "the cube as it stands" needs this
 * mapping, and getting it wrong is not a rounding error: picking the we-own
 * curve for a cube the opponent holds prices a redouble the player does not
 * have. It lives here, next to the curves it selects, so no caller re-derives
 * it.
 */
static inline CubeOwnership cube_ownership_for_player(
    const CubeState* cube,
    uint8_t player
) {
    if (cube->owner == CUBE_CENTERED) {
        return EQUITY_CENTERED_CUBE;
    }
    if ((player == BG_WHITE && cube->owner == CUBE_OWNED_BY_WHITE) ||
        (player == BG_BLACK && cube->owner == CUBE_OWNED_BY_BLACK)) {
        return EQUITY_WE_OWN_CUBE;
    }
    return EQUITY_OPPONENT_OWNS;
}

/*
 * The absolute owner an ownership names, given whose point of view it is read
 * from. The inverse of cube_ownership_for_player(), and it sits here so the
 * pair cannot drift: anything that stores a mover-relative ownership and later
 * has to write down WHICH SIDE holds the cube - a supervised row's OGID is the
 * case this was written for - needs the round trip to be exact at all three
 * values and from both seats.
 *
 * It recovers the owner and NOT the cube value, because an ownership never
 * carried one. A caller wanting a whole CubeState owes the value separately.
 */
static inline CubeOwner cube_owner_for_ownership(CubeOwnership ownership,
                                                 uint8_t player) {
    if (ownership == EQUITY_CENTERED_CUBE) return CUBE_CENTERED;
    const int we_own = (ownership == EQUITY_WE_OWN_CUBE);
    const int white = (player == BG_WHITE);
    return (we_own == white) ? CUBE_OWNED_BY_WHITE : CUBE_OWNED_BY_BLACK;
}

/*
 * The same cube, read from the other player's point of view.
 *
 * An ownership is mover-relative, so every site that carries one across a
 * perspective change owes this flip: the search resolves ownership once at the
 * root and then evaluates leaves from the on-roll side, and the network input
 * the aux tail feeds (docs/plans/CUBEFUL_EVALUATOR.md section 11.8) reads it
 * from whichever perspective the extractor was given. Centred is its own
 * mirror, which is why this cannot be a boolean.
 */
static inline CubeOwnership cube_ownership_flipped(CubeOwnership ownership) {
    if (ownership == EQUITY_WE_OWN_CUBE) return EQUITY_OPPONENT_OWNS;
    if (ownership == EQUITY_OPPONENT_OWNS) return EQUITY_WE_OWN_CUBE;
    return EQUITY_CENTERED_CUBE;
}

float cubeful_equity_by_ownership(
    const EvalResult* e,
    float cube_efficiency,
    CubeOwnership ownership
);

/*
 * Jacoby-aware variant. Only EQUITY_CENTERED_CUBE is affected: Jacoby lapses
 * the moment the cube is turned, so an owned cube always scores gammons.
 * cubeful_equity_by_ownership(e, x, o) == cubeful_equity_by_ownership_jacoby(e, x, o, 0).
 */
float cubeful_equity_by_ownership_jacoby(
    const EvalResult* e,
    float cube_efficiency,
    CubeOwnership ownership,
    int jacoby
);

/*
 * Match-aware cubeful equity.
 *
 * Same Janowski piecewise-linear formula as cubeful_equity_by_ownership(), but
 * gammon and backgammon outcomes are weighted by MET-derived point values
 * relative to a single win:
 *   single_win_value         = 1
 *   gammon_win_value(extra)  = gv_win   (0..1, MET met_gammon_value(... win))
 *   backgammon_win_value(extra over gammon) = bv_win  (MET met_backgammon_value)
 *   single_loss / gv_loss / bv_loss similarly.
 *
 * At gv=1, bv=1 (money game) this matches cubeful_equity_by_ownership().
 * At DMP (gv=0, bv=0) gammons and backgammons collapse to single wins.
 *
 * Pass gv_win=bv_win=gv_loss=bv_loss=1.0 to recover money-game behaviour;
 * higher-level helpers in src/eval/equity.h convert an EquityMatchContext
 * into these four values via met_gammon_value() / met_backgammon_value().
 */
float cubeful_equity_by_ownership_match(
    const EvalResult* e,
    float cube_efficiency,
    CubeOwnership ownership,
    float gv_win,
    float bv_win,
    float gv_loss,
    float bv_loss
);

#ifdef __cplusplus
}
#endif

#endif // CUBEFUL_EQUITY_H
