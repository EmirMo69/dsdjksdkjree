#include "cubeful_equity.h"
#include "../eval/equity.h"

/*
 * The one clamp. Declared in cubeful_equity.h, where the invariants and the
 * reason the copy is local are documented; the match path in cube_decision.c
 * calls this rather than keeping its own partial version.
 */
EvalResult cubeful_sanitize_outputs(const EvalResult* e) {
    EvalResult s = *e;
    /* SCALAR_EQUITY stores a per-unit equity in [-3,3] in the win field; the
     * nested probability invariants do not apply, so leave it untouched. */
    if (s.output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return s;
    if (s.win < 0.0f) s.win = 0.0f;
    else if (s.win > 1.0f) s.win = 1.0f;
    const float loss = 1.0f - s.win;
    if (s.gammon_win < 0.0f) s.gammon_win = 0.0f;
    else if (s.gammon_win > s.win) s.gammon_win = s.win;
    if (s.bg_win < 0.0f) s.bg_win = 0.0f;
    else if (s.bg_win > s.gammon_win) s.bg_win = s.gammon_win;
    if (s.gammon_loss < 0.0f) s.gammon_loss = 0.0f;
    else if (s.gammon_loss > loss) s.gammon_loss = loss;
    if (s.bg_loss < 0.0f) s.bg_loss = 0.0f;
    else if (s.bg_loss > s.gammon_loss) s.bg_loss = s.gammon_loss;
    return s;
}

float cubeful_avg_win_value(const EvalResult* e) {
    // For nested probs: win = P(any win), gammon_win includes bg_win.
    // Clamp RAW invariant violations so W stays in [1,3].
    EvalResult s = cubeful_sanitize_outputs(e);
    float total_win = s.win;
    if (total_win < MIN_PROB_EPSILON) {
        return 1.0f;  // Default for near-certain loss
    }
    // Weighted average: single=1, gammon=2, backgammon=3
    // P(single) = win - gammon_win, P(gammon not bg) = gammon_win - bg_win
    // Simplifies to: (win + gammon_win + bg_win) / win
    return (s.win + s.gammon_win + s.bg_win) / total_win;
}

float cubeful_avg_loss_value(const EvalResult* e) {
    // For nested probs: total_loss = 1 - win, gammon_loss includes bg_loss.
    // Clamp RAW invariant violations so L stays in [1,3].
    EvalResult s = cubeful_sanitize_outputs(e);
    float total_loss = 1.0f - s.win;

    if (total_loss < MIN_PROB_EPSILON) {
        return 1.0f;  // Default for near-certain win
    }
    // Weighted average: single=1, gammon=2, backgammon=3
    // P(single loss) = total_loss - gammon_loss, P(gammon not bg) = gammon_loss - bg_loss
    // Simplifies to: (total_loss + gammon_loss + bg_loss) / total_loss
    return (total_loss + s.gammon_loss + s.bg_loss) / total_loss;
}

float cubeful_live_take_point(float W, float L) {
    // TP = (L - 0.5) / (W + L + 0.5)
    // Derivation: at the take point, expected value of taking = -1 (value of pass)
    return (L - 0.5f) / (W + L + 0.5f);
}

float cubeful_live_cash_point(float W, float L) {
    // Cash point = 1 - opponent's take point
    // Opponent's avg win value = our L, opponent's avg loss value = our W
    // CP = 1 - TP_opponent = 1 - (W - 0.5) / (W + L + 0.5) = (L + 1) / (W + L + 0.5)
    return 1.0f - cubeful_live_take_point(L, W);
}

float cubeful_live_equity(float p, float W, float L) {
    float TP = cubeful_live_take_point(W, L);
    float CP = cubeful_live_cash_point(W, L);  // 1 - opponent's take point

    if (p <= TP) {
        // Losing zone: interpolate from (0, -L) to (TP, -1)
        // At p=0, equity = -L (we lose L points on average)
        // At p=TP, equity = -1 (take point = indifferent between take/pass)
        if (TP < MIN_PROB_EPSILON) {
            return -L;  // Edge case: TP near 0
        }
        return -L + p * (L - 1.0f) / TP;
    } else if (p >= CP) {
        // Winning zone: interpolate from (CP, +1) to (1, +W)
        // At p=CP, equity = +1 (cash point = indifferent between cash/play)
        // At p=1, equity = +W (we win W points on average)
        float denom = 1.0f - CP;
        if (denom < MIN_PROB_EPSILON) {
            return W;  // Edge case: CP near 1
        }
        return 1.0f + (p - CP) * (W - 1.0f) / denom;
    } else {
        // Middle zone: interpolate from (TP, -1) to (CP, +1)
        // Linear from take point to cash point
        float denom = CP - TP;
        if (denom < MIN_PROB_EPSILON) {
            return 0.0f;  // Edge case: TP ≈ CP
        }
        return -1.0f + (p - TP) * 2.0f / denom;
    }
}

float cubeful_dead_equity(const EvalResult* e) {
    // Dead cube equity = cubeless equity = standard equity formula.
    // Sanitize RAW invariant violations so the dead term of the Janowski blend
    // uses the same nested-valid gammon/BG rates as the live W/L terms (no-op
    // for NESTED/INDEPENDENT/SCALAR; the original e is untouched).
    EvalResult s = cubeful_sanitize_outputs(e);
    return eval_equity(&s);
}

/*
 * Dead-cube equity under the Jacoby rule.
 *
 * With the Jacoby rule in force and the cube still centered, gammons and
 * backgammons score as plain wins, so the dead-cube equity collapses to
 * 2p - 1. Once the cube has been turned Jacoby no longer applies and the
 * ordinary gammon-weighted equity is correct, which is why this is only ever
 * reached from the centered branch.
 */
static float cubeful_dead_equity_jacoby(const EvalResult* e) {
    EvalResult s = cubeful_sanitize_outputs(e);
    return 2.0f * s.win - 1.0f;
}

/*
 * Centered live equity under the Jacoby rule.
 *
 * The take and cash points are unchanged: they are set by the doubling window,
 * which still prices gammons because the cube is about to be turned. What
 * changes is the value of the two outer segments. Below the take point and
 * above the cash point the game is decided without the cube ever moving, so
 * under Jacoby those outcomes are worth exactly -1 and +1 rather than -L and
 * +W.
 */
static float cubeful_live_equity_jacoby(float p, float W, float L) {
    float TP = cubeful_live_take_point(W, L);
    float CP = cubeful_live_cash_point(W, L);

    if (p <= TP) {
        return -1.0f;
    } else if (p >= CP) {
        return 1.0f;
    } else {
        float denom = CP - TP;
        if (denom < MIN_PROB_EPSILON) {
            return 0.0f;
        }
        return -1.0f + (p - TP) * 2.0f / denom;
    }
}

float cubeful_money_equity(const EvalResult* e, float cube_efficiency) {
    return cubeful_money_equity_jacoby(e, cube_efficiency, 0);
}

float cubeful_money_equity_jacoby(const EvalResult* e, float cube_efficiency,
                                  int jacoby) {
    /* Defensive SCALAR_EQUITY short-circuit (see cubeful_equity_by_ownership). */
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return e->win;

    // Janowski's formula:
    // E(cubeful) = E(dead) × (1-x) + E(live) × x

    /*
     * One clamped copy feeds every term of the blend. W, L and the dead equity
     * were already computed from clamped copies; reading the interpolation
     * variable raw put it on a curve built from different numbers, so a RAW
     * network reporting win = 1.02 landed past the cash point of a curve whose
     * W is the clamped one and the piecewise formula returned more than the
     * position's own best case.
     */
    EvalResult s = cubeful_sanitize_outputs(e);
    float W = cubeful_avg_win_value(&s);
    float L = cubeful_avg_loss_value(&s);
    float win_prob = eval_total_win(&s);

    /*
     * Jacoby has to be applied to BOTH halves of the blend or the two halves
     * disagree about whether gammons count, and the blend interpolates between
     * two different games.
     */
    float dead_eq = jacoby ? cubeful_dead_equity_jacoby(&s)
                           : cubeful_dead_equity(&s);
    float live_eq = jacoby ? cubeful_live_equity_jacoby(win_prob, W, L)
                           : cubeful_live_equity(win_prob, W, L);

    // Clamp cube efficiency to valid range
    if (cube_efficiency < 0.0f) cube_efficiency = 0.0f;
    if (cube_efficiency > 1.0f) cube_efficiency = 1.0f;

    return dead_eq * (1.0f - cube_efficiency) + live_eq * cube_efficiency;
}

/*
 * Live equity when opponent owns the cube (Janowski piecewise linear).
 *
 * No cash point for us since we can't redouble. Two segments:
 *   p <= TP: losing zone, interpolate (0, -L) to (TP, -1)
 *   p > TP:  winning zone, interpolate (TP, -1) to (1, +W)
 */
static float cubeful_live_equity_opponent_owns(float p, float W, float L) {
    float TP = cubeful_live_take_point(W, L);

    if (p <= TP) {
        if (TP < MIN_PROB_EPSILON) return -L;
        return -L + p * (L - 1.0f) / TP;
    } else {
        float denom = 1.0f - TP;
        if (denom < MIN_PROB_EPSILON) return W;
        return -1.0f + (p - TP) * (W + 1.0f) / denom;
    }
}

/*
 * Live equity when we own the cube (Janowski piecewise linear).
 *
 * We can cash/redouble but opponent cannot double us. Two segments:
 *   p <= CP: interpolate (0, -L) to (CP, +1)
 *   p > CP:  winning zone, interpolate (CP, +1) to (1, +W)
 */
static float cubeful_live_equity_we_own(float p, float W, float L) {
    float CP = cubeful_live_cash_point(W, L);

    if (p <= CP) {
        if (CP < MIN_PROB_EPSILON) return -L;
        return -L + p * (L + 1.0f) / CP;
    } else {
        float denom = 1.0f - CP;
        if (denom < MIN_PROB_EPSILON) return W;
        return 1.0f + (p - CP) * (W - 1.0f) / denom;
    }
}

float cubeful_equity_by_ownership(
    const EvalResult* e,
    float cube_efficiency,
    CubeOwnership ownership
) {
    return cubeful_equity_by_ownership_jacoby(e, cube_efficiency, ownership, 0);
}

float cubeful_equity_by_ownership_jacoby(
    const EvalResult* e,
    float cube_efficiency,
    CubeOwnership ownership,
    int jacoby
) {
    /* SCALAR_EQUITY (equity-mode) networks ship a single per-unit equity
     * scalar without the win/gammon decomposition Janowski needs. Such
     * networks need their own cube path, and search-side gating prevents
     * Janowski from being invoked for them. This branch is defensive: it
     * returns the raw cubeless scalar if anyone slips through. */
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return e->win;

    float x = cube_efficiency;
    if (x < 0.0f) x = 0.0f;
    if (x > 1.0f) x = 1.0f;

    /* One clamped copy for every term, as in cubeful_money_equity_jacoby. */
    EvalResult s = cubeful_sanitize_outputs(e);
    float dead_eq = cubeful_dead_equity(&s);
    float W = cubeful_avg_win_value(&s);
    float L = cubeful_avg_loss_value(&s);
    float p = eval_total_win(&s);

    switch (ownership) {
        case EQUITY_CENTERED_CUBE:
            return cubeful_money_equity_jacoby(&s, x, jacoby);

        /*
         * Jacoby lapses the moment the cube is turned, so an owned cube always
         * scores gammons. Both branches below are deliberately Jacoby-blind.
         */
        case EQUITY_WE_OWN_CUBE:
            return dead_eq * (1.0f - x)
                 + cubeful_live_equity_we_own(p, W, L) * x;

        case EQUITY_OPPONENT_OWNS:
            return dead_eq * (1.0f - x)
                 + cubeful_live_equity_opponent_owns(p, W, L) * x;

        default:
            return cubeful_money_equity_jacoby(&s, x, jacoby);
    }
}

/*
 * Match-aware average win value.
 *
 * In money: W_money = E[points|win]. With single=1, gammon=2, bg=3
 *   W_money = (win + gammon_win + bg_win) / win.
 *
 * In match (single-win-equivalent units):
 *   single_win = 1, gammon_win = 1 + gv_win, bg_win = 1 + gv_win + bv_win.
 * Carrying through the algebra:
 *   W_match = (win + gv_win * gammon_win + bv_win * bg_win) / win.
 *
 * gv_win / bv_win = 1.0 reduces to the money formula.
 */
static float cubeful_avg_win_value_match(
    const EvalResult* e, float gv_win, float bv_win
) {
    float total_win = e->win;
    if (total_win < MIN_PROB_EPSILON) return 1.0f;
    return (total_win + gv_win * e->gammon_win + bv_win * e->bg_win) / total_win;
}

/* Symmetric for losses. */
static float cubeful_avg_loss_value_match(
    const EvalResult* e, float gv_loss, float bv_loss
) {
    float total_loss = 1.0f - e->win;
    if (total_loss < MIN_PROB_EPSILON) return 1.0f;
    return (total_loss + gv_loss * e->gammon_loss + bv_loss * e->bg_loss) / total_loss;
}

/* Match-aware dead equity: cubeless equity using MET-adjusted gammon values. */
static float cubeful_dead_equity_match(
    const EvalResult* e,
    float gv_win, float bv_win, float gv_loss, float bv_loss
) {
    /* Mirror equity_from_nested_match() — kept inline here so cubeful_equity.c
     * doesn't depend on equity_util.h (header was already independent). */
    return 2.0f * e->win - 1.0f
         + gv_win * e->gammon_win
         + bv_win * e->bg_win
         - gv_loss * e->gammon_loss
         - bv_loss * e->bg_loss;
}

float cubeful_equity_by_ownership_match(
    const EvalResult* e,
    float cube_efficiency,
    CubeOwnership ownership,
    float gv_win,
    float bv_win,
    float gv_loss,
    float bv_loss
) {
    /* Defensive SCALAR_EQUITY short-circuit (see cubeful_equity_by_ownership). */
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return e->win;

    float x = cube_efficiency;
    if (x < 0.0f) x = 0.0f;
    if (x > 1.0f) x = 1.0f;

    /* Clamp once, here, rather than in each of the three helpers below: they
     * all read the same five outputs, and a W built from clamped probabilities
     * against a p read raw is the inconsistency the clamp exists to prevent.
     * The money twins clamp inside cubeful_avg_win_value() / _loss_value(). */
    EvalResult s = cubeful_sanitize_outputs(e);

    float dead_eq = cubeful_dead_equity_match(&s, gv_win, bv_win, gv_loss, bv_loss);
    float W = cubeful_avg_win_value_match(&s, gv_win, bv_win);
    float L = cubeful_avg_loss_value_match(&s, gv_loss, bv_loss);
    float p = eval_total_win(&s);

    /* The piecewise-linear live-equity helpers parameterize purely on (p, W, L)
     * and the canonical take/cash points TP, CP — all derived from W and L —
     * so once W/L are MET-adjusted the same formulas apply. The 0.5 constant
     * inside the take-point formula is the "value of a pass" (–1) shifted by
     * the cube; it stays at 0.5 because the cube cost is symmetric. */
    switch (ownership) {
        case EQUITY_CENTERED_CUBE: {
            /* Live, centered cube: use the same piecewise interpolation as
             * cubeful_live_equity() but with match-adjusted W and L. */
            float live_eq = cubeful_live_equity(p, W, L);
            return dead_eq * (1.0f - x) + live_eq * x;
        }

        case EQUITY_WE_OWN_CUBE:
            return dead_eq * (1.0f - x)
                 + cubeful_live_equity_we_own(p, W, L) * x;

        case EQUITY_OPPONENT_OWNS:
            return dead_eq * (1.0f - x)
                 + cubeful_live_equity_opponent_owns(p, W, L) * x;

        default:
            return dead_eq * (1.0f - x) + cubeful_live_equity(p, W, L) * x;
    }
}
