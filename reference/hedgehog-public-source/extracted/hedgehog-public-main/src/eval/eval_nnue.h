// eval_nnue.h - NNUE-style evaluation with incremental accumulator updates
#ifndef EVAL_NNUE_H
#define EVAL_NNUE_H

#include "eval_fn.h"
#include "equity.h"
#include "eval_terminal.h"
#include "../nn/nn_eval.hpp"
#include "../nn/nn_features.hpp"
#include <stdlib.h>
#include <string.h>

// NNUE evaluation context with accumulator support
typedef struct {
    NNEvalNetwork* network;
    NNAccumulator accumulator;      // Current accumulator state
    BoardState current_state;          // Board state corresponding to accumulator
    uint8_t current_perspective;    // Perspective of current accumulator
    int accumulator_valid;          // 1 if accumulator is valid for current_state
    // Cube/match state for the FEAT aux tail, read by every full refresh this
    // context performs. Defaulted to centred, and inert on a network whose
    // encoding sets no aux block. It rides on the CONTEXT and not on a
    // parameter because the leaf entry points below are called through the
    // LeafEvalFn / EvalFn function pointers, which cannot carry an extra
    // argument; `void* ctx` is the one channel those signatures already have.
    // MUST stay last: unified_search.hpp reads the network as *(NNEvalNetwork**)ctx.
    NNAuxContext aux;
} NNUEContext;

// Create NNUE context
static inline NNUEContext* nnue_context_create(const char* model_path) {
    NNUEContext* ctx = (NNUEContext*)malloc(sizeof(NNUEContext));
    if (!ctx) return NULL;

    ctx->network = (NNEvalNetwork*)malloc(sizeof(NNEvalNetwork));
    if (!ctx->network) {
        free(ctx);
        return NULL;
    }

    if (nn_load(ctx->network, model_path) != 0) {
        free(ctx->network);
        free(ctx);
        return NULL;
    }

    nn_accumulator_init(&ctx->accumulator);
    ctx->accumulator_valid = 0;
    nn_aux_context_init(&ctx->aux);

    return ctx;
}

// Free NNUE context
static inline void nnue_context_free(NNUEContext* ctx) {
    if (ctx) {
        if (ctx->network) {
            // Release the heap-allocated dense_chain (if any) before freeing
            // the struct storage. A bare free(ctx->network) would leak the
            // chain on dense-input networks. (eval O2)
            nn_destroy(ctx->network);
            free(ctx->network);
        }
        free(ctx);
    }
}

// Initialize/refresh accumulator for a given state
static inline void nnue_set_root(NNUEContext* ctx, BoardState state, uint8_t perspective) {
    NNFeatureVector fv;
    nn_extract_features_for_aux(ctx->network, state, perspective, &ctx->aux, &fv);
    nn_accumulator_refresh(ctx->network, &fv, &ctx->accumulator);
    ctx->current_state = state;
    ctx->current_perspective = perspective;
    ctx->accumulator_valid = 1;
}

// Evaluate using accumulator (internal helper)
static inline EvalResult nnue_eval_with_accumulator(NNUEContext* ctx, const NNAccumulator* acc,
                                                     BoardState state, uint8_t perspective) {
    // A finished game has an exact value; skip the NN approximation so 1-ply
    // move selection across a winning bear-off ranks the winning move at its
    // true win/gammon/BG value. This is the chokepoint for nnue_eval_child /
    // nnue_eval_successors. (eval O1)
    EvalResult terminal;
    if (eval_terminal_position(state, perspective, &terminal))
        return terminal;

    float output[NN_OUTPUT_SIZE];
    nn_forward_with_accumulator(ctx->network, acc, state, perspective, output);
    /* The SIX-wide bridge: the narrow one force-zeroes `cubeful`, which stops
     * architecture C's own equity at this line. See eval_ensemble.h. */
    return eval_result_from_nn(output, ctx->network->output_mode, state, perspective);
}

// The explicit-cube form, and the real implementation. `aux` is read instead of
// the context's own, which is what lets a caller holding a cube per CALL - the
// cube tree prices one leaf under three ownerships - reach this without writing
// to a context the rest of its tool shares. The EvalFn-shaped wrapper below
// supplies the context's field, so no existing caller changed.
static inline EvalResult eval_nnue_aux(BoardState state, int color, NNUEContext* nnue_ctx,
                                       const NNAuxContext* aux) {
    // Exact value for a finished game (0-ply across a winning move). (eval O1)
    EvalResult terminal;
    if (eval_terminal_position(state, (uint8_t)color, &terminal))
        return terminal;

    NNFeatureVector fv;
    nn_extract_features_for_aux(nnue_ctx->network, state, (uint8_t)color, aux, &fv);

    float output[NN_OUTPUT_SIZE];
    if (nn_needs_state_forward(nnue_ctx->network)) {
        /* Use accumulator path for SIMD-accelerated expert/MoE forward pass */
        NNAccumulator acc;
        nn_accumulator_refresh(nnue_ctx->network, &fv, &acc);
        nn_forward_with_accumulator(nnue_ctx->network, &acc, state, (uint8_t)color, output);
    } else {
        nn_forward(nnue_ctx->network, &fv, output);
    }

    /* The SIX-wide bridge: the narrow one force-zeroes `cubeful`, which stops
     * architecture C's own equity at this line. See eval_ensemble.h. */
    return eval_result_from_nn(output, nnue_ctx->network->output_mode, state, (uint8_t)color);
}

// Standard evaluation (compatible with EvalFn signature)
// Uses full computation, ignoring accumulator
static inline EvalResult eval_nnue(BoardState state, int color, void* ctx) {
    NNUEContext* nnue_ctx = (NNUEContext*)ctx;
    return eval_nnue_aux(state, color, nnue_ctx, &nnue_ctx->aux);
}

// EvalAuxFn-shaped form of the same call, for a SearchConfig / MatchPlayerConfig
// that carries a live cube (CUBEFUL_EVALUATOR.md section 11.8, S5b).
static inline EvalResult eval_nnue_aux_fn(BoardState state, int color, void* ctx,
                                          const NNAuxContext* aux) {
    return eval_nnue_aux(state, color, (NNUEContext*)ctx, aux);
}

// Evaluate a child state incrementally from parent
// parent_acc: accumulator computed for parent state
// parent_state: the parent board state
// child_state: the child board state to evaluate
// perspective: evaluation perspective (color)
// Returns: evaluation result
static inline EvalResult nnue_eval_child(
    NNUEContext* ctx,
    const NNAccumulator* parent_acc,
    BoardState parent_state,
    BoardState child_state,
    uint8_t perspective
) {
    // Copy parent accumulator and update incrementally
    NNAccumulator child_acc;
    nn_accumulator_copy(parent_acc, &child_acc);
    nn_accumulator_update(ctx->network, &child_acc, parent_state, child_state, perspective);

    return nnue_eval_with_accumulator(ctx, &child_acc, child_state, perspective);
}

// Batch evaluate multiple children from a single parent
// This is the main optimization: compute parent accumulator once,
// then update incrementally for each child
typedef struct {
    EvalResult* results;    // Array of evaluation results
    float* equities;        // Array of equity values
    int count;              // Number of results
} NNUEBatchResult;

static inline NNUEBatchResult* nnue_batch_result_create(int capacity) {
    NNUEBatchResult* batch = (NNUEBatchResult*)malloc(sizeof(NNUEBatchResult));
    batch->results = (EvalResult*)malloc(capacity * sizeof(EvalResult));
    batch->equities = (float*)malloc(capacity * sizeof(float));
    batch->count = 0;
    return batch;
}

static inline void nnue_batch_result_free(NNUEBatchResult* batch) {
    if (batch) {
        free(batch->results);
        free(batch->equities);
        free(batch);
    }
}

// Evaluate multiple successor states from a parent state
// This is the key NNUE optimization function
static inline NNUEBatchResult* nnue_eval_successors(
    NNUEContext* ctx,
    BoardState parent_state,
    BoardState* successors,
    int num_successors,
    uint8_t perspective
) {
    NNUEBatchResult* batch = nnue_batch_result_create(num_successors);

    // Compute parent accumulator once
    NNAccumulator parent_acc;
    NNFeatureVector parent_fv;
    nn_extract_features_for_aux(ctx->network, parent_state, perspective, &ctx->aux, &parent_fv);
    nn_accumulator_refresh(ctx->network, &parent_fv, &parent_acc);

    // Evaluate each successor incrementally
    for (int i = 0; i < num_successors; i++) {
        batch->results[i] = nnue_eval_child(
            ctx, &parent_acc, parent_state, successors[i], perspective
        );
        batch->equities[i] = eval_equity(&batch->results[i]);
    }

    batch->count = num_successors;
    return batch;
}

// Find best move among successors using NNUE batch evaluation
// Returns index of best move, -1 if no successors
static inline int nnue_find_best_successor(
    NNUEContext* ctx,
    BoardState parent_state,
    BoardState* successors,
    int num_successors,
    uint8_t perspective,
    EvalResult* out_best_eval
) {
    if (num_successors == 0) return -1;

    NNUEBatchResult* batch = nnue_eval_successors(
        ctx, parent_state, successors, num_successors, perspective
    );

    int best_idx = 0;
    float best_equity = batch->equities[0];

    for (int i = 1; i < num_successors; i++) {
        if (batch->equities[i] > best_equity) {
            best_equity = batch->equities[i];
            best_idx = i;
        }
    }

    if (out_best_eval) {
        *out_best_eval = batch->results[best_idx];
    }

    nnue_batch_result_free(batch);
    return best_idx;
}

#endif
