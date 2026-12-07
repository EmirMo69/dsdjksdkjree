#ifndef NN_FEATURES_HPP
#define NN_FEATURES_HPP

#include "../backgammon.hpp"
#include "../cube/cube_types.h"
#include "../cube/cubeful_equity.h"
#include "nn_config.hpp"
#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

// Feature encoding: CHECKERS_PER_POINT levels per point per side, plus bar features
// With 8 levels: (24 × 2 × 8) + (2 × 8) = 400 features
#define NN_FEATURES ogx::nn::INPUT_SIZE
#define NN_CHECKERS_PER_POINT ogx::nn::CHECKERS_PER_POINT

// Maximum features that can be added or removed in a single delta
// Theoretical max: all pip features + bar features + borne-off features
// In practice, a single move changes far fewer features (typically <20)
#define NN_MAX_DELTA_FEATURES 128

typedef struct {
    uint16_t feature_indices[NN_FEATURES];
    uint8_t feature_counts[NN_FEATURES];
    uint16_t num_active;
} NNFeatureVector;

void nn_extract_features(BoardState state, uint8_t perspective, NNFeatureVector* fv);
void nn_feature_print(const NNFeatureVector* fv);

// Compute feature differences between old and new board states
// Outputs: added_indices/counts = features present in new but not old
//          removed_indices/counts = features present in old but not new
// Returns: number of features that changed (added + removed)
int nn_compute_feature_delta(
    BoardState old_state,
    BoardState new_state,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
);

// Forward declaration of encoding struct (defined in nn_eval.hpp)
struct NNEvalNetwork;
typedef struct {
    uint8_t encoding_style;
    uint8_t pip_levels;
    uint8_t bar_levels;
    uint8_t borne_off_levels;
    uint8_t pip_zero_explicit;
    uint8_t bar_zero_explicit;
    uint8_t borne_off_zero_explicit;
    uint8_t aux_blocks;  // Aux feature block bitmask, mirrors FeatChunk.aux_blocks
} FeatureEncoding;

// borne_off_zero_explicit is a tri-state (field is uint8_t):
//   0 = implicit  : borne-off levels 1..N, no level-0 feature.
//   1 = cumulative: level-0 always active (legacy N-hot). "Exactly 0 off" is the
//                   ABSENCE of level-1, so the gammon signal is buried under the
//                   loud always-on level-0 and the loser's board features.
//   2 = exclusive : level-0 active IFF exactly 0 borne off, else levels 1..N.
//                   Gives "0 off" (the gammon condition) its own active feature
//                   while staying N-hot -> fixes the deep-bearoff gammon blind
//                   spot without breaking a mixed-encoding ensemble accumulator.
// Values 0 and 1 both allocate one extra (level-0) slot per player, so the block
// layout is identical for 1 and 2; only the activation pattern differs.
#define BORNE_OFF_ZERO_IMPLICIT   0
#define BORNE_OFF_ZERO_CUMULATIVE 1
#define BORNE_OFF_ZERO_EXCLUSIVE  2

// Cube and match state for the FEAT aux tail (AUX_BLOCK_CUBE / AUX_BLOCK_MATCH,
// docs/plans/CUBEFUL_EVALUATOR.md section 11.8). Deliberately small: the sparse
// extractor needs the cube to emit its block, and nothing else about the game.
//
// `ownership` is MOVER-RELATIVE, read from the same perspective the extractor is
// given. It is a CubeOwnership and NOT the absolute CubeOwner the dense path
// takes: a CubeOwner names white or black, a CubeOwnership names mine or theirs,
// and substituting one for the other is a silent wrong answer rather than a
// compile error. cube_ownership_for_player() (cubeful_equity.h) is the one door
// from a CubeState to this field.
//
// `our_away` / `their_away` are ACCEPTED AND IGNORED at this stage. The match
// block is RESERVED until M6, so it contributes width to the input vector and
// never an index. The fields exist so a call site plumbing cube state carries
// the score at the same time, and M6 populates the block without moving a
// single signature again.
typedef struct {
    CubeOwnership ownership;
    uint8_t is_cube_action;
    uint8_t our_away;
    uint8_t their_away;
} NNAuxContext;

// Zero IS the cube-blind default. EQUITY_CENTERED_CUBE is CubeOwnership's
// first enumerator and the other three fields default to 0, so any context
// struct carrying an NNAuxContext is correctly centred after calloc, memset or
// `= {}` without naming the field. That is what lets the leaf-evaluation
// contexts below grow one of these without every construction site changing.
// The assert keeps it a checked fact rather than a coincidence.
static_assert((int)EQUITY_CENTERED_CUBE == 0,
              "a zero-initialised NNAuxContext must mean a centred cube");

// The cube-blind default: centred cube, not a cube action, no match score.
static inline void nn_aux_context_init(NNAuxContext* aux) {
    aux->ownership = EQUITY_CENTERED_CUBE;
    aux->is_cube_action = 0;
    aux->our_away = 0;
    aux->their_away = 0;
}

// The cube for ONE full refresh, from an ownership resolved once at the root of
// a decision and held relative to `root_color`.
//
// Ownership is mover-relative and the extractor reads it from whichever
// perspective it is handed, so any site carrying a root-resolved ownership down
// to a leaf owes the mirror: a refresh from the other side under the root's own
// value prices a redouble the evaluated side does not hold. Both surfaces reach
// it here (the search's five refreshes through _unified_aux_for_perspective(),
// the browser's leaf through wasm_leaf_eval()), so the rule has one statement
// and one test.
//
// The other three fields stay at the cube-blind default: no caller of this form
// names a cube action, and the match block is reserved until M6.
static inline NNAuxContext nn_aux_for_perspective(CubeOwnership root_pov,
                                                  int root_color,
                                                  uint8_t perspective) {
    NNAuxContext aux;
    nn_aux_context_init(&aux);
    aux.ownership = ((int)perspective == root_color)
                        ? root_pov
                        : cube_ownership_flipped(root_pov);
    return aux;
}

// The cube for ONE full refresh taken from a named perspective, straight off
// the absolute CubeState a tool holds at its root.
//
// This is the sibling of nn_aux_for_perspective() for the other shape of caller.
// That one takes an ownership already resolved against a root colour and owes
// the mirror; this one takes the cube itself, which names its owner absolutely,
// so there is no mirror to get wrong: asking it from each side of the board
// returns the two ownerships of one cube by construction. A tool evaluating a
// successor from the opponent's seat wants THIS form, and the one place it can
// still go wrong is passing the mover's colour instead of the colour the
// evaluation is taken from.
static inline NNAuxContext nn_aux_for_cube(const CubeState* cube,
                                           uint8_t perspective) {
    NNAuxContext aux;
    nn_aux_context_init(&aux);
    if (cube != nullptr) aux.ownership = cube_ownership_for_player(cube, perspective);
    return aux;
}

// The inverse trip: a CubeState a SEARCH can resolve, from an aux already
// resolved for one perspective.
//
// An EvalFn-shaped adapter is handed an NNAuxContext and has to reach a search
// entrypoint that takes the cube absolutely, because the search resolves it
// against its own root colour. cube_owner_for_ownership() is the one door for
// that direction, so this is two lines rather than a second derivation of it,
// and the round trip back through cube_ownership_for_player() is the identity.
//
// The VALUE is 1 and says nothing: no consumer of this form reads it. The aux
// tail carries ownership and not magnitude (section 11.8 reserves that
// question), and a search's own cube value comes from its match context.
static inline CubeState nn_cube_for_aux(const NNAuxContext* aux,
                                        uint8_t perspective) {
    CubeState cube;
    cube.value = 1;
    cube.owner = cube_owner_for_ownership(aux->ownership, perspective);
    return cube;
}

// Does this encoding's aux tail carry the cube? The question is the difference
// between a network whose five probabilities are a function of the board alone
// and one whose are a function of (board, ownership), which is what decides
// whether a cube-tree leaf is one forward pass priced three ways or three
// forward passes (CubeTreeConfig::eval_set_ownership). Asked per model, never
// per leaf: an encoding is fixed for the life of a loaded network.
int nn_encoding_reads_cube(const FeatureEncoding* enc);

// First input index of the FEAT aux tail, so the tail's rows can be told apart
// from the board's in a matrix that stores them in one block. Exported from the
// extractor's own arithmetic rather than re-derived: C2 found five
// implementations of the feature count and one of them disagreeing with the
// other four, and a sixth answer to "where does the tail start" would put the
// trainer's partial freeze on a different boundary than the extractor writes
// at. Undefined for an encoding this extractor cannot emit; the caller that
// freezes on it is required to treat a base outside [0, input_size] as "no
// tail" (see nn_train.cpp's FREEZE_INPUT_BOARD).
int nn_aux_block_base(const FeatureEncoding* enc);

// The same question of a network, which is the form every caller asks it in.
// False for a NULL network and for every model published to date.
int nn_reads_cube(const struct NNEvalNetwork* nn);

// Runtime encoding-aware feature extraction
// Uses the encoding parameters to determine feature layout
//
// These two carry no cube state. When the encoding sets an aux block they
// default it to nn_aux_context_init(), exactly as the bare dense extractor
// defaults to CUBE_CENTERED; a caller holding real cube state must use the
// _aux sibling below. With aux_blocks == 0 the two forms are byte-identical.
void nn_extract_features_with_encoding(BoardState state, uint8_t perspective,
                                       const FeatureEncoding* enc, NNFeatureVector* fv);

// Network-aware feature extraction (reads encoding from network)
void nn_extract_features_for(const struct NNEvalNetwork* nn, BoardState state,
                             uint8_t perspective, NNFeatureVector* fv);

// Explicit-cube siblings of the two above, and the real implementations: the
// cube-blind forms are wrappers over these. `aux` is read only for the blocks
// the encoding actually sets, so passing one to a network with aux_blocks == 0
// costs nothing and changes nothing.
void nn_extract_features_with_encoding_aux(BoardState state, uint8_t perspective,
                                           const FeatureEncoding* enc,
                                           const NNAuxContext* aux,
                                           NNFeatureVector* fv);
void nn_extract_features_for_aux(const struct NNEvalNetwork* nn, BoardState state,
                                 uint8_t perspective, const NNAuxContext* aux,
                                 NNFeatureVector* fv);

// Dense float feature extraction. This build has no dense input layouts, so the
// extractors below write a zero vector; a model whose FEAT chunk declares
// EncodingType::DENSE_FLOAT is refused at load time instead of being evaluated
// on that zero vector. The entry points remain for ABI compatibility.
void nn_extract_dense_for(const struct NNEvalNetwork* nn, BoardState state,
                          uint8_t perspective, float* out);
void nn_extract_dense_for_with_cube(const struct NNEvalNetwork* nn, BoardState state,
                                    uint8_t perspective, CubeOwner cube_owner,
                                    float* out);

// Network-free layout-indexed dense extraction. `layout_code` is an
// ogx::nn::format::DenseFeatureLayout value; `input_size` gives the zero-fill
// length. This is the single dispatch the network-aware
// nn_extract_dense_for_with_cube delegates to.
void nn_extract_dense_layout(uint8_t layout_code, uint32_t input_size,
                             BoardState state, uint8_t perspective,
                             CubeOwner cube_owner, float* out);

// 1 if this build has an extractor for `layout_code`, 0 otherwise. Every dense
// layout falls back to a zero vector when unimplemented, which evaluates to a
// confident-looking but meaningless equity, so the loader consults this and
// refuses such a model instead of running it. Builds that link a reduced set of
// extractors answer accordingly.
int nn_dense_layout_supported(uint8_t layout_code);

// The delta family below is cube-blind, and stays that way on purpose.
//
// A delta is taken between two BOARDS within one cube state: the cube cannot
// change without the cube action that ends the search, and BoardState carries
// no cube at all, so no delta function could emit a cube feature even if it
// wanted to. The aux tail is therefore identical across every delta and is
// correctly absent from both the added and the removed list. Combined with TAIL
// placement (no existing feature base moves) and unit feature counts, the
// incremental accumulator stays exact under an aux-carrying encoding.
//
// What this rests on is that a delta is applied to an accumulator built by a
// FULL extraction, never used as a full vector itself. A caller that built a
// vector from a delta and fed it to nn_accumulator_refresh would silently drop
// the tail; no such caller exists, and adding one would be the bug.
//
// Runtime encoding-aware delta computation
int nn_compute_feature_delta_with_encoding(
    BoardState old_state,
    BoardState new_state,
    uint8_t perspective,
    const FeatureEncoding* enc,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
);

// Decoded-core delta computation: operates on two pre-decoded boards so the
// per-node hot path can share a single decode across both perspectives.
int nn_compute_feature_delta_decoded(
    const FeatureEncoding* enc,
    const BoardDecode* old_d,
    const BoardDecode* new_d,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
);

// Move-driven (touched-points) delta: identical output to `_decoded`, but the
// regular-pip scan visits only the board points listed in `touched` (ascending),
// as produced by bg_decode_delta. `old_d` is the parent decode, `new_d` the
// bg_decode_delta-patched child decode.
int nn_compute_feature_delta_touched(
    const FeatureEncoding* enc,
    const BoardDecode* old_d,
    const BoardDecode* new_d,
    const uint8_t* touched, int n_touched,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
);

// Cached-parent delta: caller supplies the already-decoded old (parent) board;
// only the new board is decoded internally.
int nn_compute_feature_delta_cached_with_encoding(
    const BoardDecode* old_d,
    BoardState new_state,
    uint8_t perspective,
    const FeatureEncoding* enc,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
);

// Network-aware delta computation (reads encoding from network)
int nn_compute_feature_delta_for(
    const struct NNEvalNetwork* nn,
    BoardState old_state,
    BoardState new_state,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
);

// Network-aware cached-parent delta (reads encoding from network)
int nn_compute_feature_delta_cached_for(
    const struct NNEvalNetwork* nn,
    const BoardDecode* old_d,
    BoardState new_state,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
);

#ifdef __cplusplus
}
#endif

#endif
