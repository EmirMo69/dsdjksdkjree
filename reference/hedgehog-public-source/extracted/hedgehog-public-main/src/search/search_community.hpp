// search_community.hpp
//
// Minimal expectiminimax search.
//
// Plain depth-limited expectiminimax with no pruning, no reductions, no
// transposition table, and no threading. Intended for depths 0, 1, and 2.
//
// All public functions return an EvalResult in root_color's perspective
// (probabilities labelled from root's POV).

#ifndef SEARCH_COMMUNITY_HPP
#define SEARCH_COMMUNITY_HPP

#include "../backgammon.hpp"
#include "../eval/eval_nnue.h"
#include "../eval/eval_ensemble.h"
#include "../eval/equity.h"
#include "../explore/explore_delta.h"
#include "../explore/state_explorer.h"
#include "../cube/cube_search.h"
#include "../cube/cubeful_equity.h"

namespace ogx_community {

// Function pointer type for a leaf evaluator matching eval_nnue / eval_ensemble.
typedef EvalResult (*LeafFn)(BoardState, int, void*);

// Compute stm's equity from a result stored in root's POV.
//
// match_ctx is from root_color's POV (NULL for money game). When stm differs
// from root_color, both the EvalResult and the match context flip together
// so the equity is consistent with stm's preferences.
static inline float equity_for_stm(
    const EvalResult* root_pov, int root_color, int stm,
    const EquityMatchContext* match_ctx
) {
    if (stm == root_color) {
        return eval_equity_match(root_pov, match_ctx);
    }
    EvalResult flipped = eval_flip(root_pov);
    if (match_ctx == nullptr) {
        return eval_equity(&flipped);
    }
    EquityMatchContext flipped_ctx = equity_match_flip(match_ctx);
    return eval_equity_match(&flipped, &flipped_ctx);
}

// Cubeful variant of equity_for_stm.
//
// match_ctx is from root_color's POV (NULL = money game). When stm differs
// from root_color, both EvalResult and match_ctx flip together so that the
// cubeful piecewise-linear formula sees match-adjusted W/L from stm's POV.
static inline float cubeful_equity_for_stm(
    const EvalResult* root_pov, int root_color, int stm,
    const CubeState* cube, float cube_efficiency,
    const EquityMatchContext* match_ctx
) {
    CubeOwnership ownership = cube_ownership_for_player(cube, (uint8_t)stm);
    if (stm == root_color) {
        return cubeful_equity_match(root_pov, cube_efficiency, ownership, match_ctx);
    }
    EvalResult flipped = eval_flip(root_pov);
    if (match_ctx == nullptr) {
        return cubeful_equity_by_ownership(&flipped, cube_efficiency, ownership);
    }
    EquityMatchContext flipped_ctx = equity_match_flip(match_ctx);
    return cubeful_equity_match(&flipped, cube_efficiency, ownership, &flipped_ctx);
}

// Accumulate src * weight into acc.
static inline void acc_add_weighted(EvalResult* acc, const EvalResult* src, float weight) {
    acc->win         += src->win         * weight;
    acc->gammon_win  += src->gammon_win  * weight;
    acc->bg_win      += src->bg_win      * weight;
    acc->gammon_loss += src->gammon_loss * weight;
    acc->bg_loss     += src->bg_loss     * weight;
}

static inline void acc_scale(EvalResult* acc, float inv_total) {
    acc->win         *= inv_total;
    acc->gammon_win  *= inv_total;
    acc->bg_win      *= inv_total;
    acc->gammon_loss *= inv_total;
    acc->bg_loss     *= inv_total;
}

// Core recursive search.
// Returns EvalResult in root_color's POV.
//
// If cube != nullptr, the choice at interior nodes uses cubeful equity.
// If match_ctx != nullptr, cubeless interior choices use match-aware equity.
// Intended for depths 0, 1, and 2; higher depths work but cost grows fast.
static inline EvalResult search(
    LeafFn leaf, void* eval_ctx,
    BoardState state,
    int root_color,
    int stm,
    int depth,
    const CubeState* cube,
    float cube_efficiency,
    const EquityMatchContext* match_ctx
) {
    // Leaf: evaluate in stm's POV, flip to root if needed.
    if (depth <= 0) {
        EvalResult e = leaf(state, stm, eval_ctx);
        if (stm != root_color) {
            e = eval_flip(&e);
        }
        return e;
    }

    EvalResult agg = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    float total_weight = 0.0f;
    BoardState successors[MAX_SUCCESSOR_STATES];

    // 21 distinct dice pairs with standard weighting (doubles=1, non-doubles=2).
    for (int d1 = 1; d1 <= 6; d1++) {
        for (int d2 = d1; d2 <= 6; d2++) {
            float weight = (d1 == d2) ? 1.0f : 2.0f;
            int n = explore_delta(state, stm, (uint8_t)d1, (uint8_t)d2, successors);

            EvalResult roll_result;
            if (n <= 0) {
                // Forced pass: no legal moves for this roll.
                // Recurse into the same state with the other side to move.
                roll_result = search(
                    leaf, eval_ctx, state, root_color, 1 - stm, depth - 1,
                    cube, cube_efficiency, match_ctx);
            } else {
                // stm picks the successor that maximizes stm's equity.
                EvalResult best = { 0, 0, 0, 0, 0 };
                float best_key = -1e30f;
                bool have_best = false;
                for (int i = 0; i < n; i++) {
                    EvalResult child = search(
                        leaf, eval_ctx, successors[i], root_color, 1 - stm, depth - 1,
                        cube, cube_efficiency, match_ctx);
                    float key = cube
                        ? cubeful_equity_for_stm(&child, root_color, stm, cube, cube_efficiency, match_ctx)
                        : equity_for_stm(&child, root_color, stm, match_ctx);
                    if (!have_best || key > best_key) {
                        best_key = key;
                        best = child;
                        have_best = true;
                    }
                }
                roll_result = best;
            }

            acc_add_weighted(&agg, &roll_result, weight);
            total_weight += weight;
        }
    }

    if (total_weight > 0.0f) {
        acc_scale(&agg, 1.0f / total_weight);
    }
    return agg;
}

// =========================================================================
// Public API
// =========================================================================

// At depth <= 0 the public entry returns a static eval from root_color's
// perspective directly. Inside the recursive `search()`, depth==0 is still
// hit with stm = side about to roll at the leaf, where eval(stm) + flip is
// the correct convention. The asymmetric handling matters for ensembles
// whose routing depends on perspective: routing the leaf via stm (rather
// than root) when called directly at depth 0 selects a different
// sub-network and so produces a slightly different prediction.

static inline EvalResult community_search_nnue(
    NNUEContext* ctx, BoardState state,
    int root_color, int side_to_move, int depth,
    StateExplorerFn /*explorer*/,
    const EquityMatchContext* match_ctx = nullptr
) {
    if (depth <= 0) return eval_nnue(state, root_color, ctx);
    return search(&eval_nnue, ctx, state, root_color, side_to_move, depth,
                  nullptr, 0.0f, match_ctx);
}

static inline EvalResult community_search_ensemble(
    NNEnsembleContext* ctx, BoardState state,
    int root_color, int side_to_move, int depth,
    StateExplorerFn /*explorer*/,
    const EquityMatchContext* match_ctx = nullptr
) {
    if (depth <= 0) return eval_ensemble(state, root_color, ctx);
    return search(&eval_ensemble, ctx, state, root_color, side_to_move, depth,
                  nullptr, 0.0f, match_ctx);
}

static inline EvalResult community_search_nnue_cubeful(
    NNUEContext* ctx, BoardState state,
    int root_color, int side_to_move, int depth,
    StateExplorerFn /*explorer*/,
    const CubeState* cube, float cube_efficiency,
    const EquityMatchContext* match_ctx = nullptr
) {
    if (depth <= 0) return eval_nnue(state, root_color, ctx);
    return search(&eval_nnue, ctx, state, root_color, side_to_move, depth,
                  cube, cube_efficiency, match_ctx);
}

static inline EvalResult community_search_ensemble_cubeful(
    NNEnsembleContext* ctx, BoardState state,
    int root_color, int side_to_move, int depth,
    StateExplorerFn /*explorer*/,
    const CubeState* cube, float cube_efficiency,
    const EquityMatchContext* match_ctx = nullptr
) {
    if (depth <= 0) return eval_ensemble(state, root_color, ctx);
    return search(&eval_ensemble, ctx, state, root_color, side_to_move, depth,
                  cube, cube_efficiency, match_ctx);
}

} // namespace ogx_community

#endif // SEARCH_COMMUNITY_HPP
