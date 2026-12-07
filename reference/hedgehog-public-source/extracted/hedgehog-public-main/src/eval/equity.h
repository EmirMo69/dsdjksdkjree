#ifndef EQUITY_H
#define EQUITY_H

#include <stddef.h>  /* for NULL */
#include "eval_types.h"
#include "frame_flip.h"
#include "equity_util.h"
#include "../cube/met.h"
#include "../cube/cubeful_equity.h"
#include "../cube/cube_decision.h"  /* cube_position_to_mwc, CubeMatchScore */

// EvalResult uses NESTED probabilities from the neural network:
//   win         = P(any win)           - includes gammon and backgammon
//   gammon_win  = P(gammon win)        - includes backgammon
//   bg_win      = P(backgammon win)
//   gammon_loss = P(gammon loss)       - includes backgammon
//   bg_loss     = P(backgammon loss)

// Total win probability (any win)
// Since win already includes gammon and bg wins, just return win
static inline float eval_total_win(const EvalResult* e) {
    return e->win;
}

// Compute expected value (equity) in points using correct formula for nested probs
// Point values: win=+1, gammon=+2, backgammon=+3 (losses are negative).
// For SCALAR_EQUITY-tagged results (equity-mode networks) the
// stored `win` field IS the per-unit equity scalar; return it unchanged.
static inline float eval_equity(const EvalResult* e) {
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return e->win;
    return equity_from_nested(e->win, e->gammon_win, e->bg_win,
                              e->gammon_loss, e->bg_loss);
}

// eval_flip below names every field it carries, in two designated initialisers.
// A field added to EvalResult and not named in BOTH branches is value-initialised
// to zero, so every flip discards it in silence, at roughly a hundred call sites,
// and the engine reports a number that is wrong rather than one that is absent.
// When this fires: update eval_flip's two initialisers to carry the new field,
// then update the size here. The mapping itself (that flipping twice returns what
// went in, over every float the struct has) is pinned by
// tests/test_mwc_currency.cpp, which derives its width from the struct rather than
// naming five fields. Both are needed: this assert fires at the instant of the
// widen and points at the function, the test checks that the fix is the right one.
static_assert(sizeof(EvalResult) == 28,
              "EvalResult changed size: teach eval_flip the new field, then update "
              "this assert.");

/*
 * A NOTE ON `cubeful`, and it is a decision rather than an omission.
 *
 * eval_equity(), match_emg_equity() and eval_equity_match() below do NOT read
 * e->cubeful, and must not start. That slot is the NETWORK's own estimate of a
 * cubeful equity; these functions are the CUBELESS checker currency, and the
 * cube's price is Janowski's, computed by the cube door from the probability
 * block. Feeding the network's estimate into them would either double-count the
 * cube or silently replace a priced number with an unpriced one, and nothing
 * downstream could tell which had happened.
 */

// Flip evaluation to opponent's perspective: the EvalResult wrapper over the
// shared rule in frame_flip.h.
// For nested probs: opponent's win = our loss, swap gammon/bg win<->loss.
// For SCALAR_EQUITY: per-unit equity flips sign; other fields stay zero.
static inline EvalResult eval_flip(const EvalResult* e) {
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) {
        /* NOT ogx_frame_flip(), and deliberately so. A SCALAR_EQUITY result
         * carries a per-unit equity in `win` and no outcome distribution at
         * all, so the flip is a pure negation of slot 0 and the four
         * probability slots are held at zero rather than exchanged. Routing
         * this branch through the shared rule would apply `1 - win` to a signed
         * equity and shuffle four zeroes, which is a different mapping wearing
         * the same name. Only `cubeful` behaves identically in both branches. */
        EvalResult flipped = {
            .win = -e->win,
            .gammon_win = 0.0f,
            .bg_win = 0.0f,
            .gammon_loss = 0.0f,
            .bg_loss = 0.0f,
            .cubeful = -e->cubeful,
            .output_mode = NN_OUTPUT_MODE_SCALAR_EQUITY
        };
        return flipped;
    }
    /* The shared rule, over the six slots: frame_flip.h names what each one
     * does and why two of them are not a swap. The in/out temporaries keep this
     * strictly conforming rather than viewing the struct as a float array, and
     * -O3 folds them away. The three search-golden tiers are the check that it
     * did. The designated initialiser below is still the ratchet the note above
     * describes: an unnamed field would be zeroed rather than carried. */
    const float in[OGX_FRAME_FLIP_SLOTS] = {
        e->win, e->gammon_win, e->bg_win, e->gammon_loss, e->bg_loss, e->cubeful
    };
    float out[OGX_FRAME_FLIP_SLOTS];
    ogx_frame_flip(in, out);
    EvalResult flipped = {
        .win = out[0],
        .gammon_win = out[1],
        .bg_win = out[2],
        .gammon_loss = out[3],
        .bg_loss = out[4],
        .cubeful = out[5],
        .output_mode = e->output_mode
    };
    return flipped;
}

/*
 * The NATIVE value of an eval: money equity in a money game, MWC (from the
 * evaluated side, cube centred at `cube_value`) at a match score. MWC is what a
 * match decision is worth; every EMG number below is mwc_to_equity() of it, and
 * a stored match analysis is quoted in it
 * (docs/plans/MATCH_MWC_STORED_CURRENCY.md).
 */
static inline float match_native_equity(const EvalResult* e,
                                        const CubeMatchScore* score,
                                        int cube_value) {
    /* SCALAR_EQUITY networks carry the per-unit equity in `win` and have no
     * outcome distribution to price against the MET. Same policy as
     * eval_equity_match(): hand the scalar back unchanged. */
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return e->win;
    if (score == NULL || score->match_length <= 0) return eval_equity(e);

    if (cube_value < 1) cube_value = 1;
    if (cube_value > 255) cube_value = 255;
    CubeState cube;
    cube.value = (uint8_t)cube_value;
    cube.owner = CUBE_CENTERED;
    return cube_position_to_mwc(e, score, &cube);
}

/*
 * The EMG anchor pair of a match score at `cube_value`, from the side `score`
 * is quoted for. The one place a CubeMatchScore becomes emg_anchors() input.
 */
static inline void match_emg_anchors(const CubeMatchScore* score, int cube_value,
                                     float* lo, float* hi) {
    if (cube_value < 1) cube_value = 1;
    if (cube_value > 255) cube_value = 255;
    int my_away, opp_away;
    met_calc_away(score->match_length, score->my_score, score->opp_score,
                  &my_away, &opp_away);
    emg_anchors(my_away, opp_away, cube_value, score->post_crawford, lo, hi);
}

/*
 * THE match-play checker currency: EMG (normalized MWC) for an eval at a match
 * score, anchored on the pre-decision cube stake. A single loss scores -1 and a
 * single win +1, so the scalar is directly comparable with money equity and
 * poolable with cube EMG, and the MET decides what a gammon is worth - nothing
 * at all at DMP, where this collapses to 2*win - 1.
 *
 * `score == NULL` (or a money score) returns money equity, which IS the EMG of
 * a money game. Every surface that ranks or reports checker play at a score
 * goes through here: analyze_match, select_move, the WASM move lists and
 * move_selector. It lives here because the alternative - a private copy per
 * surface - is what let select_move go without one at all and rank DMP moves
 * by their gammons.
 *
 * eval_equity_match() below is the price-based sibling of this function and
 * agrees with it to float precision (test_mwc_currency); use whichever of the
 * two currencies - CubeMatchScore or EquityMatchContext - the caller already
 * holds.
 */
static inline float match_emg_equity(const EvalResult* e,
                                     const CubeMatchScore* score,
                                     int cube_value) {
    /* SCALAR_EQUITY networks carry the per-unit equity in `win` and have no
     * outcome distribution to price against the MET. Same policy as
     * eval_equity_match(): hand the scalar back unchanged. */
    const float v = match_native_equity(e, score, cube_value);
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY ||
        score == NULL || score->match_length <= 0) return v;
    float lo, hi;
    match_emg_anchors(score, cube_value, &lo, &hi);
    return mwc_to_equity(v, lo, hi);
}

/*
 * Match context for equity calculation.
 * Contains score information needed to compute match-adjusted gammon values.
 */
typedef struct {
    int my_away;        /* Points I need to win */
    int opp_away;       /* Points opponent needs to win */
    int cube_value;     /* Current cube value (1 if centered) */
} EquityMatchContext;

/*
 * Create an equity match context from match score.
 *
 * @param match_length Total points needed to win match
 * @param my_score My current score
 * @param opp_score Opponent's current score
 * @param cube_value Current cube value
 * @return EquityMatchContext for use with eval_equity_match
 */
static inline EquityMatchContext equity_match_context(
    int match_length,
    int my_score,
    int opp_score,
    int cube_value
) {
    EquityMatchContext ctx;
    ctx.my_away = match_length - my_score;
    ctx.opp_away = match_length - opp_score;
    ctx.cube_value = cube_value;
    if (ctx.my_away < 1) ctx.my_away = 1;
    if (ctx.opp_away < 1) ctx.opp_away = 1;
    return ctx;
}

/*
 * Flip the perspective of a match equity context.
 *
 * EquityMatchContext is always written from the perspective of the side
 * whose equity is being computed. When the search recurses into the
 * opponent's POV, my_away and opp_away must swap. cube_value is invariant.
 */
static inline EquityMatchContext equity_match_flip(const EquityMatchContext* ctx) {
    EquityMatchContext flipped;
    flipped.my_away = ctx->opp_away;
    flipped.opp_away = ctx->my_away;
    flipped.cube_value = ctx->cube_value;
    return flipped;
}

/*
 * Compute match-adjusted equity using MET gammon/backgammon values.
 *
 * In money game, gammon=+1 extra, backgammon=+1 extra over gammon.
 * In match play, these values are adjusted based on match score.
 *
 * @param e Evaluation result (nested probabilities)
 * @param ctx Match context (NULL for money game)
 * @return Match-adjusted equity, or money game equity if ctx is NULL
 */
static inline float eval_equity_match(const EvalResult* e, const EquityMatchContext* ctx) {
    /* SCALAR_EQUITY networks carry the per-unit equity in `win`; the match
     * context does not modify it (equity-mode networks have no
     * gammon decomposition to MET-adjust). */
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return e->win;

    if (ctx == NULL) {
        /* Money game - use standard equity */
        return eval_equity(e);
    }

    /* Get match-adjusted gammon and backgammon values */
    float gv_win = met_gammon_value(ctx->my_away, ctx->opp_away, ctx->cube_value, 1);
    float bv_win = met_backgammon_value(ctx->my_away, ctx->opp_away, ctx->cube_value, 1);
    float gv_loss = met_gammon_value(ctx->my_away, ctx->opp_away, ctx->cube_value, 0);
    float bv_loss = met_backgammon_value(ctx->my_away, ctx->opp_away, ctx->cube_value, 0);

    return equity_from_nested_match(
        e->win, e->gammon_win, e->bg_win,
        e->gammon_loss, e->bg_loss,
        gv_win, bv_win, gv_loss, bv_loss
    );
}

/*
 * Match-aware cubeful equity convenience: combines Janowski's piecewise-linear
 * cubeful formula with MET-adjusted gammon/backgammon values.
 *
 * If match_ctx is NULL, falls back to plain cubeful_equity_by_ownership() —
 * money game, money gammon weights.
 */
static inline float cubeful_equity_match(
    const EvalResult* e,
    float cube_efficiency,
    CubeOwnership ownership,
    const EquityMatchContext* match_ctx
) {
    /* SCALAR_EQUITY-tagged results don't carry the win/gammon decomposition
     * that Janowski's piecewise-linear cubeful formula consumes. Equity-mode
     * networks need their own cube path; here we defensively short-circuit to the raw
     * scalar so any accidental Janowski call returns a sensible (cubeless)
     * equity rather than garbage. */
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return e->win;

    if (match_ctx == NULL) {
        return cubeful_equity_by_ownership(e, cube_efficiency, ownership);
    }

    /* A cube with no leverage at this score and value is worth the cubeless
     * match equity, with no Janowski blend and no live take/cash points - a
     * 1-point match, 2-away/2-away, or a cube that already decides the match
     * for both. match_cubeful_mwc() applies exactly this test on the MWC side;
     * without it here the linear sibling priced a dead cube as live and paid
     * DMP a cube premium (+0.291 against the correct +0.200 on a 60% winner). */
    CubeMatchScore dead_test = cube_score_from_aways(match_ctx->my_away,
                                                     match_ctx->opp_away);
    if (cube_should_skip_for_score(&dead_test, match_ctx->cube_value)) {
        return eval_equity_match(e, match_ctx);
    }

    float gv_win = met_gammon_value(match_ctx->my_away, match_ctx->opp_away,
                                    match_ctx->cube_value, 1);
    float bv_win = met_backgammon_value(match_ctx->my_away, match_ctx->opp_away,
                                        match_ctx->cube_value, 1);
    float gv_loss = met_gammon_value(match_ctx->my_away, match_ctx->opp_away,
                                     match_ctx->cube_value, 0);
    float bv_loss = met_backgammon_value(match_ctx->my_away, match_ctx->opp_away,
                                         match_ctx->cube_value, 0);
    return cubeful_equity_by_ownership_match(
        e, cube_efficiency, ownership,
        gv_win, bv_win, gv_loss, bv_loss
    );
}


/*
 * THE match-play checker currency, priced cubefully.
 *
 * match_emg_equity() above is the cubeless sibling and this is its cubeful
 * twin: same scale, same anchors, so the two are directly subtractable and a
 * loss expressed in either is expressed in EMG at the same score.
 *
 * The currency is MET-exact MWC, not the linear Janowski-on-EMG overlay that
 * cubeful_equity_match() computes. Those are different numbers wherever the MET
 * is curved (mean |delta| 0.110 EMG, max 0.983 over match lengths 2-11), and
 * only this one agrees with the cube panel beside it, whose own MWC comes from
 * the same match_cubeful_mwc(). See docs/plans/archive/2026-08-09-cube/CUBEFUL_CHECKER_ANALYSIS.md
 * section 3.
 *
 * Money play needs no such care: money EMG is money equity, and
 * cubeful_equity_by_ownership() is already the money cubeful equity.
 *
 * `ownership` is from the perspective the EvalResult was computed in. The
 * result is NOT bounded by +/-1: a live recube is worth more than the cube on
 * the table, so anything that formats or clamps this must accept roughly
 * [-3, +3] (plan section 4b).
 *
 * This is the scalar, not the door. A position inside the exact short-bearoff
 * window has a better answer than Janowski's estimate of it, and picking
 * between the two is checker_cubeful.hpp's job, not this function's.
 */
static inline float match_cubeful_emg_jacoby(const EvalResult* e,
                                            float cube_efficiency,
                                            const CubeMatchScore* score,
                                            int cube_value,
                                            CubeOwnership ownership,
                                            int jacoby) {
    /* Same policy as match_emg_equity(): a SCALAR_EQUITY network carries the
     * per-unit equity in `win` and has no outcome distribution to price. */
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return e->win;
    if (score == NULL || score->match_length <= 0) {
        return cubeful_equity_by_ownership_jacoby(e, cube_efficiency, ownership,
                                                  jacoby);
    }
    /* Jacoby is a MONEY rule and stops here. Falling through with the bit set
     * would price a match ply under a rule the match is not played by, which is
     * the same reason every surface zeroes it against match_length before
     * handing it to cube_decider_set_jacoby(). A caller that got that wrong is
     * corrected rather than obeyed: there is no match arithmetic to apply it
     * to. */
    (void)jacoby;

    if (cube_value < 1) cube_value = 1;
    if (cube_value > 255) cube_value = 255;
    /* The anchors match_emg_equity() uses, deliberately: a cubeful number on a
     * different normalization would not be comparable with the cubeless one it
     * sits beside. */
    float lo, hi;
    match_emg_anchors(score, cube_value, &lo, &hi);
    return mwc_to_equity(
        match_cubeful_mwc(e, cube_efficiency, score, cube_value, ownership),
        lo, hi);
}

/*
 * The cubeful twin of match_native_equity(): money cubeful equity in a money
 * game, cubeful MWC at a match score. Ranks exactly as
 * match_cubeful_emg_jacoby() does, the two being one affine map apart.
 */
static inline float match_cubeful_native(const EvalResult* e,
                                         float cube_efficiency,
                                         const CubeMatchScore* score,
                                         int cube_value,
                                         CubeOwnership ownership,
                                         int jacoby) {
    if (e->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY ||
        score == NULL || score->match_length <= 0) {
        return match_cubeful_emg_jacoby(e, cube_efficiency, score, cube_value,
                                        ownership, jacoby);
    }
    if (cube_value < 1) cube_value = 1;
    if (cube_value > 255) cube_value = 255;
    return match_cubeful_mwc(e, cube_efficiency, score, cube_value, ownership);
}

/*
 * The Jacoby-free spelling, defined THROUGH the one above rather than beside
 * it, exactly as cubeful_equity_by_ownership() is defined through
 * cubeful_equity_by_ownership_jacoby(). Every existing caller keeps the number
 * it had: jacoby = 0 is OGX's historical money rule set, bit for bit.
 */
static inline float match_cubeful_emg(const EvalResult* e,
                                      float cube_efficiency,
                                      const CubeMatchScore* score,
                                      int cube_value,
                                      CubeOwnership ownership) {
    return match_cubeful_emg_jacoby(e, cube_efficiency, score, cube_value,
                                    ownership, 0);
}

#endif
