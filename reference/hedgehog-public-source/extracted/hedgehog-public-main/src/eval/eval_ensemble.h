// eval_ensemble.h - Ensemble evaluation with leaf-level routing
//
// Routes each position to its specialist sub-network based on board features.
// Supports endgame table integration (shared across all sub-networks).

#ifndef EVAL_ENSEMBLE_H
#define EVAL_ENSEMBLE_H

#include "eval_fn.h"
#include "eval_nnue.h"
#include "eval_endgame.h"
#include "equity.h"
#include "../nn/nn_ensemble.hpp"
#include "../nn/nn_io.hpp"
#include "../nn/nn_format.hpp"
#include "../nn/dense_chain.hpp"
#include "../endgame/endgame_table.h"
#include "../endgame/gammon_table.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <vector>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    // IMPORTANT: network MUST be the first member.
    // The search extracts it via *(NNEvalNetwork**)ctx for accumulator
    // management. Set to the default sub-network from the ensemble.
    // The ensemble leaf evaluators ignore the search accumulators and do their
    // own full evaluation per position, but the search infrastructure still
    // needs a valid network pointer.
    NNEvalNetwork* network;
    NNEnsemble* ensemble;
    EndgameTable* endgame_table;   // shared across all networks (may be NULL)
    GammonTable* gammon_table;     // shared (may be NULL)
    // Overlay toggles. Default 1 (on). Set to 0 to bypass at eval time.
    // Both are no-ops while gammon_table is NULL, which is what the stub
    // endgame backend in src/endgame/endgame_stub.cpp always yields.
    int apply_bg_overlay;
    int apply_gammon_overlay;
    // Cube/match state for the FEAT aux tail, read by every full refresh this
    // context performs, on whichever sub-network a position routes to.
    // Defaulted to centred, and inert on a network whose encoding sets no aux
    // block. It rides on the CONTEXT and not on a parameter because the leaf
    // entry points are called through the LeafEvalFn / EvalFn function
    // pointers, which cannot carry an extra argument; `void* ctx` is the one
    // channel those signatures already have. Last, so `network` stays first.
    NNAuxContext aux;
} NNEnsembleContext;

// Create ensemble context from model path (auto-detects single vs ensemble)
static inline NNEnsembleContext* ensemble_context_create(
    const char* model_path,
    const char* endgame_cache_path
) {
    NNEnsembleContext* ctx = (NNEnsembleContext*)calloc(1, sizeof(NNEnsembleContext));
    if (!ctx) return NULL;

    ctx->ensemble = (NNEnsemble*)calloc(1, sizeof(NNEnsemble));
    if (!ctx->ensemble) { free(ctx); return NULL; }

    if (ogx::nn::nn_load_auto_ensemble(ctx->ensemble, model_path) != ogx::nn::IOResult::SUCCESS) {
        free(ctx->ensemble);
        free(ctx);
        return NULL;
    }

    // Set primary network for search infrastructure (accumulator management)
    ctx->network = ctx->ensemble->networks[ctx->ensemble->default_network];

    // Load endgame table and gammon table together: the database that backs
    // the gammon table only makes sense to page in when the caller actually
    // wants exact-table lookups. Both are NULL with the shipped stub backend,
    // and every consumer falls through to the network in that case.
    if (endgame_cache_path) {
        ctx->endgame_table = endgame_table_create(endgame_cache_path);
        if (ctx->endgame_table) {
            ctx->gammon_table = gammon_table_create(nullptr, nullptr);
        }
    }

    ctx->apply_bg_overlay = 1;
    ctx->apply_gammon_overlay = 1;
    nn_aux_context_init(&ctx->aux);

    return ctx;
}

static inline void ensemble_context_free(NNEnsembleContext* ctx) {
    if (ctx) {
        if (ctx->endgame_table) endgame_table_free(ctx->endgame_table);
        if (ctx->gammon_table) gammon_table_free(ctx->gammon_table);
        if (ctx->ensemble) {
            nn_ensemble_free(ctx->ensemble);
            free(ctx->ensemble);
        }
        free(ctx);
    }
}

// Turn one sub-network's raw outputs into the ensemble's answer for `state`:
// the gammon and BG overlays. Shared by the single-position and batched entry
// points so the two can never drift apart.
static inline EvalResult ensemble_finish_output(
    NNEnsembleContext* ectx,
    int net_idx,
    BoardState state,
    int color,
    float* output
) {
    const NNEvalNetwork* sub_nn = ectx->ensemble->networks[net_idx];

    /* The SIX-wide bridge, and it is what makes slot 5 reachable at all. The
     * narrow one force-zeroes `cubeful`, so architecture C's own equity stopped
     * at this line: the policy read zero, the trainer measured zero against its
     * targets, and the bootstrap then trained the head toward zero - a corpus of
     * confident zeros, which at the loss is indistinguishable from correct values
     * that happen to be near zero. `output` is NN_OUTPUT_SIZE wide at every
     * caller and a five-output net's forward writes its slot 5 as an explicit
     * 0.0f, so this is inert on everything published. */
    EvalResult nn_result = eval_result_from_nn(output, sub_nn->output_mode, state, (uint8_t)color);

    // Overlay exact gammon/BG from gammon table if applicable.
    if (ectx->apply_gammon_overlay) {
        eval_gammon_table_overlay(ectx->gammon_table, state, (uint8_t)color, &nn_result);
    }

    // BG-only overlay for positions where the NN underestimates backgammon risk.
    if (ectx->apply_bg_overlay) {
        eval_bg_only_overlay(ectx->gammon_table, state, (uint8_t)color, &nn_result);
    }

    return nn_result;
}

// The explicit-cube form, and the real implementation - the same pairing
// nn_ensemble_eval_aux has one level down, and for the same reason: a cube-tree
// leaf holds a cube per CALL, and the context it would otherwise publish onto is
// what the rest of the tool evaluates its own leaves through.
static inline EvalResult eval_ensemble_aux(BoardState state, int color,
                                           NNEnsembleContext* ectx,
                                           const NNAuxContext* aux) {
    // Check for terminal position (game over) before NN evaluation
    EvalResult terminal;
    if (eval_terminal_position(state, (uint8_t)color, &terminal))
        return terminal;

    // Route and evaluate
    float output[NN_OUTPUT_SIZE];
    int net_idx = -1;
    nn_ensemble_eval_aux(ectx->ensemble, state, (uint8_t)color, aux,
                         output, &net_idx);
    if (net_idx < 0 || net_idx >= ectx->ensemble->num_networks) net_idx = ectx->ensemble->default_network;

    return ensemble_finish_output(ectx, net_idx, state, color, output);
}

// Standard evaluation (EvalFn-compatible signature)
// Routes position to appropriate sub-network, NN-only (no endgame table).
// Endgame table is checked at the root level before search begins, not here,
// to avoid mixed evaluation when some successors are table-eligible and others aren't.
static inline EvalResult eval_ensemble(BoardState state, int color, void* ctx) {
    NNEnsembleContext* ectx = (NNEnsembleContext*)ctx;
    return eval_ensemble_aux(state, color, ectx, &ectx->aux);
}

// EvalAuxFn-shaped form of the same call, for a SearchConfig / MatchPlayerConfig
// that carries a live cube (CUBEFUL_EVALUATOR.md section 11.8, S5b).
static inline EvalResult eval_ensemble_aux_fn(BoardState state, int color, void* ctx,
                                              const NNAuxContext* aux) {
    return eval_ensemble_aux(state, color, (NNEnsembleContext*)ctx, aux);
}

// Batch-evaluate every successor of one parent, the ensemble analogue of
// nnue_eval_successors.
//
// The saving is the input accumulator. nn_ensemble_eval refreshes it from
// scratch for every position; here each sub-network that any successor routes
// to refreshes the PARENT once and then applies the per-successor delta, which
// touches a handful of feature rows instead of all of them. Successors routing
// to different sub-nets are grouped so each group pays one refresh.
//
// Values match eval_ensemble to float rounding: the incremental accumulator
// sums the same weights in a different order. Dense-input sub-nets have no
// accumulator to carry, so they fall back to the per-position path.
static inline void eval_ensemble_successors(
    NNEnsembleContext* ectx,
    BoardState parent_state,
    const BoardState* successors,
    int num_successors,
    int perspective,
    EvalResult* out
) {
    NNEnsemble* ens = ectx->ensemble;
    static thread_local std::vector<uint8_t> route;
    route.resize((size_t)num_successors);

    // Route once per successor, and note which sub-nets are in play.
    bool used[NN_MAX_ENSEMBLE_NETWORKS] = {false};
    for (int i = 0; i < num_successors; i++) {
        int r = nn_ensemble_route(ens, successors[i], (uint8_t)perspective);
        if (r < 0 || r >= ens->num_networks) r = ens->default_network;
        route[i] = (uint8_t)r;
        used[r] = true;
    }

    for (int net = 0; net < ens->num_networks; net++) {
        if (!used[net]) continue;
        NNEvalNetwork* nn = ens->networks[net];
        bool sparse = (nn->input_mode != NN_INPUT_MODE_DENSE_FLOAT);

        NNAccumulator parent_acc;
        if (sparse) {
            NNFeatureVector fv;
            nn_extract_features_for_aux(nn, parent_state, (uint8_t)perspective,
                                        &ectx->aux, &fv);
            nn_accumulator_refresh(nn, &fv, &parent_acc);
        }

        for (int i = 0; i < num_successors; i++) {
            if (route[i] != net) continue;
            if (eval_terminal_position(successors[i], (uint8_t)perspective, &out[i]))
                continue;

            NNAccumulator acc;
            if (sparse) {
                nn_accumulator_copy(&parent_acc, &acc);
                nn_accumulator_update(nn, &acc, parent_state, successors[i],
                                      (uint8_t)perspective);
            } else {
                NNFeatureVector fv;
                nn_extract_features_for_aux(nn, successors[i], (uint8_t)perspective,
                                            &ectx->aux, &fv);
                nn_accumulator_refresh(nn, &fv, &acc);
            }

            float output[NN_OUTPUT_SIZE];
            nn_forward_with_accumulator(nn, &acc, successors[i], (uint8_t)perspective, output);
            out[i] = ensemble_finish_output(ectx, net, successors[i], perspective, output);
        }
    }
}

#ifdef __cplusplus
}
#endif

#endif // EVAL_ENSEMBLE_H
