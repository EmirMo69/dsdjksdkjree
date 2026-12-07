#include "cube_decision.h"
#include "../eval/equity.h"
#include <stddef.h>  /* for NULL */

const char* cube_action_str(CubeAction action) {
    switch (action) {
        case CUBE_NO_DOUBLE:     return "No Double";
        case CUBE_DOUBLE_TAKE:   return "Double/Take";
        case CUBE_DOUBLE_PASS:   return "Double/Pass";
        case CUBE_TOO_GOOD:      return "Too Good";
        case CUBE_REDOUBLE_TAKE: return "Redouble/Take";
        case CUBE_REDOUBLE_PASS: return "Redouble/Pass";
        default:                 return "Unknown";
    }
}

/*
 * Whether a gammon is still in play, read through the same clamp the equity
 * formulas use. An evaluation that says "no chance of winning at all, but some
 * chance of winning a gammon" is incoherent; the curves already price it at
 * zero gammons, and the label the flag gates must agree with them.
 */
static int has_gammon_chances(const EvalResult* e) {
    return cubeful_sanitize_outputs(e).gammon_win > 0.0f;
}

/*
 * Shared classification for the money game, given the three equities.
 *
 * `gammon_chances` is whether a gammon is still possible; it only gates the
 * optional label on the pass side, mirroring the reference implementation. With
 * no gammon to protect, an indifferent cash is reported as a plain double
 * rather than an optional one.
 */
static void cube_classify_money(CubeDecision* result, const CubeState* cube,
                                int gammon_chances, int jacoby) {
    float nd = result->no_double_equity;
    float dt = result->double_take_equity;
    float dp = result->double_pass_equity;

    /* One rule, one place: see cube_opponent_takes in cube_types.h. */
    int opponent_takes = cube_opponent_takes(dt, dp);

    /* The value of the branch the opponent will actually choose. */
    float realized = opponent_takes ? dt : dp;
    float gain = realized - nd;

    int should_double;
    result->is_optional = 0;

    if (gain > CUBE_OPTIONAL_MARGIN) {
        should_double = 1;
    } else if (gain >= -CUBE_OPTIONAL_MARGIN) {
        /*
         * Inside the indifference band. Doubling and playing on are worth the
         * same, so leave the cube and flag the decision as free. The pass side
         * additionally requires real gammon chances (and, under Jacoby, a cube
         * that has already been turned) before it counts as optional.
         */
        int optional = opponent_takes
            || (gammon_chances && (!jacoby || cube->owner != CUBE_CENTERED));
        result->is_optional = optional;
        should_double = optional ? 0 : (gain > 0.0f);
    } else {
        should_double = 0;
    }

    if (should_double) {
        if (opponent_takes) {
            result->action = (cube->owner == CUBE_CENTERED)
                ? CUBE_DOUBLE_TAKE : CUBE_REDOUBLE_TAKE;
        } else {
            result->action = (cube->owner == CUBE_CENTERED)
                ? CUBE_DOUBLE_PASS : CUBE_REDOUBLE_PASS;
        }
    } else {
        /* "Too good": playing on for the gammon beats cashing. */
        result->action = (nd > dp) ? CUBE_TOO_GOOD : CUBE_NO_DOUBLE;
    }
}

CubeDecision cube_evaluate_double(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player
) {
    return cube_evaluate_double_jacoby(e, cube_efficiency, cube, player, 0);
}

CubeDecision cube_evaluate_double_jacoby(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player,
    int jacoby
) {
    /* No limit recorded: cube_limit_efficiency() is the identity and every line
     * below is what it has always been. See cube_evaluate_double_capped. */
    return cube_evaluate_double_capped(e, cube_efficiency, cube, player, jacoby,
                                       CUBE_LIMIT_UNSET);
}

CubeDecision cube_evaluate_double_capped(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player,
    int jacoby,
    int cube_limit
) {
    CubeDecision result;
    result.is_optional = 0;

    /*
     * The no-double value is the position's cubeful equity under the cube AS IT
     * STANDS, so it is the curve for the current ownership in both branches
     * below. Reading the centered curve for a cube the opponent holds prices a
     * double we do not have; reading the we-own curve prices a redouble we do
     * not have. Jacoby rides along correctly for free: the ownership-aware
     * helper ignores the flag for any turned cube, since the rule lapses the
     * moment the cube moves.
     */
    CubeOwnership nd_ownership = cube_ownership_for_player(cube, player);

    /*
     * Each branch is priced at the efficiency of ITS OWN cube. Without a limit
     * these are both `cube_efficiency` and nothing below changes; with one, the
     * cube a double lands on may be at the cap and therefore dead, which is the
     * whole of stage C. Scale invariance is what makes the second line a
     * separate question rather than a doubling of the first.
     */
    const float x_nd = cube_limit_efficiency(cube_efficiency, (int)cube->value,
                                             cube_limit);
    const float x_dt = cube_limit_efficiency(cube_efficiency, (int)cube->value * 2,
                                             cube_limit);

    // Check if player can double
    /* CUBE_MAX_VALUE, not the match's limit: a cube limit is refused at the
     * cube_decide.hpp door, which is the one place that holds it, and these
     * evaluators stay the 64-cap backstop they have always been. */
    if (!cube_can_double(cube, player, CUBE_MAX_VALUE)) {
        result.action = CUBE_NO_DOUBLE;
        result.no_double_equity = cubeful_equity_by_ownership_jacoby(
            e, x_nd, nd_ownership, jacoby);
        result.double_take_equity = result.no_double_equity;
        result.double_pass_equity = 1.0f;
        return result;
    }

    // Compute equities using Janowski's ownership-specific formulas
    // No-double: cubeful equity at current cube ownership (per unit of cube value)
    result.no_double_equity = cubeful_equity_by_ownership_jacoby(
        e, x_nd, nd_ownership, jacoby);
    result.double_pass_equity = 1.0f;

    /*
     * Double/take: after doubling, opponent owns cube at 2x value. Per-unit
     * equity depends on cube ownership, so use opponent-owns formula. Jacoby
     * never applies here: the cube has been turned, so gammons count again.
     */
    result.double_take_equity =
        2.0f * cubeful_equity_by_ownership(e, x_dt, EQUITY_OPPONENT_OWNS);

    cube_classify_money(&result, cube, has_gammon_chances(e), jacoby);
    return result;
}

int cube_should_take(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube
) {
    return cube_should_take_capped(e, cube_efficiency, cube, CUBE_LIMIT_UNSET);
}

int cube_should_take_capped(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    int cube_limit
) {
    // Compare equity of taking vs passing directly.
    // After taking, we own the cube at 2x value.
    // Per-unit cubeful equity with us owning cube, scaled by 2 for new cube value.
    /* At its own efficiency: the cube the taker would own may be at the match's
     * cap, in which case owning it buys nothing and the take point is the
     * dead-cube one. Identity without a recorded limit. */
    const int post_cv = (cube != NULL ? (int)cube->value : 1) * 2;
    const float x_take = cube_limit_efficiency(cube_efficiency, post_cv, cube_limit);
    float eq_take = 2.0f * cubeful_equity_by_ownership(e, x_take, EQUITY_WE_OWN_CUBE);

    // Passing loses the current stake = -1
    float eq_pass = -1.0f;

    /* Strict: at exact indifference the doubled stake is declined, which is what
     * cube_classify_money predicts on the doubler's side. */
    return eq_take > eq_pass;
}

/* Defined with the other MET helpers below; needed here for the band. */
static int score_met_post_crawford(const CubeMatchScore* score);

/*
 * The indifference band in MWC at this score and stake.
 *
 * MWC and normalised equity are related by an affine map whose scale is half
 * the MWC span between winning and losing the current cube, so a band of
 * CUBE_OPTIONAL_MARGIN in equity is CUBE_OPTIONAL_MARGIN * span / 2 in MWC.
 * The span is a property of the score, not a constant: it runs from about 0.2
 * at a compressed score to about 0.5, and a single number for both ends is
 * either too wide somewhere or too narrow. Too wide is the harmful direction -
 * it flags a real error as a free choice and forgives it - so the band is
 * derived here rather than pinned. The anchors are the same two MET lookups the
 * analysis layer uses for its EMG scale (met.h, mwc_to_equity), so the band and
 * the units it bounds cannot drift apart.
 */
static float optional_margin_mwc(const CubeState* cube, const CubeMatchScore* score) {
    if (score == NULL || score->match_length <= 0) {
        /* Not a match score: the values are already points, not MWC. */
        return CUBE_OPTIONAL_MARGIN;
    }
    int pc = score_met_post_crawford(score);
    int my_away = score->match_length - score->my_score;
    int opp_away = score->match_length - score->opp_score;
    int cv = cube->value;
    float mwc_win = met_after_points_ex(my_away, opp_away, cv, pc);
    float mwc_lose = met_after_points_ex(my_away, opp_away, -cv, pc);
    float span = mwc_win - mwc_lose;
    /* Degenerate span: the same guard mwc_to_equity uses, where the MWC scale
     * carries no information and the raw value is passed through. */
    if (span < 1e-4f) return CUBE_OPTIONAL_MARGIN;
    return CUBE_OPTIONAL_MARGIN * span * 0.5f;
}

/*
 * Build a match-play cube decision from three MWC scalars, all from the
 * doubler's perspective, absolute [0,1]:
 *   no_double_mwc   - cubeful MWC of playing on at the current cube/ownership
 *   double_pass_mwc - MWC if the doubler doubles and the opponent passes
 *   double_take_mwc - cubeful MWC if the doubler doubles and the opponent takes
 * `player`/`cube` gate the doubler's option: an opponent-owned cube means no
 * double is available, mirroring the static early return.
 */
static CubeDecision cube_decide_from_mwc(
    float no_double_mwc, float double_pass_mwc, float double_take_mwc,
    const CubeState* cube, uint8_t player, const CubeMatchScore* score,
    int gammon_chances
) {
    CubeDecision result;
    result.is_optional = 0;
    result.no_double_equity = no_double_mwc;

    /* The doubler has no cube to offer: either the opponent owns it, or the
     * score makes the double meaningless (dead cube, post-Crawford leader). The
     * "take" branch collapses onto the no-double value and only the pass anchor
     * is meaningful. Mirrors cube_evaluate_double_match's early return. */
    if (!cube_can_double_at_score(cube, player, score, CUBE_MAX_VALUE)) {
        result.action = CUBE_NO_DOUBLE;
        result.double_take_equity = no_double_mwc;
        result.double_pass_equity = double_pass_mwc;
        return result;
    }

    result.double_pass_equity = double_pass_mwc;
    result.double_take_equity = double_take_mwc;

    /* One rule, one place: see cube_opponent_takes in cube_types.h. Both terms
     * are MWC from the doubler's seat, which is the same scale the money path
     * compares in points. */
    int opponent_takes = cube_opponent_takes(double_take_mwc, double_pass_mwc);

    float realized = opponent_takes ? double_take_mwc : double_pass_mwc;
    float gain = realized - no_double_mwc;
    float margin = optional_margin_mwc(cube, score);

    int should_double;
    result.is_optional = 0;
    if (gain > margin) {
        should_double = 1;
    } else if (gain >= -margin) {
        /*
         * Inside the indifference band, with the same pass-side gate the money
         * path applies (cube_classify_money): an indifferent CASH is only a
         * free choice when there are gammons left to protect by playing on.
         * With none, the position is a plain double and reporting it optional
         * would forgive a real missed cash. There is no Jacoby clause because
         * match play has no Jacoby rule.
         */
        int optional = opponent_takes || gammon_chances;
        result.is_optional = optional;
        should_double = optional ? 0 : (gain > 0.0f);
    } else {
        should_double = 0;
    }

    if (should_double) {
        if (opponent_takes) {
            result.action = (cube->owner == CUBE_CENTERED) ?
                CUBE_DOUBLE_TAKE : CUBE_REDOUBLE_TAKE;
        } else {
            result.action = (cube->owner == CUBE_CENTERED) ?
                CUBE_DOUBLE_PASS : CUBE_REDOUBLE_PASS;
        }
    } else {
        /* "Too good": playing on for the gammon beats cashing. */
        if (no_double_mwc > double_pass_mwc) {
            result.action = CUBE_TOO_GOOD;
        } else {
            result.action = CUBE_NO_DOUBLE;
        }
    }
    return result;
}

float cube_get_take_point(const EvalResult* e, float cube_efficiency) {
    // Take point is the win probability where take/pass is indifferent
    //
    // Dead cube take point: when you take with no redouble chance
    // At TP: 2*(p*W - (1-p)*L) = -1  (take equity = pass equity)
    // Solving: p = (L - 0.5) / (W + L)
    //
    // Live cube take point: TP = (L - 0.5) / (W + L + 0.5)
    //
    // Actual take point interpolates between them based on cube efficiency
    float W = cubeful_avg_win_value(e);
    float L = cubeful_avg_loss_value(e);

    float live_tp = cubeful_live_take_point(W, L);  // (L-0.5)/(W+L+0.5)
    float dead_tp = (L - 0.5f) / (W + L);           // (L-0.5)/(W+L)

    // Interpolate: higher efficiency -> closer to live (lower) take point
    return dead_tp * (1.0f - cube_efficiency) + live_tp * cube_efficiency;
}

float cube_get_double_point(const EvalResult* e, float cube_efficiency) {
    // Double point is the win probability where double/no-double is indifferent
    //
    // For a centered cube (live):
    //   DP = 1 - 2*TP approximately, where TP is the take point
    //   With TP ≈ 20%, DP ≈ 60%
    //
    // More precise formula from Janowski:
    //   DP = (1 + x) / (2 + x) where x = (W+L-2)/(2+W+L) * cube_efficiency
    //   For gammon-free games (W=L=1), x=0, so DP = 0.5
    //
    // Using symmetry: DP = 1 - TP for live cube
    // Interpolate with dead cube DP for actual cube efficiency

    float W = cubeful_avg_win_value(e);
    float L = cubeful_avg_loss_value(e);

    // Live cube double point: DP = 1 - opponent's TP
    // Opponent's W = our L, opponent's L = our W
    float opp_tp = cubeful_live_take_point(L, W);
    float live_dp = 1.0f - opp_tp;

    // Dead cube double point: E(double/take) = E(no double)
    // 2*(p*W - (1-p)*L) = p*W - (1-p)*L → only at equity=0, i.e., p = L/(W+L)
    float dead_dp = L / (W + L);

    // Interpolate based on cube efficiency
    // Higher efficiency -> closer to live (higher) double point
    return dead_dp * (1.0f - cube_efficiency) + live_dp * cube_efficiency;
}

CubeAnalysis cube_analyze_position(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player_on_roll
) {
    CubeAnalysis analysis;

    // Get doubling decision
    analysis.double_decision = cube_evaluate_double(e, cube_efficiency, cube, player_on_roll);

    // Get take point and double point
    analysis.take_point = cube_get_take_point(e, cube_efficiency);
    analysis.double_point = cube_get_double_point(e, cube_efficiency);

    // Current winning probability
    analysis.current_win_prob = eval_total_win(e);

    // Should opponent take if we double?
    // Need to flip evaluation to opponent's perspective
    EvalResult opp_view = eval_flip(e);
    analysis.opponent_should_take = cube_should_take(&opp_view, cube_efficiency, cube);

    return analysis;
}

/* ================================================================
 * Match play cubeful MWC helpers (Janowski model)
 *
 * MWC_cubeful = MWC_dead * (1-x) + MWC_live * x
 *
 * MWC_dead = standard position-to-MWC (no cube dynamics)
 * MWC_live = piecewise linear interpolation using live take/cash points
 * ================================================================ */

/*
 * Extract conditional gammon rates from evaluation.
 *
 * The absolute outputs are clamped to the nested invariants first, so a rate
 * derived here and a win probability read elsewhere in the same formula
 * describe the same position. The conditional rates then land in [0,1] with
 * bg <= g by construction rather than by a second clamp of their own.
 */
static void extract_gammon_rates(const EvalResult* e,
                                  float* g_w, float* bg_w,
                                  float* g_l, float* bg_l) {
    EvalResult s = cubeful_sanitize_outputs(e);
    float p = s.win;
    float q = 1.0f - p;
    *g_w = 0.0f; *bg_w = 0.0f; *g_l = 0.0f; *bg_l = 0.0f;
    if (p > 0.001f) {
        *g_w = s.gammon_win / p;
        *bg_w = s.bg_win / p;
    }
    if (q > 0.001f) {
        *g_l = s.gammon_loss / q;
        *bg_l = s.bg_loss / q;
    }
}

/*
 * Which MET column this score's lookups come out of. Every use below feeds
 * met_after_points_ex(), which prices an OUTCOME, so the answer is the caller's
 * cube_score_met_post_crawford() flag and NOT "is this game post-Crawford" -
 * see cube_decision.h. met_get_ex itself only diverges from the Crawford column
 * when one side is 1-away, so a stray flag is inert elsewhere.
 */
static int score_met_post_crawford(const CubeMatchScore* score) {
    return (score != NULL && score->post_crawford) ? 1 : 0;
}

/*
 * Dead cube take point at a specific cube value for match play.
 * win probability where E[take] = E[pass], assuming no future redoubling.
 */
static float match_dead_tp_for_cv(const EvalResult* e,
                                   int my_away, int opp_away, int cv, int pc) {
    float mwc_pass = met_after_points_ex(my_away, opp_away, -cv, pc);
    int new_cv = cv * 2;

    float g_w, bg_w, g_l, bg_l;
    extract_gammon_rates(e, &g_w, &bg_w, &g_l, &bg_l);

    float A = (1.0f - g_w) * met_after_points_ex(my_away, opp_away, new_cv, pc)
            + (g_w - bg_w) * met_after_points_ex(my_away, opp_away, new_cv * 2, pc)
            + bg_w * met_after_points_ex(my_away, opp_away, new_cv * 3, pc);
    float B = (1.0f - g_l) * met_after_points_ex(my_away, opp_away, -new_cv, pc)
            + (g_l - bg_l) * met_after_points_ex(my_away, opp_away, -new_cv * 2, pc)
            + bg_l * met_after_points_ex(my_away, opp_away, -new_cv * 3, pc);

    float denom = A - B;
    if (denom < 0.001f) return 0.5f;

    float tp = (mwc_pass - B) / denom;
    if (tp < 0.0f) tp = 0.0f;
    if (tp > 1.0f) tp = 1.0f;
    return tp;
}

/*
 * Recursive live cube take point for match play.
 * TP_live(c) = TP_dead(c) * (1 - TP_opp_live(2c))
 *
 * The recube-vigorish factor (1 - ...) must use the OPPONENT's live take point
 * at the doubled level, not our own: once we take at cv we own the cube, and
 * our cash comes from redoubling to 2c, where the OPPONENT faces the take/pass.
 * So the recursion flips perspective every level (eval_flip + swap away). This
 * reduces to the money value (0.20 gammon-free, where our TP == opp TP by
 * symmetry) and to the correct asymmetric-score take points; recursing on the
 * same player instead swaps the two sides' take points at asymmetric scores.
 *
 * Terminates when further doubling exceeds practical match limits.
 */
static float match_live_tp(const EvalResult* e,
                            int my_away, int opp_away, int cv, int pc) {
    /* Base case: doubled cube exceeds match relevance or max cube value */
    int doubled = cv * 2;
    if (doubled > my_away * 4 || doubled > opp_away * 4 || cv >= 64) {
        return match_dead_tp_for_cv(e, my_away, opp_away, cv, pc);
    }

    float tp_dead = match_dead_tp_for_cv(e, my_away, opp_away, cv, pc);
    /* Opponent's live take point at the doubled level (their decision after our
     * redouble): flip the eval and swap the away scores. */
    EvalResult opp = eval_flip(e);
    float opp_tp_next = match_live_tp(&opp, opp_away, my_away, doubled, pc);

    float result = tp_dead * (1.0f - opp_tp_next);
    if (result < 0.0f) result = 0.0f;
    if (result > 1.0f) result = 1.0f;
    return result;
}

/*
 * Piecewise linear MWC interpolation.
 *
 * 4-breakpoint version (centered cube — both players can double):
 *   (0, mwc_0), (TP, mwc_tp), (CP, mwc_cp), (1, mwc_1)
 *
 * 3-breakpoint version (opponent owns — we cannot double/cash):
 *   (0, mwc_0), (TP, mwc_tp), (1, mwc_1)
 *   Pass cp < 0 to use 3-breakpoint mode.
 */
static float mwc_piecewise_linear(float p,
                                   float tp, float cp,
                                   float mwc_0, float mwc_tp,
                                   float mwc_cp, float mwc_1) {
    int use_cash_point = (cp > tp + 0.001f);

    if (p <= tp) {
        /* Losing zone: interpolate (0, mwc_0) to (TP, mwc_tp) */
        if (tp < 0.001f) return mwc_0;
        return mwc_0 + p * (mwc_tp - mwc_0) / tp;
    } else if (use_cash_point && p >= cp) {
        /* Winning zone (centered only): interpolate (CP, mwc_cp) to (1, mwc_1) */
        float denom = 1.0f - cp;
        if (denom < 0.001f) return mwc_1;
        return mwc_cp + (p - cp) * (mwc_1 - mwc_cp) / denom;
    } else if (use_cash_point) {
        /* Middle zone (centered): interpolate (TP, mwc_tp) to (CP, mwc_cp) */
        float denom = cp - tp;
        if (denom < 0.001f) return (mwc_tp + mwc_cp) * 0.5f;
        return mwc_tp + (p - tp) * (mwc_cp - mwc_tp) / denom;
    } else {
        /* No cash point (opponent owns): interpolate (TP, mwc_tp) to (1, mwc_1) */
        float denom = 1.0f - tp;
        if (denom < 0.001f) return mwc_1;
        return mwc_tp + (p - tp) * (mwc_1 - mwc_tp) / denom;
    }
}

/*
 * Live-MWC interpolation when WE own the cube.
 *
 * 3-breakpoint version (we can cash/redouble, opponent cannot double us):
 *   (0, mwc_0), (CP, mwc_cp), (1, mwc_1)
 *
 * Mirrors cubeful_live_equity_we_own() in cubeful_equity.c. There is NO take
 * point: the opponent cannot double us out, so the centered model's
 * "doubled out at -cv" breakpoint does not apply here.
 */
static float mwc_live_we_own(float p, float cp,
                             float mwc_0, float mwc_cp, float mwc_1) {
    if (p <= cp) {
        /* Below cash point: interpolate (0, mwc_0) to (CP, mwc_cp) */
        if (cp < 0.001f) return mwc_0;
        return mwc_0 + p * (mwc_cp - mwc_0) / cp;
    } else {
        /* Above cash point: interpolate (CP, mwc_cp) to (1, mwc_1) */
        float denom = 1.0f - cp;
        if (denom < 0.001f) return mwc_1;
        return mwc_cp + (p - cp) * (mwc_1 - mwc_cp) / denom;
    }
}

/*
 * Compute cubeful MWC for a position using Janowski's model.
 *
 * MWC_cubeful = MWC_dead * (1-x) + MWC_live * x
 *
 * The live piecewise model depends on cube ownership, mirroring the money-game
 * live-equity helpers in cubeful_equity.c:
 *   EQUITY_CENTERED_CUBE  -> 4-breakpoint (take + cash); cubeful_live_equity
 *   EQUITY_WE_OWN_CUBE    -> 3-breakpoint (cash only, no take point);
 *                            cubeful_live_equity_we_own
 *   EQUITY_OPPONENT_OWNS  -> 3-breakpoint (take only, no cash);
 *                            cubeful_live_equity_opponent_owns
 *
 * This ownership distinction is critical: a centered model applied to an
 * owned cube adds a spurious "doubled out at -cv" breakpoint, distorting
 * redouble and take points at score.
 */
float match_cubeful_mwc(const EvalResult* e,
                         float cube_efficiency,
                                const CubeMatchScore* score,
                                int cv,
                                CubeOwnership ownership) {
    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);
    int pc = score_met_post_crawford(score);

    /* The interpolation variable has to be a probability: a RAW network's win
     * above 1 would read as past the cash point and return an MWC above the
     * mwc_1 knot. The breakpoints below come from extract_gammon_rates(), which
     * clamps the same way. */
    float p = cubeful_sanitize_outputs(e).win;

    /* Dead cube MWC */
    CubeState temp_cube;
    temp_cube.value = (uint8_t)(cv > 255 ? 255 : cv);
    temp_cube.owner = CUBE_CENTERED;
    float mwc_dead = cube_position_to_mwc(e, score, &temp_cube);

    /*
     * The cube carries no leverage at this value and score (1-point match,
     * Crawford, already decides the match for both, 2-away/2-away): the
     * position is worth its cubeless MWC, with no Janowski blend and no live
     * take/cash points. Checked here rather than at the callers so every
     * consumer - the static decision, the take side and the cube tree's leaves
     * - values a dead cube the same way.
     */
    if (cube_should_skip_for_score(score, cv)) {
        return mwc_dead;
    }

    /* Conditional gammon rates */
    float g_w, bg_w, g_l, bg_l;
    extract_gammon_rates(e, &g_w, &bg_w, &g_l, &bg_l);

    /* Breakpoint MWC values */
    /* At p=0: all losses, gammon-weighted at cube value */
    float mwc_0 = (1.0f - g_l) * met_after_points_ex(my_away, opp_away, -cv, pc)
                + (g_l - bg_l) * met_after_points_ex(my_away, opp_away, -cv * 2, pc)
                + bg_l * met_after_points_ex(my_away, opp_away, -cv * 3, pc);

    /* At take point: pass value (lose cv points) - used by centered/opp-owns */
    float mwc_tp = met_after_points_ex(my_away, opp_away, -cv, pc);

    /* At cash point: cash value (win cv points) - used by centered/we-own */
    float mwc_cp = met_after_points_ex(my_away, opp_away, cv, pc);

    /* At p=1: all wins, gammon-weighted at cube value */
    float mwc_1 = (1.0f - g_w) * met_after_points_ex(my_away, opp_away, cv, pc)
                + (g_w - bg_w) * met_after_points_ex(my_away, opp_away, cv * 2, pc)
                + bg_w * met_after_points_ex(my_away, opp_away, cv * 3, pc);

    /* Live MWC via the ownership-specific piecewise model */
    float mwc_live;
    if (ownership == EQUITY_WE_OWN_CUBE) {
        /* Cash point: 1 - opponent's live take point (we can cash/redouble). */
        EvalResult opp_eval = eval_flip(e);
        float opp_tp = match_live_tp(&opp_eval, opp_away, my_away, cv, pc);
        float cp = 1.0f - opp_tp;
        mwc_live = mwc_live_we_own(p, cp, mwc_0, mwc_cp, mwc_1);
    } else if (ownership == EQUITY_OPPONENT_OWNS) {
        /* Take point only (opponent can cash us out; we cannot double). */
        float tp = match_live_tp(e, my_away, opp_away, cv, pc);
        mwc_live = mwc_piecewise_linear(p, tp, /*cp=*/-1.0f,
                                        mwc_0, mwc_tp, mwc_cp, mwc_1);
    } else {
        /* Centered: both take and cash breakpoints. */
        float tp = match_live_tp(e, my_away, opp_away, cv, pc);
        EvalResult opp_eval = eval_flip(e);
        float opp_tp = match_live_tp(&opp_eval, opp_away, my_away, cv, pc);
        float cp = 1.0f - opp_tp;
        if (tp >= cp) return mwc_dead;  /* Degenerate: fall back to dead cube */
        mwc_live = mwc_piecewise_linear(p, tp, cp,
                                        mwc_0, mwc_tp, mwc_cp, mwc_1);
    }

    /* Janowski formula for match play */
    return mwc_dead * (1.0f - cube_efficiency) + mwc_live * cube_efficiency;
}

/* ================================================================
 * Match-aware cube decision implementations.
 * ================================================================ */

int cube_is_dead_for_both(const CubeMatchScore* score, int cube_value) {
    if (score == NULL || score->match_length == 0) {
        return 0;  /* Money game: the cube is never dead */
    }

    /* 1-point match: cube is meaningless */
    if (score->match_length == 1) {
        return 1;
    }

    /* Crawford game: cube is disabled */
    if (score->is_crawford) {
        return 1;
    }

    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);

    if (cube_value < 1) cube_value = 1;

    /*
     * The cube already decides the match for both sides, so neither player has
     * anything to gain by turning it and no cube decision exists at all.
     */
    return (my_away <= cube_value && opp_away <= cube_value) ? 1 : 0;
}

int cube_should_skip_for_score(const CubeMatchScore* score, int cube_value) {
    if (cube_is_dead_for_both(score, cube_value)) {
        return 1;
    }
    if (score == NULL || score->match_length == 0) {
        return 0;
    }

    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);

    /*
     * 2-away/2-away. Once the cube is turned it is dead, and the reference
     * implementation additionally values the pre-double position cubelessly
     * here: with the cube centered at 2-away/2-away, a game won undoubled is
     * worth the same match-winning chance as one won on a 2-cube, so the
     * centered cube carries no leverage of its own. Turning it still changes
     * the game (the passer concedes match point), so this is a valuation rule
     * only - cube_can_double_at_score() keeps the decision live.
     */
    return (my_away == 2 && opp_away == 2) ? 1 : 0;
}

int cube_can_double_at_score(const CubeState* cube, uint8_t player,
                             const CubeMatchScore* score, int limit) {
    if (!cube_can_double(cube, player, limit)) {
        return 0;
    }

    if (score == NULL || score->match_length == 0) {
        return 1;  /* Money game: ownership and the cap are the only rules */
    }

    if (score->is_crawford) {
        return 0;
    }

    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);

    /*
     * Doubling is pointless once the cube on the table already wins the match:
     * the surplus points are unusable, and offering the cube only gives the
     * opponent a recube they could not otherwise have.
     */
    if (cube->value >= my_away) {
        return 0;
    }

    /* Post-Crawford, the 1-away leader has nothing to gain by doubling. The
     * predicate below is also true in the Crawford game, which is fine: that
     * game already returned above on score->is_crawford. */
    if (my_away == 1 &&
        cube_score_met_post_crawford(score->match_length, score->my_score,
                                     score->opp_score)) {
        return 0;
    }

    return 1;
}

int cube_double_is_free(const CubeState* cube, uint8_t player,
                        const CubeMatchScore* score, int limit) {
    if (!cube_can_double_at_score(cube, player, score, limit)) {
        return 0;
    }

    if (score == NULL || score->match_length == 0 || score->is_crawford) {
        return 0;
    }

    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);

    /*
     * The opponent is 1-away, so every loss ends the match at any cube value:
     * turning the cube is risk-free and therefore never wrong. (Reaching 1-away
     * means either the Crawford game, excluded above, or post-Crawford.)
     */
    return (opp_away == 1) ? 1 : 0;
}

float cube_position_to_mwc(
    const EvalResult* e,
    const CubeMatchScore* score,
    const CubeState* cube
) {
    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);
    int pc = score_met_post_crawford(score);

    int cv = cube->value;

    /* Calculate expected MWC.
     *
     * The six outcome weights below are differences, so unclamped outputs make
     * them negative - a position that scores "minus 3% chance of a plain win"
     * and pays the plain-win MWC for it. Clamping first makes them a genuine
     * probability distribution summing to 1. */
    EvalResult s = cubeful_sanitize_outputs(e);

    float win_single = s.win - s.gammon_win;
    float win_gammon = s.gammon_win - s.bg_win;
    float win_bg = s.bg_win;

    float lose_single = (1.0f - s.win) - s.gammon_loss;
    float lose_gammon = s.gammon_loss - s.bg_loss;
    float lose_bg = s.bg_loss;

    /* MWC for each outcome */
    float mwc_win_single = met_after_points_ex(my_away, opp_away, cv, pc);
    float mwc_win_gammon = met_after_points_ex(my_away, opp_away, cv * 2, pc);
    float mwc_win_bg = met_after_points_ex(my_away, opp_away, cv * 3, pc);

    float mwc_lose_single = met_after_points_ex(my_away, opp_away, -cv, pc);
    float mwc_lose_gammon = met_after_points_ex(my_away, opp_away, -cv * 2, pc);
    float mwc_lose_bg = met_after_points_ex(my_away, opp_away, -cv * 3, pc);

    /* Weighted average */
    float mwc = win_single * mwc_win_single +
                win_gammon * mwc_win_gammon +
                win_bg * mwc_win_bg +
                lose_single * mwc_lose_single +
                lose_gammon * mwc_lose_gammon +
                lose_bg * mwc_lose_bg;

    return mwc;
}

float cube_get_take_point_match(
    const EvalResult* e,
    float cube_efficiency,
    const CubeMatchScore* score,
    const CubeState* cube
) {
    (void)cube_efficiency;  /* Match play uses MET directly */

    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);
    int pc = score_met_post_crawford(score);

    int cv = cube->value;
    int new_cv = cv * 2;  /* Cube value after double */

    /* MWC if I pass: opponent wins cv points */
    float mwc_pass = met_after_points_ex(my_away, opp_away, -cv, pc);

    /* MWC for each outcome if I take */
    float mwc_win_single = met_after_points_ex(my_away, opp_away, new_cv, pc);
    float mwc_win_gammon = met_after_points_ex(my_away, opp_away, new_cv * 2, pc);
    float mwc_win_bg = met_after_points_ex(my_away, opp_away, new_cv * 3, pc);
    float mwc_lose_single = met_after_points_ex(my_away, opp_away, -new_cv, pc);
    float mwc_lose_gammon = met_after_points_ex(my_away, opp_away, -new_cv * 2, pc);
    float mwc_lose_bg = met_after_points_ex(my_away, opp_away, -new_cv * 3, pc);

    /*
     * Gammon-adjusted take point calculation.
     *
     * We want to find win probability w where E[take] = E[pass].
     * Using conditional gammon rates from the position evaluation:
     *   g_w = P(gammon | win), bg_w = P(backgammon | win)
     *   g_l = P(gammon | loss), bg_l = P(backgammon | loss)
     *
     * E[take] = w * A + (1-w) * B, where:
     *   A = expected MWC given win = (1-g_w)*M1 + (g_w-bg_w)*M2 + bg_w*M3
     *   B = expected MWC given loss = (1-g_l)*L1 + (g_l-bg_l)*L2 + bg_l*L3
     *
     * Solving: w = (mwc_pass - B) / (A - B)
     */
    /* Conditional gammon rates, clamped and shared with the MWC path. */
    float g_w, bg_w, g_l, bg_l;
    extract_gammon_rates(e, &g_w, &bg_w, &g_l, &bg_l);

    /* Expected MWC given win (A) and given loss (B) */
    float A = (1.0f - g_w) * mwc_win_single
            + (g_w - bg_w) * mwc_win_gammon
            + bg_w * mwc_win_bg;

    float B = (1.0f - g_l) * mwc_lose_single
            + (g_l - bg_l) * mwc_lose_gammon
            + bg_l * mwc_lose_bg;

    /* Solve for take point: w = (mwc_pass - B) / (A - B) */
    float denom = A - B;
    if (denom < 0.001f) return 0.5f;  /* Avoid division by zero */

    float tp = (mwc_pass - B) / denom;

    /* Clamp to valid range */
    if (tp < 0.0f) tp = 0.0f;
    if (tp > 1.0f) tp = 1.0f;

    return tp;
}

float cube_get_double_point_match(
    const EvalResult* e,
    float cube_efficiency,
    const CubeMatchScore* score,
    const CubeState* cube
) {
    (void)cube_efficiency;

    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);
    int pc = score_met_post_crawford(score);

    int cv = cube->value;
    int new_cv = cv * 2;  /* Cube value after double */

    /*
     * Gammon-adjusted double point calculation.
     *
     * Double point is the win probability where E[double] = E[no double].
     * We compute E[double/take] (assuming opponent takes) and find where
     * it equals E[no double].
     *
     * After opponent takes, they own the cube at new_cv.
     * E[double/take] = w * A + (1-w) * B, where:
     *   A = expected MWC given we win (with their cube)
     *   B = expected MWC given we lose (with their cube)
     */

    /* MWC for each outcome after double/take */
    float mwc_win_single = met_after_points_ex(my_away, opp_away, new_cv, pc);
    float mwc_win_gammon = met_after_points_ex(my_away, opp_away, new_cv * 2, pc);
    float mwc_win_bg = met_after_points_ex(my_away, opp_away, new_cv * 3, pc);
    float mwc_lose_single = met_after_points_ex(my_away, opp_away, -new_cv, pc);
    float mwc_lose_gammon = met_after_points_ex(my_away, opp_away, -new_cv * 2, pc);
    float mwc_lose_bg = met_after_points_ex(my_away, opp_away, -new_cv * 3, pc);

    /* MWC for each outcome if we don't double (current cube) */
    float mwc_nd_win_single = met_after_points_ex(my_away, opp_away, cv, pc);
    float mwc_nd_win_gammon = met_after_points_ex(my_away, opp_away, cv * 2, pc);
    float mwc_nd_win_bg = met_after_points_ex(my_away, opp_away, cv * 3, pc);
    float mwc_nd_lose_single = met_after_points_ex(my_away, opp_away, -cv, pc);
    float mwc_nd_lose_gammon = met_after_points_ex(my_away, opp_away, -cv * 2, pc);
    float mwc_nd_lose_bg = met_after_points_ex(my_away, opp_away, -cv * 3, pc);

    /* Conditional gammon rates, clamped and shared with the MWC path. */
    float g_w, bg_w, g_l, bg_l;
    extract_gammon_rates(e, &g_w, &bg_w, &g_l, &bg_l);

    /* Expected MWC given win (A) and loss (B) after double/take */
    float A_dt = (1.0f - g_w) * mwc_win_single
               + (g_w - bg_w) * mwc_win_gammon
               + bg_w * mwc_win_bg;

    float B_dt = (1.0f - g_l) * mwc_lose_single
               + (g_l - bg_l) * mwc_lose_gammon
               + bg_l * mwc_lose_bg;

    /* Expected MWC given win (A) and loss (B) if no double */
    float A_nd = (1.0f - g_w) * mwc_nd_win_single
               + (g_w - bg_w) * mwc_nd_win_gammon
               + bg_w * mwc_nd_win_bg;

    float B_nd = (1.0f - g_l) * mwc_nd_lose_single
               + (g_l - bg_l) * mwc_nd_lose_gammon
               + bg_l * mwc_nd_lose_bg;

    /*
     * E[double/take] = w * A_dt + (1-w) * B_dt = B_dt + w * (A_dt - B_dt)
     * E[no double]   = w * A_nd + (1-w) * B_nd = B_nd + w * (A_nd - B_nd)
     *
     * Set equal and solve for w:
     * B_dt + w * (A_dt - B_dt) = B_nd + w * (A_nd - B_nd)
     * w * [(A_dt - B_dt) - (A_nd - B_nd)] = B_nd - B_dt
     * w = (B_nd - B_dt) / [(A_dt - B_dt) - (A_nd - B_nd)]
     */
    float denom = (A_dt - B_dt) - (A_nd - B_nd);
    if (denom < 0.001f && denom > -0.001f) {
        /* Degenerate case: use simplified formula */
        float my_tp = cube_get_take_point_match(e, cube_efficiency, score, cube);
        return 1.0f - my_tp;
    }

    float dp = (B_nd - B_dt) / denom;

    /* Clamp to valid range */
    if (dp < 0.0f) dp = 0.0f;
    if (dp > 1.0f) dp = 1.0f;

    return dp;
}

CubeDecision cube_evaluate_double_match(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player,
    const CubeMatchScore* score
) {
    return cube_evaluate_double_match_capped(e, cube_efficiency, cube, player,
                                             score, CUBE_LIMIT_UNSET);
}

CubeDecision cube_evaluate_double_match_capped(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t player,
    const CubeMatchScore* score,
    int cube_limit
) {
    CubeDecision result;
    result.is_optional = 0;

    /*
     * A dead cube is NOT a missing decision. Every branch below stays on the
     * ordinary path: match_cubeful_mwc() already values a dead cube cubelessly,
     * and cube_can_double_at_score() decides whether an offer is available. The
     * one score where the two disagree is 2-away/2-away, where the valuation is
     * cubeless but the double is a real choice - which is what this function
     * used to answer with a triple of zeros.
     */
    int pc = score_met_post_crawford(score);
    int my_away = score->match_length - score->my_score;
    int opp_away = score->match_length - score->opp_score;

    /* MWC if opponent passes our double: we win the current cube value. Shared
     * by both the can-double and can't-double branches below. */
    float double_pass = met_after_points_ex(my_away, opp_away, cube->value, pc);

    /* Each branch at its own cube's efficiency, exactly as on the money side.
     * match_cubeful_mwc() at x = 0 returns the dead-cube MWC it already returns
     * where the score kills the cube, so a cap needs no branch of its own. */
    const float x_nd = cube_limit_efficiency(cube_efficiency, (int)cube->value,
                                             cube_limit);
    const float x_dt = cube_limit_efficiency(cube_efficiency, (int)cube->value * 2,
                                             cube_limit);

    /* Cubeful MWC of playing on under the cube as it stands - the same rule as
     * the money path's nd_ownership, and for the same reason. A cube the
     * opponent owns still carries their leverage, so valuing it cubelessly (as
     * this branch used to) overstates the position by the whole cube. Where the
     * cube really is dead, match_cubeful_mwc() returns the cubeless MWC itself,
     * so those scores are unchanged. */
    CubeOwnership nd_ownership = cube_ownership_for_player(cube, player);
    float no_double = match_cubeful_mwc(e, x_nd, score,
                                        cube->value, nd_ownership);

    if (!cube_can_double_at_score(cube, player, score, CUBE_MAX_VALUE)) {
        /* No double is available: the opponent owns the cube, it is maxed, or
         * the score makes doubling meaningless. cube_decide_from_mwc collapses
         * the take branch onto the no-double value. */
        return cube_decide_from_mwc(no_double, double_pass, no_double,
                                    cube, player, score,
                                    /*gammon_chances=*/has_gammon_chances(e));
    }

    /* Cubeful MWC if opponent takes our double (opponent owns at 2x). */
    float double_take = match_cubeful_mwc(e, x_dt, score,
                                          cube->value * 2, EQUITY_OPPONENT_OWNS);

    /* The comparison (opponent-takes, should-double, too-good, action labels)
     * lives in cube_decide_from_mwc, so every caller that supplies MWC values
     * takes structurally the same shape. */
    return cube_decide_from_mwc(no_double, double_pass, double_take, cube, player,
                                score, /*gammon_chances=*/has_gammon_chances(e));
}

int cube_should_take_match(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    const CubeMatchScore* score
) {
    return cube_should_take_match_capped(e, cube_efficiency, cube, score,
                                         CUBE_LIMIT_UNSET);
}

int cube_should_take_match_capped(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    const CubeMatchScore* score,
    int cube_limit
) {
    /*
     * No dead-cube short circuit: a take at 2-away/2-away is a real decision
     * (pass and the doubler reaches match point with the cube centered), and
     * match_cubeful_mwc() below already values the taken cube cubelessly when
     * it is dead. Answering "always take" here contradicted the doubler's own
     * classification.
     */
    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);
    int pc = score_met_post_crawford(score);

    int cv = cube->value;

    /* MWC if we pass: lose cv points */
    float mwc_pass = met_after_points_ex(my_away, opp_away, -cv, pc);

    /* MWC if we take: cubeful MWC with us owning the cube at 2x value.
     * After taking we own the cube (opponent cannot double us), so use the
     * we-own model - not the centered model, which would add a spurious
     * "doubled out" breakpoint and distort the take point at score. */
    /* The cube the taker would own, at its own efficiency: dead at the cap. */
    float mwc_take = match_cubeful_mwc(
        e, cube_limit_efficiency(cube_efficiency, cv * 2, cube_limit), score,
        cv * 2, EQUITY_WE_OWN_CUBE);

    /* Strict, matching cube_decide_from_mwc's tie convention. */
    return mwc_take > mwc_pass;
}

/*
 * The doubling window, both edges from the engine. See cube_decision.h for the
 * conventions and for why a consumer must not re-derive these.
 *
 * One take point is computed and the cash point is its complement, so the two
 * can never disagree about the same threshold. The take point is the taker's,
 * so the taker's evaluation and the taker's score are what the underlying
 * functions are given: eval_flip() for the first, the swapped scores for the
 * second. cube_get_take_point_match() ignores cube_efficiency (match play
 * prices the cube through the MET, not through Janowski's blend), which is why
 * the same x can be passed on both branches without a special case here.
 */
CubeWindow cube_window(
    const EvalResult* doubler_eval,
    float cube_efficiency,
    const CubeMatchScore* score,
    const CubeState* pre_double_cube,
    int cube_limit,
    int decision_searched
) {
    CubeWindow w;
    w.take_point = 0.0f;
    w.cash_point = 0.0f;
    w.valid = 0;
    w.static_only = decision_searched ? 1 : 0;

    if (doubler_eval == NULL || pre_double_cube == NULL) return w;
    /* No win/gammon split to derive W and L from: scalar-equity nets
     * carry a per-unit equity in the win field and have no window to report. */
    if (doubler_eval->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return w;

    EvalResult taker_eval = eval_flip(doubler_eval);

    /*
     * The threshold belongs to the cube the TAKER would own, which is twice
     * this one - so that is the cube whose efficiency prices it. Under a cap
     * within one doubling the answer is the dead-cube take point (25% of a
     * gammonless position, against the live 20%), because a cube that can never
     * be turned again carries no leverage to pay for the extra stake. Identity
     * without a recorded limit, and the same helper the verdict beside it uses.
     */
    const int post_cv = (int)pre_double_cube->value * 2;
    const float x_take = cube_limit_efficiency(cube_efficiency, post_cv, cube_limit);

    float tp;
    if (score != NULL && score->match_length > 0) {
        CubeMatchScore taker_score = *score;
        taker_score.my_score = score->opp_score;
        taker_score.opp_score = score->my_score;
        /* Match play prices the cube through the MET and this function ignores
         * x entirely: it solves E[take] = E[pass] over MET outcome values with
         * no redouble leverage in it, so it is ALREADY the dead-cube threshold
         * and a cap has nothing to change here. x_take is passed for the one
         * reason the plain efficiency was: so the two branches read alike. */
        tp = cube_get_take_point_match(&taker_eval, x_take,
                                       &taker_score, pre_double_cube);
    } else {
        tp = cube_get_take_point(&taker_eval, x_take);
    }

    if (tp < 0.0f) tp = 0.0f;
    if (tp > 1.0f) tp = 1.0f;

    w.take_point = tp;
    w.cash_point = 1.0f - tp;
    w.valid = 1;
    return w;
}
