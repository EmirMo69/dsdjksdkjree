// eval_fn.h
#ifndef EVAL_FN_H
#define EVAL_FN_H

#include "eval_types.h"
#include "../backgammon.hpp"
#include "../nn/nn_features.hpp"   // NNAuxContext, for the explicit-cube form

// Function type for leaf node evaluation
// Returns probabilities from perspective of `color`
typedef EvalResult (*EvalFn)(BoardState state, int color, void* ctx);

// The explicit-cube sibling, and the channel a producer holding a LIVE cube
// reaches its network through (docs/plans/CUBEFUL_EVALUATOR.md section 11.8,
// stage S5b). `aux` is resolved per CALL and read from the perspective `color`
// names, so a caller holding one cube for a whole playout still owes the mirror
// at every evaluation taken from the other side; nn_aux_for_perspective() is
// that one door.
//
// It is a second pointer rather than a widened EvalFn because the cube must NOT
// travel on `ctx`: that context is the whole tool's - play_match shares one
// across its threads, and the checker search reads its aux field for its own
// leaves - so a cube written there is at once a data race and a cube left
// behind for the next reader. The same pairing that eval_nnue_aux and its two
// siblings already have one level down.
typedef EvalResult (*EvalAuxFn)(BoardState state, int color, void* ctx,
                                const NNAuxContext* aux);

// A bounded evaluation, for a caller that keeps only the best of its candidates
// (docs/documentation/STAR_PRUNING.md, "The root window"). Returns `color`'s
// evaluation, or sets *cut = 1 when the search proved `color`'s money cubeless
// equity is at least `beta` - a candidate the caller has already beaten - in
// which case the returned value is not the candidate's value. `aux` may be NULL
// for a centred cube. An evaluator that cannot bound leaves *cut 0 and answers
// exactly.
typedef EvalResult (*EvalBoundedFn)(BoardState state, int color, void* ctx,
                                    const NNAuxContext* aux, float beta, int* cut);

// Context structure (optional, for stateful evaluators like NN)
typedef struct {
    void* data;
    void (*cleanup)(void*);
} EvalContext;

#endif
