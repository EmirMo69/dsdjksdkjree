#ifndef NN_EVAL_HPP
#define NN_EVAL_HPP

#include "nn_features.hpp"
#include <stdint.h>
#include <stddef.h>
#include <cmath>

#ifdef __cplusplus
#include "nn_config.hpp"
extern "C" {
#endif

// Input/output sizes (derived from nn_config.hpp)
#define NN_INPUT_SIZE ogx::nn::INPUT_SIZE      // 430 (N-hot) or 432 (1-hot)
#define NN_OUTPUT_SIZE ogx::nn::OUTPUT_SIZE    // 6: the five probabilities + the cubeful slot
// How many of those slots are PROBABILITIES (5). This is the width of anything
// sized to what a FILE can carry rather than to what this build computes: the
// MXOE chunk has no width field, so the MoE head arrays below are this wide and
// not NN_OUTPUT_SIZE. See the three-widths note in nn_config.hpp.
#define NN_PROB_OUTPUT_SIZE ogx::nn::PROB_OUTPUT_SIZE

// Maximum sizes for array allocation (supports all presets and encodings).
// Must accommodate the widest encoding any model may store. The default board
// encoding is 8 levels/point (432 features); the widest defined encoding uses
// 15 levels/point (24*2*15 pip + 2*15 bar + 2*16 off = 782) so that
// points/bar stacked with >8 checkers are represented exactly (max is 15).
// Per-model FeatureEncoding (pip_levels/bar_levels) selects the actual width.
// The cap sits ABOVE the widest board encoding to leave room for the FEAT aux
// tail (nn_format.hpp): 782 + 4 cube + 14 reserved match = 800, and the spare
// 32 columns absorb a Crawford bit and a cube-value thermometer without a
// second raise. The cap is not in the file format, so raising it again costs
// no format break, but it does change sizeof(OptimizerState) and so refuses
// every optimizer sidecar, which is why the headroom is taken once.
// The network's own input matrix is no longer bounded by this: it is packed to
// input_size x hidden1_size on the heap (see NNEvalNetwork::input_weights).
// What still uses this bound is the per-thread training state in nn_train.hpp
// (input_gradients / input_m / input_v, 6.5 MB each), whose loops run to the
// net's runtime input_size. Trainer-side only; nothing the browser loads pays
// for it.
// The bound is also what makes a column TRAINABLE rather than merely loadable:
// nn_accumulate_gradients and its scaled twin drop a feature index at or above
// it (`if (idx >= NN_MAX_INPUT_SIZE) continue;`), with no gradient and no
// warning, so an aux column past the cap would silently train to zero.
#define NN_MAX_INPUT_SIZE 832
#define NN_MAX_HIDDEN1_SIZE 2048
// Raised 512 -> 1024 to allow shipping 1024x1024 production nets. The h1->h2
// weights live in the heap-allocated dense_chain (sized to the net's actual
// hidden2_size), so the only static cost of this bound is the per-thread
// training-state arrays in nn_train.hpp ([H2][H1] m/v/grad, heap-allocated);
// at 1024 each is ~8 MB, trivially within trainer RAM.
#define NN_MAX_HIDDEN2_SIZE 1024

// Max number of dense float inputs, for imported networks that use a dense
// input vector instead of the sparse NNUE encoding.
// Retained only as a parser sanity bound — the dense chain itself heap-allocates
// per-network and pays no memory cost for unused slots.
#define NN_MAX_DENSE_INPUTS 256

// Input modes
//   0 = sparse N/1-hot NNUE features (existing path, supports accumulator deltas)
//   1 = dense float input vector (no accumulator path; full forward each eval)
#define NN_INPUT_MODE_SPARSE      0
#define NN_INPUT_MODE_DENSE_FLOAT 1

// Activation codes — match ogx::nn::format::Activation enum
#define NN_ACT_CLIPPED_RELU      0
#define NN_ACT_RELU              1
#define NN_ACT_SIGMOID           2
#define NN_ACT_TANH              3
#define NN_ACT_LINEAR            4
#define NN_ACT_LEAKY_RELU        5
#define NN_ACT_PIECEWISE_LINEAR  6   // Use per-network LUT from DenseMlpChain::activation_lut

// Legacy defines for backward compatibility (map to max sizes)
#define NN_HIDDEN1_SIZE NN_MAX_HIDDEN1_SIZE
#define NN_HIDDEN2_SIZE NN_MAX_HIDDEN2_SIZE

// Version 6: Original 402 input features
// Version 7: Added expert features support
// Version 8: Increased MAX_HIDDEN2_SIZE from 128 to 512
// Version 9: Added Mixture-of-Experts (MoE) support
#define NN_MAGIC_NUMBER 0x4E4E4639  // "NNF9"
#define NN_VERSION 9

// Expert feature constants (must match nn_config.hpp)
// Enlarging this changes NNEvalNetwork's raw layout, so legacy direct-dump .bin
// files (v6–v9) no longer load; OGXF (chunk-based, stores expert_input_size and
// only that many weights) is unaffected and ≤16-expert models still load fine.
#define NN_MAX_EXPERT_FEATURES 64
#define NN_EXPERT_HIDDEN_SIZE 32

// Expert-feature routing mode (NNEvalNetwork::expert_mode). Authoritative flag
// for the new hidden1 expert pathway; serialized into NETW reserved[1] (Phase 4).
//   NONE: no expert features.
//   H2:   legacy expert_hidden -> hidden2 (all existing models). NOTE old
//         serialized models carry expert_mode==0 even when they use H2 experts;
//         the H2 forward path therefore keys off expert_hidden_size>0, not this
//         flag. This flag is authoritative ONLY for H1.
//   H1:   new direct expert -> hidden1 projection via expert_to_h1 (W_e2h1).
#define EXPERT_MODE_NONE 0
#define EXPERT_MODE_H2   1
#define EXPERT_MODE_H1   2

// Mixture-of-Experts constants (must match nn_config.hpp)
#define NN_MAX_MOE_EXPERTS 8
#define NN_MAX_MOE_EXPERT_HIDDEN 32
#define NN_MAX_MOE_H1_SIZE 512      // Max h1 for MoE heads (memory constraint)
#define NN_MAX_MOE_H2_SIZE 128      // Max h2 for MoE heads (each head's hidden dim)
#define NN_MAX_MOE_GATE_HIDDEN 16   // Max gate hidden layer size (0 = direct linear)

// Hard-coded rule-based routing constants
#define NN_MAX_MOE_ROUTING_RULES 8
#define NN_MAX_MOE_RULE_CONDITIONS 4

// Comparison operators for routing rules
enum MoeCompareOp : uint8_t {
    MOE_OP_LT = 0,   // <
    MOE_OP_GT = 1,   // >
    MOE_OP_LE = 2,   // <=
    MOE_OP_GE = 3,   // >=
    MOE_OP_EQ = 4,   // == (with epsilon)
};

struct MoeRoutingCondition {
    uint8_t feature_index;  // Index into router_values[] array
    uint8_t op;             // MoeCompareOp
    uint16_t feature_id;    // Feature ID (for serialization, resolved to index at load)
    float threshold;        // Normalized value to compare against
};

struct MoeRoutingRule {
    uint8_t expert;          // Target expert index (0 to K-1)
    uint8_t num_conditions;  // Number of conditions (AND-ed, max MAX_MOE_RULE_CONDITIONS)
    uint8_t _pad[2];
    MoeRoutingCondition conditions[NN_MAX_MOE_RULE_CONDITIONS];
};

// Evaluate a single routing rule against feature values
// Returns true if ALL conditions match (AND logic)
// Inline so it's available in all Highway SIMD target compilations
inline bool nn_evaluate_routing_rule(const MoeRoutingRule* rule, const float* features) {
    for (int c = 0; c < rule->num_conditions; c++) {
        const MoeRoutingCondition& cond = rule->conditions[c];
        if (cond.feature_index >= NN_MAX_EXPERT_FEATURES) return false;
        float val = features[cond.feature_index];
        bool match = false;
        switch (cond.op) {
            case MOE_OP_LT: match = val < cond.threshold; break;
            case MOE_OP_GT: match = val > cond.threshold; break;
            case MOE_OP_LE: match = val <= cond.threshold; break;
            case MOE_OP_GE: match = val >= cond.threshold; break;
            case MOE_OP_EQ: match = fabsf(val - cond.threshold) < 1e-6f; break;
        }
        if (!match) return false;
    }
    return true;
}

typedef float nn_weight_t;
typedef float nn_accum_t;

// Default member initialisers for the heap-owned pointers in NNEvalNetwork.
//
// `NNEvalNetwork nn;` on the stack leaves them holding whatever the stack
// happened to contain — frequently a pointer a PREVIOUS network at the same
// stack depth had already freed. The loaders release the old allocation before
// installing the new one (correct, and required: the browser reloads a model
// into a live network on every model switch), so that stale pointer reaches
// free() and the process dies. This was latent for dense_chain long before
// input_weights joined it; it survived only because the field's offset happened
// to land on stack bytes that were usually zero.
//
// Initialising them here makes a default-constructed network safe by
// construction, so no caller has to remember `= {}`. Guarded so the header
// still compiles as C, where the struct is only ever reached through calloc.
#ifdef __cplusplus
#define NN_OWNED_INIT(v) = v
#else
#define NN_OWNED_INIT(v)
#endif

// Forward declaration of the heap-allocated dense MLP chain (see dense_chain.hpp).
// NNEvalNetwork holds a nullable pointer; lifetime is managed via nn_destroy /
// nn_copy. Forward declaration keeps nn_eval.hpp's extern "C" surface valid for
// C consumers (they can hold an opaque pointer without seeing the C++ struct).
#ifdef __cplusplus
extern "C++" {
    struct DenseMlpChain;
}
#else
struct DenseMlpChain;
#endif

// FeatureEncoding is defined in nn_features.hpp (which we include)

struct NNEvalNetwork {
    // Runtime configuration (stored at start for easy access)
    int input_size;        // Actual input size (for validation on load)
    int hidden1_size;      // Actual hidden1 size (1 to MAX_HIDDEN1_SIZE)
    int hidden2_size;      // Actual hidden2 size (0 = single layer, else 1 to MAX_HIDDEN2_SIZE)

    // Feature encoding configuration (enables loading models with different encodings)
    FeatureEncoding feature_encoding;

    // Input → h1 (sparse-NNUE only — dense networks store this in dense_chain
    // and leave this null, paying nothing for it).
    //
    // Heap-owned, packed row-major [input_size × hidden1_size]. This was a fixed
    // `weights[NN_MAX_INPUT_SIZE][NN_MAX_HIDDEN1_SIZE]` array: 782 × 2048 floats
    // = 6.1 MB in every network whatever its real shape, which is 69% of the
    // struct and, multiplied by an ensemble's sub-network count, the single
    // largest block of memory the browser holds. A 432 × 256 net needs 0.42 MB
    // of that.
    //
    // The row stride is nn->hidden1_size, NOT NN_MAX_HIDDEN1_SIZE. Never index
    // this pointer directly — go through nn_input_row() / nn_input_row_mut(),
    // which apply the stride. A raw `input_weights[i * 2048 + j]` compiles fine
    // and reads the wrong weights.
    //
    // Row count is input_size, so rows are addressable only for
    // idx < input_size. Changing input_size or hidden1_size on a live network
    // invalidates the allocation: call nn_alloc_input_weights() after any such
    // change (nn_set_encoding already does).
    nn_weight_t* input_weights NN_OWNED_INIT(nullptr);
    int input_weights_capacity NN_OWNED_INIT(0);   // floats allocated; 0 when null
    nn_accum_t biases[NN_MAX_HIDDEN1_SIZE];

    // Hidden2 / output weights/biases used to live here as fixed-size arrays:
    //   nn_weight_t hidden2_weights[NN_MAX_HIDDEN2_SIZE][NN_MAX_HIDDEN1_SIZE];  (4 MB)
    //   nn_accum_t hidden2_biases[NN_MAX_HIDDEN2_SIZE];
    //   nn_weight_t output_weights[NN_MAX_HIDDEN2_SIZE][NN_OUTPUT_SIZE];
    //   nn_weight_t output_weights_h1[NN_MAX_HIDDEN1_SIZE][NN_OUTPUT_SIZE];
    //   nn_accum_t output_biases[NN_OUTPUT_SIZE];
    // Task 2b moved them into dense_chain (see dense_chain.hpp); access via
    // nn_h2_weights / nn_h2_biases / nn_output_weights / nn_output_biases
    // accessors at the bottom of this file. The struct shrank by ~4 MB.

    // Expert feature network (only used if expert_hidden_size > 0)
    // Set via OG_EXPERT_FEATURES=1 environment variable
    int expert_input_size;   // Number of expert features (0 = disabled)
    int expert_hidden_size;  // Expert hidden layer size (0 = disabled)

    // Expert feature IDs: which features are enabled (from nn_format.hpp expert_id namespace)
    // Only the first expert_input_size entries are valid
    // This allows models to specify exactly which expert features they use
    uint16_t expert_feature_ids[NN_MAX_EXPERT_FEATURES];

    // Router feature configuration (separate from expert features for gate routing)
    // If router_input_size == 0, falls back to using expert_feature_ids (backward compatible)
    int router_input_size;                   // Number of router features (0 = use expert features)
    uint16_t router_feature_ids[NN_MAX_EXPERT_FEATURES];  // Which features for routing

    // Expert input → expert hidden weights
    nn_weight_t expert_weights[NN_MAX_EXPERT_FEATURES][NN_EXPERT_HIDDEN_SIZE];
    nn_accum_t expert_biases[NN_EXPERT_HIDDEN_SIZE];

    // Hidden2 weights from expert hidden layer
    // Used alongside hidden2_weights to combine NNUE and expert paths
    nn_weight_t hidden2_weights_expert[NN_MAX_HIDDEN2_SIZE][NN_EXPERT_HIDDEN_SIZE];

    // ========================================================================
    // Mixture-of-Experts (MoE) configuration - REVISED ARCHITECTURE
    // ========================================================================
    // MoE replaces h2 with K "heads", where each head is equivalent to h2.
    // Gate uses expert_hidden for routing decisions.
    //
    // K=0: Single-layer network (h1 → output directly, no expert features)
    // K=1: Standard 2-layer with expert features (backward compatible, uses
    //      hidden2_weights, hidden2_weights_expert, output_weights)
    // K≥2: Full MoE with K heads, top_k selection:
    //      h1 + expert_hidden → head_k[h2_size] → output_k
    //      gate: expert_hidden → gate_logits → softmax → top_k → weights
    //      output = weighted sum of selected head outputs
    //
    // Set moe_num_experts=0 for single-layer, 1 for 2-layer, ≥2 for MoE

    int moe_num_experts;             // K: 0=single-layer, 1=2-layer, ≥2=MoE
    int moe_top_k;                   // Number of experts to activate during training (1 ≤ top_k ≤ K)
    int moe_inference_top_k;         // Number of experts for inference (0 = same as moe_top_k)
    float moe_load_balance_lambda;   // Load balancing loss coefficient (0=disabled)
    float moe_auxiliary_lambda;      // Auxiliary expert loss coefficient (0=disabled)
    float moe_selection_lambda;      // Selection loss coefficient: push gate toward best expert (0=disabled)
    bool moe_straight_through;       // Use Straight-Through Estimator for backward pass
    bool moe_stochastic_routing;     // Sample from softmax distribution instead of argmax (training only)
    float moe_gate_temperature;      // Softmax temperature for routing (1.0 = standard, >1 = soft, <1 = sharp)

    // Gating network: expert_features → [gate_hidden →] gate_logits[K]
    // Gate uses expert features directly (not expert_hidden) for routing
    // This allows truly freezing the routing during Phase 2 training
    // Only used when moe_num_experts ≥ 2
    int moe_gate_hidden_size;                // Gate hidden layer size (0 = direct linear)
    nn_weight_t moe_gate_h1_weights[NN_MAX_MOE_GATE_HIDDEN][NN_MAX_EXPERT_FEATURES];  // expert_features → gate_hidden
    nn_accum_t moe_gate_h1_biases[NN_MAX_MOE_GATE_HIDDEN];
    nn_weight_t moe_gate_out_weights[NN_MAX_MOE_EXPERTS][NN_MAX_MOE_GATE_HIDDEN];     // gate_hidden → logits (when gate_hidden > 0)
    nn_accum_t moe_gate_out_biases[NN_MAX_MOE_EXPERTS];
    // Legacy: direct linear gate (used when gate_hidden_size == 0)
    nn_weight_t moe_gate_weights[NN_MAX_MOE_EXPERTS][NN_MAX_EXPERT_FEATURES];
    nn_accum_t moe_gate_biases[NN_MAX_MOE_EXPERTS];

    // Expert heads: each head takes h1 + expert_hidden → head[h2_size] → output
    // Only used when moe_num_experts ≥ 2
    // Note: Uses smaller max sizes to control struct memory footprint
    nn_weight_t moe_h1_weights[NN_MAX_MOE_EXPERTS][NN_MAX_MOE_H2_SIZE][NN_MAX_MOE_H1_SIZE];
    nn_accum_t moe_head_biases[NN_MAX_MOE_EXPERTS][NN_MAX_MOE_H2_SIZE];
    nn_weight_t moe_expert_weights[NN_MAX_MOE_EXPERTS][NN_MAX_MOE_H2_SIZE][NN_MAX_MOE_EXPERT_HIDDEN];
    // NN_PROB_OUTPUT_SIZE and not NN_OUTPUT_SIZE: a MoE head can only carry the
    // slots the MXOE chunk stores, and that chunk has no width field of its own
    // (nn_io.cpp writes and reads exactly PROB_OUTPUT_SIZE heads). A sixth plane
    // here would be written by nothing, read by nothing and restored as zero, at
    // a cost of 4,128 bytes on every instance - which an ensemble multiplies by
    // its sub-network count, in a WASM heap that never shrinks.
    nn_weight_t moe_output_weights[NN_MAX_MOE_EXPERTS][NN_PROB_OUTPUT_SIZE][NN_MAX_MOE_H2_SIZE];
    nn_accum_t moe_output_biases[NN_MAX_MOE_EXPERTS][NN_PROB_OUTPUT_SIZE];

    // A block of four `_legacy_moe_expert_*` arrays used to sit here, described
    // as "only used during model loading for format conversion". Nothing ever
    // read or wrote them: the sole thing that filled them was the legacy .bin
    // loader's raw suffix memcpy, and no forward, backward or serialisation path
    // consulted them afterwards. They cost 1.005 MB per network, which an
    // ensemble multiplies by its sub-network count (~10 MB on a 10-net model,
    // for every browser tab). Removed; see the note on legacy .bin sizing below.

    // ========================================================================
    // Hard-coded rule-based routing for MoE
    // ========================================================================
    // When moe_router_mode == 1 (hardcoded), positions are assigned to experts
    // by evaluating rules against router features. Rules are evaluated in order,
    // first match wins. Unmatched positions go to moe_default_expert.
    // Gate gradients are skipped entirely — only expert heads train.
    uint8_t moe_router_mode;      // 0 = learned (default), 1 = hardcoded
    uint8_t moe_default_expert;   // Default expert for unmatched positions (hardcoded mode)
    uint8_t moe_num_rules;        // Number of routing rules
    uint8_t _router_pad;
    MoeRoutingRule moe_rules[NN_MAX_MOE_ROUTING_RULES];

    // ========================================================================
    // Output mode: controls probability output structure
    // ========================================================================
    // Named constants live in nn_constants.hpp:
    //   NN_OUTPUT_MODE_NESTED        = 0 (default): conditional probabilities;
    //       gwin = P(win) * raw[1], bgwin = gwin * raw[2], etc.
    //   NN_OUTPUT_MODE_INDEPENDENT   = 1: each output is a direct independent
    //       probability; inference clamps gwin<=win, bgwin<=gwin, etc.
    //   NN_OUTPUT_MODE_RAW           = 2: pass-through 5 sigmoids.
    //   NN_OUTPUT_MODE_SCALAR_EQUITY = 3: raw[0] is a single per-unit equity
    //       scalar (linear output), raw[1..4] = 0. Equity helpers short-circuit
    //       to outputs[0] instead of applying the nested-probability formula.
    //       Used by equity-mode networks.
    uint8_t output_mode;          // see NN_OUTPUT_MODE_* constants
    uint8_t num_outputs;          // 1, 3, or 5 active outputs (default: 5 for backward compat)
    float constraint_penalty_lambda;  // Training-only: quadratic penalty for constraint violations (not serialized)

    // ========================================================================
    // Dense float input path (imported networks with a dense input vector)
    // ========================================================================
    // When input_mode == NN_INPUT_MODE_DENSE_FLOAT, the sparse NNUE pipeline
    // is disabled (no feature_indices/feature_counts, no accumulator deltas).
    // Forward pass is a standard dense GEMV; weights live in dense_chain
    // (heap-allocated DenseMlpChain). hidden_activation /
    // output_activation_default are honoured in both the sparse and dense
    // paths.
    uint8_t input_mode;              // NN_INPUT_MODE_* (default 0 = sparse)
    uint8_t hidden_activation;       // NN_ACT_* (default CLIPPED_RELU = 0)
    uint8_t output_activation_default;  // NN_ACT_* (default SIGMOID = 2)

    // Per-slot override of the byte above: bit k set means output slot k takes
    // NN_ACT_LINEAR whatever the default says.
    //
    // Read it through ogx::nn::output_act_for_slot(default, mask, k). Do NOT
    // apply output_activation_default to one slot directly, which is exactly
    // what the `_default` in its name is there to make you notice: a site that
    // sigmoids a slot the mask calls linear returns a plausible number in
    // [0,1] and fails silently.
    //
    // Zero on every shipped model, and free: this byte and the three above it
    // sit in tail padding before the 8-byte-aligned dense_chain pointer, so
    // sizeof(NNEvalNetwork) does not move. nn_copy POD-copies the struct, so
    // the mask propagates with it.
    //
    // On disk it is NETW.reserved[2], and a non-zero mask raises the file's
    // min_reader_minor so an older reader REFUSES the file rather than loading
    // it and sigmoiding a linear slot.
    uint8_t output_linear_mask;      // bit k: output slot k is NN_ACT_LINEAR

    // Heap-owned dense MLP chain (input -> h1 [-> h2 -> ... -> output]).
    // - For sparse-NNUE networks: always nullptr.
    // - For dense networks: non-null, owned by this struct, freed by nn_destroy.
    // Layout, input size and (eventually) hidden/output sizes are stored inside
    // the chain rather than as separate struct fields. See dense_chain.hpp.
    struct DenseMlpChain* dense_chain NN_OWNED_INIT(nullptr);

    // ========================================================================
    // Hybrid hidden1 expert pathway (expert_mode == EXPERT_MODE_H1)
    // ========================================================================
    // Expert features project LINEARLY into the pre-activation hidden1 vector:
    //   h1_pre[j] += sum_e expert_val[e] * expert_to_h1[e][j]
    // recomputed per node (experts are nonlinear board functions and cannot be
    // incrementally accumulated). The board part of h1 stays a sparse-NNUE
    // accumulator. Zero matrix == no expert contribution (function-preserving
    // until trained). Only the first expert_input_size rows are meaningful.
    //
    // PLACEMENT: kept at the very END of the struct (after dense_chain) so that
    // no legacy .bin / WASM loader offsetof() into the earlier fields shifts.
    // The struct grows ~128 KB; old .bin files (now shorter) fail to load
    // gracefully (short-read), .ogxf is unaffected (additive EXH1 chunk, Phase 4).
    nn_weight_t expert_to_h1[NN_MAX_EXPERT_FEATURES][NN_MAX_HIDDEN1_SIZE];
    uint8_t expert_mode;   // EXPERT_MODE_* — authoritative for H1 (see notes above)
};

// C compatibility typedef (C doesn't support struct tag without typedef)
#ifndef __cplusplus
typedef struct NNEvalNetwork NNEvalNetwork;
#endif

// ============================================================================
// Input → h1 weight access
// ============================================================================
// The input matrix is heap-owned and packed at a stride of nn->hidden1_size.
// These are the ONLY supported way to reach a row. Both are valid from C and
// C++; the _mut form is the writable one (C has no overloading, hence two
// names rather than a const/non-const pair).
//
// Row idx is valid for 0 <= idx < nn->input_size. Callers loop to
// nn->input_size, never to NN_MAX_INPUT_SIZE — the tail rows the old fixed
// array provided no longer exist.
static inline const nn_weight_t* nn_input_row(const NNEvalNetwork* nn, int idx) {
    return nn->input_weights + (size_t)idx * (size_t)nn->hidden1_size;
}
static inline nn_weight_t* nn_input_row_mut(NNEvalNetwork* nn, int idx) {
    return nn->input_weights + (size_t)idx * (size_t)nn->hidden1_size;
}

// (Re)allocate input_weights for the network's CURRENT input_size ×
// hidden1_size and zero-fill it. Any previous contents are discarded — this is
// an allocation call, not a resize, and every caller either follows it by
// filling the matrix or genuinely wants zeros. Frees and nulls when the product
// is 0. Returns 0 on success, -1 on allocation failure (leaving the network
// with no input matrix). Idempotent: a second call at the same dimensions
// reuses the existing buffer and just re-zeroes it.
int nn_alloc_input_weights(NNEvalNetwork* nn);

// Re-shape the packed input matrix to new_input_size × new_h1, PRESERVING the
// overlapping top-left block (rows and columns that exist in both shapes) and
// zeroing anything new. Updates nn->input_size and nn->hidden1_size on success,
// so the struct and its stride never disagree — callers must not set those
// fields themselves. Returns 0 on success, -1 on bad dimensions or allocation
// failure (leaving the network untouched).
//
// This is what a widen/re-encode needs: with the matrix packed at a stride of
// hidden1_size, columns past the current width do not exist, so a tool cannot
// write the new neurons' incoming weights before growing the buffer.
int nn_resize_input_weights(NNEvalNetwork* nn, int new_input_size, int new_h1);

// True when this network's forward pass depends on board state/perspective
// beyond the sparse feature vector, so a plain nn_forward(fv) would be WRONG and
// the caller must use the state-aware path instead — either the accumulator path
// (nn_accumulator_refresh + nn_forward_with_accumulator) or
// nn_forward_with_expert(state, perspective).
//
// Covers all four classes that nn_forward cannot evaluate correctly:
//   - DENSE_FLOAT input nets: nn_forward zero-fills them.
//   - H2 expert hidden layer (expert_hidden_size > 0): experts feed hidden2.
//   - Mixture of Experts (moe_num_experts > 0).
//   - H1 expert→hidden1 projection (EXPERT_MODE_H1): leaves expert_hidden_size
//     == 0, so the old `expert_hidden_size > 0 || moe` gate silently dropped it.
//
// Centralizes the gate that was copy-pasted (and incomplete) across every
// 0-ply / TD-bootstrap leaf site; keeps those paths consistent with search.
static inline int nn_needs_state_forward(const NNEvalNetwork* nn) {
    return nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT
        || nn->expert_hidden_size > 0
        || nn->moe_num_experts > 0
        || nn->expert_mode == EXPERT_MODE_H1;
}

// NNUE-style accumulator for incremental updates
// Stores the hidden1 layer state before ReLU activation
//
// A quantized network accumulates the SAME layer in int32 at scale S0 rather
// than in float (docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md section 3.1), so the two
// share one element rather than adding a second array: int32_t and float are
// the same width, the struct does not grow, and every nn_accumulator_copy stays
// what it costs today. Which member is live is the NETWORK's property, not the
// accumulator's - read it with nn_is_quantized(nn) - and an accumulator is only
// ever paired with the network that filled it. The int32 form is EXACT (feature
// counts are always 1), so an incremental add/subtract equals a refresh there,
// which the float form cannot promise.
typedef struct {
    union {
        nn_accum_t values[NN_MAX_HIDDEN1_SIZE];   // float pre-ReLU (float networks)
        int32_t qvalues[NN_MAX_HIDDEN1_SIZE];     // int32 pre-ReLU x S0 (quantized)
    };
    int hidden1_size;                         // Actual size being used
    int computed;                             // Flag: 1 if valid, 0 if needs recomputation
} NNAccumulator;

// Accumulator management functions
void nn_accumulator_init(NNAccumulator* acc);
void nn_accumulator_refresh(const NNEvalNetwork* nn, const NNFeatureVector* fv, NNAccumulator* acc);
void nn_accumulator_copy(const NNAccumulator* src, NNAccumulator* dst);

// Incremental update: add features (when checkers are placed)
void nn_accumulator_add_features(const NNEvalNetwork* nn, NNAccumulator* acc,
                                  const uint16_t* indices, const uint8_t* counts, int num_features);

// Incremental update: remove features (when checkers are removed)
void nn_accumulator_sub_features(const NNEvalNetwork* nn, NNAccumulator* acc,
                                  const uint16_t* indices, const uint8_t* counts, int num_features);

// Materialise hidden layer 1's PRE-activation as floats from an accumulator.
// The one door for a reader that wants h1 out of an accumulator without running
// a forward pass: on a float network it copies, on a quantized one it converts
// the int32 accumulator by layer 0's scale. `out` needs acc->hidden1_size
// floats. Reading acc->values directly is correct only for a float network and
// reads int32 bit patterns as floats on a quantized one.
void nn_accumulator_h1_pre(const NNEvalNetwork* nn, const NNAccumulator* acc, float* out);

// One accumulator block of outputs for the SIMD target actually dispatched to.
// The output width below which the sparse-input GEMV has no ILP and loses; see
// docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md section 9.
size_t nn_sparse_min_out(void);

// Build the sparse-input transposed layout for every layer of `nn` that
// qualifies, and return how many got one. Call it on a network whose weights
// are FINAL: it is a cache over them, and dense_chain.hpp names the two doors
// that keep it honest (the OGXF loader builds, nn_apply_batch_update drops).
int nn_build_sparse_layout(NNEvalNetwork* nn);

// Forward pass using pre-computed accumulator (faster than nn_forward)
// state and perspective are used for expert feature computation when enabled
void nn_forward_with_accumulator(const NNEvalNetwork* nn, const NNAccumulator* acc,
                                  BoardState state, uint8_t perspective,
                                  float outputs[NN_OUTPUT_SIZE]);

// Fast forward pass returning only equity (for move comparison)
// state and perspective are used for expert feature computation when enabled
void nn_forward_equity(const NNEvalNetwork* nn, const NNAccumulator* acc,
                       BoardState state, uint8_t perspective, float* equity);

// Batch evaluation: evaluate multiple successor positions at once
// Returns equities for all positions. Much faster than individual calls.
// parent_acc: accumulator for the parent position
// parent_state: the parent board state
// successors: array of successor board states
// num_successors: number of successors
// equities: output array of equities (must be at least num_successors floats)
// perspective: the perspective to evaluate from
void nn_batch_eval_successors(const NNEvalNetwork* nn,
                               const NNAccumulator* parent_acc,
                               BoardState parent_state,
                               const BoardState* successors,
                               int num_successors,
                               float* equities,
                               uint8_t perspective);

// High-level incremental update: update accumulator from board state transition
// Returns: number of features that changed
int nn_accumulator_update(const NNEvalNetwork* nn, NNAccumulator* acc,
                          BoardState old_state, BoardState new_state, uint8_t perspective);

// Incremental update from two pre-decoded boards. Lets the search hot path share
// one child decode across both perspectives (the decode is perspective-agnostic;
// perspective only selects which borne-off count is "ours"). Returns features changed.
int nn_accumulator_update_decoded(const NNEvalNetwork* nn, NNAccumulator* acc,
                                  const BoardDecode* old_d, const BoardDecode* new_d,
                                  uint8_t perspective);

// Incremental update with a cached (already-decoded) parent and a raw child state
// (decoded once internally). For sites that hold the parent decode but not the child.
int nn_accumulator_update_cached(const NNEvalNetwork* nn, NNAccumulator* acc,
                                 const BoardDecode* old_d, BoardState new_state,
                                 uint8_t perspective);

// Move-driven incremental update: parent + bg_decode_delta-patched child decode
// plus the list of changed board points (1..24), so the feature delta visits
// only the touched points instead of scanning all 24. The touched list and child
// decode are perspective-agnostic, so the search computes them once (via
// bg_decode_delta) and calls this for both perspectives. Returns features changed.
int nn_accumulator_update_touched(const NNEvalNetwork* nn, NNAccumulator* acc,
                                  const BoardDecode* old_d, const BoardDecode* new_d,
                                  const uint8_t* touched, int n_touched,
                                  uint8_t perspective);

// Enable expert features on an existing network (requires hidden2_size > 0)
// feature_ids: array of feature IDs (NULL = use defaults)
// num_features: number of features (0 = use default count)
// Returns 0 on success, -1 if network has no hidden2 layer
int nn_enable_expert_features(NNEvalNetwork* nn, const uint16_t* feature_ids, int num_features);

// Enable the hybrid hidden1 expert pathway (EXPERT_MODE_H1). Works for
// single-layer (80x0) nets too — experts project directly into pre-activation
// hidden1 via W_e2h1 (zero-init, function-preserving). Drops expert_hidden.
// feature_ids: array of feature IDs (NULL = use defaults); num_features: count
// (0 = default count). Returns 0 on success.
int nn_enable_expert_features_h1(NNEvalNetwork* nn, const uint16_t* feature_ids, int num_features);

// Enable separate router features for MoE gate (requires expert_input_size > 0)
// If router features are set, the MoE gate uses these instead of expert_feature_ids.
// This allows independent tuning of routing vs expert computation features.
// feature_ids: array of feature IDs to use for routing
// num_features: number of router features
// Returns 0 on success, -1 if expert features not enabled
int nn_enable_router_features(NNEvalNetwork* nn, const uint16_t* feature_ids, int num_features);

// Enable Mixture-of-Experts on an existing network (requires hidden2_size > 0)
// num_experts: number of expert heads (1-4), 0 to disable
// expert_hidden_size: hidden layer size per expert (default 32)
// Returns 0 on success, -1 if network has no hidden2 layer
int nn_enable_moe(NNEvalNetwork* nn, int num_experts, int expert_hidden_size);

// Apply special gate initialization mode after nn_enable_moe
// Modes: "random" (default), "contact_split" (DEPRECATED - use nn_set_hardcoded_routing instead)
// contact_feature_idx: index of "contact" in expert_input_size (only needed for contact_split)
int nn_apply_gate_init_mode(NNEvalNetwork* nn, const char* mode, int contact_feature_idx);

// Set hard-coded routing rules on a MoE network
// When active, positions are routed to experts by evaluating rules against router features.
// Gate weights are ignored at runtime and gate gradients are skipped during training.
// Returns 0 on success, -1 on validation error
int nn_set_hardcoded_routing(NNEvalNetwork* nn, const MoeRoutingRule* rules,
                             int num_rules, int default_expert);

// Initialize with default configuration (512x64)
void nn_init(NNEvalNetwork* nn);
void nn_init_seed(NNEvalNetwork* nn, unsigned int seed);

// Initialize with specific configuration
void nn_init_config(NNEvalNetwork* nn, int hidden1_size, int hidden2_size);
void nn_init_config_seed(NNEvalNetwork* nn, int hidden1_size, int hidden2_size, unsigned int seed);
// N-layer generalization: init a fresh sparse-NNUE net with `num_hidden` hidden
// layers of widths hidden_sizes[0..num_hidden-1]. nn_init_config_seed delegates
// here with {h1} or {h1,h2}, so depth ∈ {1,2} is bit-identical (same RNG order).
void nn_init_config_deep(NNEvalNetwork* nn, const int* hidden_sizes, int num_hidden,
                         unsigned int seed);

// Release any heap state owned by `nn` (currently: the optional dense_chain).
// The struct itself is NOT freed — caller owns the storage. Idempotent on a
// freshly zero-initialised network (chain is null). MUST NOT be called on a
// struct with garbage in dense_chain (e.g. uninitialised stack, memset(0xAB)).
void nn_destroy(NNEvalNetwork* nn);

// Deep-copy src into dst. Equivalent to `*dst = *src` plus a deep-clone of the
// optional dense_chain. Replaces every `memcpy(dst, src, sizeof(NNEvalNetwork))`
// in the codebase: shallow copy would alias dst->dense_chain to src's, leading
// to double-free on destruction.
//
// Preconditions: dst->dense_chain must be valid (either null or previously
// allocated by us). dst's prior chain (if any) is released before the copy.
void nn_copy(NNEvalNetwork* dst, const NNEvalNetwork* src);

void nn_forward(const NNEvalNetwork* nn, const NNFeatureVector* fv, float outputs[NN_OUTPUT_SIZE]);

// Forward pass with expert features (for training - matches nn_backward's internal computation)
// This version computes expert features from state/perspective, which nn_forward doesn't do.
void nn_forward_with_expert(const NNEvalNetwork* nn, const NNFeatureVector* fv,
                            BoardState state, uint8_t perspective, float outputs[NN_OUTPUT_SIZE]);

// Deep-MLP forward tail for sparse-NNUE networks with N (>2) hidden
// layers. The caller supplies hidden layer 1's PRE-activation `h1_pre` (length
// nn->hidden1_size, already including any EXPERT_MODE_H1 projection). This walks
// the interior hidden→hidden transitions (chain->weights[1..N-1]) and the output
// layer (chain->weights[N]) from the heap chain and writes final probabilities
// into `outputs`. If `pre_store` is non-null (length ≥ N of float*), the
// pre-activation of hidden layer L (length hidden_sizes[L]) is copied into
// pre_store[L] for L=1..N-1 (slot 0 unused) — the backward pass uses these to
// differentiate. Expert/MoE are never used here (deep nets forbid them).
// Both the target forward and the backward recompute call this, so they agree.
// If `raw_out` is non-null, the pre-final-probs raw outputs (post output-
// activation, e.g. sigmoid logits) are copied there — the backward needs these
// for its output-layer loss gradient math.
void nn_forward_sparse_deep(const NNEvalNetwork* nn, const float* h1_pre,
                            float outputs[NN_OUTPUT_SIZE], float** pre_store,
                            float* raw_out = nullptr);

// Forward pass for a dense-input network from a pre-extracted dense vector.
// Caller supplies the dense_input (length = nn->dense_chain->input_size) and
// is responsible for the encoding (e.g. via nn_extract_dense_for_with_cube).
// Used by the scalar-equity cube-decision path to issue two forwards from the
// same board encoding with only the cube one-hot varying.
// Requires nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT; sparse networks should
// use nn_forward / nn_forward_with_accumulator instead.
void nn_forward_dense(const NNEvalNetwork* nn, const float* dense_input,
                      float outputs[NN_OUTPUT_SIZE]);

// Save network to file. Returns 0 on success, -1 on error.
int nn_save(const NNEvalNetwork* nn, const char* filename);
int nn_load(NNEvalNetwork* nn, const char* filename);

// Get MoE expert routing for a position
// Returns selected expert, gate probabilities, and expert feature values
// Handles both hardcoded routing and learned gate
void nn_get_moe_routing(const NNEvalNetwork* nn, BoardState state, uint8_t perspective,
                        int* selected_expert, float* gate_probs, float* expert_values_out);

// Get network configuration description
const char* nn_get_config_string(const NNEvalNetwork* nn);

// Feature encoding helpers
void nn_get_default_encoding(FeatureEncoding* enc);
int nn_encoding_feature_count(const FeatureEncoding* enc);
void nn_set_encoding(NNEvalNetwork* nn, const FeatureEncoding* enc);

#ifdef __cplusplus
}

// =============================================================================
// Inline chain accessors (C++ only) — provide flat float* pointers to the
// (formerly static) post-h1 weight/bias layers now owned by nn->dense_chain.
//
// Layout (matches the legacy 2D layout — same row-major order):
//   - nn_h2_weights(nn)  : float[hidden2_size * hidden1_size]  (h2-major)
//   - nn_h2_biases (nn)  : float[hidden2_size]
//   - nn_output_weights(nn) : float[in * nn_output_width(nn)]
//                             where in = (hidden2_size > 0 ? hidden2_size : hidden1_size)
//   - nn_output_biases (nn) : float[nn_output_width(nn)]
//
// The output layer's width is nn_output_width(nn), NOT NN_OUTPUT_SIZE. They are
// different numbers on every model published before the cubeful slot existed:
// the build computes a 6-slot output VECTOR, while the stored layer such a file
// describes is 5 columns wide. Striding this buffer by NN_OUTPUT_SIZE reads the
// wrong weights and runs off the end of the allocation, silently, with no
// assert anywhere - so every index into it goes through the accessor below.
//
// All accessors require nn->dense_chain != nullptr; callers that may operate
// on partially-initialised networks (e.g. legacy .bin loaders mid-transition)
// must check first.
// =============================================================================
#include "dense_chain.hpp"

inline nn_weight_t* nn_h2_weights(NNEvalNetwork* nn) {
    return nn->dense_chain->weights[1].data();
}
inline const nn_weight_t* nn_h2_weights(const NNEvalNetwork* nn) {
    return nn->dense_chain->weights[1].data();
}
inline nn_accum_t* nn_h2_biases(NNEvalNetwork* nn) {
    return nn->dense_chain->biases[1].data();
}
inline const nn_accum_t* nn_h2_biases(const NNEvalNetwork* nn) {
    return nn->dense_chain->biases[1].data();
}

// Number of hidden layers (1..NN_MAX_DENSE_HIDDEN_LAYERS). The chain is the
// single source of truth for depth; nn->hidden1_size/hidden2_size are derived
// aliases (hidden2_size == the width of the 2nd hidden layer, or 0 for depth 1).
inline int nn_num_hidden(const NNEvalNetwork* nn) {
    return (int)nn->dense_chain->num_hidden_layers;
}
// Width of hidden layer i (0-based: 0 = h1). Reads the chain.
inline int nn_hidden_size(const NNEvalNetwork* nn, int i) {
    return nn->dense_chain->hidden_sizes[i];
}
inline int nn_output_layer_index(const NNEvalNetwork* nn) {
    // Output weights live in chain->weights[num_hidden_layers]. For depth 1 → 1,
    // depth 2 → 2 (identical to the former (hidden2_size>0)?2:1), depth N → N.
    return (int)nn->dense_chain->num_hidden_layers;
}
inline nn_weight_t* nn_output_weights(NNEvalNetwork* nn) {
    return nn->dense_chain->weights[nn_output_layer_index(nn)].data();
}
inline const nn_weight_t* nn_output_weights(const NNEvalNetwork* nn) {
    return nn->dense_chain->weights[nn_output_layer_index(nn)].data();
}
inline nn_accum_t* nn_output_biases(NNEvalNetwork* nn) {
    return nn->dense_chain->biases[nn_output_layer_index(nn)].data();
}
inline const nn_accum_t* nn_output_biases(const NNEvalNetwork* nn) {
    return nn->dense_chain->biases[nn_output_layer_index(nn)].data();
}

// PHYSICAL width of the stored output layer: the stride of nn_output_weights()
// and the extent of nn_output_biases(). Read from the file's final LAYR entry,
// so it is 5 for every model published to date and 6 only for one a tool has
// widened. Clamped to NN_OUTPUT_SIZE because the logical vector cannot hold
// more than the build computes; the loader already refuses anything wider.
inline int nn_output_width(const NNEvalNetwork* nn) {
    const int w = (int)nn->dense_chain->output_size;
    return (w < NN_OUTPUT_SIZE) ? w : NN_OUTPUT_SIZE;
}

// Per-network piecewise-linear activation LUT. Lives in the dense_chain (shared
// by dense AND sparse-NNUE networks). Returns nullptr when the net has no chain
// or carries no LUT, in which case the activation helpers degrade
// NN_ACT_PIECEWISE_LINEAR to an expf sigmoid. The LUT is consulted ONLY when
// hidden_activation == NN_ACT_PIECEWISE_LINEAR; it is ignored for every other
// mode (including CLIPPED_RELU), so threading it through the sparse forward paths
// is a no-op for OGX-native nets (which have no LUT) and bit-exact for them.
// True when this network's weights are stored quantized (stage 3 of
// docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md). Such a network
// has NO float input matrix and NO float hidden weights: nn->input_weights is
// null and chain->weights[0..N-1] are empty, so every path that reads float
// weights must ask this first. It is
// an INFERENCE-ONLY artifact - training, widening, deepening or extracting a
// sub-net from one is an error, not a limitation to engineer around.
inline bool nn_is_quantized(const NNEvalNetwork* nn) {
    return nn->dense_chain != nullptr && nn->dense_chain->quantized != 0;
}

inline const PiecewiseLut* nn_activation_lut(const NNEvalNetwork* nn) {
    if (!nn->dense_chain) return nullptr;
    if (nn->dense_chain->activation_lut.x_starts.empty()) return nullptr;
    return &nn->dense_chain->activation_lut;
}
#endif

#endif
