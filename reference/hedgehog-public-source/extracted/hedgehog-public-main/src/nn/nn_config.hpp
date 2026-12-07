#ifndef NN_CONFIG_HPP
#define NN_CONFIG_HPP

#include <cstdlib>
#include <cstring>
#include <cstdio>   // std::sscanf in get_hidden_sizes_from_env (self-contained)

// Network size presets for different use cases
// These define the hidden layer sizes (input and output are fixed)

namespace ogx {
namespace nn {

// ============================================================================
// Feature Encoding Selection (compile-time)
// ============================================================================
//
// NN_FEATURE_ENCODING controls how checker counts are encoded as features:
//   0 = N-hot (cumulative): N checkers activates features for levels 1..N
//   1 = 1-hot (exclusive):  N checkers activates only the level-N feature
//
// Set via compiler flag: -DNN_FEATURE_ENCODING=0 for N-hot encoding
// Default: 1-hot (1)
//
#ifndef NN_FEATURE_ENCODING
#define NN_FEATURE_ENCODING 1
#endif

constexpr int FEATURE_ENCODING = NN_FEATURE_ENCODING;
constexpr bool ENCODING_IS_NHOT = (FEATURE_ENCODING == 0);
constexpr bool ENCODING_IS_1HOT = (FEATURE_ENCODING == 1);

// Feature encoding configuration
// CHECKERS_PER_POINT: how many checker counts are distinguished per point
// With 8: 1,2,3,4,5,6,7,8+ checkers are all distinct features
constexpr int CHECKERS_PER_POINT = 8;

// ============================================================================
// Feature Layout Documentation
// ============================================================================
//
// All indices are relative to the perspective player.
//
// N-HOT ENCODING (NN_FEATURE_ENCODING=0):
// ---------------------------------------
// [0, 192)     = Opponent checkers on points 1-24 (24 points × 8 levels)
// [192, 384)   = Our checkers on points 1-24 (24 points × 8 levels)
// [384, 392)   = Our checkers on bar (8 levels)
// [392, 400)   = Opponent checkers on bar (8 levels)
// [400, 416)   = Our borne-off (16 levels: 0-15 checkers borne off)
// [416, 432)   = Opponent borne-off (16 levels: 0-15 checkers borne off)
// Total: 432 features
//
// For each point/bar location, if there are N checkers, features for levels
// 1 through N are ALL active. For borne-off, level-0 is explicit (critical
// for gammon detection), and if N checkers are borne off, levels 0 through N
// are ALL active. This provides:
// - Monotonic feature activation (adding a checker only adds features)
// - Efficient incremental updates (delta = difference in level counts)
// - Natural representation of "at least N checkers" patterns
// - Weights represent marginal values (w_k = value of k-th checker)
// - Explicit "0 borne off" signal for gammon detection
//
// 1-HOT ENCODING (NN_FEATURE_ENCODING=1):
// ---------------------------------------
// [0, 192)     = Opponent checkers on points 1-24 (24 points × 8 levels)
// [192, 384)   = Our checkers on points 1-24 (24 points × 8 levels)
// [384, 392)   = Our checkers on bar (8 levels)
// [392, 400)   = Opponent checkers on bar (8 levels)
// [400, 416)   = Our borne-off (16 levels: 0-15 checkers borne off)
// [416, 432)   = Opponent borne-off (16 levels: 0-15 checkers borne off)
// Total: 432 features
//
// For each point/bar, EXACTLY ONE feature is active (the level matching count).
// Empty locations have no active feature.
// For borne-off, level 0 is explicit (important for gammon detection).
// - Weights represent absolute values (w_k = value of exactly k checkers)
// - No inductive bias toward smooth/monotonic value functions
// - Incremental updates require 2 ops per location (remove old, add new)

// Borne-off levels: both encodings have explicit level-0 for gammon detection
// - N-hot: levels 0-15 (0 borne off = level-0 feature active)
// - 1-hot: levels 0-15 (0 borne off = level-0 feature active)
constexpr int BORNE_OFF_LEVELS = 16;

constexpr int PIP_FEATURES = 24 * 2 * CHECKERS_PER_POINT;  // 384
constexpr int BAR_FEATURES = 2 * CHECKERS_PER_POINT;        // 16
constexpr int BORNE_OFF_FEATURES = 2 * BORNE_OFF_LEVELS;    // 32

// Feature index bases for each category
constexpr int BORNE_OFF_BASE = PIP_FEATURES + BAR_FEATURES; // 400
constexpr int OUR_BORNE_OFF_BASE = BORNE_OFF_BASE;          // 400
constexpr int OPP_BORNE_OFF_BASE = BORNE_OFF_BASE + BORNE_OFF_LEVELS; // 416

// Total input size
constexpr int INPUT_SIZE = PIP_FEATURES + BAR_FEATURES + BORNE_OFF_FEATURES;
// 384 + 16 + 32 = 432

// The width of this build's output VECTOR: how many slots an EvalResult, a
// `float output[]` and a gradient row carry. It is NOT the width of any stored
// output LAYER - that is chain->output_size, read from the file, and the two
// differ on every model published before the cubeful slot existed.
constexpr int OUTPUT_SIZE = 6;    // win, gammon_win, bg_win, gammon_loss, bg_loss, cubeful

// How many of those slots are PROBABILITIES, which is where the nested product
// structure lives and where the legacy num_outputs ladder (1/3/5) applies.
// Three different questions are spelled with the number five in this tree and
// none is a synonym for another: this one, OUTPUT_SIZE above (what the build
// computes), and format::LEGACY_OUTPUT_SIZE (what published files and older
// readers have baked in). nn_io.cpp static-asserts this against that one.
constexpr int PROB_OUTPUT_SIZE = 5;

// Output indices (fixed regardless of num_outputs)
constexpr int OUT_WIN = 0;
constexpr int OUT_GWIN = 1;
constexpr int OUT_BGWIN = 2;
constexpr int OUT_GLOSS = 3;
constexpr int OUT_BGLOSS = 4;
constexpr int OUT_CUBEFUL = 5;    // signed per-unit cubeful equity, not a probability

// Valid num_outputs values: 1 (win only), 3 (win + gammon), 5 (full probabilities),
// 6 (probabilities + the cubeful equity slot).
// Returns true if the given output index is active for the given num_outputs
inline bool output_active(int num_outputs, int output_idx) {
    // A slot past the probability block is active only when the network's own
    // declared width REACHES it. The legacy ladder below cannot answer for such
    // a slot: its first line asks `num_outputs >= 5`, which is true of every
    // model ever shipped, so folding slot 5 into it would report a cubeful head
    // on all of them and let uninitialised stack flow out of the forward pass as
    // a plausible equity. This line is what keeps a 5-output file inert.
    if (output_idx >= PROB_OUTPUT_SIZE) return num_outputs > output_idx;
    if (num_outputs >= 5) return true;
    if (num_outputs >= 3) return output_idx != OUT_BGWIN && output_idx != OUT_BGLOSS;
    return output_idx == OUT_WIN;
}

// Is `num_outputs` a legal DECLARED width for a network whose stored output
// layer is `physical_width` wide? Two independent conditions, and the second is
// the one that bites.
//
// The ladder above is the first: 1, 3, 5 and 6 are the only values that mean
// anything, so 2, 4 and 7 are typos rather than configurations. The cubeful
// slot is spelled PROB_OUTPUT_SIZE + 1 and not OUTPUT_SIZE, because OUTPUT_SIZE
// is what the BUILD computes and a later match-play widen would move it,
// silently making 6 illegal and 7 legal, which is the reverse of the truth.
//
// The second condition is that a declared width may never EXCEED the stored
// one. Declaring more outputs does not widen the layer, so a net declaring 6
// over a five-wide layer names a slot with no column behind it, and BOTH
// directions are then quiet about it. The forward pass bounds its accumulation
// by nn_output_width(), so the logit stays 0 and the slot reads activation(0),
// which is 0.5 under the default sigmoid rather than anything a reader would
// question. nn_apply_batch_update bounds its output rows by the same physical
// width, so the slot's gradient is computed and discarded. The net therefore
// declares a cubeful head, reports a plausible constant out of it, and learns
// nothing, with no log line anywhere saying so.
inline bool num_outputs_fits_width(int num_outputs, int physical_width) {
    if (num_outputs != 1 && num_outputs != 3 &&
        num_outputs != PROB_OUTPUT_SIZE && num_outputs != PROB_OUTPUT_SIZE + 1) {
        return false;
    }
    return num_outputs <= physical_width;
}

// The third width fault, and the one the two conditions above cannot see. A
// net may declare six outputs over a six-wide layer and leave the linear mask
// clear, and then the cubeful slot is a SIGMOID: confined to (0, 1), where the
// quantity it holds is a signed per-unit equity running to about +-3. The head
// trains, the gradient arrives, every structural check passes and the number is
// wrong by construction. Nothing derived the mask from the declared width, so
// this is that derivation, asked wherever num_outputs_fits_width is.
//
// ONE-SIDED, for the reason the loader's own comment gives: bits at or above
// the declared width are never consulted, so a stray bit naming a slot that
// does not exist is inert and refusing it would reject a file over a field
// nothing reads. What may not happen is a declared slot 5 without its bit.
//
// Bits 0-4 are none of this predicate's business. Whether a PROBABILITY slot
// may be linear is a question about output_mode - a SCALAR_EQUITY net's slot 0
// is linear through the network default - and answering it here would tie two
// unrelated fields together.
inline bool linear_mask_fits_num_outputs(int num_outputs, unsigned char linear_mask) {
    if (num_outputs <= PROB_OUTPUT_SIZE) return true;
    return (linear_mask & (unsigned char)(1u << OUT_CUBEFUL)) != 0;
}

// ---------------------------------------------------------------------------
// Per-slot output activation
// ---------------------------------------------------------------------------
// `linear_mask` names the output slots that take a LINEAR activation whatever
// the network's default output activation says: bit k names slot k. A clear bit
// takes `default_act`, so a zero mask reproduces the historical behaviour at
// every call site, expression for expression.
//
// This is the sibling of output_active() above, and deliberately NOT folded
// into it. output_active asks whether a slot carries meaning, which is what
// gates gradients and targets; this asks what SHAPE the slot's value has. The
// two questions are orthogonal, and the ~30 callers of output_active only ever
// asked the first one.
//
// Both take the scalars they need rather than a NNEvalNetwork*: nn_eval.hpp
// includes this header and never the reverse, so this file cannot see the
// struct that carries the mask.
static_assert(OUTPUT_SIZE <= 8,
              "output_linear_mask is a single byte, one bit per output slot. "
              "Widening OUTPUT_SIZE past 8 needs a wider mask on NNEvalNetwork "
              "and a second carrier byte in the NETW chunk before slot 8 could "
              "be named at all.");

inline unsigned char output_act_for_slot(unsigned char default_act,
                                         unsigned char linear_mask, int k) {
    // 4 is NN_ACT_LINEAR, spelled as the literal because the NN_ACT_* macros
    // live in nn_eval.hpp (which includes this header). apply_output_act_scalar
    // in nn_constants.hpp spells its own cases the same way, for the same
    // reason.
    return (linear_mask & (unsigned char)(1u << k)) ? (unsigned char)4 : default_act;
}

// Maximum sizes for array allocation (largest preset)
constexpr int MAX_HIDDEN1_SIZE = 2048;
constexpr int MAX_HIDDEN2_SIZE = 512;

// Expert feature configuration
constexpr int MAX_EXPERT_FEATURES = 64;    // Max expert features (see nn_eval.hpp)
constexpr int EXPERT_FEATURES = 4;          // Current features: pip_count(2) + blot_count(2)
constexpr int EXPERT_HIDDEN_SIZE = 32;      // Expert hidden layer size

// Mixture-of-Experts (MoE) configuration
// Revised architecture: K experts REPLACE h2 layer (each head is like h2)
//   K=0: Single-layer network (h1 → output, no expert features, no h2)
//   K=1: Standard 2-layer with expert features (backward compatible)
//   K≥2: Full MoE with K heads, top_k selection
// Gate uses expert_hidden output (not hardcoded position features)
constexpr int MAX_MOE_EXPERTS = 8;          // Maximum number of expert heads
constexpr int MAX_MOE_EXPERT_HIDDEN = 32;   // Expert hidden layer size (for gate input)
constexpr int MAX_MOE_GATE_HIDDEN = 16;     // Maximum gate hidden layer size (0 = no hidden layer)

// Memory limits for MoE head weights (smaller than main network to control struct size)
// When MoE is enabled with K≥2, the network sizes are validated against these limits
constexpr int MAX_MOE_H1_SIZE = 512;        // Max h1 size for MoE (h1 → heads)
constexpr int MAX_MOE_H2_SIZE = 128;        // Max h2 size for MoE (each head's hidden dim)

// Hard-coded rule-based routing for MoE
constexpr int MAX_MOE_ROUTING_RULES = 8;     // Maximum number of routing rules
constexpr int MAX_MOE_RULE_CONDITIONS = 4;   // Maximum conditions per rule (AND-ed)

// Network configuration
struct NetworkConfig {
    int hidden1_size;
    int hidden2_size;
    const char* name;
};

// Preset configurations (v8 format supports up to 2048x512)
// Small: Single layer for fast training/testing (~16K params)
constexpr NetworkConfig CONFIG_SMALL = {80, 0, "small"};

// Medium: Balanced architecture for development (~95K params)
constexpr NetworkConfig CONFIG_MEDIUM = {256, 64, "medium"};

// Large: Production quality (~1.3M params)
constexpr NetworkConfig CONFIG_LARGE = {2048, 512, "large"};

// Default: Same as large for compatibility (~1.3M params)
constexpr NetworkConfig CONFIG_DEFAULT = {2048, 512, "default"};

// Get configuration from environment variable OG_NETWORK_SIZE
// Values: "small", "medium", "large", "default"
// Also supports custom format: "H1xH2" e.g., "256x32"
inline NetworkConfig get_network_config() {
    const char* env = std::getenv("OG_NETWORK_SIZE");
    if (!env || std::strlen(env) == 0) {
        return CONFIG_DEFAULT;
    }

    if (std::strcmp(env, "small") == 0) {
        return CONFIG_SMALL;
    } else if (std::strcmp(env, "medium") == 0) {
        return CONFIG_MEDIUM;
    } else if (std::strcmp(env, "large") == 0) {
        return CONFIG_LARGE;
    } else if (std::strcmp(env, "default") == 0) {
        return CONFIG_DEFAULT;
    }

    // Try parsing custom format "H1xH2"
    int h1 = 0, h2 = 0;
    if (std::sscanf(env, "%dx%d", &h1, &h2) == 2) {
        if (h1 > 0 && h1 <= MAX_HIDDEN1_SIZE && h2 >= 0 && h2 <= MAX_HIDDEN2_SIZE) {
            static NetworkConfig custom = {h1, h2, "custom"};
            return custom;
        }
    }

    // Try parsing single layer format "H1"
    if (std::sscanf(env, "%d", &h1) == 1) {
        if (h1 > 0 && h1 <= MAX_HIDDEN1_SIZE) {
            static NetworkConfig custom = {h1, 0, "custom"};
            return custom;
        }
    }

    return CONFIG_DEFAULT;
}

// Calculate parameter count for a configuration
// PROB_OUTPUT_SIZE and not OUTPUT_SIZE: this counts the parameters a network
// CREATED at one of the presets above actually has, and a created network's
// output layer is built at the stored width (see nn_init_config in nn_eval.cpp).
inline int calc_param_count(const NetworkConfig& cfg) {
    if (cfg.hidden2_size == 0) {
        // Single hidden layer
        return INPUT_SIZE * cfg.hidden1_size + cfg.hidden1_size +  // input->h1 + biases
               cfg.hidden1_size * PROB_OUTPUT_SIZE + PROB_OUTPUT_SIZE;        // h1->output + biases
    } else {
        // Two hidden layers
        return INPUT_SIZE * cfg.hidden1_size + cfg.hidden1_size +           // input->h1 + biases
               cfg.hidden1_size * cfg.hidden2_size + cfg.hidden2_size +     // h1->h2 + biases
               cfg.hidden2_size * PROB_OUTPUT_SIZE + PROB_OUTPUT_SIZE;       // h2->output + biases
    }
}

}  // namespace nn
}  // namespace ogx

#endif  // NN_CONFIG_HPP
