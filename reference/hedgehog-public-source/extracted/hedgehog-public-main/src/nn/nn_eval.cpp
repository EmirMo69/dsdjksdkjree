#undef HWY_TARGET_INCLUDE
#define HWY_TARGET_INCLUDE "nn/nn_eval.cpp"
#include "hwy/foreach_target.h"

#include "nn_eval.hpp"
#include "dense_chain.hpp"
#include "nn_io.hpp"
#include "nn_expert.hpp"
#include "nn_expert_registry.hpp"
#include "nn_constants.hpp"
#include "nn_quant.hpp"
#include "../eval/equity_util.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <ctime>
#include "hwy/highway.h"

using namespace ogx::nn;

// Sanity check: after the dense_chain refactor, NNEvalNetwork must be MUCH
// smaller than the pre-refactor layout — dense_weights[256][2048] (2 MB) is
// gone, replaced by an 8-byte heap pointer.
// Hard-coding the exact expected size would couple this to every MoE-array
// dimension; instead we assert an upper bound that catches accidental
// re-introduction of the old static blocks. Task 1 removed the 2 MB
// dense_weights block (~14 MB → ~12 MB); Task 2b removed the post-h1
// arrays (hidden2_weights ~4 MB, output_weights_h1 ~40 KB, etc.) bringing
// the struct down to ~8 MB or under.
// Tier 0 of the memory work then dropped the four dead _legacy_moe_* arrays
// (~10 MB -> ~8.9 MB). The bound tracks the current size with a little slack
// rather than sitting a full megabyte above it: at 9.912 MB the old 10 MB
// bound had 90 KB of headroom and was about to start failing builds for
// unrelated reasons, and a bound far above the real size catches nothing.
// Tier 2 then moved the input matrix (weights[782][2048], 6.1 MB) to a packed
// heap allocation sized to input_size x hidden1_size, taking ~8.9 MB -> ~2.8 MB.
static_assert(sizeof(NNEvalNetwork) < 3 * 1024 * 1024,
              "NNEvalNetwork grew past its budget. The struct is allocated once "
              "per ensemble sub-network (10+ on shipped models) and the whole "
              "thing is resident in the browser, so a new fixed-size array here "
              "costs every tab that array times the sub-network count. Put new "
              "per-network parameters in the heap-allocated dense_chain.");

// Non-SIMD functions - only compile once
#if HWY_ONCE

// Box-Muller state for Gaussian random numbers
static int bm_has_spare = 0;
static float bm_spare = 0.0f;

// Reset Box-Muller state (call before seeded initialization)
static void reset_gaussian_state(void) {
    bm_has_spare = 0;
    bm_spare = 0.0f;
}

// Box-Muller transform for Gaussian random numbers
static float rand_gaussian(void) {
    if (bm_has_spare) {
        bm_has_spare = 0;
        return bm_spare;
    }

    float u, v, s;
    do {
        u = (float)rand() / (float)RAND_MAX * 2.0f - 1.0f;
        v = (float)rand() / (float)RAND_MAX * 2.0f - 1.0f;
        s = u * u + v * v;
    } while (s >= 1.0f || s == 0.0f);

    s = sqrtf(-2.0f * logf(s) / s);
    bm_spare = v * s;
    bm_has_spare = 1;
    return u * s;
}

// Initialization mode: 0 = Standard Parametrization (He/Xavier), 1 = μP
// Cached to avoid repeated getenv() calls and to allow deterministic behavior
// once the first network has been initialized.
static int init_mode_cached = -1;

static int get_init_mode(void) {
    if (init_mode_cached < 0) {
        const char* env = std::getenv("OG_INIT_MODE");
        if (env != nullptr && (std::strcmp(env, "mup") == 0 ||
                                std::strcmp(env, "muP") == 0 ||
                                std::strcmp(env, "MUP") == 0 ||
                                std::strcmp(env, "1") == 0)) {
            init_mode_cached = 1;
        } else {
            init_mode_cached = 0;
        }
    }
    return init_mode_cached;
}

// Initialize at the compile-time capacity caps: NN_MAX_HIDDEN1_SIZE x
// NN_MAX_HIDDEN2_SIZE (currently 2048x1024), NOT a fixed default architecture.
//
// Trap: this ties the DEFAULT architecture to a BOUND, so raising either cap
// silently re-architects every net built by nn_init()/nn_init_seed() and also
// shifts the RNG draw. Nothing in the training pipeline depends on it - models
// come from nn_init_config_deep() with explicit sizes
// - but tests, benches and ad-hoc tools do. The 512 -> 1024 hidden2 bump moved
// test_adamw_bias_correction's net out from under it exactly this way.
// Prefer nn_init_config_seed()/nn_init_config_deep() with explicit sizes.
extern "C" void nn_init(NNEvalNetwork* nn) {
    nn_init_config_seed(nn, NN_MAX_HIDDEN1_SIZE, NN_MAX_HIDDEN2_SIZE, (unsigned int)time(NULL));
}

extern "C" void nn_init_seed(NNEvalNetwork* nn, unsigned int seed) {
    nn_init_config_seed(nn, NN_MAX_HIDDEN1_SIZE, NN_MAX_HIDDEN2_SIZE, seed);
}

extern "C" void nn_init_config(NNEvalNetwork* nn, int hidden1_size, int hidden2_size) {
    nn_init_config_seed(nn, hidden1_size, hidden2_size, (unsigned int)time(NULL));
}

// Feature encoding helper implementations
extern "C" void nn_get_default_encoding(FeatureEncoding* enc) {
#if NN_FEATURE_ENCODING == 1
    enc->encoding_style = 1;  // 1-hot
    enc->pip_levels = 8;
    enc->bar_levels = 8;
    enc->borne_off_levels = 15;
    enc->pip_zero_explicit = 0;
    enc->bar_zero_explicit = 0;
    enc->borne_off_zero_explicit = 1;  // 1-hot has explicit level-0 for borne-off
#else
    enc->encoding_style = 0;  // N-hot
    enc->pip_levels = 8;
    enc->bar_levels = 8;
    enc->borne_off_levels = 15;
    enc->pip_zero_explicit = 0;
    enc->bar_zero_explicit = 0;
    enc->borne_off_zero_explicit = 1;  // N-hot also needs explicit level-0 for gammon detection
#endif
    enc->aux_blocks = 0;
}

// Sibling of format::calc_feature_count(); the two are compared on every load,
// so the aux block term has to be the same term in both.
extern "C" int nn_encoding_feature_count(const FeatureEncoding* enc) {
    int pip = 24 * 2 * (enc->pip_levels + (enc->pip_zero_explicit ? 1 : 0));
    int bar = 2 * (enc->bar_levels + (enc->bar_zero_explicit ? 1 : 0));
    int boff_levels = enc->borne_off_levels + (enc->borne_off_zero_explicit ? 1 : 0);
    int boff = 2 * boff_levels;
    int aux = ogx::nn::format::aux_block_feature_count(enc->aux_blocks);
    return pip + bar + boff + aux;
}

// (Re)allocate the packed input matrix for the current input_size ×
// hidden1_size. See the contract in nn_eval.hpp.
extern "C" int nn_alloc_input_weights(NNEvalNetwork* nn) {
    if (!nn) return -1;
    const long long need = (long long)nn->input_size * (long long)nn->hidden1_size;
    if (need <= 0) {
        free(nn->input_weights);
        nn->input_weights = nullptr;
        nn->input_weights_capacity = 0;
        return 0;
    }
    if (nn->input_weights && nn->input_weights_capacity == (int)need) {
        // Same shape: keep the buffer, honour the documented zero-fill.
        std::memset(nn->input_weights, 0, (size_t)need * sizeof(nn_weight_t));
        return 0;
    }
    nn_weight_t* buf = (nn_weight_t*)calloc((size_t)need, sizeof(nn_weight_t));
    if (!buf) return -1;
    free(nn->input_weights);
    nn->input_weights = buf;
    nn->input_weights_capacity = (int)need;
    return 0;
}

extern "C" int nn_resize_input_weights(NNEvalNetwork* nn, int new_input_size, int new_h1) {
    if (!nn || new_input_size < 0 || new_h1 < 0) return -1;
    const long long need = (long long)new_input_size * (long long)new_h1;
    if (need == 0) {
        free(nn->input_weights);
        nn->input_weights = nullptr;
        nn->input_weights_capacity = 0;
        nn->input_size = new_input_size;
        nn->hidden1_size = new_h1;
        return 0;
    }
    nn_weight_t* buf = (nn_weight_t*)calloc((size_t)need, sizeof(nn_weight_t));
    if (!buf) return -1;
    if (nn->input_weights) {
        const int copy_rows = (nn->input_size < new_input_size) ? nn->input_size : new_input_size;
        const int copy_cols = (nn->hidden1_size < new_h1) ? nn->hidden1_size : new_h1;
        for (int i = 0; i < copy_rows; i++) {
            std::memcpy(buf + (size_t)i * new_h1,
                        nn->input_weights + (size_t)i * nn->hidden1_size,
                        (size_t)copy_cols * sizeof(nn_weight_t));
        }
    }
    free(nn->input_weights);
    nn->input_weights = buf;
    nn->input_weights_capacity = (int)need;
    nn->input_size = new_input_size;
    nn->hidden1_size = new_h1;
    return 0;
}

extern "C" void nn_set_encoding(NNEvalNetwork* nn, const FeatureEncoding* enc) {
    nn->feature_encoding = *enc;
    const int old_input_size = nn->input_size;
    nn->input_size = nn_encoding_feature_count(enc);
    // A different encoding is a different input_size, which is the row count of
    // the packed input matrix. Re-allocating here keeps the invariant that
    // input_weights is always addressable for every row < input_size; callers
    // fill the matrix afterwards.
    if (nn->input_size != old_input_size || !nn->input_weights) {
        nn_alloc_input_weights(nn);
    }
}

extern "C" void nn_init_config_seed(NNEvalNetwork* nn, int hidden1_size, int hidden2_size, unsigned int seed) {
    // Thin wrapper: build a {h1} or {h1,h2} size list and delegate. Depth ∈ {1,2}
    // is bit-identical (same RNG draw order) to the pre-generalization code.
    if (hidden2_size > 0) {
        const int sizes[2] = { hidden1_size, hidden2_size };
        nn_init_config_deep(nn, sizes, 2, seed);
    } else {
        const int sizes[1] = { hidden1_size };
        nn_init_config_deep(nn, sizes, 1, seed);
    }
}

extern "C" void nn_init_config_deep(NNEvalNetwork* nn, const int* hidden_sizes,
                                    int num_hidden, unsigned int seed) {
    if (num_hidden < 1) num_hidden = 1;
    if (num_hidden > NN_MAX_DENSE_HIDDEN_LAYERS) num_hidden = NN_MAX_DENSE_HIDDEN_LAYERS;

    // Validate and store configuration
    nn->input_size = NN_INPUT_SIZE;  // Store for model compatibility checking
    // Derived aliases: hidden1_size = width of layer 0; hidden2_size = width of
    // layer 1 (0 for depth 1). Widths of layers ≥2 live only in the chain.
    int h1 = hidden_sizes[0];
    int h2 = (num_hidden >= 2) ? hidden_sizes[1] : 0;
    nn->hidden1_size = (h1 > 0 && h1 <= NN_MAX_HIDDEN1_SIZE) ? h1 : NN_MAX_HIDDEN1_SIZE;
    nn->hidden2_size = (h2 >= 0 && h2 <= NN_MAX_HIDDEN2_SIZE) ? h2 : NN_MAX_HIDDEN2_SIZE;

    // Clamped per-layer widths used consistently for chain allocation AND init,
    // so the chain matches the He-init loop below exactly. Layer 0/1 clamp to the
    // legacy maxima (bit-identical for depth ≤ 2); deeper layers clamp to the
    // chain's width guard.
    int sizes_clamped[NN_MAX_DENSE_HIDDEN_LAYERS];
    sizes_clamped[0] = nn->hidden1_size;
    if (num_hidden >= 2) sizes_clamped[1] = nn->hidden2_size;
    for (int i = 2; i < num_hidden; i++) {
        int w = hidden_sizes[i];
        sizes_clamped[i] = (w > 0 && w <= NN_MAX_DENSE_LAYER_WIDTH) ? w : NN_MAX_DENSE_LAYER_WIDTH;
    }

    // Initialize feature encoding based on compile-time setting
    nn_get_default_encoding(&nn->feature_encoding);

    srand(seed);
    reset_gaussian_state();  // Reset Box-Muller state for reproducibility

    // Zero out all weights first. The input matrix is heap-owned and sized to
    // input_size × hidden1_size, both of which were just set above. As with
    // dense_chain below, the pointer is nulled before allocating: a
    // stack-allocated `NNEvalNetwork nn;` carries garbage here and the free()
    // inside nn_alloc_input_weights would fault on it. Same caveat as
    // dense_chain — this leaks a buffer the caller had already allocated.
    nn->input_weights = nullptr;
    nn->input_weights_capacity = 0;
    nn_alloc_input_weights(nn);
    memset(nn->biases, 0, sizeof(nn->biases));

    // Dense float input path: disabled by default; matches legacy clipped_relu+sigmoid behaviour
    nn->input_mode = NN_INPUT_MODE_SPARSE;
    nn->hidden_activation = NN_ACT_CLIPPED_RELU;
    nn->output_activation_default = NN_ACT_SIGMOID;
    // No slot overrides the default. Explicit because the surrounding code
    // does not memset the struct: a stack-allocated NNEvalNetwork carries
    // garbage here, and a garbage mask would make random slots linear.
    nn->output_linear_mask = 0;

    // Allocate the dense_chain for sparse-NNUE post-h1 layers. weights[0]/biases[0]
    // are left empty (input layer lives in nn->weights / nn->biases); weights[1..N]
    // / biases[1..N] hold the layers that used to be hidden2_weights / hidden2_biases
    // / output_weights[_h1] / output_biases (zero-initialised here, populated below).
    //
    // CONTRACT: callers must pass an `nn` whose dense_chain is EITHER null (e.g.
    // value-initialised heap allocation, or freshly memset/calloc'd) OR a valid
    // previously-allocated chain. Stack-allocated `NNEvalNetwork nn;` with
    // uninitialised dense_chain is not supported — call `nn_destroy(&nn)`
    // (which is safe only if the pointer was previously zeroed by us) or
    // value-init the struct first. For backward compatibility with existing
    // tests that stack-allocate without value-init, we unconditionally null
    // the pointer first; this leaks any previously-allocated chain owned by
    // the caller.
    nn->dense_chain = nullptr;
    // PROB_OUTPUT_SIZE, not NN_OUTPUT_SIZE: a freshly created network declares
    // num_outputs = 5 below, so it is a legacy-shaped network and its stored
    // output layer is the legacy width. Building it 6 wide would give it a dead
    // column that num_outputs says carries no meaning, and - because
    // min_reader_minor_for_outputs() keys on num_outputs and not on the physical
    // width - would emit files that older readers refuse with no flag raised.
    // The tool that widens a net to 6 outputs sets both together.
    nn->dense_chain = dense_chain_create_sparse_deep(sizes_clamped, num_hidden,
                                                     ogx::nn::PROB_OUTPUT_SIZE);

    // Init mode: SP (standard He/Xavier) or μP (Maximal Update Parametrization).
    // μP differs only in the *output* (readout) layer: init std = 1/fan_in
    // instead of 1/sqrt(fan_in). This, combined with LR_out ∝ 1/fan_in, gives
    // width-invariant feature learning dynamics (Yang & Hu 2021, Tensor Programs V).
    // Hidden and input layers keep their 1/sqrt(fan_in) init under both SP and μP;
    // μP's width-independence properties apply to the LR schedule (per-layer),
    // not to the hidden-layer init std itself.
    const int mup = get_init_mode();

    // Input -> Hidden1 layer: He init for Clipped ReLU (unchanged between SP and μP)
    // With ACTIVATION_CAP=6.0, standard He init works well (saturation is rare)
    float std_input = sqrtf(2.0f / NN_INPUT_SIZE);
    for (int i = 0; i < NN_INPUT_SIZE; i++) {
        nn_weight_t* row = nn_input_row_mut(nn, i);
        for (int j = 0; j < nn->hidden1_size; j++) {
            row[j] = rand_gaussian() * std_input;
        }
    }

    // Chain layer init (generalized to N hidden layers). Interior transitions
    // L=1..N-1 (h_L → h_{L+1}) get He init [fan_out × fan_in] out-major; the
    // final layer L=N (h_N → output) gets Xavier/μP init [fan_in × NN_OUTPUT].
    // For N∈{1,2} this reproduces the former two-branch code bit-for-bit (same
    // RNG draw order): a single interior draw of [h2×h1] then the output draw.
    DenseMlpChain* chain = nn->dense_chain;
    for (int L = 1; L < num_hidden; L++) {
        const int fan_in = sizes_clamped[L - 1];
        const int fan_out = sizes_clamped[L];
        // He initialization (unchanged under μP for hidden layers)
        float std_hidden = sqrtf(2.0f / fan_in);
        float* w = chain->weights[L].data();
        for (int i = 0; i < fan_out; i++) {
            for (int j = 0; j < fan_in; j++) {
                w[i * fan_in + j] = rand_gaussian() * std_hidden;
            }
        }
    }
    // Output layer:
    //   SP : Xavier/Glorot = sqrt(2/(fan_in + NN_OUTPUT_SIZE))
    //   μP : 1/fan_in (scales as 1/fan_in, NOT 1/sqrt(fan_in))
    {
        const int fan_in = sizes_clamped[num_hidden - 1];
        // The layer's OWN width, for the fan-out term and for the stride: this
        // buffer is chain->output_size wide, which is not NN_OUTPUT_SIZE.
        const int ow = (int)chain->output_size;
        float std_output = mup
            ? (1.0f / (float)fan_in)
            : sqrtf(2.0f / (fan_in + ow));
        float* out_w = chain->weights[num_hidden].data();
        for (int i = 0; i < fan_in; i++) {
            for (int j = 0; j < ow; j++) {
                out_w[i * ow + j] = rand_gaussian() * std_output;
            }
        }
    }

    // Initialize num_outputs (default: 5, all active)
    nn->num_outputs = 5;

    // Initialize output biases to produce realistic backgammon probabilities.
    // This creates stronger initial gradients by avoiding the "safe middle ground"
    // where all outputs are near 0.5 due to sigmoid(0).
    // Raw outputs: r[0]=P(win), r[1]=P(gammon|win), r[2]=P(bg|gwin),
    //              r[3]=P(gammon|loss), r[4]=P(bg|gloss)
    // Backgammon statistics: gammons ~25-30% of games, backgammons ~1-3%
    float* out_b = chain->biases[num_hidden].data();
    out_b[0] = 0.0f;    // P(win): sigmoid(0) = 0.5 (fair game)
    out_b[1] = -0.85f;  // P(gammon|win): sigmoid(-0.85) ≈ 0.30
    out_b[2] = -2.2f;   // P(bg|gwin): sigmoid(-2.2) ≈ 0.10
    out_b[3] = -0.85f;  // P(gammon|loss): sigmoid(-0.85) ≈ 0.30
    out_b[4] = -2.2f;   // P(bg|gloss): sigmoid(-2.2) ≈ 0.10

    // Initialize expert features if enabled via OG_EXPERT_FEATURES=1
    memset(nn->expert_weights, 0, sizeof(nn->expert_weights));
    memset(nn->expert_biases, 0, sizeof(nn->expert_biases));
    memset(nn->hidden2_weights_expert, 0, sizeof(nn->hidden2_weights_expert));

    // Hybrid hidden1 expert pathway (EXPERT_MODE_H1): zero matrix == no expert
    // contribution, so a freshly initialised / converted net behaves identically
    // until W_e2h1 is trained. Mode defaults to NONE; enabled via
    // nn_enable_expert_features_h1().
    memset(nn->expert_to_h1, 0, sizeof(nn->expert_to_h1));
    nn->expert_mode = EXPERT_MODE_NONE;

    // Initialize expert_feature_ids to zeros
    memset(nn->expert_feature_ids, 0, sizeof(nn->expert_feature_ids));

    // Initialize router feature fields to zeros (disabled - use expert features by default)
    nn->router_input_size = 0;
    memset(nn->router_feature_ids, 0, sizeof(nn->router_feature_ids));

    // Initialize hard-coded routing fields (disabled by default)
    nn->moe_router_mode = 0;
    nn->moe_default_expert = 0;
    nn->moe_num_rules = 0;
    memset(nn->moe_rules, 0, sizeof(nn->moe_rules));

    // Initialize MoE (disabled by default - enabled via TrainingConfig)
    // Revised architecture: K=0 disabled, K=1 standard 2-layer, K≥2 full MoE
    nn->moe_num_experts = 0;
    nn->moe_top_k = 0;
    nn->moe_inference_top_k = 0;
    nn->moe_load_balance_lambda = 0.0f;
    nn->moe_auxiliary_lambda = 0.0f;
    nn->moe_selection_lambda = 0.0f;
    nn->moe_straight_through = false;
    nn->moe_stochastic_routing = false;
    nn->moe_gate_temperature = 1.0f;  // Default: standard softmax
    memset(nn->moe_gate_weights, 0, sizeof(nn->moe_gate_weights));
    memset(nn->moe_gate_biases, 0, sizeof(nn->moe_gate_biases));
    memset(nn->moe_h1_weights, 0, sizeof(nn->moe_h1_weights));
    memset(nn->moe_head_biases, 0, sizeof(nn->moe_head_biases));
    memset(nn->moe_expert_weights, 0, sizeof(nn->moe_expert_weights));
    memset(nn->moe_output_weights, 0, sizeof(nn->moe_output_weights));
    memset(nn->moe_output_biases, 0, sizeof(nn->moe_output_biases));

    // Experts require exactly depth 2 (they feed the single h2 layer). Deep nets
    // (num_hidden > 2) never enable experts — see the expert/MoE guard.
    if (nn_expert_features_enabled() && num_hidden == 2) {
        nn->expert_input_size = NN_EXPERT_FEATURES;
        nn->expert_hidden_size = NN_EXPERT_HIDDEN_SIZE;

        // Set default expert feature IDs (pip count + blot count)
        nn_get_default_expert_feature_ids(nn->expert_feature_ids);

        // Zero initialization for expert input weights (already done by memset above).
        // Initialize expert biases to a small positive value to enable gradient flow.
        // With bias=0, expert_hidden=0, and d_clipped_relu(0)=0, so all expert
        // gradients would be permanently zero.
        for (int eh = 0; eh < NN_EXPERT_HIDDEN_SIZE; eh++) {
            nn->expert_biases[eh] = 0.1f;
        }

        // Initialize h2e weights with small He init to break the training deadlock.
        // With zero h2e weights, expert_hidden_gradients = sum(h2_grad * h2e) = 0,
        // so expert input weights and biases get zero gradients and never learn.
        // Small random h2e provides immediate gradient flow to the expert pathway.
        float std_h2e = sqrtf(2.0f / NN_EXPERT_HIDDEN_SIZE) * 0.1f;
        for (int j = 0; j < nn->hidden2_size; j++) {
            for (int eh = 0; eh < NN_EXPERT_HIDDEN_SIZE; eh++) {
                nn->hidden2_weights_expert[j][eh] = rand_gaussian() * std_h2e;
            }
        }
    } else {
        nn->expert_input_size = 0;
        nn->expert_hidden_size = 0;
    }
}

// Release the dense_chain owned by `nn` (if any). Idempotent on a freshly
// initialised network (chain is null). The struct itself is not freed.
extern "C" void nn_destroy(NNEvalNetwork* nn) {
    if (!nn) return;
    if (nn->dense_chain) {
        dense_chain_destroy(nn->dense_chain);
        nn->dense_chain = nullptr;
    }
    free(nn->input_weights);
    nn->input_weights = nullptr;
    nn->input_weights_capacity = 0;
}

// Deep-copy src into dst. Replaces every `memcpy(NNEvalNetwork)` site so a
// dense_chain owned by src does not get aliased into dst (double-free hazard).
extern "C" void nn_copy(NNEvalNetwork* dst, const NNEvalNetwork* src) {
    if (dst == src) return;
    // Release any chain dst currently owns BEFORE overwriting the pointer field.
    nn_destroy(dst);
    // POD-copy everything. The dense_chain and input_weights pointers in dst now
    // alias src's; we fix both immediately below.
    std::memcpy(dst, src, sizeof(NNEvalNetwork));
    // Deep-clone the chain if src has one.
    if (src->dense_chain) {
        dst->dense_chain = dense_chain_clone(src->dense_chain);
    } else {
        dst->dense_chain = nullptr;
    }
    // Same for the input matrix. nn_destroy(dst) above already freed dst's own
    // buffer, so the aliased pointer the memcpy just wrote is the only reference
    // and must be replaced, not freed again.
    dst->input_weights = nullptr;
    dst->input_weights_capacity = 0;
    if (src->input_weights && src->input_weights_capacity > 0) {
        if (nn_alloc_input_weights(dst) == 0 && dst->input_weights) {
            std::memcpy(dst->input_weights, src->input_weights,
                        (size_t)src->input_weights_capacity * sizeof(nn_weight_t));
        }
    }
}

// Enable expert features on an existing network (post-init or post-load)
extern "C" int nn_enable_expert_features(NNEvalNetwork* nn, const uint16_t* feature_ids, int num_features) {
    if (nn->hidden2_size == 0) {
        return -1;  // Expert features require a two-layer network
    }

    // Determine feature count and IDs
    if (num_features <= 0 || feature_ids == NULL) {
        // Use defaults
        nn->expert_input_size = nn_get_default_expert_feature_ids(nn->expert_feature_ids);
    } else {
        nn->expert_input_size = (num_features <= NN_MAX_EXPERT_FEATURES) ? num_features : NN_MAX_EXPERT_FEATURES;
        memcpy(nn->expert_feature_ids, feature_ids, nn->expert_input_size * sizeof(uint16_t));
    }
    nn->expert_hidden_size = NN_EXPERT_HIDDEN_SIZE;

    // Zero-initialize expert input weights
    memset(nn->expert_weights, 0, sizeof(nn->expert_weights));

    // Set expert biases to small positive value for gradient flow
    // (d_clipped_relu(0)=0 would permanently block gradients if biases were zero)
    for (int eh = 0; eh < NN_EXPERT_HIDDEN_SIZE; eh++) {
        nn->expert_biases[eh] = 0.1f;
    }

    // Initialize h2e weights with small He init to break the training deadlock.
    // With zero h2e weights, expert_hidden_gradients = sum(h2_grad * h2e) = 0,
    // so expert input weights and biases get zero gradients and never learn.
    // Uses a local LCG to avoid corrupting global RNG state.
    float std_h2e = sqrtf(2.0f / NN_EXPERT_HIDDEN_SIZE) * 0.1f;
    unsigned int rng = (unsigned int)(nn->hidden1_size * 31 + nn->hidden2_size * 7 + 0x45584652u);
    for (int j = 0; j < nn->hidden2_size; j++) {
        for (int eh = 0; eh < NN_EXPERT_HIDDEN_SIZE; eh++) {
            // LCG + Box-Muller approximation: uniform [-1,1] * scale
            rng = rng * 1103515245u + 12345u;
            float u = ((float)(rng >> 16) / 32768.0f) - 1.0f;
            nn->hidden2_weights_expert[j][eh] = u * std_h2e;
        }
    }

    return 0;
}

// Enable the hybrid hidden1 expert pathway (EXPERT_MODE_H1) on an existing
// network. Unlike nn_enable_expert_features (H2), this works for single-layer
// (80x0) nets: experts project directly into pre-activation hidden1 via the
// W_e2h1 matrix, so no hidden2 layer is required. W_e2h1 is left zero
// (function-preserving) for training to fill in; expert_hidden_size stays 0
// (the 32-wide expert_hidden sub-net is dropped in this mode).
extern "C" int nn_enable_expert_features_h1(NNEvalNetwork* nn, const uint16_t* feature_ids, int num_features) {
    // Determine feature count and IDs
    if (num_features <= 0 || feature_ids == NULL) {
        nn->expert_input_size = nn_get_default_expert_feature_ids(nn->expert_feature_ids);
    } else {
        nn->expert_input_size = (num_features <= NN_MAX_EXPERT_FEATURES) ? num_features : NN_MAX_EXPERT_FEATURES;
        memcpy(nn->expert_feature_ids, feature_ids, nn->expert_input_size * sizeof(uint16_t));
    }

    // Direct linear expert->h1: no expert_hidden sub-net, no hidden2_weights_expert.
    nn->expert_hidden_size = 0;
    nn->expert_mode = EXPERT_MODE_H1;

    // Zero-initialise the projection (function-preserving until trained).
    memset(nn->expert_to_h1, 0, sizeof(nn->expert_to_h1));

    return 0;
}

// Enable separate router features for MoE gate
extern "C" int nn_enable_router_features(NNEvalNetwork* nn, const uint16_t* feature_ids, int num_features) {
    if (nn->expert_input_size == 0) {
        return -1;  // Router features require expert features to be enabled
    }

    if (feature_ids == NULL || num_features <= 0) {
        // Disable router features (fall back to expert features)
        nn->router_input_size = 0;
        memset(nn->router_feature_ids, 0, sizeof(nn->router_feature_ids));
        return 0;
    }

    nn->router_input_size = (num_features <= NN_MAX_EXPERT_FEATURES) ? num_features : NN_MAX_EXPERT_FEATURES;
    memcpy(nn->router_feature_ids, feature_ids, nn->router_input_size * sizeof(uint16_t));

    return 0;
}

// Enable Mixture-of-Experts on an existing network (revised architecture)
// num_experts (K):
//   0 = disable MoE, use standard network (hidden2_size=0 means single-layer)
//   1 = standard 2-layer with expert features (backward compatible)
//   2-4 = full MoE with K heads replacing h2, top_k selection
// expert_hidden_size: size of expert hidden layer for gate input (default 32)
// top_k: number of experts to activate per position (default: all, i.e., K)
// Returns 0 on success, -1 on validation error
extern "C" int nn_enable_moe(NNEvalNetwork* nn, int num_experts, int /*expert_hidden_size*/) {
    // Handle disable case
    if (num_experts == 0) {
        nn->moe_num_experts = 0;
        nn->moe_top_k = 0;
        nn->moe_inference_top_k = 0;
        return 0;
    }

    // Validate num_experts
    if (num_experts < 0 || num_experts > NN_MAX_MOE_EXPERTS) {
        return -1;
    }

    // K=1 is just standard 2-layer, needs hidden2 layer
    if (num_experts == 1) {
        if (nn->hidden2_size == 0) {
            return -1;  // K=1 requires 2-layer network
        }
        nn->moe_num_experts = 1;
        nn->moe_top_k = 1;
        nn->moe_inference_top_k = 0;  // Not used for K=1
        return 0;  // No MoE weights needed for K=1
    }

    // K >= 2: full MoE - validate network size limits
    if (nn->hidden1_size > NN_MAX_MOE_H1_SIZE) {
        return -1;  // h1 too large for MoE heads
    }
    if (nn->hidden2_size > NN_MAX_MOE_H2_SIZE) {
        return -1;  // h2 (head size) too large for MoE
    }
    if (nn->expert_hidden_size == 0) {
        return -1;  // MoE requires expert features for gating
    }

    nn->moe_num_experts = num_experts;
    nn->moe_top_k = num_experts;  // Default: all experts (soft gating for training)
    nn->moe_inference_top_k = 1;  // Default: top-1 for fast inference

    // Initialize with local LCG to avoid corrupting global RNG state
    unsigned int rng = (unsigned int)(nn->hidden1_size * 31 + nn->hidden2_size * 7 + num_experts * 13 + 0x4D4F4578u);

    // Random-initialize gate weights to break symmetry
    // Gate now uses expert_features directly (not expert_hidden) for routing
    // Small std (0.1) so initial gate probabilities are roughly uniform but not identical
    // This prevents the "first expert always wins" problem with zero init
    const int exp_in = nn->expert_input_size;
    const int exp_h = nn->expert_hidden_size;
    const int gate_h = nn->moe_gate_hidden_size;  // May be set before calling nn_enable_moe
    const float gate_std = 0.1f;

    if (gate_h > 0) {
        // Gate with hidden layer: expert_features → gate_hidden → logits
        // Initialize gate h1 (expert_features → gate_hidden) with He init
        float std_h1 = sqrtf(2.0f / exp_in) * 0.5f;
        for (int gh = 0; gh < gate_h; gh++) {
            for (int ei = 0; ei < exp_in; ei++) {
                rng = rng * 1103515245u + 12345u;
                float u = ((float)(rng >> 16) / 32768.0f) - 1.0f;
                nn->moe_gate_h1_weights[gh][ei] = u * std_h1;
            }
            nn->moe_gate_h1_biases[gh] = 0.0f;
        }
        // Initialize gate output (gate_hidden → logits) with small random values
        float std_out = sqrtf(2.0f / gate_h) * 0.5f;
        for (int k = 0; k < num_experts; k++) {
            for (int gh = 0; gh < gate_h; gh++) {
                rng = rng * 1103515245u + 12345u;
                float u = ((float)(rng >> 16) / 32768.0f) - 1.0f;
                nn->moe_gate_out_weights[k][gh] = u * std_out;
            }
            nn->moe_gate_out_biases[k] = 0.0f;
        }
    } else {
        // Direct linear gate (legacy): expert_features → logits
        for (int k = 0; k < num_experts; k++) {
            for (int ei = 0; ei < exp_in; ei++) {
                rng = rng * 1103515245u + 12345u;
                float u = ((float)(rng >> 16) / 32768.0f) - 1.0f;
                nn->moe_gate_weights[k][ei] = u * gate_std;
            }
            // Small random bias to further break symmetry
            rng = rng * 1103515245u + 12345u;
            float u = ((float)(rng >> 16) / 32768.0f) - 1.0f;
            nn->moe_gate_biases[k] = u * gate_std;
        }
    }

    // Initialize expert_weights with small He init to provide routing signal.
    // Without this, expert_hidden = expert_biases (constant 0.1) for all positions,
    // and the gate cannot learn to route based on pip count, contact, etc.
    if (exp_in > 0) {
        float std_expert = sqrtf(2.0f / exp_in) * 0.1f;
        for (int ei = 0; ei < exp_in; ei++) {
            for (int eh = 0; eh < exp_h; eh++) {
                rng = rng * 1103515245u + 12345u;
                float u = ((float)(rng >> 16) / 32768.0f) - 1.0f;
                nn->expert_weights[ei][eh] = u * std_expert;
            }
        }
    }

    // Initialize head weights with He init
    const int h1_size = nn->hidden1_size;
    const int h2_size = nn->hidden2_size;

    float std_h1_to_head = sqrtf(2.0f / h1_size);
    float std_exp_to_head = sqrtf(2.0f / exp_h);
    float std_head_to_out = sqrtf(2.0f / h2_size);

    for (int k = 0; k < num_experts; k++) {
        // h1 → head[k] weights
        for (int j = 0; j < h2_size; j++) {
            for (int i = 0; i < h1_size; i++) {
                rng = rng * 1103515245u + 12345u;
                float u = ((float)(rng >> 16) / 32768.0f) - 1.0f;
                nn->moe_h1_weights[k][j][i] = u * std_h1_to_head;
            }
            // Head bias = 0.1 for gradient flow through clipped ReLU
            nn->moe_head_biases[k][j] = 0.1f;
        }

        // expert_hidden → head[k] weights
        for (int j = 0; j < h2_size; j++) {
            for (int e = 0; e < exp_h; e++) {
                rng = rng * 1103515245u + 12345u;
                float u = ((float)(rng >> 16) / 32768.0f) - 1.0f;
                nn->moe_expert_weights[k][j][e] = u * std_exp_to_head;
            }
        }

        // head[k] → output weights. The MXOE chunk stores PROB_OUTPUT_SIZE heads
        // and has no width field of its own, which is why the head arrays are
        // exactly that wide: there is no sixth plane to write, and the RNG is
        // drawn only for the stored slots, so the weight stream of every
        // existing shape is unchanged draw for draw.
        for (int o = 0; o < NN_PROB_OUTPUT_SIZE; o++) {
            for (int j = 0; j < h2_size; j++) {
                rng = rng * 1103515245u + 12345u;
                float u = ((float)(rng >> 16) / 32768.0f) - 1.0f;
                nn->moe_output_weights[k][o][j] = u * std_head_to_out;
            }
            // Output biases: realistic backgammon probabilities
            switch (o) {
                case 0: nn->moe_output_biases[k][o] = 0.0f; break;    // P(win)
                case 1: nn->moe_output_biases[k][o] = -0.85f; break;  // P(gammon|win)
                case 2: nn->moe_output_biases[k][o] = -2.2f; break;   // P(bg|gwin)
                case 3: nn->moe_output_biases[k][o] = -0.85f; break;  // P(gammon|loss)
                case 4: nn->moe_output_biases[k][o] = -2.2f; break;   // P(bg|gloss)
                default: nn->moe_output_biases[k][o] = 0.0f; break;
            }
        }
    }

    return 0;
}

// Apply special gate initialization mode after nn_enable_moe
// Returns 0 on success, -1 on failure
// Modes:
//   "random": Do nothing (keep random init)
//   "contact_split": [DEPRECATED] E0 for racing (contact=0), E1 for contact (contact=1)
//                    Use nn_set_hardcoded_routing() instead for deterministic routing.
extern "C" int nn_apply_gate_init_mode(NNEvalNetwork* nn, const char* mode, int contact_feature_idx) {
    if (!mode || strcmp(mode, "random") == 0) {
        return 0;  // Nothing to do
    }

    if (nn->moe_num_experts < 2) {
        return 0;  // Not MoE, nothing to do
    }

    if (strcmp(mode, "contact_split") == 0) {
        // E0 for racing (contact=0), E1 for contact (contact=1)
        // With 2 experts and direct linear gate:
        //   logit[k] = bias[k] + sum(weight[k][f] * feature[f])
        //
        // Set:
        //   E0: bias=+1, contact_weight=-3 → racing(0): +1, contact(1): -2
        //   E1: bias=-1, contact_weight=+3 → racing(0): -1, contact(1): +2
        // This ensures clear separation based on contact feature

        if (contact_feature_idx < 0 || contact_feature_idx >= nn->expert_input_size) {
            fprintf(stderr, "contact_split: contact feature not found (idx=%d, input_size=%d)\n",
                    contact_feature_idx, nn->expert_input_size);
            return -1;
        }

        if (nn->moe_num_experts != 2) {
            fprintf(stderr, "contact_split: only supports 2 experts (got %d)\n", nn->moe_num_experts);
            return -1;
        }

        // Zero out all gate weights first
        int exp_in = nn->expert_input_size;
        for (int k = 0; k < 2; k++) {
            for (int f = 0; f < exp_in; f++) {
                nn->moe_gate_weights[k][f] = 0.0f;
            }
        }

        // Set biases: E0 positive, E1 negative
        nn->moe_gate_biases[0] = +1.0f;
        nn->moe_gate_biases[1] = -1.0f;

        // Set contact feature weight: E0 negative (prefer racing), E1 positive (prefer contact)
        nn->moe_gate_weights[0][contact_feature_idx] = -3.0f;
        nn->moe_gate_weights[1][contact_feature_idx] = +3.0f;

        printf("Gate init mode: contact_split (contact_idx=%d)\n", contact_feature_idx);
        printf("  E0: bias=+1.0, contact_weight=-3.0 (prefers racing)\n");
        printf("  E1: bias=-1.0, contact_weight=+3.0 (prefers contact)\n");

        return 0;
    }

    fprintf(stderr, "Unknown gate init mode: %s\n", mode);
    return -1;
}

// nn_evaluate_routing_rule is defined inline in nn_eval.hpp

// Set hard-coded routing rules on a MoE network
extern "C" int nn_set_hardcoded_routing(NNEvalNetwork* nn, const MoeRoutingRule* rules,
                                         int num_rules, int default_expert) {
    if (nn->moe_num_experts < 2) {
        fprintf(stderr, "nn_set_hardcoded_routing: requires moe_num_experts >= 2 (got %d)\n",
                nn->moe_num_experts);
        return -1;
    }
    if (num_rules < 0 || num_rules > NN_MAX_MOE_ROUTING_RULES) {
        fprintf(stderr, "nn_set_hardcoded_routing: num_rules %d out of range [0, %d]\n",
                num_rules, NN_MAX_MOE_ROUTING_RULES);
        return -1;
    }
    if (default_expert < 0 || default_expert >= nn->moe_num_experts) {
        fprintf(stderr, "nn_set_hardcoded_routing: default_expert %d out of range [0, %d)\n",
                default_expert, nn->moe_num_experts);
        return -1;
    }

    nn->moe_router_mode = 1;
    nn->moe_default_expert = (uint8_t)default_expert;
    nn->moe_num_rules = (uint8_t)num_rules;

    for (int r = 0; r < num_rules; r++) {
        nn->moe_rules[r] = rules[r];
        if (rules[r].expert >= nn->moe_num_experts) {
            fprintf(stderr, "nn_set_hardcoded_routing: rule %d expert %d >= num_experts %d\n",
                    r, rules[r].expert, nn->moe_num_experts);
            return -1;
        }
        if (rules[r].num_conditions > NN_MAX_MOE_RULE_CONDITIONS) {
            fprintf(stderr, "nn_set_hardcoded_routing: rule %d has %d conditions (max %d)\n",
                    r, rules[r].num_conditions, NN_MAX_MOE_RULE_CONDITIONS);
            return -1;
        }
    }

    return 0;
}

// Initialize accumulator to empty state
extern "C" void nn_accumulator_init(NNAccumulator* acc) {
    memset(acc->values, 0, sizeof(acc->values));
    acc->hidden1_size = NN_MAX_HIDDEN1_SIZE;  // Default, will be set by refresh
    acc->computed = 0;
}

// nn_accumulator_refresh - SIMD implementation in per-target namespace, dispatch in block 2

// Copy accumulator (for branching in search tree)
extern "C" void nn_accumulator_copy(const NNAccumulator* src, NNAccumulator* dst) {
    // Only copy actual used values, not full MAX size
    // For 80-neuron network: copies 328 bytes instead of 8200 bytes
    int h1_size = src->hidden1_size;
    memcpy(dst->values, src->values, h1_size * sizeof(nn_accum_t));
    dst->hidden1_size = h1_size;
    dst->computed = src->computed;
}

// nn_accumulator_add/sub_features - SIMD implementation in per-target namespace, dispatch in block 2

#endif  // HWY_ONCE (non-SIMD functions)

HWY_BEFORE_NAMESPACE();
namespace nn_eval {
namespace HWY_NAMESPACE {

namespace hn = hwy::HWY_NAMESPACE;

// Transpose-reduce base case: 4 vectors of exactly 4 lanes each.
// 4x4 transpose + vertical add → [sumA, sumB, sumC, sumD]
template<class D, class V>
HWY_INLINE void ReduceSum4x4(D d, V a0, V a1, V a2, V a3,
                              float* HWY_RESTRICT out) {
    auto t01_lo = hn::InterleaveLower(d, a0, a1);   // [A0,B0,A1,B1]
    auto t01_hi = hn::InterleaveUpper(d, a0, a1);   // [A2,B2,A3,B3]
    auto t23_lo = hn::InterleaveLower(d, a2, a3);   // [C0,D0,C1,D1]
    auto t23_hi = hn::InterleaveUpper(d, a2, a3);   // [C2,D2,C3,D3]
    auto row0 = hn::ConcatLowerLower(d, t23_lo, t01_lo);  // [A0,B0,C0,D0]
    auto row1 = hn::ConcatUpperUpper(d, t23_lo, t01_lo);  // [A1,B1,C1,D1]
    auto row2 = hn::ConcatLowerLower(d, t23_hi, t01_hi);  // [A2,B2,C2,D2]
    auto row3 = hn::ConcatUpperUpper(d, t23_hi, t01_hi);  // [A3,B3,C3,D3]
    auto sums = hn::Add(hn::Add(row0, row1), hn::Add(row2, row3));
    hn::StoreU(sums, d, out);
}

// Transpose-reduce: compute 4 horizontal sums from 4 SIMD vectors.
// For NF=4: direct 4x4 transpose+add.
// For NF>4: fold to 4 lanes via pairwise half-add, then transpose.
template<class D, class V>
HWY_INLINE void ReduceSum4(D d, V a0, V a1, V a2, V a3,
                            float* HWY_RESTRICT out) {
    constexpr size_t N = HWY_MAX_LANES_D(D);
    if constexpr (N == 4) {
        ReduceSum4x4(d, a0, a1, a2, a3, out);
    } else if constexpr (N == 8) {
        const hn::Half<D> dh;
        ReduceSum4x4(dh,
            hn::Add(hn::LowerHalf(dh, a0), hn::UpperHalf(dh, a0)),
            hn::Add(hn::LowerHalf(dh, a1), hn::UpperHalf(dh, a1)),
            hn::Add(hn::LowerHalf(dh, a2), hn::UpperHalf(dh, a2)),
            hn::Add(hn::LowerHalf(dh, a3), hn::UpperHalf(dh, a3)),
            out);
    } else {
        // NF=16 (AVX-512) or wider: fold twice
        const hn::Half<D> dh;
        const hn::Half<hn::Half<D>> dhh;
        auto fold = [&](V v) {
            auto h = hn::Add(hn::LowerHalf(dh, v), hn::UpperHalf(dh, v));
            return hn::Add(hn::LowerHalf(dhh, h), hn::UpperHalf(dhh, h));
        };
        ReduceSum4x4(dhh, fold(a0), fold(a1), fold(a2), fold(a3), out);
    }
}

// Apply hidden-layer activation in place to a buffer.
// CLIPPED_RELU takes the SIMD min/max fast path; other modes fall back to
// scalar via ogx::nn::apply_hidden_act_scalar (which encodes the format-spec
// semantics, e.g. NN_ACT_SIGMOID = raw sigmoid). `lut` is consulted only
// when mode == NN_ACT_PIECEWISE_LINEAR.
HWY_INLINE void apply_hidden_act_buffer(uint8_t mode, float* HWY_RESTRICT buf, int n,
                                         const PiecewiseLut* lut = nullptr) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);
    if (mode == NN_ACT_CLIPPED_RELU) {
        const auto zero = hn::Zero(df);
        const auto cap = hn::Set(df, ACTIVATION_CAP);
        size_t j = 0;
        for (; j + NF <= (size_t)n; j += NF) {
            auto v = hn::LoadU(df, &buf[j]);
            hn::StoreU(hn::Min(hn::Max(v, zero), cap), df, &buf[j]);
        }
        for (; j < (size_t)n; j++) {
            float v = buf[j];
            buf[j] = (v > 0.0f) ? ((v < ACTIVATION_CAP) ? v : ACTIVATION_CAP) : 0.0f;
        }
        return;
    }
    for (int j = 0; j < n; j++) {
        buf[j] = ogx::nn::apply_hidden_act_scalar(mode, buf[j], lut);
    }
}

// ============================================================================
// Sparse-input fp32 GEMV (docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md section 9)
// ============================================================================
//
// The dense kernel above streams every input; this one streams only the inputs
// that are not exactly zero, which on a measured hidden layer is about a third
// of them. Per nonzero input it does one broadcast, eight loads and eight
// FMAs, covering 8*NF outputs: precisely apply_dense_layer's inner instruction
// density, over a third of the iterations. That is why the speedup tracks the
// activation density (2.34x at fox's 256x96 and the measured 0.34).
//
// It computes the SAME FUNCTION, since x * 0 contributes exactly 0 to a finite
// accumulator, but it is NOT bit-identical: apply_dense_layer sums each output
// over NF lanes and reduces at the end, while this accumulates each output in
// one place. Measured at 7e-07 on an output, which is 300x below the plan's
// transparent bar and is why this is gated by G1 rather than by a byte diff.
//
// The weights arrive TRANSPOSED, [in][out], from dense_chain_sparse_weights().
constexpr size_t kSparseMaxIn = 4096;

// The nonzero list, built branchlessly: a scalar scan mispredicts on about a
// third of a hidden vector, which at these widths is a double-digit fraction of
// the whole GEMV. Written once, because the float and quantized sparse kernels
// differ only in what they do with the list.
HWY_INLINE size_t sparse_nonzero_indices(const float* HWY_RESTRICT in, int in_size,
                                         int32_t* HWY_RESTRICT idx) {
    const hn::ScalableTag<float> df;
    const hn::RebindToSigned<decltype(df)> di;
    const size_t NF = hn::Lanes(df);
    const auto zero = hn::Zero(df);
    size_t nnz = 0;
    size_t i = 0;
    for (; i + NF <= (size_t)in_size; i += NF) {
        const auto v = hn::LoadU(df, in + i);
        nnz += hn::CompressStore(hn::Iota(di, (int32_t)i),
                                 hn::RebindMask(di, hn::Ne(v, zero)), di, idx + nnz);
    }
    for (; i < (size_t)in_size; i++) {
        idx[nnz] = (int32_t)i;
        nnz += (in[i] != 0.0f) ? 1u : 0u;
    }
    return nnz;
}

HWY_INLINE void apply_dense_layer_sparse(const float* HWY_RESTRICT in, int in_size,
                                         const float* HWY_RESTRICT wt,
                                         const nn_accum_t* HWY_RESTRICT biases,
                                         int out_size, float* HWY_RESTRICT out,
                                         uint8_t hidden_activation,
                                         const PiecewiseLut* lut = nullptr) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);

    int32_t idx[kSparseMaxIn];
    const size_t nnz = sparse_nonzero_indices(in, in_size, idx);

    const size_t O = (size_t)out_size;
    size_t j = 0;
    for (; j + 8 * NF <= O; j += 8 * NF) {
        auto a0 = hn::LoadU(df, biases + j + 0 * NF);
        auto a1 = hn::LoadU(df, biases + j + 1 * NF);
        auto a2 = hn::LoadU(df, biases + j + 2 * NF);
        auto a3 = hn::LoadU(df, biases + j + 3 * NF);
        auto a4 = hn::LoadU(df, biases + j + 4 * NF);
        auto a5 = hn::LoadU(df, biases + j + 5 * NF);
        auto a6 = hn::LoadU(df, biases + j + 6 * NF);
        auto a7 = hn::LoadU(df, biases + j + 7 * NF);
        for (size_t k = 0; k < nnz; k++) {
            const size_t i = (size_t)idx[k];
            const auto x = hn::Set(df, in[i]);
            const float* HWY_RESTRICT r = wt + i * O + j;
            a0 = hn::MulAdd(x, hn::LoadU(df, r + 0 * NF), a0);
            a1 = hn::MulAdd(x, hn::LoadU(df, r + 1 * NF), a1);
            a2 = hn::MulAdd(x, hn::LoadU(df, r + 2 * NF), a2);
            a3 = hn::MulAdd(x, hn::LoadU(df, r + 3 * NF), a3);
            a4 = hn::MulAdd(x, hn::LoadU(df, r + 4 * NF), a4);
            a5 = hn::MulAdd(x, hn::LoadU(df, r + 5 * NF), a5);
            a6 = hn::MulAdd(x, hn::LoadU(df, r + 6 * NF), a6);
            a7 = hn::MulAdd(x, hn::LoadU(df, r + 7 * NF), a7);
        }
        hn::StoreU(a0, df, out + j + 0 * NF);
        hn::StoreU(a1, df, out + j + 1 * NF);
        hn::StoreU(a2, df, out + j + 2 * NF);
        hn::StoreU(a3, df, out + j + 3 * NF);
        hn::StoreU(a4, df, out + j + 4 * NF);
        hn::StoreU(a5, df, out + j + 5 * NF);
        hn::StoreU(a6, df, out + j + 6 * NF);
        hn::StoreU(a7, df, out + j + 7 * NF);
    }
    for (; j + NF <= O; j += NF) {
        auto a0 = hn::LoadU(df, biases + j);
        for (size_t k = 0; k < nnz; k++) {
            const size_t i = (size_t)idx[k];
            a0 = hn::MulAdd(hn::Set(df, in[i]), hn::LoadU(df, wt + i * O + j), a0);
        }
        hn::StoreU(a0, df, out + j);
    }
    for (; j < O; j++) {
        float s = biases[j];
        for (size_t k = 0; k < nnz; k++) {
            const size_t i = (size_t)idx[k];
            s += in[i] * wt[i * O + j];
        }
        out[j] = s;
    }
    // The activation is applied over the whole buffer rather than per block, so
    // that every activation mode and the per-network LUT reach it through the
    // one helper the dense path uses.
    apply_hidden_act_buffer(hidden_activation, out, out_size, lut);
}

// One accumulator block of outputs, for the SIMD target actually dispatched to.
// Below this the sparse kernel has no ILP and loses; see the plan's section 9
// table. It is a property of the kernel's blocking, not a tuned constant.
size_t sparse_min_out_impl() {
    const hn::ScalableTag<float> df;
    return 8 * hn::Lanes(df);
}


// Deep-MLP forward tail for sparse-NNUE nets with N (>2) hidden layers.
// Defined below, after apply_dense_layer (the GEMV it runs on); declared here
// so nn_forward_from_accumulator_impl can call it directly rather than paying a
// dynamic dispatch to re-enter the same translation unit.
void nn_forward_sparse_deep_impl(const NNEvalNetwork* nn, const float* h1_pre,
                                 float outputs[NN_OUTPUT_SIZE], float** pre_store,
                                 float* raw_out);

// Same, for the quantized layer-0 accumulation nn_forward_impl needs before it
// can hand a pre-activation to the tail above.
void nn_accumulator_refresh_impl(const NNEvalNetwork* nn, const NNFeatureVector* fv,
                                 NNAccumulator* acc);

void nn_forward_impl(const NNEvalNetwork* nn, const NNFeatureVector* fv, float outputs[NN_OUTPUT_SIZE]) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);
    const int h1_size = nn->hidden1_size;
    const int h2_size = nn->hidden2_size;

    // A quantized net has no float input matrix to walk here. Refresh the int32
    // accumulator (the exact layer-0 path) and hand the pre-activation to the
    // deep tail, which is where every tier is honoured. Experts are not computed
    // on this entry point for a quantized net any more than for a float one -
    // callers that need them ask nn_needs_state_forward first.
    if (nn_is_quantized(nn)) {
        NNAccumulator qacc;
        nn_accumulator_refresh_impl(nn, fv, &qacc);
        const float inv = nn->dense_chain->weight_inv_scale[0];
        float h1_pre[NN_MAX_HIDDEN1_SIZE];
        for (int i = 0; i < h1_size; i++) h1_pre[i] = (float)qacc.qvalues[i] * inv;
        nn_forward_sparse_deep_impl(nn, h1_pre, outputs, nullptr, nullptr);
        return;
    }

    // Compute hidden1 layer (sparse input) - feature-major for cache efficiency
    float hidden1[NN_MAX_HIDDEN1_SIZE];

    // Initialize with biases using SIMD
    size_t j = 0;
    for (; j + NF <= (size_t)h1_size; j += NF) {
        hn::StoreU(hn::LoadU(df, &nn->biases[j]), df, &hidden1[j]);
    }
    for (; j < (size_t)h1_size; j++) {
        hidden1[j] = nn->biases[j];
    }

    // Feature-major accumulation: iterate over features (good cache locality)
    for (int k = 0; k < fv->num_active && k < NN_FEATURES; k++) {
        uint16_t idx = fv->feature_indices[k];
        if (idx >= (uint16_t)nn->input_size) continue;
        const float* weight_row = nn_input_row(nn, idx);  // Contiguous packed row
        const auto count_vec = hn::Set(df, (float)fv->feature_counts[k]);

        // SIMD inner loop over hidden1 neurons
        j = 0;
        for (; j + NF <= (size_t)h1_size; j += NF) {
            auto h1 = hn::LoadU(df, &hidden1[j]);
            auto w = hn::LoadU(df, &weight_row[j]);
            h1 = hn::MulAdd(count_vec, w, h1);
            hn::StoreU(h1, df, &hidden1[j]);
        }
        // Scalar remainder
        float count = (float)fv->feature_counts[k];
        for (; j < (size_t)h1_size; j++) {
            hidden1[j] += weight_row[j] * count;
        }
    }

    // Past two hidden layers the interior transitions live in the dense_chain
    // and the tail below cannot express them - it would read chain->weights[N],
    // the OUTPUT layer, at h2's stride. `hidden1` holds the PRE-activation here,
    // which is exactly the deep tail's input contract (it applies the hidden
    // activation itself), so hand off before the activation below. The
    // accumulator door dispatches on the same condition at the same point.
    //
    // The C door `nn_forward` used to make this hand-off itself, over a scalar
    // h1 accumulation of its own written output-major: the same arithmetic in
    // the same order, so moving it here is bit-identical, but one loop over the
    // weights instead of two and the SIMD feature-major one rather than the
    // cache-hostile one.
    if (nn_num_hidden(nn) > 2) {
        nn_forward_sparse_deep_impl(nn, hidden1, outputs, nullptr, nullptr);
        return;
    }

    // Apply hidden-layer activation (CLIPPED_RELU SIMD fast path; scalar fallback
    // for others). The per-network LUT is consulted only for PIECEWISE_LINEAR and
    // is nullptr for OGX-native (clipped-ReLU) nets, so this stays bit-exact.
    const PiecewiseLut* act_lut = nn_activation_lut(nn);
    apply_hidden_act_buffer(nn->hidden_activation, hidden1, h1_size, act_lut);

    float raw_outputs[NN_OUTPUT_SIZE];

    const nn_accum_t* out_b = nn_output_biases(nn);

    if (h2_size > 0) {
        // Two-layer network: compute hidden2 layer using SIMD with FMA
        const nn_weight_t* h2_w = nn_h2_weights(nn);  // [h2 × h1] row-major
        const nn_accum_t*  h2_b = nn_h2_biases(nn);
        const nn_weight_t* out_w = nn_output_weights(nn);  // [h2 × nn_output_width(nn)]

        float hidden2[NN_MAX_HIDDEN2_SIZE];
        // The same sparse-input h1->h2 the accumulator door takes, for the same
        // reason and under the same refusal. This door is not the hot path, but
        // the two must not drift further apart than they already have (they
        // sum h2 in different shapes and so already differ in the last bit);
        // one taking a third of the iterations and the other not would be a
        // second, larger asymmetry with nothing pinning it.
        const float* h2_wt_fv = (nn->expert_hidden_size == 0)
            ? dense_chain_sparse_weights(nn->dense_chain, 1) : nullptr;
        if (h2_wt_fv) {
            apply_dense_layer_sparse(hidden1, h1_size, h2_wt_fv, h2_b, h2_size, hidden2,
                                     nn->hidden_activation, act_lut);
        } else {
        for (int j = 0; j < h2_size; j++) {
            auto acc = hn::Zero(df);

            size_t i = 0;
            for (; i + NF <= (size_t)h1_size; i += NF) {
                auto h1_vec = hn::LoadU(df, &hidden1[i]);
                auto w_vec = hn::LoadU(df, &h2_w[j * h1_size + i]);
                acc = hn::MulAdd(h1_vec, w_vec, acc);
            }

            float sum = h2_b[j] + hn::ReduceSum(df, acc);

            // Handle remaining elements
            for (; i < (size_t)h1_size; i++) {
                sum += hidden1[i] * h2_w[j * h1_size + i];
            }

            // Clipped ReLU
            hidden2[j] = (sum > 0.0f) ? ((sum < ACTIVATION_CAP) ? sum : ACTIVATION_CAP) : 0.0f;
        }
        }

        // Compute output layer from hidden2 (contiguous weight access).
        // The stride is the LAYER's width, not NN_OUTPUT_SIZE. The legacy shape
        // keeps its own branch with a compile-time stride so that its codegen -
        // and so its last-bit arithmetic under -ffp-contract=fast - is untouched
        // by the widen; the general branch serves a layer of any other width.
        const int ow = nn_output_width(nn);
        float logits[NN_OUTPUT_SIZE] = {};
        for (int k = 0; k < ow; k++) logits[k] = out_b[k];
        if (ow == ogx::nn::PROB_OUTPUT_SIZE) {
            for (int i = 0; i < h2_size; i++) {
                float h = hidden2[i];
                const nn_weight_t* w = &out_w[i * ogx::nn::PROB_OUTPUT_SIZE];
                logits[0] += h * w[0]; logits[1] += h * w[1]; logits[2] += h * w[2];
                logits[3] += h * w[3]; logits[4] += h * w[4];
            }
        } else {
            for (int i = 0; i < h2_size; i++) {
                float h = hidden2[i];
                const nn_weight_t* w = &out_w[(size_t)i * (size_t)ow];
                for (int k = 0; k < ow; k++) logits[k] += h * w[k];
            }
        }
        for (int k = 0; k < NN_OUTPUT_SIZE; k++) {
            raw_outputs[k] = ogx::nn::output_active(nn->num_outputs, k)
                ? apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, k), logits[k], act_lut) : 0.0f;
        }
    } else {
        // Single-layer network: output directly from hidden1
        const nn_weight_t* out_w = nn_output_weights(nn);  // [h1 × nn_output_width]
        const int ow = nn_output_width(nn);
        float logits[NN_OUTPUT_SIZE] = {};
        for (int k = 0; k < ow; k++) logits[k] = out_b[k];
        if (ow == ogx::nn::PROB_OUTPUT_SIZE) {
            for (int i = 0; i < h1_size; i++) {
                float h = hidden1[i];
                const nn_weight_t* w = &out_w[i * ogx::nn::PROB_OUTPUT_SIZE];
                logits[0] += h * w[0]; logits[1] += h * w[1]; logits[2] += h * w[2];
                logits[3] += h * w[3]; logits[4] += h * w[4];
            }
        } else {
            for (int i = 0; i < h1_size; i++) {
                float h = hidden1[i];
                const nn_weight_t* w = &out_w[(size_t)i * (size_t)ow];
                for (int k = 0; k < ow; k++) logits[k] += h * w[k];
            }
        }
        for (int k = 0; k < NN_OUTPUT_SIZE; k++) {
            raw_outputs[k] = ogx::nn::output_active(nn->num_outputs, k)
                ? apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, k), logits[k], act_lut) : 0.0f;
        }
    }

    // Convert to final probabilities with architectural constraints
    ogx::nn::compute_final_probs_dispatch(raw_outputs, outputs, nn->output_mode);
}

// Unified forward pass from accumulator - computes probabilities and optionally equity
// Uses 4-way ILP for hidden2 layer for better performance
// If outputs != NULL, stores 5 probabilities; if equity != NULL, stores computed equity
void nn_forward_from_accumulator_impl(const NNEvalNetwork* nn, const NNAccumulator* accumulator,
                                       BoardState state, uint8_t perspective,
                                       float* outputs, float* equity) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);
    const int h1_size = nn->hidden1_size;
    const int h2_size = nn->hidden2_size;

    // Copy accumulator (board part) pre-activation values into hidden1. A
    // quantized net holds the same layer as int32 at layer 0's scale, so the
    // copy is a convert-and-scale; from here on everything is float and the
    // two paths are one (plan section 3.1).
    float hidden1[NN_MAX_HIDDEN1_SIZE];
    size_t j = 0;
    if (nn_is_quantized(nn)) {
        const hn::ScalableTag<int32_t> di;
        const float inv = nn->dense_chain->weight_inv_scale[0];
        const auto inv_v = hn::Set(df, inv);
        for (; j + NF <= (size_t)h1_size; j += NF) {
            hn::StoreU(hn::Mul(hn::ConvertTo(df, hn::LoadU(di, &accumulator->qvalues[j])), inv_v),
                       df, &hidden1[j]);
        }
        for (; j < (size_t)h1_size; j++) {
            hidden1[j] = (float)accumulator->qvalues[j] * inv;
        }
    } else {
        for (; j + NF <= (size_t)h1_size; j += NF) {
            hn::StoreU(hn::LoadU(df, &accumulator->values[j]), df, &hidden1[j]);
        }
        for (; j < (size_t)h1_size; j++) {
            hidden1[j] = accumulator->values[j];
        }
    }

    // Expert features feed h1 (EXPERT_MODE_H1) or h2 (legacy expert_hidden), so
    // they must be extracted BEFORE the hidden activation and for ALL net sizes
    // (the H1 path must reach the single-layer 80x0 case). Computed once here;
    // the h2>0 block below reuses expert_values for the legacy expert_hidden.
    float expert_values[NN_MAX_EXPERT_FEATURES] = {0};
    if (nn->expert_input_size > 0) {
        nn_compute_selected_expert_features(
            nn->expert_feature_ids, nn->expert_input_size,
            state, perspective, expert_values);
    }

    // Hybrid hidden1: inject the dense expert->h1 projection into the
    // pre-activation accumulator (the board part is already in hidden1[]). The
    // activation below covers the combined board+expert sum. Mirrors the
    // accumulator MulAdd kernel.
    if (nn->expert_mode == EXPERT_MODE_H1 && nn->expert_input_size > 0) {
        for (int e = 0; e < nn->expert_input_size; e++) {
            const float v = expert_values[e];
            if (v == 0.0f) continue;
            const nn_weight_t* row = nn->expert_to_h1[e];  // [h1_size]
            const auto vv = hn::Set(df, v);
            size_t i = 0;
            for (; i + NF <= (size_t)h1_size; i += NF) {
                auto h = hn::LoadU(df, &hidden1[i]);
                h = hn::MulAdd(vv, hn::LoadU(df, &row[i]), h);
                hn::StoreU(h, df, &hidden1[i]);
            }
            for (; i < (size_t)h1_size; i++) {
                hidden1[i] += v * row[i];
            }
        }
    }

    // Deep (N>2 hidden) nets: the interior layers live in the dense_chain and
    // cannot be expressed by the 2-layer/1-layer accumulator tail below. At this
    // point hidden1[] holds the h1 PRE-activation (board accumulator + any
    // EXPERT_MODE_H1 projection) — exactly nn_forward_sparse_deep's input
    // contract (it applies the hidden activation itself, matching the training
    // forward). Hand off, finalize equity identically to the shallow paths, and
    // return before the shallow tail runs.
    // A quantized net joins them at EVERY depth rather than only past 2: the
    // shallow tail below is hand-inlined around float h2 weights and a legacy
    // expert-hidden path that section 2 of the plan refuses, while the deep tail
    // is the uniform per-layer walk a tier plugs into. One path, one place a
    // tier is honoured.
    if (nn_num_hidden(nn) > 2 || nn_is_quantized(nn)) {
        float final_probs[NN_OUTPUT_SIZE];
        nn_forward_sparse_deep_impl(nn, hidden1, final_probs, nullptr, nullptr);
        if (outputs) {
            for (int i = 0; i < NN_OUTPUT_SIZE; i++) outputs[i] = final_probs[i];
        }
        if (equity) {
            *equity = equity_from_nn_output_with_mode(final_probs, nn->output_mode);
        }
        return;
    }

    // Per-network LUT for PIECEWISE_LINEAR hidden activation (nullptr otherwise);
    // ignored for every other mode, so OGX-native (clipped-ReLU) eval is bit-exact.
    const PiecewiseLut* act_lut = nn_activation_lut(nn);
    apply_hidden_act_buffer(nn->hidden_activation, hidden1, h1_size, act_lut);

    float raw_outputs[NN_OUTPUT_SIZE];

    if (h2_size > 0) {
        // expert_values already computed above (hoisted so the H1 path reaches
        // all net sizes); the legacy expert_hidden below reuses them.

        // Compute router features for gate (separate from expert features if configured)
        // If router_input_size > 0, compute router-specific features for gate routing
        // Otherwise, reuse expert_values directly (backward compatible, no copy)
        float router_values_buf[NN_MAX_EXPERT_FEATURES] = {0};
        const float* router_values = expert_values;  // Default: reuse expert_values
        const int router_in_size = nn->router_input_size > 0 ? nn->router_input_size : nn->expert_input_size;
        if (nn->router_input_size > 0 && router_in_size > 0) {
            nn_compute_selected_expert_features(
                nn->router_feature_ids, router_in_size, state, perspective, router_values_buf);
            router_values = router_values_buf;
        }

        // Compute expert hidden layer if enabled
        float expert_hidden[NN_EXPERT_HIDDEN_SIZE] = {0};
        if (nn->expert_hidden_size > 0 && nn->expert_input_size > 0) {
            // Expert input -> Expert hidden (small dense layer)
            for (int eh = 0; eh < nn->expert_hidden_size; eh++) {
                float sum = nn->expert_biases[eh];
                for (int ei = 0; ei < nn->expert_input_size; ei++) {
                    sum += expert_values[ei] * nn->expert_weights[ei][eh];
                }
                // Clipped ReLU
                expert_hidden[eh] = (sum > 0.0f) ? ((sum < ACTIVATION_CAP) ? sum : ACTIVATION_CAP) : 0.0f;
            }
        }

        // Two-layer network: compute hidden2 layer with 4-way ILP
        float hidden2[NN_MAX_HIDDEN2_SIZE];

        // Chain-resident post-h1 weights/biases (flat row-major, exact sizes).
        const nn_weight_t* h2_w = nn_h2_weights(nn);   // [h2 × h1]
        const nn_accum_t*  h2_b = nn_h2_biases(nn);

        // Sparse-input h1->h2 when this layer has the transposed layout (plan
        // section 9). This is the dominant GEMV of a shipped two-layer model and
        // the reason the layout exists: 2.34x at fox's 256x96.
        //
        // It is refused when the legacy expert-hidden path is live, because
        // that adds a second term to the h2 PRE-activation and the sparse
        // kernel activates the buffer itself. Section 2 of the plan refuses the
        // same path for quantization, for the same structural reason. Nothing
        // shipped carries one: fox projects its experts into h1 instead.
        const float* h2_wt = (nn->expert_hidden_size == 0)
            ? dense_chain_sparse_weights(nn->dense_chain, 1) : nullptr;
        if (h2_wt) {
            apply_dense_layer_sparse(hidden1, h1_size, h2_wt, h2_b, h2_size, hidden2,
                                     nn->hidden_activation, act_lut);
        } else {

        // 8-way ILP with deferred horizontal reduction via transpose-reduce.
        // The inner loop uses 8 independent SIMD accumulators (loads h1 once per 8 weight rows).
        // Instead of 8 individual ReduceSum calls, we use ReduceSum4 which transposes
        // 4 accumulators and does a single vertical add tree.
        int jj = 0;
        const hn::ScalableTag<float> df4;  // tag for ReduceSum4 output (4 floats)
        (void)df4;
        for (; jj + 8 <= h2_size; jj += 8) {
            auto acc0 = hn::Zero(df), acc1 = hn::Zero(df);
            auto acc2 = hn::Zero(df), acc3 = hn::Zero(df);
            auto acc4 = hn::Zero(df), acc5 = hn::Zero(df);
            auto acc6 = hn::Zero(df), acc7 = hn::Zero(df);

            const nn_weight_t* row0 = &h2_w[(jj+0) * h1_size];
            const nn_weight_t* row1 = &h2_w[(jj+1) * h1_size];
            const nn_weight_t* row2 = &h2_w[(jj+2) * h1_size];
            const nn_weight_t* row3 = &h2_w[(jj+3) * h1_size];
            const nn_weight_t* row4 = &h2_w[(jj+4) * h1_size];
            const nn_weight_t* row5 = &h2_w[(jj+5) * h1_size];
            const nn_weight_t* row6 = &h2_w[(jj+6) * h1_size];
            const nn_weight_t* row7 = &h2_w[(jj+7) * h1_size];

            size_t i = 0;
            for (; i + NF <= (size_t)h1_size; i += NF) {
                auto h1 = hn::LoadU(df, &hidden1[i]);
                acc0 = hn::MulAdd(h1, hn::LoadU(df, &row0[i]), acc0);
                acc1 = hn::MulAdd(h1, hn::LoadU(df, &row1[i]), acc1);
                acc2 = hn::MulAdd(h1, hn::LoadU(df, &row2[i]), acc2);
                acc3 = hn::MulAdd(h1, hn::LoadU(df, &row3[i]), acc3);
                acc4 = hn::MulAdd(h1, hn::LoadU(df, &row4[i]), acc4);
                acc5 = hn::MulAdd(h1, hn::LoadU(df, &row5[i]), acc5);
                acc6 = hn::MulAdd(h1, hn::LoadU(df, &row6[i]), acc6);
                acc7 = hn::MulAdd(h1, hn::LoadU(df, &row7[i]), acc7);
            }

            // Deferred horizontal reduction: transpose 4 accumulators + vertical add
            float sums_lo[4], sums_hi[4];
            ReduceSum4(df, acc0, acc1, acc2, acc3, sums_lo);
            ReduceSum4(df, acc4, acc5, acc6, acc7, sums_hi);

            float sum0 = h2_b[jj]   + sums_lo[0];
            float sum1 = h2_b[jj+1] + sums_lo[1];
            float sum2 = h2_b[jj+2] + sums_lo[2];
            float sum3 = h2_b[jj+3] + sums_lo[3];
            float sum4 = h2_b[jj+4] + sums_hi[0];
            float sum5 = h2_b[jj+5] + sums_hi[1];
            float sum6 = h2_b[jj+6] + sums_hi[2];
            float sum7 = h2_b[jj+7] + sums_hi[3];

            for (; i < (size_t)h1_size; i++) {
                float h = hidden1[i];
                sum0 += h * row0[i];
                sum1 += h * row1[i];
                sum2 += h * row2[i];
                sum3 += h * row3[i];
                sum4 += h * row4[i];
                sum5 += h * row5[i];
                sum6 += h * row6[i];
                sum7 += h * row7[i];
            }

            for (int eh = 0; eh < nn->expert_hidden_size; eh++) {
                float e = expert_hidden[eh];
                sum0 += e * nn->hidden2_weights_expert[jj][eh];
                sum1 += e * nn->hidden2_weights_expert[jj+1][eh];
                sum2 += e * nn->hidden2_weights_expert[jj+2][eh];
                sum3 += e * nn->hidden2_weights_expert[jj+3][eh];
                sum4 += e * nn->hidden2_weights_expert[jj+4][eh];
                sum5 += e * nn->hidden2_weights_expert[jj+5][eh];
                sum6 += e * nn->hidden2_weights_expert[jj+6][eh];
                sum7 += e * nn->hidden2_weights_expert[jj+7][eh];
            }

            hidden2[jj]   = (sum0 > 0.0f) ? ((sum0 < ACTIVATION_CAP) ? sum0 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+1] = (sum1 > 0.0f) ? ((sum1 < ACTIVATION_CAP) ? sum1 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+2] = (sum2 > 0.0f) ? ((sum2 < ACTIVATION_CAP) ? sum2 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+3] = (sum3 > 0.0f) ? ((sum3 < ACTIVATION_CAP) ? sum3 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+4] = (sum4 > 0.0f) ? ((sum4 < ACTIVATION_CAP) ? sum4 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+5] = (sum5 > 0.0f) ? ((sum5 < ACTIVATION_CAP) ? sum5 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+6] = (sum6 > 0.0f) ? ((sum6 < ACTIVATION_CAP) ? sum6 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+7] = (sum7 > 0.0f) ? ((sum7 < ACTIVATION_CAP) ? sum7 : ACTIVATION_CAP) : 0.0f;
        }
        // 4-way ILP remainder (for h2_size not divisible by 8)
        for (; jj + 4 <= h2_size; jj += 4) {
            auto acc0 = hn::Zero(df), acc1 = hn::Zero(df);
            auto acc2 = hn::Zero(df), acc3 = hn::Zero(df);

            const nn_weight_t* row0 = &h2_w[(jj+0) * h1_size];
            const nn_weight_t* row1 = &h2_w[(jj+1) * h1_size];
            const nn_weight_t* row2 = &h2_w[(jj+2) * h1_size];
            const nn_weight_t* row3 = &h2_w[(jj+3) * h1_size];

            size_t i = 0;
            for (; i + NF <= (size_t)h1_size; i += NF) {
                auto h1 = hn::LoadU(df, &hidden1[i]);
                acc0 = hn::MulAdd(h1, hn::LoadU(df, &row0[i]), acc0);
                acc1 = hn::MulAdd(h1, hn::LoadU(df, &row1[i]), acc1);
                acc2 = hn::MulAdd(h1, hn::LoadU(df, &row2[i]), acc2);
                acc3 = hn::MulAdd(h1, hn::LoadU(df, &row3[i]), acc3);
            }

            float sums4[4];
            ReduceSum4(df, acc0, acc1, acc2, acc3, sums4);
            float sum0 = h2_b[jj]   + sums4[0];
            float sum1 = h2_b[jj+1] + sums4[1];
            float sum2 = h2_b[jj+2] + sums4[2];
            float sum3 = h2_b[jj+3] + sums4[3];

            for (; i < (size_t)h1_size; i++) {
                sum0 += hidden1[i] * row0[i];
                sum1 += hidden1[i] * row1[i];
                sum2 += hidden1[i] * row2[i];
                sum3 += hidden1[i] * row3[i];
            }

            for (int eh = 0; eh < nn->expert_hidden_size; eh++) {
                sum0 += expert_hidden[eh] * nn->hidden2_weights_expert[jj][eh];
                sum1 += expert_hidden[eh] * nn->hidden2_weights_expert[jj+1][eh];
                sum2 += expert_hidden[eh] * nn->hidden2_weights_expert[jj+2][eh];
                sum3 += expert_hidden[eh] * nn->hidden2_weights_expert[jj+3][eh];
            }

            hidden2[jj]   = (sum0 > 0.0f) ? ((sum0 < ACTIVATION_CAP) ? sum0 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+1] = (sum1 > 0.0f) ? ((sum1 < ACTIVATION_CAP) ? sum1 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+2] = (sum2 > 0.0f) ? ((sum2 < ACTIVATION_CAP) ? sum2 : ACTIVATION_CAP) : 0.0f;
            hidden2[jj+3] = (sum3 > 0.0f) ? ((sum3 < ACTIVATION_CAP) ? sum3 : ACTIVATION_CAP) : 0.0f;
        }
        // Handle remaining h2 neurons
        for (; jj < h2_size; jj++) {
            const nn_weight_t* row = &h2_w[jj * h1_size];
            auto acc = hn::Zero(df);
            size_t i = 0;
            for (; i + NF <= (size_t)h1_size; i += NF) {
                auto h1 = hn::LoadU(df, &hidden1[i]);
                acc = hn::MulAdd(h1, hn::LoadU(df, &row[i]), acc);
            }
            float sum = h2_b[jj] + hn::ReduceSum(df, acc);
            for (; i < (size_t)h1_size; i++) {
                sum += hidden1[i] * row[i];
            }
            // Add expert hidden contribution
            for (int eh = 0; eh < nn->expert_hidden_size; eh++) {
                sum += expert_hidden[eh] * nn->hidden2_weights_expert[jj][eh];
            }
            // Clipped ReLU
            hidden2[jj] = (sum > 0.0f) ? ((sum < ACTIVATION_CAP) ? sum : ACTIVATION_CAP) : 0.0f;
        }
        }  // end of the dense h1->h2 arm

        // Compute output layer
        if (nn->moe_num_experts >= 2) {
            // ================================================================
            // Mixture-of-Experts forward pass (INFERENCE MODE)
            // Uses moe_inference_top_k for sparse selection (hard gating)
            // Each head replaces h2: h1 + expert_hidden → head_k → output_k
            // Gate uses expert_hidden for routing
            // ================================================================
            const int K = nn->moe_num_experts;
            // For inference: use inference_top_k (0 means fall back to moe_top_k)
            const int inference_k = nn->moe_inference_top_k > 0 ? nn->moe_inference_top_k : nn->moe_top_k;
            const int raw_top_k = inference_k > 0 ? inference_k : K;
            // Clamp top_k to valid range [1, K]
            const int top_k = raw_top_k > K ? K : (raw_top_k < 1 ? 1 : raw_top_k);
            const int exp_h = nn->expert_hidden_size;

            if (nn->moe_router_mode == 1) {
                // Hard-coded routing: evaluate rules, first match wins
                int selected_expert = nn->moe_default_expert;
                for (int r = 0; r < nn->moe_num_rules; r++) {
                    if (nn_evaluate_routing_rule(&nn->moe_rules[r], router_values)) {
                        selected_expert = nn->moe_rules[r].expert;
                        break;
                    }
                }

                // Compute single head output with SIMD (4-way ILP for h1 dimension)
                float head_hidden[NN_MAX_MOE_H2_SIZE];
                const int sel = selected_expert;
                int jj = 0;
                for (; jj + 4 <= h2_size; jj += 4) {
                    auto acc0 = hn::Zero(df);
                    auto acc1 = hn::Zero(df);
                    auto acc2 = hn::Zero(df);
                    auto acc3 = hn::Zero(df);

                    size_t idx = 0;
                    for (; idx + NF <= (size_t)h1_size; idx += NF) {
                        auto h1 = hn::LoadU(df, &hidden1[idx]);
                        acc0 = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[sel][jj][idx]), acc0);
                        acc1 = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[sel][jj+1][idx]), acc1);
                        acc2 = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[sel][jj+2][idx]), acc2);
                        acc3 = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[sel][jj+3][idx]), acc3);
                    }

                    float sum0 = nn->moe_head_biases[sel][jj]   + hn::ReduceSum(df, acc0);
                    float sum1 = nn->moe_head_biases[sel][jj+1] + hn::ReduceSum(df, acc1);
                    float sum2 = nn->moe_head_biases[sel][jj+2] + hn::ReduceSum(df, acc2);
                    float sum3 = nn->moe_head_biases[sel][jj+3] + hn::ReduceSum(df, acc3);

                    // Scalar remainder for h1 dimension
                    for (; idx < (size_t)h1_size; idx++) {
                        sum0 += hidden1[idx] * nn->moe_h1_weights[sel][jj][idx];
                        sum1 += hidden1[idx] * nn->moe_h1_weights[sel][jj+1][idx];
                        sum2 += hidden1[idx] * nn->moe_h1_weights[sel][jj+2][idx];
                        sum3 += hidden1[idx] * nn->moe_h1_weights[sel][jj+3][idx];
                    }

                    // Expert hidden contribution (small, keep scalar)
                    for (int e = 0; e < exp_h; e++) {
                        sum0 += expert_hidden[e] * nn->moe_expert_weights[sel][jj][e];
                        sum1 += expert_hidden[e] * nn->moe_expert_weights[sel][jj+1][e];
                        sum2 += expert_hidden[e] * nn->moe_expert_weights[sel][jj+2][e];
                        sum3 += expert_hidden[e] * nn->moe_expert_weights[sel][jj+3][e];
                    }

                    // Clipped ReLU
                    head_hidden[jj]   = (sum0 > 0.0f) ? ((sum0 < ACTIVATION_CAP) ? sum0 : ACTIVATION_CAP) : 0.0f;
                    head_hidden[jj+1] = (sum1 > 0.0f) ? ((sum1 < ACTIVATION_CAP) ? sum1 : ACTIVATION_CAP) : 0.0f;
                    head_hidden[jj+2] = (sum2 > 0.0f) ? ((sum2 < ACTIVATION_CAP) ? sum2 : ACTIVATION_CAP) : 0.0f;
                    head_hidden[jj+3] = (sum3 > 0.0f) ? ((sum3 < ACTIVATION_CAP) ? sum3 : ACTIVATION_CAP) : 0.0f;
                }
                // Handle remaining h2 neurons
                for (; jj < h2_size; jj++) {
                    auto acc_s = hn::Zero(df);
                    size_t idx = 0;
                    for (; idx + NF <= (size_t)h1_size; idx += NF) {
                        auto h1 = hn::LoadU(df, &hidden1[idx]);
                        acc_s = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[sel][jj][idx]), acc_s);
                    }
                    float sum = nn->moe_head_biases[sel][jj] + hn::ReduceSum(df, acc_s);
                    for (; idx < (size_t)h1_size; idx++) {
                        sum += hidden1[idx] * nn->moe_h1_weights[sel][jj][idx];
                    }
                    for (int e = 0; e < exp_h; e++) {
                        sum += expert_hidden[e] * nn->moe_expert_weights[sel][jj][e];
                    }
                    head_hidden[jj] = (sum > 0.0f) ? ((sum < ACTIVATION_CAP) ? sum : ACTIVATION_CAP) : 0.0f;
                }

                // Output layer with SIMD dot products
                for (int o = 0; o < NN_OUTPUT_SIZE; o++) {
                    // A MoE head carries only the slots MXOE stores, so a slot
                    // past the probability block is zero here as surely as an
                    // inactive one: there is no weight plane to read.
                    if (o >= NN_PROB_OUTPUT_SIZE ||
                        !ogx::nn::output_active(nn->num_outputs, o)) {
                        raw_outputs[o] = 0.0f;
                        continue;
                    }
                    auto acc_o = hn::Zero(df);
                    size_t oj = 0;
                    for (; oj + NF <= (size_t)h2_size; oj += NF) {
                        auto hh = hn::LoadU(df, &head_hidden[oj]);
                        acc_o = hn::MulAdd(hh, hn::LoadU(df, &nn->moe_output_weights[sel][o][oj]), acc_o);
                    }
                    float logit = nn->moe_output_biases[sel][o] + hn::ReduceSum(df, acc_o);
                    for (; oj < (size_t)h2_size; oj++) {
                        logit += head_hidden[oj] * nn->moe_output_weights[sel][o][oj];
                    }
                    raw_outputs[o] = apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, o), logit, act_lut);
                }
            } else {
            // Step 1: Compute gate logits from router_values
            // If gate_hidden_size > 0: router_features → gate_hidden (ReLU) → logits
            // Otherwise: router_features → logits (direct linear)
            // Note: router_values uses router_feature_ids if router_input_size > 0,
            //       otherwise falls back to expert_values (backward compatible)
            float gate_logits[NN_MAX_MOE_EXPERTS];
            const int gate_hidden_size = nn->moe_gate_hidden_size;
            const float temp = nn->moe_gate_temperature > 0.0f ? nn->moe_gate_temperature : 1.0f;
            if (gate_hidden_size > 0) {
                // Gate with hidden layer
                float gate_hidden[NN_MAX_MOE_GATE_HIDDEN];
                for (int gh = 0; gh < gate_hidden_size; gh++) {
                    float sum = nn->moe_gate_h1_biases[gh];
                    for (int ri = 0; ri < router_in_size; ri++) {
                        sum += router_values[ri] * nn->moe_gate_h1_weights[gh][ri];
                    }
                    gate_hidden[gh] = sum > 0.0f ? sum : 0.0f;  // ReLU
                }
                for (int k = 0; k < K; k++) {
                    float logit = nn->moe_gate_out_biases[k];
                    for (int gh = 0; gh < gate_hidden_size; gh++) {
                        logit += gate_hidden[gh] * nn->moe_gate_out_weights[k][gh];
                    }
                    gate_logits[k] = logit / temp;
                }
            } else {
                // Direct linear gate (legacy)
                for (int k = 0; k < K; k++) {
                    float logit = nn->moe_gate_biases[k];
                    for (int ri = 0; ri < router_in_size; ri++) {
                        logit += router_values[ri] * nn->moe_gate_weights[k][ri];
                    }
                    gate_logits[k] = logit / temp;
                }
            }

            // Step 2: Top-k selection (find indices of top_k largest logits)
            int selected[NN_MAX_MOE_EXPERTS];
            for (int i = 0; i < K; i++) selected[i] = i;  // Initialize with all indices
            // Simple partial sort: move top_k largest to front
            for (int i = 0; i < top_k; i++) {
                int max_idx = i;
                for (int j = i + 1; j < K; j++) {
                    if (gate_logits[selected[j]] > gate_logits[selected[max_idx]]) {
                        max_idx = j;
                    }
                }
                if (max_idx != i) {
                    int tmp = selected[i];
                    selected[i] = selected[max_idx];
                    selected[max_idx] = tmp;
                }
            }

            // Step 3: Softmax over selected experts only (with overflow protection)
            float gate_weights[NN_MAX_MOE_EXPERTS] = {0};
            float max_logit = gate_logits[selected[0]];
            for (int i = 1; i < top_k; i++) {
                if (gate_logits[selected[i]] > max_logit) max_logit = gate_logits[selected[i]];
            }
            float sum_exp = 0.0f;
            for (int i = 0; i < top_k; i++) {
                // Clamp exponent to prevent overflow/underflow (exp(-88) ≈ 0, exp(88) ≈ inf)
                float exp_arg = gate_logits[selected[i]] - max_logit;
                if (exp_arg < -88.0f) exp_arg = -88.0f;
                float w = expf(exp_arg);
                gate_weights[selected[i]] = w;
                sum_exp += w;
            }
            for (int i = 0; i < top_k; i++) {
                gate_weights[selected[i]] /= sum_exp;
            }

            // Step 4: Compute selected heads' outputs with SIMD
            // Each head: h1 + expert_hidden → head_hidden → output
            float head_outputs[NN_MAX_MOE_EXPERTS][NN_OUTPUT_SIZE];
            for (int i = 0; i < top_k; i++) {
                int k = selected[i];

                // Head hidden: h1 + expert_hidden → head_k[h2_size] (4-way ILP)
                float head_hidden[NN_MAX_MOE_H2_SIZE];
                int jj = 0;
                for (; jj + 4 <= h2_size; jj += 4) {
                    auto hacc0 = hn::Zero(df);
                    auto hacc1 = hn::Zero(df);
                    auto hacc2 = hn::Zero(df);
                    auto hacc3 = hn::Zero(df);

                    size_t idx = 0;
                    for (; idx + NF <= (size_t)h1_size; idx += NF) {
                        auto h1 = hn::LoadU(df, &hidden1[idx]);
                        hacc0 = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[k][jj][idx]), hacc0);
                        hacc1 = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[k][jj+1][idx]), hacc1);
                        hacc2 = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[k][jj+2][idx]), hacc2);
                        hacc3 = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[k][jj+3][idx]), hacc3);
                    }

                    float sum0 = nn->moe_head_biases[k][jj]   + hn::ReduceSum(df, hacc0);
                    float sum1 = nn->moe_head_biases[k][jj+1] + hn::ReduceSum(df, hacc1);
                    float sum2 = nn->moe_head_biases[k][jj+2] + hn::ReduceSum(df, hacc2);
                    float sum3 = nn->moe_head_biases[k][jj+3] + hn::ReduceSum(df, hacc3);

                    for (; idx < (size_t)h1_size; idx++) {
                        sum0 += hidden1[idx] * nn->moe_h1_weights[k][jj][idx];
                        sum1 += hidden1[idx] * nn->moe_h1_weights[k][jj+1][idx];
                        sum2 += hidden1[idx] * nn->moe_h1_weights[k][jj+2][idx];
                        sum3 += hidden1[idx] * nn->moe_h1_weights[k][jj+3][idx];
                    }

                    for (int e = 0; e < exp_h; e++) {
                        sum0 += expert_hidden[e] * nn->moe_expert_weights[k][jj][e];
                        sum1 += expert_hidden[e] * nn->moe_expert_weights[k][jj+1][e];
                        sum2 += expert_hidden[e] * nn->moe_expert_weights[k][jj+2][e];
                        sum3 += expert_hidden[e] * nn->moe_expert_weights[k][jj+3][e];
                    }

                    head_hidden[jj]   = (sum0 > 0.0f) ? ((sum0 < ACTIVATION_CAP) ? sum0 : ACTIVATION_CAP) : 0.0f;
                    head_hidden[jj+1] = (sum1 > 0.0f) ? ((sum1 < ACTIVATION_CAP) ? sum1 : ACTIVATION_CAP) : 0.0f;
                    head_hidden[jj+2] = (sum2 > 0.0f) ? ((sum2 < ACTIVATION_CAP) ? sum2 : ACTIVATION_CAP) : 0.0f;
                    head_hidden[jj+3] = (sum3 > 0.0f) ? ((sum3 < ACTIVATION_CAP) ? sum3 : ACTIVATION_CAP) : 0.0f;
                }
                for (; jj < h2_size; jj++) {
                    auto acc_s = hn::Zero(df);
                    size_t idx = 0;
                    for (; idx + NF <= (size_t)h1_size; idx += NF) {
                        auto h1 = hn::LoadU(df, &hidden1[idx]);
                        acc_s = hn::MulAdd(h1, hn::LoadU(df, &nn->moe_h1_weights[k][jj][idx]), acc_s);
                    }
                    float sum = nn->moe_head_biases[k][jj] + hn::ReduceSum(df, acc_s);
                    for (; idx < (size_t)h1_size; idx++) {
                        sum += hidden1[idx] * nn->moe_h1_weights[k][jj][idx];
                    }
                    for (int e = 0; e < exp_h; e++) {
                        sum += expert_hidden[e] * nn->moe_expert_weights[k][jj][e];
                    }
                    head_hidden[jj] = (sum > 0.0f) ? ((sum < ACTIVATION_CAP) ? sum : ACTIVATION_CAP) : 0.0f;
                }

                // Head output: head_hidden → output_k with SIMD
                for (int o = 0; o < NN_OUTPUT_SIZE; o++) {
                    if (o >= NN_PROB_OUTPUT_SIZE ||
                        !ogx::nn::output_active(nn->num_outputs, o)) {
                        head_outputs[k][o] = 0.0f;
                        continue;
                    }
                    auto acc_o = hn::Zero(df);
                    size_t oj = 0;
                    for (; oj + NF <= (size_t)h2_size; oj += NF) {
                        auto hh = hn::LoadU(df, &head_hidden[oj]);
                        acc_o = hn::MulAdd(hh, hn::LoadU(df, &nn->moe_output_weights[k][o][oj]), acc_o);
                    }
                    float logit = nn->moe_output_biases[k][o] + hn::ReduceSum(df, acc_o);
                    for (; oj < (size_t)h2_size; oj++) {
                        logit += head_hidden[oj] * nn->moe_output_weights[k][o][oj];
                    }
                    head_outputs[k][o] = apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, o), logit, act_lut);
                }
            }

            // Step 5: Weighted combination (only selected experts contribute)
            for (int o = 0; o < NN_OUTPUT_SIZE; o++) {
                if (!ogx::nn::output_active(nn->num_outputs, o)) {
                    raw_outputs[o] = 0.0f;
                    continue;
                }
                float combined = 0.0f;
                for (int i = 0; i < top_k; i++) {
                    int k = selected[i];
                    combined += gate_weights[k] * head_outputs[k][o];
                }
                raw_outputs[o] = combined;
            }
            } // end learned gate
        } else {
            // K=0 or K=1: Standard output from hidden2 (contiguous weight access)
            const nn_weight_t* out_w = nn_output_weights(nn);    // [h2 × nn_output_width]
            const nn_accum_t*  out_b = nn_output_biases(nn);
            const int ow = nn_output_width(nn);
            float logits[NN_OUTPUT_SIZE] = {};
            for (int k = 0; k < ow; k++) logits[k] = out_b[k];
            if (ow == ogx::nn::PROB_OUTPUT_SIZE) {
                for (int i = 0; i < h2_size; i++) {
                    float h = hidden2[i];
                    const nn_weight_t* w = &out_w[i * ogx::nn::PROB_OUTPUT_SIZE];
                    logits[0] += h * w[0]; logits[1] += h * w[1]; logits[2] += h * w[2];
                    logits[3] += h * w[3]; logits[4] += h * w[4];
                }
            } else {
                for (int i = 0; i < h2_size; i++) {
                    float h = hidden2[i];
                    const nn_weight_t* w = &out_w[(size_t)i * (size_t)ow];
                    for (int k = 0; k < ow; k++) logits[k] += h * w[k];
                }
            }
            for (int k = 0; k < NN_OUTPUT_SIZE; k++) {
                raw_outputs[k] = ogx::nn::output_active(nn->num_outputs, k)
                    ? apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, k), logits[k], act_lut) : 0.0f;
            }
        }
    } else {
        // Single-layer network: output directly from hidden1
        const nn_weight_t* out_w = nn_output_weights(nn);    // [h1 × nn_output_width]
        const nn_accum_t*  out_b = nn_output_biases(nn);
        const int ow = nn_output_width(nn);
        float logits[NN_OUTPUT_SIZE] = {};
        for (int k = 0; k < ow; k++) logits[k] = out_b[k];
        if (ow == ogx::nn::PROB_OUTPUT_SIZE) {
            for (int i = 0; i < h1_size; i++) {
                float h = hidden1[i];
                const nn_weight_t* w = &out_w[i * ogx::nn::PROB_OUTPUT_SIZE];
                logits[0] += h * w[0]; logits[1] += h * w[1]; logits[2] += h * w[2];
                logits[3] += h * w[3]; logits[4] += h * w[4];
            }
        } else {
            for (int i = 0; i < h1_size; i++) {
                float h = hidden1[i];
                const nn_weight_t* w = &out_w[(size_t)i * (size_t)ow];
                for (int k = 0; k < ow; k++) logits[k] += h * w[k];
            }
        }
        for (int k = 0; k < NN_OUTPUT_SIZE; k++) {
            raw_outputs[k] = ogx::nn::output_active(nn->num_outputs, k)
                ? apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, k), logits[k], act_lut) : 0.0f;
        }
    }

    // Convert to final probabilities with architectural constraints
    float final_probs[NN_OUTPUT_SIZE];
    ogx::nn::compute_final_probs_dispatch(raw_outputs, final_probs, nn->output_mode);

    // Store outputs if requested
    if (outputs) {
        for (int i = 0; i < NN_OUTPUT_SIZE; i++) {
            outputs[i] = final_probs[i];
        }
    }

    // Compute and store equity if requested
    if (equity) {
        *equity = equity_from_nn_output_with_mode(final_probs, nn->output_mode);
    }
}

// Wrapper for backward compatibility: returns 5 probabilities
void nn_forward_with_accumulator_impl(const NNEvalNetwork* nn, const NNAccumulator* accumulator,
                                       BoardState state, uint8_t perspective,
                                       float outputs[NN_OUTPUT_SIZE]) {
    nn_forward_from_accumulator_impl(nn, accumulator, state, perspective, outputs, nullptr);
}

// Wrapper for backward compatibility: returns equity only
void nn_forward_equity_impl(const NNEvalNetwork* nn, const NNAccumulator* accumulator,
                             BoardState state, uint8_t perspective,
                             float* equity) {
    nn_forward_from_accumulator_impl(nn, accumulator, state, perspective, nullptr, equity);
}

// ============================================================================
// Dense float input forward pass
// ============================================================================
//
// Used when nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT. The NNUE accumulator
// is bypassed entirely; hidden1 is computed as a plain dense GEMV from a float
// input vector. The post-hidden1 path mirrors nn_forward_impl (no expert / MoE
// support).
// Generic GEMV for a hidden->hidden dense layer.
// Weights are row-major [out_size x in_size] (out-major), i.e. row jj contains
// the in_size weights flowing into output unit jj. Bias and activation are
// applied in place.
//
// SIMD strategy mirrors the sparse h1->h2 kernel above (lines ~951-1097):
// register-blocked GEMV with 8-way / 4-way / scalar tiers over the output axis,
// each tier accumulating along the input axis via hn::MulAdd, with deferred
// horizontal reduction via ReduceSum4. Each input element is loaded once per
// 8-output block (8 weight rows reuse the same `in[i]` vector), maximizing
// memory bandwidth. Activation dispatch stays per-output scalar so all 6
// NN_ACT_* modes work without per-activation specialisation.
HWY_INLINE void apply_dense_layer(const float* HWY_RESTRICT in, int in_size,
                                  const nn_weight_t* HWY_RESTRICT weights,
                                  const nn_accum_t* HWY_RESTRICT biases,
                                  int out_size,
                                  float* HWY_RESTRICT out,
                                  uint8_t hidden_activation,
                                  const PiecewiseLut* lut = nullptr) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);

    int jj = 0;
    // 8-way ILP over outputs; SIMD over inputs; deferred horizontal reduction.
    for (; jj + 8 <= out_size; jj += 8) {
        auto acc0 = hn::Zero(df), acc1 = hn::Zero(df);
        auto acc2 = hn::Zero(df), acc3 = hn::Zero(df);
        auto acc4 = hn::Zero(df), acc5 = hn::Zero(df);
        auto acc6 = hn::Zero(df), acc7 = hn::Zero(df);

        const nn_weight_t* row0 = weights + (size_t)(jj + 0) * (size_t)in_size;
        const nn_weight_t* row1 = weights + (size_t)(jj + 1) * (size_t)in_size;
        const nn_weight_t* row2 = weights + (size_t)(jj + 2) * (size_t)in_size;
        const nn_weight_t* row3 = weights + (size_t)(jj + 3) * (size_t)in_size;
        const nn_weight_t* row4 = weights + (size_t)(jj + 4) * (size_t)in_size;
        const nn_weight_t* row5 = weights + (size_t)(jj + 5) * (size_t)in_size;
        const nn_weight_t* row6 = weights + (size_t)(jj + 6) * (size_t)in_size;
        const nn_weight_t* row7 = weights + (size_t)(jj + 7) * (size_t)in_size;

        size_t i = 0;
        for (; i + NF <= (size_t)in_size; i += NF) {
            auto x = hn::LoadU(df, &in[i]);
            acc0 = hn::MulAdd(x, hn::LoadU(df, &row0[i]), acc0);
            acc1 = hn::MulAdd(x, hn::LoadU(df, &row1[i]), acc1);
            acc2 = hn::MulAdd(x, hn::LoadU(df, &row2[i]), acc2);
            acc3 = hn::MulAdd(x, hn::LoadU(df, &row3[i]), acc3);
            acc4 = hn::MulAdd(x, hn::LoadU(df, &row4[i]), acc4);
            acc5 = hn::MulAdd(x, hn::LoadU(df, &row5[i]), acc5);
            acc6 = hn::MulAdd(x, hn::LoadU(df, &row6[i]), acc6);
            acc7 = hn::MulAdd(x, hn::LoadU(df, &row7[i]), acc7);
        }

        float sums_lo[4], sums_hi[4];
        ReduceSum4(df, acc0, acc1, acc2, acc3, sums_lo);
        ReduceSum4(df, acc4, acc5, acc6, acc7, sums_hi);

        float sum0 = biases[jj + 0] + sums_lo[0];
        float sum1 = biases[jj + 1] + sums_lo[1];
        float sum2 = biases[jj + 2] + sums_lo[2];
        float sum3 = biases[jj + 3] + sums_lo[3];
        float sum4 = biases[jj + 4] + sums_hi[0];
        float sum5 = biases[jj + 5] + sums_hi[1];
        float sum6 = biases[jj + 6] + sums_hi[2];
        float sum7 = biases[jj + 7] + sums_hi[3];

        for (; i < (size_t)in_size; i++) {
            float x = in[i];
            sum0 += x * row0[i];
            sum1 += x * row1[i];
            sum2 += x * row2[i];
            sum3 += x * row3[i];
            sum4 += x * row4[i];
            sum5 += x * row5[i];
            sum6 += x * row6[i];
            sum7 += x * row7[i];
        }

        out[jj + 0] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum0, lut);
        out[jj + 1] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum1, lut);
        out[jj + 2] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum2, lut);
        out[jj + 3] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum3, lut);
        out[jj + 4] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum4, lut);
        out[jj + 5] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum5, lut);
        out[jj + 6] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum6, lut);
        out[jj + 7] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum7, lut);
    }
    // 4-way ILP remainder (out_size not divisible by 8).
    for (; jj + 4 <= out_size; jj += 4) {
        auto acc0 = hn::Zero(df), acc1 = hn::Zero(df);
        auto acc2 = hn::Zero(df), acc3 = hn::Zero(df);

        const nn_weight_t* row0 = weights + (size_t)(jj + 0) * (size_t)in_size;
        const nn_weight_t* row1 = weights + (size_t)(jj + 1) * (size_t)in_size;
        const nn_weight_t* row2 = weights + (size_t)(jj + 2) * (size_t)in_size;
        const nn_weight_t* row3 = weights + (size_t)(jj + 3) * (size_t)in_size;

        size_t i = 0;
        for (; i + NF <= (size_t)in_size; i += NF) {
            auto x = hn::LoadU(df, &in[i]);
            acc0 = hn::MulAdd(x, hn::LoadU(df, &row0[i]), acc0);
            acc1 = hn::MulAdd(x, hn::LoadU(df, &row1[i]), acc1);
            acc2 = hn::MulAdd(x, hn::LoadU(df, &row2[i]), acc2);
            acc3 = hn::MulAdd(x, hn::LoadU(df, &row3[i]), acc3);
        }

        float sums4[4];
        ReduceSum4(df, acc0, acc1, acc2, acc3, sums4);
        float sum0 = biases[jj + 0] + sums4[0];
        float sum1 = biases[jj + 1] + sums4[1];
        float sum2 = biases[jj + 2] + sums4[2];
        float sum3 = biases[jj + 3] + sums4[3];

        for (; i < (size_t)in_size; i++) {
            float x = in[i];
            sum0 += x * row0[i];
            sum1 += x * row1[i];
            sum2 += x * row2[i];
            sum3 += x * row3[i];
        }

        out[jj + 0] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum0, lut);
        out[jj + 1] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum1, lut);
        out[jj + 2] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum2, lut);
        out[jj + 3] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum3, lut);
    }
    // Scalar-output remainder (≤3 outputs left).
    for (; jj < out_size; jj++) {
        const nn_weight_t* w_row = weights + (size_t)jj * (size_t)in_size;
        auto acc = hn::Zero(df);
        size_t i = 0;
        for (; i + NF <= (size_t)in_size; i += NF) {
            acc = hn::MulAdd(hn::LoadU(df, &in[i]),
                             hn::LoadU(df, &w_row[i]), acc);
        }
        float sum = biases[jj] + hn::ReduceSum(df, acc);
        for (; i < (size_t)in_size; i++) {
            sum += in[i] * w_row[i];
        }
        out[jj] = ogx::nn::apply_hidden_act_scalar(hidden_activation, sum, lut);
    }
}

// ============================================================================
// Quantized storage, float arithmetic (mode F)
// ============================================================================
//
// Stage 3 of docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md. ONE kernel serves all three
// mode-F widths, because the only thing the width changes is the load: the
// stored int16 / int8 / fp16 is widened to float in registers and everything
// after it - the accumulation, the bias, the activation - is apply_dense_layer's
// own float arithmetic, in the same 8/4/1-way shape. So the error is weight
// rounding and nothing else: no activation error term, no requantizer and no
// overflow question at any width or layer width (plan section 3.2).
//
// The scale is applied ONCE per output, after the whole dot product, which is
// why the bias is added last rather than folded into the stored integers.

template <class DF>
HWY_INLINE hn::Vec<DF> QWidenLoad(DF df, const int16_t* HWY_RESTRICT p) {
    const hn::Rebind<int16_t, DF> d16;
    const hn::Rebind<int32_t, DF> d32;
    return hn::ConvertTo(df, hn::PromoteTo(d32, hn::LoadU(d16, p)));
}
template <class DF>
HWY_INLINE hn::Vec<DF> QWidenLoad(DF df, const int8_t* HWY_RESTRICT p) {
    const hn::Rebind<int8_t, DF> d8;
    const hn::Rebind<int16_t, DF> d16;
    const hn::Rebind<int32_t, DF> d32;
    return hn::ConvertTo(df, hn::PromoteTo(d32, hn::PromoteTo(d16, hn::LoadU(d8, p))));
}
// fp16 is stored as its IEEE binary16 bit pattern (dense_chain.hpp), which is
// what hwy::float16_t is; the cast is the same type pun the OGXF reader makes
// over the file's own bytes.
template <class DF>
HWY_INLINE hn::Vec<DF> QWidenLoad(DF df, const uint16_t* HWY_RESTRICT p) {
    const hn::Rebind<hwy::float16_t, DF> dh;
    return hn::PromoteTo(df, hn::LoadU(dh, reinterpret_cast<const hwy::float16_t*>(p)));
}

HWY_INLINE float QWidenScalar(int16_t v) { return (float)v; }
HWY_INLINE float QWidenScalar(int8_t v)  { return (float)v; }
HWY_INLINE float QWidenScalar(uint16_t v) {
    hwy::float16_t h;
    memcpy(&h, &v, sizeof(h));
    return (float)hwy::F32FromF16(h);
}

template <typename QW>
HWY_INLINE void apply_dense_layer_qf(const float* HWY_RESTRICT in, int in_size,
                                     const QW* HWY_RESTRICT weights,
                                     const nn_accum_t* HWY_RESTRICT biases,
                                     float inv_scale,
                                     int out_size,
                                     float* HWY_RESTRICT out,
                                     uint8_t hidden_activation,
                                     const PiecewiseLut* lut = nullptr) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);

    int jj = 0;
    for (; jj + 8 <= out_size; jj += 8) {
        auto acc0 = hn::Zero(df), acc1 = hn::Zero(df);
        auto acc2 = hn::Zero(df), acc3 = hn::Zero(df);
        auto acc4 = hn::Zero(df), acc5 = hn::Zero(df);
        auto acc6 = hn::Zero(df), acc7 = hn::Zero(df);

        const QW* row0 = weights + (size_t)(jj + 0) * (size_t)in_size;
        const QW* row1 = weights + (size_t)(jj + 1) * (size_t)in_size;
        const QW* row2 = weights + (size_t)(jj + 2) * (size_t)in_size;
        const QW* row3 = weights + (size_t)(jj + 3) * (size_t)in_size;
        const QW* row4 = weights + (size_t)(jj + 4) * (size_t)in_size;
        const QW* row5 = weights + (size_t)(jj + 5) * (size_t)in_size;
        const QW* row6 = weights + (size_t)(jj + 6) * (size_t)in_size;
        const QW* row7 = weights + (size_t)(jj + 7) * (size_t)in_size;

        size_t i = 0;
        for (; i + NF <= (size_t)in_size; i += NF) {
            auto x = hn::LoadU(df, &in[i]);
            acc0 = hn::MulAdd(x, QWidenLoad(df, &row0[i]), acc0);
            acc1 = hn::MulAdd(x, QWidenLoad(df, &row1[i]), acc1);
            acc2 = hn::MulAdd(x, QWidenLoad(df, &row2[i]), acc2);
            acc3 = hn::MulAdd(x, QWidenLoad(df, &row3[i]), acc3);
            acc4 = hn::MulAdd(x, QWidenLoad(df, &row4[i]), acc4);
            acc5 = hn::MulAdd(x, QWidenLoad(df, &row5[i]), acc5);
            acc6 = hn::MulAdd(x, QWidenLoad(df, &row6[i]), acc6);
            acc7 = hn::MulAdd(x, QWidenLoad(df, &row7[i]), acc7);
        }

        float sums_lo[4], sums_hi[4];
        ReduceSum4(df, acc0, acc1, acc2, acc3, sums_lo);
        ReduceSum4(df, acc4, acc5, acc6, acc7, sums_hi);

        float dot0 = sums_lo[0], dot1 = sums_lo[1], dot2 = sums_lo[2], dot3 = sums_lo[3];
        float dot4 = sums_hi[0], dot5 = sums_hi[1], dot6 = sums_hi[2], dot7 = sums_hi[3];

        for (; i < (size_t)in_size; i++) {
            float x = in[i];
            dot0 += x * QWidenScalar(row0[i]);
            dot1 += x * QWidenScalar(row1[i]);
            dot2 += x * QWidenScalar(row2[i]);
            dot3 += x * QWidenScalar(row3[i]);
            dot4 += x * QWidenScalar(row4[i]);
            dot5 += x * QWidenScalar(row5[i]);
            dot6 += x * QWidenScalar(row6[i]);
            dot7 += x * QWidenScalar(row7[i]);
        }

        out[jj + 0] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 0] + dot0 * inv_scale, lut);
        out[jj + 1] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 1] + dot1 * inv_scale, lut);
        out[jj + 2] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 2] + dot2 * inv_scale, lut);
        out[jj + 3] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 3] + dot3 * inv_scale, lut);
        out[jj + 4] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 4] + dot4 * inv_scale, lut);
        out[jj + 5] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 5] + dot5 * inv_scale, lut);
        out[jj + 6] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 6] + dot6 * inv_scale, lut);
        out[jj + 7] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 7] + dot7 * inv_scale, lut);
    }
    for (; jj + 4 <= out_size; jj += 4) {
        auto acc0 = hn::Zero(df), acc1 = hn::Zero(df);
        auto acc2 = hn::Zero(df), acc3 = hn::Zero(df);

        const QW* row0 = weights + (size_t)(jj + 0) * (size_t)in_size;
        const QW* row1 = weights + (size_t)(jj + 1) * (size_t)in_size;
        const QW* row2 = weights + (size_t)(jj + 2) * (size_t)in_size;
        const QW* row3 = weights + (size_t)(jj + 3) * (size_t)in_size;

        size_t i = 0;
        for (; i + NF <= (size_t)in_size; i += NF) {
            auto x = hn::LoadU(df, &in[i]);
            acc0 = hn::MulAdd(x, QWidenLoad(df, &row0[i]), acc0);
            acc1 = hn::MulAdd(x, QWidenLoad(df, &row1[i]), acc1);
            acc2 = hn::MulAdd(x, QWidenLoad(df, &row2[i]), acc2);
            acc3 = hn::MulAdd(x, QWidenLoad(df, &row3[i]), acc3);
        }

        float sums4[4];
        ReduceSum4(df, acc0, acc1, acc2, acc3, sums4);
        float dot0 = sums4[0], dot1 = sums4[1], dot2 = sums4[2], dot3 = sums4[3];

        for (; i < (size_t)in_size; i++) {
            float x = in[i];
            dot0 += x * QWidenScalar(row0[i]);
            dot1 += x * QWidenScalar(row1[i]);
            dot2 += x * QWidenScalar(row2[i]);
            dot3 += x * QWidenScalar(row3[i]);
        }

        out[jj + 0] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 0] + dot0 * inv_scale, lut);
        out[jj + 1] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 1] + dot1 * inv_scale, lut);
        out[jj + 2] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 2] + dot2 * inv_scale, lut);
        out[jj + 3] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj + 3] + dot3 * inv_scale, lut);
    }
    for (; jj < out_size; jj++) {
        const QW* w_row = weights + (size_t)jj * (size_t)in_size;
        auto acc = hn::Zero(df);
        size_t i = 0;
        for (; i + NF <= (size_t)in_size; i += NF) {
            acc = hn::MulAdd(hn::LoadU(df, &in[i]), QWidenLoad(df, &w_row[i]), acc);
        }
        float dot = hn::ReduceSum(df, acc);
        for (; i < (size_t)in_size; i++) dot += in[i] * QWidenScalar(w_row[i]);
        out[jj] = ogx::nn::apply_hidden_act_scalar(hidden_activation, biases[jj] + dot * inv_scale, lut);
    }
}

// The sparse-input shape over quantized storage (plan stage 6c). Same kernel as
// apply_dense_layer_sparse, same nonzero list, one widening load in place of a
// float load, and the layer's scale applied once per output at the end.
//
// It exists because the two shipped decisions collide without it: a browser is
// SERVED the quantized bytes (stage 4) and a quantized chain got no sparse
// layout (stage 6b), so a quantized tab paid mode F's slowdown and lost the
// zero skipping as well. Measured on NEON at fox's 256x96 and the 0.34 density
// a real h1 runs at, against the fp32 dense kernel: quantized dense 0.52x,
// quantized sparse 1.42x. At the deep shapes it also overtakes the FLOAT sparse
// kernel (1024x512: 1.30x at int16 and 1.55x at fp16, against 1.12x fp32),
// because that kernel is memory-bound there and half the bytes is half the
// traffic.
//
// The accumulator starts at ZERO rather than at the bias, which is the one
// structural difference from the float kernel: the bias is in the output's
// units and the accumulator is in the weights', so it cannot be folded in.
template <typename QW>
HWY_INLINE void apply_dense_layer_qf_sparse(const float* HWY_RESTRICT in, int in_size,
                                            const QW* HWY_RESTRICT wt,
                                            const nn_accum_t* HWY_RESTRICT biases,
                                            float inv_scale,
                                            int out_size, float* HWY_RESTRICT out,
                                            uint8_t hidden_activation,
                                            const PiecewiseLut* lut = nullptr) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);
    const auto vs = hn::Set(df, inv_scale);

    int32_t idx[kSparseMaxIn];
    const size_t nnz = sparse_nonzero_indices(in, in_size, idx);

    const size_t O = (size_t)out_size;
    size_t j = 0;
    for (; j + 8 * NF <= O; j += 8 * NF) {
        auto a0 = hn::Zero(df), a1 = hn::Zero(df), a2 = hn::Zero(df), a3 = hn::Zero(df);
        auto a4 = hn::Zero(df), a5 = hn::Zero(df), a6 = hn::Zero(df), a7 = hn::Zero(df);
        for (size_t k = 0; k < nnz; k++) {
            const size_t i = (size_t)idx[k];
            const auto x = hn::Set(df, in[i]);
            const QW* HWY_RESTRICT r = wt + i * O + j;
            a0 = hn::MulAdd(x, QWidenLoad(df, r + 0 * NF), a0);
            a1 = hn::MulAdd(x, QWidenLoad(df, r + 1 * NF), a1);
            a2 = hn::MulAdd(x, QWidenLoad(df, r + 2 * NF), a2);
            a3 = hn::MulAdd(x, QWidenLoad(df, r + 3 * NF), a3);
            a4 = hn::MulAdd(x, QWidenLoad(df, r + 4 * NF), a4);
            a5 = hn::MulAdd(x, QWidenLoad(df, r + 5 * NF), a5);
            a6 = hn::MulAdd(x, QWidenLoad(df, r + 6 * NF), a6);
            a7 = hn::MulAdd(x, QWidenLoad(df, r + 7 * NF), a7);
        }
        hn::StoreU(hn::MulAdd(a0, vs, hn::LoadU(df, biases + j + 0 * NF)), df, out + j + 0 * NF);
        hn::StoreU(hn::MulAdd(a1, vs, hn::LoadU(df, biases + j + 1 * NF)), df, out + j + 1 * NF);
        hn::StoreU(hn::MulAdd(a2, vs, hn::LoadU(df, biases + j + 2 * NF)), df, out + j + 2 * NF);
        hn::StoreU(hn::MulAdd(a3, vs, hn::LoadU(df, biases + j + 3 * NF)), df, out + j + 3 * NF);
        hn::StoreU(hn::MulAdd(a4, vs, hn::LoadU(df, biases + j + 4 * NF)), df, out + j + 4 * NF);
        hn::StoreU(hn::MulAdd(a5, vs, hn::LoadU(df, biases + j + 5 * NF)), df, out + j + 5 * NF);
        hn::StoreU(hn::MulAdd(a6, vs, hn::LoadU(df, biases + j + 6 * NF)), df, out + j + 6 * NF);
        hn::StoreU(hn::MulAdd(a7, vs, hn::LoadU(df, biases + j + 7 * NF)), df, out + j + 7 * NF);
    }
    for (; j + NF <= O; j += NF) {
        auto a0 = hn::Zero(df);
        for (size_t k = 0; k < nnz; k++) {
            const size_t i = (size_t)idx[k];
            a0 = hn::MulAdd(hn::Set(df, in[i]), QWidenLoad(df, wt + i * O + j), a0);
        }
        hn::StoreU(hn::MulAdd(a0, vs, hn::LoadU(df, biases + j)), df, out + j);
    }
    for (; j < O; j++) {
        float s = 0.0f;
        for (size_t k = 0; k < nnz; k++) {
            const size_t i = (size_t)idx[k];
            s += in[i] * QWidenScalar(wt[i * O + j]);
        }
        out[j] = biases[j] + s * inv_scale;
    }
    // One buffer pass for the activation, so every mode and the per-network LUT
    // reach it through the one helper the other kernels use.
    apply_hidden_act_buffer(hidden_activation, out, out_size, lut);
}

// One hidden->hidden transition, float or quantized, chosen by the chain's own
// tier table. The single door the deep tail goes through, so a tier reaches
// every depth and both forward entry points at once.
HWY_INLINE void apply_hidden_layer_any(const DenseMlpChain* chain, int L,
                                       const float* HWY_RESTRICT in, int in_size,
                                       int out_size, float* HWY_RESTRICT out,
                                       uint8_t hact, const PiecewiseLut* lut) {
    if (!chain->quantized) {
        // Sparse-input first when this layer has the transposed layout: same
        // function, a third of the iterations (plan section 9). A null answer
        // is the ordinary case, not an error.
        const float* wt = dense_chain_sparse_weights(chain, L);
        if (wt) {
            apply_dense_layer_sparse(in, in_size, wt, chain->biases[L].data(),
                                     out_size, out, hact, lut);
            return;
        }
        apply_dense_layer(in, in_size, chain->weights[L].data(), chain->biases[L].data(),
                          out_size, out, hact, lut);
        return;
    }
    const nn_accum_t* b = chain->biases[L].data();
    const float inv = chain->weight_inv_scale[(size_t)L];
    // The transposed quantized layout when this layer has one, for the same
    // reason and under the same refusal as the float branch above.
    const void* qwt = dense_chain_sparse_qweights(chain, L);
    switch ((ogx::nn::QuantTier)chain->layer_tier[(size_t)L]) {
        case ogx::nn::QuantTier::I16F:
            if (qwt)
                apply_dense_layer_qf_sparse(in, in_size, (const int16_t*)qwt, b,
                                            inv, out_size, out, hact, lut);
            else
                apply_dense_layer_qf(in, in_size, chain->qweights16[(size_t)L].data(), b,
                                     inv, out_size, out, hact, lut);
            break;
        case ogx::nn::QuantTier::I8F:
            if (qwt)
                apply_dense_layer_qf_sparse(in, in_size, (const int8_t*)qwt, b,
                                            inv, out_size, out, hact, lut);
            else
                apply_dense_layer_qf(in, in_size, chain->qweights8[(size_t)L].data(), b,
                                     inv, out_size, out, hact, lut);
            break;
        case ogx::nn::QuantTier::F16:
            // fp16 carries its own exponent, so there is no scale to undo.
            if (qwt)
                apply_dense_layer_qf_sparse(in, in_size, (const uint16_t*)qwt, b,
                                            1.0f, out_size, out, hact, lut);
            else
                apply_dense_layer_qf(in, in_size, chain->qweights_f16[(size_t)L].data(), b,
                                     1.0f, out_size, out, hact, lut);
            break;
        default:
            // I8I (mode I) and FLOAT are refused at LOAD time, so a chain that
            // reaches here with one is a loader bug rather than a file. Zeroing
            // is the loud answer: every output collapses instead of one layer
            // being quietly skipped.
            for (int j = 0; j < out_size; j++) out[j] = 0.0f;
            break;
    }
}

void nn_forward_dense_impl(const NNEvalNetwork* nn,
                           const float* dense_input,
                           float* outputs, float* equity) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);

    // All dense layers (input -> h1 -> ... -> output) live in the heap-owned
    // chain. weights[0] / biases[0] = layer 0 (input -> h1). weights[i] /
    // biases[i] for i = 1..N-1 = hidden -> hidden (out-major layout).
    // weights[N] / biases[N] = final layer h_N -> output (input-major layout).
    const DenseMlpChain* chain = nn->dense_chain;
    if (!chain || chain->weights.empty() || chain->biases.empty() ||
        chain->biases[0].empty() || chain->num_hidden_layers == 0) {
        // Empty/malformed chain: zero outputs and bail.
        if (outputs) for (int i = 0; i < NN_OUTPUT_SIZE; i++) outputs[i] = 0.0f;
        if (equity) *equity = 0.0f;
        return;
    }

    const int N = (int)chain->num_hidden_layers;
    const int n_in = (int)chain->input_size;
    const int h1_size = chain->hidden_sizes[0];
    const int out_size = (int)chain->output_size;
    const nn_weight_t* layer0 = chain->weights[0].data();
    const float* h1_biases = chain->biases[0].data();

    // Per-network activation LUT (consulted only when an activation == PIECEWISE_LINEAR).
    const PiecewiseLut* act_lut =
        chain->activation_lut.x_starts.empty() ? nullptr : &chain->activation_lut;

    // Ping-pong stack buffers for the hidden chain. Sized to the chain's max
    // layer width (4096 floats = 16 KB each, 32 KB total) — generous bound
    // around the 256/512 widths shipped models use, up to the 2048 cap.
    float buf_a[NN_MAX_DENSE_LAYER_WIDTH];
    float buf_b[NN_MAX_DENSE_LAYER_WIDTH];
    float* hidden[2] = { buf_a, buf_b };
    int cur = 0;  // hidden[cur] holds the current activations

    // Layer 0 (input -> h1): SIMD MulAdd fast path. Layer 0 weights are
    // [input_size x h1_size] row-major (input-major), so the outer loop walks
    // input features and broadcasts each into a SIMD MulAdd over h1.
    {
        size_t j = 0;
        for (; j + NF <= (size_t)h1_size; j += NF) {
            hn::StoreU(hn::LoadU(df, &h1_biases[j]), df, &hidden[cur][j]);
        }
        for (; j < (size_t)h1_size; j++) {
            hidden[cur][j] = h1_biases[j];
        }
        for (int i = 0; i < n_in; i++) {
            float x = dense_input[i];
            if (x == 0.0f) continue;
            const nn_weight_t* w = layer0 + (size_t)i * (size_t)h1_size;
            const auto xv = hn::Set(df, x);
            size_t k = 0;
            for (; k + NF <= (size_t)h1_size; k += NF) {
                auto h = hn::LoadU(df, &hidden[cur][k]);
                auto wv = hn::LoadU(df, &w[k]);
                hn::StoreU(hn::MulAdd(xv, wv, h), df, &hidden[cur][k]);
            }
            for (; k < (size_t)h1_size; k++) {
                hidden[cur][k] += x * w[k];
            }
        }
        apply_hidden_act_buffer(nn->hidden_activation, hidden[cur], h1_size, act_lut);
    }
    int cur_size = h1_size;

    // Hidden -> hidden layers (i = 1..N-1): scalar GEMV via apply_dense_layer.
    // Each iteration consumes hidden[cur] and writes hidden[1 - cur].
    for (int i = 1; i < N; i++) {
        const int next_size = chain->hidden_sizes[i];
        apply_dense_layer(hidden[cur], cur_size,
                          chain->weights[i].data(), chain->biases[i].data(),
                          next_size, hidden[1 - cur], nn->hidden_activation, act_lut);
        cur = 1 - cur;
        cur_size = next_size;
    }

    // Final layer (i = N): h_N -> output. Input-major layout
    // [cur_size x out_size] so the GEMV runs outer over hidden inputs, inner
    // over outputs (matches the earlier unrolled-by-5 kernel).
    const nn_weight_t* w_final = chain->weights[N].data();
    const float* out_biases = chain->biases[N].data();
    float logits[NN_OUTPUT_SIZE] = {};
    const int logit_size = (out_size < NN_OUTPUT_SIZE) ? out_size : NN_OUTPUT_SIZE;
    for (int k = 0; k < logit_size; k++) logits[k] = out_biases[k];
    for (int i = 0; i < cur_size; i++) {
        float h = hidden[cur][i];
        const nn_weight_t* w = w_final + (size_t)i * (size_t)out_size;
        for (int k = 0; k < logit_size; k++) {
            logits[k] += h * w[k];
        }
    }

    float raw_outputs[NN_OUTPUT_SIZE];
    for (int k = 0; k < NN_OUTPUT_SIZE; k++) {
        if (k < logit_size && ogx::nn::output_active(nn->num_outputs, k)) {
            raw_outputs[k] = apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, k), logits[k], act_lut);
        } else {
            raw_outputs[k] = 0.0f;
        }
    }

    float final_probs[NN_OUTPUT_SIZE];
    ogx::nn::compute_final_probs_dispatch(raw_outputs, final_probs, nn->output_mode);

    if (outputs) {
        for (int i = 0; i < NN_OUTPUT_SIZE; i++) outputs[i] = final_probs[i];
    }
    if (equity) {
        *equity = equity_from_nn_output_with_mode(final_probs, nn->output_mode);
    }
}

// ============================================================================
// Deep (N > 2 hidden) sparse-NNUE forward tail
// ============================================================================
//
// Runs the interior hidden->hidden transitions and the output layer for a
// sparse-input network whose extra layers live in the heap chain. The caller
// supplies hidden layer 1's PRE-activation in `h1_pre`.
//
// This used to be a scalar triple loop sitting outside HWY_AFTER_NAMESPACE, so
// it got no SIMD dispatch at all and its inner reduction was a serial
// dependency chain on one accumulator, which GCC cannot vectorise without
// -ffast-math. It also ran BEFORE the tuned h1->h2 kernel could be reached, so
// every MAC in the net went scalar, not just the extra layer's. Measured on
// Aureus's 782->512->512->256->5 contact net: 1.18 GMAC/s against the 4.9-6.8
// GMAC/s the 2-layer and dense chains reach on the same machine.
//
// It now runs on apply_dense_layer, the same register-blocked GEMV the dense
// chain uses. Two notes on preserved behaviour:
//   - The activation LUT is deliberately NOT consulted, matching the previous
//     implementation exactly. No shipped model reaches here with a LUT (every
//     PIECEWISE_LINEAR import is DENSE_FLOAT), so this is dead ground rather
//     than a live inconsistency, but it is a real gap if a sparse deep net ever
//     carries an ACTL chunk.
//   - Summation order changes, so results are NOT bit-identical to the scalar
//     version. The training forward (nn_train.cpp) and the inference forward
//     both come through here, so the two still agree with each other, which is
//     the property that matters.
void nn_forward_sparse_deep_impl(const NNEvalNetwork* nn, const float* h1_pre,
                                 float outputs[NN_OUTPUT_SIZE], float** pre_store,
                                 float* raw_out) {
    const DenseMlpChain* chain = nn->dense_chain;
    const int N = (int)chain->num_hidden_layers;
    const uint8_t hact = nn->hidden_activation;

    // Ping-pong buffers over the interior hidden layers. Widths are bounded by
    // the chain's per-layer width guard (NN_MAX_DENSE_LAYER_WIDTH).
    float buf_a[NN_MAX_DENSE_LAYER_WIDTH];
    float buf_b[NN_MAX_DENSE_LAYER_WIDTH];
    float* cur = buf_a;
    float* nxt = buf_b;
    int cur_size = nn->hidden1_size;

    // Seed `cur` with hidden-layer-1 ACTIVATIONS (h1_pre is pre-activation).
    for (int i = 0; i < cur_size; i++) cur[i] = h1_pre[i];
    apply_hidden_act_buffer(hact, cur, cur_size, nullptr);

    // Interior transitions L=1..N-1: weights[L] is [out_size × in_size] out-major,
    // which is exactly apply_dense_layer's layout.
    for (int L = 1; L < N; L++) {
        const int in_size = cur_size;
        const int out_size = chain->hidden_sizes[L];
        const nn_weight_t* w = chain->weights[L].data();
        const nn_accum_t* b = chain->biases[L].data();

        if (pre_store) {
            // The backward pass differentiates against the PRE-activation, so
            // run the GEMV with a LINEAR activation to land the raw sums in
            // pre_store[L], then activate into `nxt` in a second pass. Only the
            // training path pays the extra pass. A quantized net never reaches
            // here: it is an inference-only artifact and carries no float `w`.
            apply_dense_layer(cur, in_size, w, b, out_size, pre_store[L],
                              NN_ACT_LINEAR, nullptr);
            for (int o = 0; o < out_size; o++) {
                nxt[o] = ogx::nn::apply_hidden_act_scalar(hact, pre_store[L][o]);
            }
        } else {
            apply_hidden_layer_any(chain, L, cur, in_size, out_size, nxt, hact, nullptr);
        }

        float* tmp = cur; cur = nxt; nxt = tmp;
        cur_size = out_size;
    }

    // Output layer L=N: weights[N] is [in × output_size] input-major, so the
    // GEMV runs outer over hidden inputs and inner over the (≤5) outputs. Same
    // shape as the dense chain's final layer; ~0.3% of the net's MACs.
    //
    // The stride is chain->output_size, which is how dense_chain_create_sparse_deep
    // allocates the layer. The scalar version hardcoded NN_OUTPUT_SIZE instead,
    // which is only the same number for the 5-output nets that actually reach
    // here; on a narrower chain it strode past its own rows and read biases[N]
    // out of bounds. Bounding by output_size (as nn_forward_dense_impl already
    // does) leaves every real model bit-for-bit unaffected.
    const nn_weight_t* out_w = chain->weights[N].data();
    const nn_accum_t* out_b = chain->biases[N].data();
    const int out_size = (int)chain->output_size;
    const int logit_size = (out_size < NN_OUTPUT_SIZE) ? out_size : NN_OUTPUT_SIZE;
    float logits[NN_OUTPUT_SIZE] = {};
    for (int j = 0; j < logit_size; j++) logits[j] = out_b[j];
    for (int i = 0; i < cur_size; i++) {
        const float h = cur[i];
        const nn_weight_t* w = out_w + (size_t)i * (size_t)out_size;
        for (int j = 0; j < logit_size; j++) logits[j] += h * w[j];
    }

    float raw_outputs[NN_OUTPUT_SIZE];
    for (int j = 0; j < NN_OUTPUT_SIZE; j++) {
        raw_outputs[j] = (j < logit_size && ogx::nn::output_active(nn->num_outputs, j))
                             ? ogx::nn::apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, j), logits[j])
                             : 0.0f;
    }
    if (raw_out) {
        for (int j = 0; j < NN_OUTPUT_SIZE; j++) raw_out[j] = raw_outputs[j];
    }
    ogx::nn::compute_final_probs_dispatch(raw_outputs, outputs, nn->output_mode);
}

// ============================================================================
// Accumulator SIMD implementations
// ============================================================================

// Compute accumulator from scratch using feature vector (SIMD version)
void nn_accumulator_refresh_impl(const NNEvalNetwork* nn, const NNFeatureVector* fv, NNAccumulator* acc) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);
    const int h1_size = nn->hidden1_size;
    acc->hidden1_size = h1_size;

    // Quantized layer 0: int16 weight rows into an int32 accumulator, which is
    // EXACT - the only error at this layer is the weight rounding itself, with
    // nothing accumulating on top of it, because feature counts are 1 (plan
    // section 3.1). |acc| <= 833 * 32767 = 27.3M against int32's 2.15e9, safe
    // by a factor of 79 at the absolute feature bound.
    if (nn_is_quantized(nn)) {
        const hn::ScalableTag<int32_t> di;
        const hn::Rebind<int16_t, decltype(di)> d16;
        const size_t NI = hn::Lanes(di);
        const DenseMlpChain* chain = nn->dense_chain;
        const int32_t* qb = chain->qbiases[0].data();
        const int16_t* w0 = chain->qweights16[0].data();

        size_t j = 0;
        for (; j + NI <= (size_t)h1_size; j += NI) {
            hn::StoreU(hn::LoadU(di, &qb[j]), di, &acc->qvalues[j]);
        }
        for (; j < (size_t)h1_size; j++) acc->qvalues[j] = qb[j];

        for (int k = 0; k < fv->num_active && k < NN_FEATURES; k++) {
            uint16_t idx = fv->feature_indices[k];
            if (idx >= (uint16_t)nn->input_size) continue;
            const int16_t* row = w0 + (size_t)idx * (size_t)h1_size;
            const int32_t c = (int32_t)fv->feature_counts[k];
            const auto cv = hn::Set(di, c);
            size_t i = 0;
            for (; i + NI <= (size_t)h1_size; i += NI) {
                auto a = hn::LoadU(di, &acc->qvalues[i]);
                auto w = hn::PromoteTo(di, hn::LoadU(d16, &row[i]));
                hn::StoreU(hn::Add(a, hn::Mul(w, cv)), di, &acc->qvalues[i]);
            }
            for (; i < (size_t)h1_size; i++) acc->qvalues[i] += (int32_t)row[i] * c;
        }
        acc->computed = 1;
        return;
    }

    // Start with biases using SIMD
    size_t j = 0;
    for (; j + NF <= (size_t)h1_size; j += NF) {
        hn::StoreU(hn::LoadU(df, &nn->biases[j]), df, &acc->values[j]);
    }
    for (; j < (size_t)h1_size; j++) {
        acc->values[j] = nn->biases[j];
    }

    // Feature-major accumulation with SIMD MulAdd
    for (int k = 0; k < fv->num_active && k < NN_FEATURES; k++) {
        uint16_t idx = fv->feature_indices[k];
        if (idx >= (uint16_t)nn->input_size) continue;
        const float* weight_row = nn_input_row(nn, idx);
        const auto count_v = hn::Set(df, (float)fv->feature_counts[k]);

        size_t j = 0;
        for (; j + NF <= (size_t)h1_size; j += NF) {
            auto acc_v = hn::LoadU(df, &acc->values[j]);
            auto w = hn::LoadU(df, &weight_row[j]);
            hn::StoreU(hn::MulAdd(w, count_v, acc_v), df, &acc->values[j]);
        }
        for (; j < (size_t)h1_size; j++) {
            acc->values[j] += weight_row[j] * (float)fv->feature_counts[k];
        }
    }

    acc->computed = 1;
}

// Update accumulator with weighted features (SIMD version)
// sign = 1.0f for add, -1.0f for subtract
void nn_accumulator_update_features_impl(const NNEvalNetwork* nn, NNAccumulator* acc,
                                          const uint16_t* indices, const uint8_t* counts,
                                          int num_features, float sign) {
    const hn::ScalableTag<float> df;
    const size_t NF = hn::Lanes(df);
    const int h1_size = nn->hidden1_size;

    // Quantized: integer add and subtract, so an incremental update is EXACTLY
    // equal to a refresh. The float path is not, since float addition does not
    // commute with subtraction.
    if (nn_is_quantized(nn)) {
        const hn::ScalableTag<int32_t> di;
        const hn::Rebind<int16_t, decltype(di)> d16;
        const size_t NI = hn::Lanes(di);
        const int16_t* w0 = nn->dense_chain->qweights16[0].data();
        const int32_t isign = (sign < 0.0f) ? -1 : 1;

        for (int k = 0; k < num_features && k < NN_MAX_DELTA_FEATURES; k++) {
            uint16_t idx = indices[k];
            if (idx >= (uint16_t)nn->input_size) continue;
            const int16_t* row = w0 + (size_t)idx * (size_t)h1_size;
            const int32_t d = isign * (int32_t)counts[k];
            const auto dv = hn::Set(di, d);
            size_t i = 0;
            for (; i + NI <= (size_t)h1_size; i += NI) {
                auto a = hn::LoadU(di, &acc->qvalues[i]);
                auto w = hn::PromoteTo(di, hn::LoadU(d16, &row[i]));
                hn::StoreU(hn::Add(a, hn::Mul(w, dv)), di, &acc->qvalues[i]);
            }
            for (; i < (size_t)h1_size; i++) acc->qvalues[i] += (int32_t)row[i] * d;
        }
        return;
    }

    for (int k = 0; k < num_features && k < NN_MAX_DELTA_FEATURES; k++) {
        uint16_t idx = indices[k];
        if (idx >= (uint16_t)nn->input_size) continue;
        const float* weight_row = nn_input_row(nn, idx);
        const auto delta_v = hn::Set(df, sign * (float)counts[k]);

        size_t j = 0;
        for (; j + NF <= (size_t)h1_size; j += NF) {
            auto acc_v = hn::LoadU(df, &acc->values[j]);
            auto w = hn::LoadU(df, &weight_row[j]);
            hn::StoreU(hn::MulAdd(w, delta_v, acc_v), df, &acc->values[j]);
        }
        for (; j < (size_t)h1_size; j++) {
            acc->values[j] += weight_row[j] * sign * (float)counts[k];
        }
    }
}

}  // namespace HWY_NAMESPACE
}  // namespace nn_eval
HWY_AFTER_NAMESPACE();

#if HWY_ONCE

namespace nn_eval {
HWY_EXPORT(nn_forward_impl);
HWY_EXPORT(nn_forward_with_accumulator_impl);
HWY_EXPORT(nn_forward_equity_impl);
HWY_EXPORT(nn_forward_dense_impl);
HWY_EXPORT(nn_forward_sparse_deep_impl);
HWY_EXPORT(nn_accumulator_refresh_impl);
HWY_EXPORT(nn_accumulator_update_features_impl);
HWY_EXPORT(sparse_min_out_impl);

// Dispatch wrappers - must be inside namespace for HWY_DYNAMIC_DISPATCH to work
inline void dispatch_forward(const NNEvalNetwork* nn, const NNFeatureVector* fv, float outputs[NN_OUTPUT_SIZE]) {
    HWY_DYNAMIC_DISPATCH(nn_forward_impl)(nn, fv, outputs);
}

inline void dispatch_forward_with_accumulator(const NNEvalNetwork* nn, const NNAccumulator* acc,
                                               BoardState state, uint8_t perspective,
                                               float outputs[NN_OUTPUT_SIZE]) {
    HWY_DYNAMIC_DISPATCH(nn_forward_with_accumulator_impl)(nn, acc, state, perspective, outputs);
}

inline void dispatch_forward_equity(const NNEvalNetwork* nn, const NNAccumulator* acc,
                                     BoardState state, uint8_t perspective, float* equity) {
    HWY_DYNAMIC_DISPATCH(nn_forward_equity_impl)(nn, acc, state, perspective, equity);
}

inline void dispatch_forward_dense(const NNEvalNetwork* nn, const float* dense_input,
                                    float* outputs, float* equity) {
    HWY_DYNAMIC_DISPATCH(nn_forward_dense_impl)(nn, dense_input, outputs, equity);
}

inline void dispatch_forward_sparse_deep(const NNEvalNetwork* nn, const float* h1_pre,
                                          float outputs[NN_OUTPUT_SIZE], float** pre_store,
                                          float* raw_out) {
    HWY_DYNAMIC_DISPATCH(nn_forward_sparse_deep_impl)(nn, h1_pre, outputs, pre_store, raw_out);
}

inline void dispatch_accumulator_refresh(const NNEvalNetwork* nn, const NNFeatureVector* fv, NNAccumulator* acc) {
    HWY_DYNAMIC_DISPATCH(nn_accumulator_refresh_impl)(nn, fv, acc);
}

inline void dispatch_accumulator_update_features(const NNEvalNetwork* nn, NNAccumulator* acc,
                                                   const uint16_t* indices, const uint8_t* counts,
                                                   int num_features, float sign) {
    HWY_DYNAMIC_DISPATCH(nn_accumulator_update_features_impl)(nn, acc, indices, counts, num_features, sign);
}

inline size_t dispatch_sparse_min_out() {
    return HWY_DYNAMIC_DISPATCH(sparse_min_out_impl)();
}
}  // namespace nn_eval

// One accumulator block of outputs for the SIMD target actually dispatched to,
// which is the width below which the sparse-input kernel loses. What
// dense_chain_build_sparse() takes as its min_out; see section 9 of the plan.
extern "C" size_t nn_sparse_min_out(void) {
    return nn_eval::dispatch_sparse_min_out();
}

// Build the sparse-input layout for a network whose weights are final. Returns
// the number of layers that got one. The loader's call; a weight write owes
// dense_chain_drop_sparse().
extern "C" int nn_build_sparse_layout(NNEvalNetwork* nn) {
    if (!nn || !nn->dense_chain) return 0;
    // OGX_NO_SPARSE_GEMV=1 leaves every layer on the dense kernel. It is the
    // rollback, and it is also how the two arms of the G1 diff are produced
    // from ONE binary: the alternative is comparing two builds, which compares
    // the compiler as well as the kernel. Read once, because a forward pass
    // must not answer differently depending on when the environment changed.
    static const bool disabled = [] {
        const char* v = getenv("OGX_NO_SPARSE_GEMV");
        return v && v[0] && v[0] != '0';
    }();
    if (disabled) return 0;
    return dense_chain_build_sparse(nn->dense_chain, nn_sparse_min_out());
}

// Hidden layer 1's pre-activation as floats, whatever the network's storage.
// The one door for a reader that wants h1 out of an accumulator without running
// a forward pass; a quantized accumulator holds int32 at layer 0's scale, so
// reading acc->values there would read integer bit patterns as floats.
extern "C" void nn_accumulator_h1_pre(const NNEvalNetwork* nn, const NNAccumulator* acc,
                                      float* out) {
    const int n = acc->hidden1_size;
    if (nn_is_quantized(nn)) {
        const float inv = nn->dense_chain->weight_inv_scale[0];
        for (int j = 0; j < n; j++) out[j] = (float)acc->qvalues[j] * inv;
    } else {
        for (int j = 0; j < n; j++) out[j] = acc->values[j];
    }
}

// Accumulator functions - SIMD-dispatched implementations.
// For dense-input networks the NNUE accumulator is unused; the refresh/update
// hooks are no-ops so callers can keep the same call sites unchanged.
extern "C" void nn_accumulator_refresh(const NNEvalNetwork* nn, const NNFeatureVector* fv, NNAccumulator* acc) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        nn_accumulator_init(acc);
        acc->hidden1_size = nn->hidden1_size;
        acc->computed = 1;
        return;
    }
    nn_eval::dispatch_accumulator_refresh(nn, fv, acc);
}

extern "C" void nn_accumulator_add_features(const NNEvalNetwork* nn, NNAccumulator* acc,
                                             const uint16_t* indices, const uint8_t* counts, int num_features) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) return;
    nn_eval::dispatch_accumulator_update_features(nn, acc, indices, counts, num_features, 1.0f);
}

extern "C" void nn_accumulator_sub_features(const NNEvalNetwork* nn, NNAccumulator* acc,
                                             const uint16_t* indices, const uint8_t* counts, int num_features) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) return;
    nn_eval::dispatch_accumulator_update_features(nn, acc, indices, counts, num_features, -1.0f);
}

extern "C" void nn_forward(const NNEvalNetwork* nn, const NNFeatureVector* fv, float outputs[NN_OUTPUT_SIZE]) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        // Sparse fv carries no usable info for a dense network — callers should
        // use nn_forward_with_accumulator(state, perspective) instead. Zero the
        // outputs rather than read random h1 weights.
        for (int i = 0; i < NN_OUTPUT_SIZE; i++) outputs[i] = 0.0f;
        return;
    }
    // Depth is dispatched inside nn_forward_impl, where the h1 accumulation it
    // needs is already computed and already SIMD.
    nn_eval::dispatch_forward(nn, fv, outputs);
}

extern "C" void nn_forward_sparse_deep(const NNEvalNetwork* nn, const float* h1_pre,
                                       float outputs[NN_OUTPUT_SIZE], float** pre_store,
                                       float* raw_out) {
    nn_eval::dispatch_forward_sparse_deep(nn, h1_pre, outputs, pre_store, raw_out);
}

// Forward pass with expert features for training
// This matches nn_backward's internal forward computation exactly

extern "C" void nn_forward_with_expert(const NNEvalNetwork* nn, const NNFeatureVector* fv,
                                        BoardState state, uint8_t perspective,
                                        float outputs[NN_OUTPUT_SIZE]) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        // Dense-input networks have no expert / MoE path; reuse the dense kernel.
        (void)fv;
        float dense_input[NN_MAX_DENSE_INPUTS];
        nn_extract_dense_for(nn, state, perspective, dense_input);
        nn_eval::dispatch_forward_dense(nn, dense_input, outputs, nullptr);
        return;
    }
    const int h1_size = nn->hidden1_size;
    const int h2_size = nn->hidden2_size;
    const int expert_h_size = nn->expert_hidden_size;

    // Per-network LUT for PIECEWISE_LINEAR hidden activation (nullptr otherwise).
    // This forward must mirror the accumulator/inference path's h1 activation
    // (nn_forward_from_accumulator_impl), which honors hidden_activation + LUT, or
    // training would chase an inconsistent target. Ignored for non-LUT modes, so
    // OGX-native (clipped-ReLU) eval is bit-exact.
    const PiecewiseLut* act_lut = nn_activation_lut(nn);

    // Compute hidden1 layer (sparse input)
    float hidden1[NN_MAX_HIDDEN1_SIZE];
    for (int j = 0; j < h1_size; j++) {
        float acc = nn->biases[j];
        for (int k = 0; k < fv->num_active && k < NN_FEATURES; k++) {
            uint16_t idx = fv->feature_indices[k];
            if (idx >= (uint16_t)nn->input_size) continue;
            float count = (float)fv->feature_counts[k];
            acc += nn_input_row(nn, idx)[j] * count;
        }
        hidden1[j] = acc;
    }

    // Compute expert features (needed for expert_hidden computation)
    float expert_values[NN_MAX_EXPERT_FEATURES] = {0};
    if (nn->expert_input_size > 0) {
        nn_compute_selected_expert_features(
            nn->expert_feature_ids, nn->expert_input_size,
            state, perspective, expert_values);
    }

    // Hybrid hidden1 (EXPERT_MODE_H1): add the dense expert->h1 projection to the
    // PRE-activation hidden1[] (this path keeps hidden1[] pre-activation and
    // applies clipped_relu inline at each consumer, so the expert term must land
    // here, before those inline activations). This is the training/target forward
    // used by TD and supervised learning; the W_e2h1 term MUST match the
    // accumulator/inference path or training converges toward an inconsistent
    // target. Works for the single-layer (h2==0) 80x0 case too.
    if (nn->expert_mode == EXPERT_MODE_H1 && nn->expert_input_size > 0) {
        for (int e = 0; e < nn->expert_input_size; e++) {
            const float v = expert_values[e];
            if (v == 0.0f) continue;
            const nn_weight_t* row = nn->expert_to_h1[e];  // [h1_size]
            for (int jj = 0; jj < h1_size; jj++) {
                hidden1[jj] += v * row[jj];
            }
        }
    }

    // Compute router features for gate (separate from expert features if configured)
    float router_values[NN_MAX_EXPERT_FEATURES] = {0};
    const int router_in_size = nn->router_input_size > 0 ? nn->router_input_size : nn->expert_input_size;
    const uint16_t* router_ids = nn->router_input_size > 0 ? nn->router_feature_ids : nn->expert_feature_ids;
    if (router_in_size > 0) {
        if (nn->router_input_size > 0) {
            nn_compute_selected_expert_features(router_ids, router_in_size, state, perspective, router_values);
        } else {
            for (int i = 0; i < router_in_size; i++) {
                router_values[i] = expert_values[i];
            }
        }
    }

    // Compute expert hidden layer (if enabled)
    float expert_hidden[NN_EXPERT_HIDDEN_SIZE] = {0};
    if (expert_h_size > 0 && h2_size > 0 && nn->expert_input_size > 0) {
        // Expert input -> Expert hidden
        for (int eh = 0; eh < expert_h_size; eh++) {
            float sum = nn->expert_biases[eh];
            for (int ei = 0; ei < nn->expert_input_size; ei++) {
                sum += expert_values[ei] * nn->expert_weights[ei][eh];
            }
            // Clipped ReLU (consistent with SIMD path)
            expert_hidden[eh] = (sum > 0.0f) ? ((sum < ACTIVATION_CAP) ? sum : ACTIVATION_CAP) : 0.0f;
        }
    }

    // Deep MLP (N > 2 hidden layers): hidden1[] is fully computed above (incl.
    // any EXPERT_MODE_H1 projection). Deep nets carry no expert/MoE path, so we
    // hand the h1 pre-activation to the shared deep tail and return.
    if (nn_num_hidden(nn) > 2) {
        nn_forward_sparse_deep(nn, hidden1, outputs, nullptr);
        return;
    }

    // Compute raw sigmoid outputs (conditional probabilities)
    float raw_outputs[NN_OUTPUT_SIZE];

    if (h2_size > 0) {
        // Two-layer network
        const nn_weight_t* h2_w = nn_h2_weights(nn);  // [h2 × h1] row-major
        const nn_accum_t*  h2_b = nn_h2_biases(nn);
        float hidden2[NN_MAX_HIDDEN2_SIZE];
        for (int j = 0; j < h2_size; j++) {
            float acc = h2_b[j];
            for (int i = 0; i < h1_size; i++) {
                acc += ogx::nn::apply_hidden_act_scalar(nn->hidden_activation, hidden1[i], act_lut)
                       * h2_w[j * h1_size + i];
            }
            // Add expert hidden contribution (already ReLU'd)
            for (int eh = 0; eh < expert_h_size; eh++) {
                acc += expert_hidden[eh] * nn->hidden2_weights_expert[j][eh];
            }
            hidden2[j] = acc;
        }

        if (nn->moe_num_experts >= 2) {
            // MoE forward pass (revised architecture)
            // Each head replaces h2: h1 + expert_hidden → head_k → output_k
            const int K = nn->moe_num_experts;
            const int raw_top_k = nn->moe_top_k > 0 ? nn->moe_top_k : K;
            // Clamp top_k to valid range [1, K]
            const int top_k = raw_top_k > K ? K : (raw_top_k < 1 ? 1 : raw_top_k);
            const int exp_h = expert_h_size;

            // Apply clipped ReLU to h1 and expert_hidden
            float h1_act[NN_MAX_HIDDEN1_SIZE];
            float exp_hidden_act[NN_EXPERT_HIDDEN_SIZE];
            for (int i = 0; i < h1_size; i++) {
                h1_act[i] = ogx::nn::apply_hidden_act_scalar(nn->hidden_activation, hidden1[i], act_lut);
            }
            for (int e = 0; e < exp_h; e++) {
                exp_hidden_act[e] = expert_hidden[e];  // Already ReLU'd above
            }

            if (nn->moe_router_mode == 1) {
                // Hard-coded routing: evaluate rules, first match wins
                int selected_expert = nn->moe_default_expert;
                for (int r = 0; r < nn->moe_num_rules; r++) {
                    if (nn_evaluate_routing_rule(&nn->moe_rules[r], router_values)) {
                        selected_expert = nn->moe_rules[r].expert;
                        break;
                    }
                }

                // Compute single head output
                float head_hidden[NN_MAX_MOE_H2_SIZE];
                for (int j = 0; j < h2_size; j++) {
                    float sum = nn->moe_head_biases[selected_expert][j];
                    for (int idx = 0; idx < h1_size; idx++) {
                        sum += h1_act[idx] * nn->moe_h1_weights[selected_expert][j][idx];
                    }
                    for (int e = 0; e < exp_h; e++) {
                        sum += exp_hidden_act[e] * nn->moe_expert_weights[selected_expert][j][e];
                    }
                    head_hidden[j] = ogx::nn::clipped_relu(sum);
                }

                for (int o = 0; o < NN_OUTPUT_SIZE; o++) {
                    if (o >= NN_PROB_OUTPUT_SIZE ||
                        !ogx::nn::output_active(nn->num_outputs, o)) {
                        raw_outputs[o] = 0.0f;
                        continue;
                    }
                    float logit = nn->moe_output_biases[selected_expert][o];
                    for (int j = 0; j < h2_size; j++) {
                        logit += head_hidden[j] * nn->moe_output_weights[selected_expert][o][j];
                    }
                    raw_outputs[o] = apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, o), logit, act_lut);
                }
            } else {
            // Compute gate logits from router_values
            // If gate_hidden_size > 0: router_features → gate_hidden (ReLU) → logits
            // Otherwise: router_features → logits (direct linear)
            // Note: router_values uses router_feature_ids if router_input_size > 0
            float gate_logits[NN_MAX_MOE_EXPERTS];
            const int gate_hidden_size = nn->moe_gate_hidden_size;
            const float temp = nn->moe_gate_temperature > 0.0f ? nn->moe_gate_temperature : 1.0f;
            if (gate_hidden_size > 0) {
                // Gate with hidden layer
                float gate_hidden[NN_MAX_MOE_GATE_HIDDEN];
                for (int gh = 0; gh < gate_hidden_size; gh++) {
                    float sum = nn->moe_gate_h1_biases[gh];
                    for (int ri = 0; ri < router_in_size; ri++) {
                        sum += router_values[ri] * nn->moe_gate_h1_weights[gh][ri];
                    }
                    gate_hidden[gh] = sum > 0.0f ? sum : 0.0f;  // ReLU
                }
                for (int k = 0; k < K; k++) {
                    float logit = nn->moe_gate_out_biases[k];
                    for (int gh = 0; gh < gate_hidden_size; gh++) {
                        logit += gate_hidden[gh] * nn->moe_gate_out_weights[k][gh];
                    }
                    gate_logits[k] = logit / temp;
                }
            } else {
                // Direct linear gate (legacy)
                for (int k = 0; k < K; k++) {
                    float logit = nn->moe_gate_biases[k];
                    for (int ri = 0; ri < router_in_size; ri++) {
                        logit += router_values[ri] * nn->moe_gate_weights[k][ri];
                    }
                    gate_logits[k] = logit / temp;
                }
            }

            // Top-k selection
            int selected[NN_MAX_MOE_EXPERTS];
            for (int i = 0; i < K; i++) selected[i] = i;
            for (int i = 0; i < top_k; i++) {
                int max_idx = i;
                for (int j = i + 1; j < K; j++) {
                    if (gate_logits[selected[j]] > gate_logits[selected[max_idx]]) {
                        max_idx = j;
                    }
                }
                if (max_idx != i) {
                    int tmp = selected[i];
                    selected[i] = selected[max_idx];
                    selected[max_idx] = tmp;
                }
            }

            // Softmax over selected experts (with overflow protection)
            float gate_weights[NN_MAX_MOE_EXPERTS] = {0};
            float max_logit = gate_logits[selected[0]];
            for (int i = 1; i < top_k; i++) {
                if (gate_logits[selected[i]] > max_logit) max_logit = gate_logits[selected[i]];
            }
            float sum_exp = 0.0f;
            for (int i = 0; i < top_k; i++) {
                // Clamp exponent to prevent overflow/underflow (exp(-88) ≈ 0, exp(88) ≈ inf)
                float exp_arg = gate_logits[selected[i]] - max_logit;
                if (exp_arg < -88.0f) exp_arg = -88.0f;
                float w = expf(exp_arg);
                gate_weights[selected[i]] = w;
                sum_exp += w;
            }
            for (int i = 0; i < top_k; i++) {
                gate_weights[selected[i]] /= sum_exp;
            }

            // Compute selected heads' outputs
            float head_outputs[NN_MAX_MOE_EXPERTS][NN_OUTPUT_SIZE];
            for (int i = 0; i < top_k; i++) {
                int k = selected[i];

                // Head hidden: h1 + expert_hidden → head_k[h2_size]
                float head_hidden[NN_MAX_MOE_H2_SIZE];
                for (int j = 0; j < h2_size; j++) {
                    float sum = nn->moe_head_biases[k][j];
                    for (int idx = 0; idx < h1_size; idx++) {
                        sum += h1_act[idx] * nn->moe_h1_weights[k][j][idx];
                    }
                    for (int e = 0; e < exp_h; e++) {
                        sum += exp_hidden_act[e] * nn->moe_expert_weights[k][j][e];
                    }
                    head_hidden[j] = ogx::nn::clipped_relu(sum);
                }

                // Head output: head_hidden → output_k
                for (int o = 0; o < NN_OUTPUT_SIZE; o++) {
                    if (o >= NN_PROB_OUTPUT_SIZE ||
                        !ogx::nn::output_active(nn->num_outputs, o)) {
                        head_outputs[k][o] = 0.0f;
                        continue;
                    }
                    float logit = nn->moe_output_biases[k][o];
                    for (int j = 0; j < h2_size; j++) {
                        logit += head_hidden[j] * nn->moe_output_weights[k][o][j];
                    }
                    head_outputs[k][o] = apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, o), logit, act_lut);
                }
            }

            // Weighted combination
            for (int o = 0; o < NN_OUTPUT_SIZE; o++) {
                if (!ogx::nn::output_active(nn->num_outputs, o)) {
                    raw_outputs[o] = 0.0f;
                    continue;
                }
                float combined = 0.0f;
                for (int i = 0; i < top_k; i++) {
                    int k = selected[i];
                    combined += gate_weights[k] * head_outputs[k][o];
                }
                raw_outputs[o] = combined;
            }
            } // end learned gate

        } else if (nn->moe_num_experts == 1) {
            // K=1: Standard 2-layer output
            const nn_weight_t* out_w = nn_output_weights(nn);  // [h2 × nn_output_width]
            const nn_accum_t*  out_b = nn_output_biases(nn);
            const int ow = nn_output_width(nn);
            for (int j = 0; j < NN_OUTPUT_SIZE; j++) {
                if (!ogx::nn::output_active(nn->num_outputs, j)) {
                    raw_outputs[j] = 0.0f;
                    continue;
                }
                float logit = out_b[j];
                for (int i = 0; i < h2_size; i++) {
                    logit += ogx::nn::clipped_relu(hidden2[i]) * out_w[(size_t)i * (size_t)ow + j];
                }
                raw_outputs[j] = apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, j), logit, act_lut);
            }
        } else {
            // Standard output layer
            const nn_weight_t* out_w = nn_output_weights(nn);  // [h2 × nn_output_width]
            const nn_accum_t*  out_b = nn_output_biases(nn);
            const int ow = nn_output_width(nn);
            for (int j = 0; j < NN_OUTPUT_SIZE; j++) {
                if (!ogx::nn::output_active(nn->num_outputs, j)) {
                    raw_outputs[j] = 0.0f;
                    continue;
                }
                float logit = out_b[j];
                for (int i = 0; i < h2_size; i++) {
                    logit += ogx::nn::clipped_relu(hidden2[i]) * out_w[(size_t)i * (size_t)ow + j];
                }
                raw_outputs[j] = apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, j), logit, act_lut);
            }
        }
    } else {
        // Single-layer network (expert features and MoE not supported)
        const nn_weight_t* out_w = nn_output_weights(nn);  // [h1 × nn_output_width]
        const nn_accum_t*  out_b = nn_output_biases(nn);
        const int ow = nn_output_width(nn);
        for (int j = 0; j < NN_OUTPUT_SIZE; j++) {
            if (!ogx::nn::output_active(nn->num_outputs, j)) {
                raw_outputs[j] = 0.0f;
                continue;
            }
            float logit = out_b[j];
            for (int i = 0; i < h1_size; i++) {
                logit += ogx::nn::apply_hidden_act_scalar(nn->hidden_activation, hidden1[i], act_lut)
                         * out_w[(size_t)i * (size_t)ow + j];
            }
            raw_outputs[j] = apply_output_act_scalar(ogx::nn::output_act_for_slot(nn->output_activation_default, nn->output_linear_mask, j), logit, act_lut);
        }
    }

    // Convert to final probabilities with architectural constraints
    ogx::nn::compute_final_probs_dispatch(raw_outputs, outputs, nn->output_mode);
}

extern "C" void nn_forward_with_accumulator(const NNEvalNetwork* nn, const NNAccumulator* acc,
                                             BoardState state, uint8_t perspective,
                                             float outputs[NN_OUTPUT_SIZE]) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        float dense_input[NN_MAX_DENSE_INPUTS];
        nn_extract_dense_for(nn, state, perspective, dense_input);
        nn_eval::dispatch_forward_dense(nn, dense_input, outputs, nullptr);
        return;
    }
    nn_eval::dispatch_forward_with_accumulator(nn, acc, state, perspective, outputs);
}

extern "C" void nn_forward_equity(const NNEvalNetwork* nn, const NNAccumulator* acc,
                                   BoardState state, uint8_t perspective, float* equity) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        float dense_input[NN_MAX_DENSE_INPUTS];
        nn_extract_dense_for(nn, state, perspective, dense_input);
        nn_eval::dispatch_forward_dense(nn, dense_input, nullptr, equity);
        return;
    }
    nn_eval::dispatch_forward_equity(nn, acc, state, perspective, equity);
}

extern "C" void nn_forward_dense(const NNEvalNetwork* nn, const float* dense_input,
                                  float outputs[NN_OUTPUT_SIZE]) {
    nn_eval::dispatch_forward_dense(nn, dense_input, outputs, nullptr);
}

// Batch evaluation implementation
extern "C" void nn_batch_eval_successors(const NNEvalNetwork* nn,
                                          const NNAccumulator* parent_acc,
                                          BoardState parent_state,
                                          const BoardState* successors,
                                          int num_successors,
                                          float* equities,
                                          uint8_t perspective) {
    // Process each successor
    // Future optimization: process multiple positions in parallel using SIMD across positions
    for (int s = 0; s < num_successors; s++) {
        // Copy parent accumulator and update for this successor
        NNAccumulator child_acc;
        nn_accumulator_copy(parent_acc, &child_acc);
        nn_accumulator_update(nn, &child_acc, parent_state, successors[s], perspective);

        // Evaluate using the fast equity function with the successor state
        nn_forward_equity(nn, &child_acc, successors[s], perspective, &equities[s]);
    }
}

// Apply a precomputed add/remove delta to the accumulator.
static inline int nn_accumulator_apply_delta(
    const NNEvalNetwork* nn, NNAccumulator* acc,
    const uint16_t* added_indices, const uint8_t* added_counts, int num_added,
    const uint16_t* removed_indices, const uint8_t* removed_counts, int num_removed) {
    if (num_removed > 0) {
        nn_accumulator_sub_features(nn, acc, removed_indices, removed_counts, num_removed);
    }
    if (num_added > 0) {
        nn_accumulator_add_features(nn, acc, added_indices, added_counts, num_added);
    }
    return num_added + num_removed;
}

extern "C" int nn_accumulator_update_decoded(const NNEvalNetwork* nn, NNAccumulator* acc,
                                             const BoardDecode* old_d, const BoardDecode* new_d,
                                             uint8_t perspective) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        (void)acc; (void)old_d; (void)new_d; (void)perspective;
        return 0;
    }
    uint16_t added_indices[NN_MAX_DELTA_FEATURES];
    uint8_t added_counts[NN_MAX_DELTA_FEATURES];
    int num_added = 0;
    uint16_t removed_indices[NN_MAX_DELTA_FEATURES];
    uint8_t removed_counts[NN_MAX_DELTA_FEATURES];
    int num_removed = 0;

    nn_compute_feature_delta_decoded(
        &nn->feature_encoding, old_d, new_d, perspective,
        added_indices, added_counts, &num_added,
        removed_indices, removed_counts, &num_removed
    );

    return nn_accumulator_apply_delta(nn, acc,
        added_indices, added_counts, num_added,
        removed_indices, removed_counts, num_removed);
}

extern "C" int nn_accumulator_update_touched(const NNEvalNetwork* nn, NNAccumulator* acc,
                                             const BoardDecode* old_d, const BoardDecode* new_d,
                                             const uint8_t* touched, int n_touched,
                                             uint8_t perspective) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        (void)acc; (void)old_d; (void)new_d; (void)touched; (void)n_touched; (void)perspective;
        return 0;
    }
    uint16_t added_indices[NN_MAX_DELTA_FEATURES];
    uint8_t added_counts[NN_MAX_DELTA_FEATURES];
    int num_added = 0;
    uint16_t removed_indices[NN_MAX_DELTA_FEATURES];
    uint8_t removed_counts[NN_MAX_DELTA_FEATURES];
    int num_removed = 0;

    nn_compute_feature_delta_touched(
        &nn->feature_encoding, old_d, new_d, touched, n_touched, perspective,
        added_indices, added_counts, &num_added,
        removed_indices, removed_counts, &num_removed
    );

    return nn_accumulator_apply_delta(nn, acc,
        added_indices, added_counts, num_added,
        removed_indices, removed_counts, num_removed);
}

extern "C" int nn_accumulator_update_cached(const NNEvalNetwork* nn, NNAccumulator* acc,
                                            const BoardDecode* old_d, BoardState new_state,
                                            uint8_t perspective) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        (void)acc; (void)old_d; (void)new_state; (void)perspective;
        return 0;
    }
    BoardDecode new_d;
    bg_decode(new_state, &new_d);
    return nn_accumulator_update_decoded(nn, acc, old_d, &new_d, perspective);
}

extern "C" int nn_accumulator_update(const NNEvalNetwork* nn, NNAccumulator* acc,
                                      BoardState old_state, BoardState new_state, uint8_t perspective) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        // Dense networks recompute from scratch in nn_forward_with_accumulator;
        // there's no incremental accumulator to update.
        (void)acc; (void)old_state; (void)new_state; (void)perspective;
        return 0;
    }
    BoardDecode old_d, new_d;
    bg_decode(old_state, &old_d);
    bg_decode(new_state, &new_d);
    return nn_accumulator_update_decoded(nn, acc, &old_d, &new_d, perspective);
}

int nn_save(const NNEvalNetwork* nn, const char* filename) {
    // Use OGXF format for all new saves
    // nn_save_ogxf handles errors and returns appropriate codes
    auto result = ogx::nn::nn_save_ogxf(nn, filename, nullptr);
    if (result != ogx::nn::IOResult::SUCCESS) {
        fprintf(stderr, "Failed to save model: %s\n", ogx::nn::nn_io_error_string(result));
        return -1;
    }
    return 0;
}

int nn_load(NNEvalNetwork* nn, const char* filename) {
    // Use auto-detection to handle both OGXF and legacy formats
    auto result = ogx::nn::nn_load_auto(nn, filename, nullptr);
    if (result != ogx::nn::IOResult::SUCCESS) {
        fprintf(stderr, "Failed to load model: %s\n", ogx::nn::nn_io_error_string(result));
        return -1;
    }
    return 0;
}

// Get a human-readable description of the network configuration
const char* nn_get_config_string(const NNEvalNetwork* nn) {
    static char buffer[256];
    const char* encoding = (nn->feature_encoding.encoding_style == 0) ? "n-hot" : "1-hot";
    if (nn->hidden2_size > 0) {
        char extra_info[80] = "";
        int offset = 0;
        if (nn->expert_hidden_size > 0) {
            offset += snprintf(extra_info + offset, sizeof(extra_info) - offset,
                               " + expert(%dx%d)", nn->expert_input_size, nn->expert_hidden_size);
        }
        if (nn->moe_num_experts >= 2) {
            offset += snprintf(extra_info + offset, sizeof(extra_info) - offset,
                               " + MoE(K=%d,top_k=%d)", nn->moe_num_experts, nn->moe_top_k);
        }
        snprintf(buffer, sizeof(buffer), "%dx%dx%d%s (%d→%d→%d→%d, %s)",
                 nn->hidden1_size, nn->hidden2_size, NN_OUTPUT_SIZE, extra_info,
                 NN_INPUT_SIZE, nn->hidden1_size, nn->hidden2_size, NN_OUTPUT_SIZE, encoding);
    } else {
        snprintf(buffer, sizeof(buffer), "%dx%d (%d→%d→%d, %s)",
                 nn->hidden1_size, NN_OUTPUT_SIZE,
                 NN_INPUT_SIZE, nn->hidden1_size, NN_OUTPUT_SIZE, encoding);
    }
    return buffer;
}

extern "C" void nn_get_moe_routing(const NNEvalNetwork* nn, BoardState state, uint8_t perspective,
                                   int* selected_expert, float* gate_probs, float* expert_values_out) {
    const int K = nn->moe_num_experts;
    const int num_features = nn->expert_input_size;

    // Compute expert features
    float expert_values[NN_MAX_EXPERT_FEATURES];
    nn_compute_selected_expert_features(nn->expert_feature_ids, num_features, state, perspective, expert_values);
    if (expert_values_out) {
        for (int i = 0; i < num_features && i < NN_MAX_EXPERT_FEATURES; i++)
            expert_values_out[i] = expert_values[i];
    }

    if (nn->moe_router_mode == 1) {
        // Hardcoded routing: evaluate rules using router features
        const int router_in_size = nn->router_input_size > 0 ? nn->router_input_size : num_features;
        float router_values[NN_MAX_EXPERT_FEATURES];
        if (nn->router_input_size > 0) {
            nn_compute_selected_expert_features(nn->router_feature_ids, router_in_size, state, perspective, router_values);
        } else {
            for (int i = 0; i < router_in_size; i++) router_values[i] = expert_values[i];
        }

        int sel = nn->moe_default_expert;
        for (int r = 0; r < nn->moe_num_rules; r++) {
            if (nn_evaluate_routing_rule(&nn->moe_rules[r], router_values)) {
                sel = nn->moe_rules[r].expert;
                break;
            }
        }
        *selected_expert = sel;
        for (int k = 0; k < K; k++) gate_probs[k] = 0.0f;
        gate_probs[sel] = 1.0f;
        return;
    }

    // Learned gate: compute logits from router features
    const int router_in_size = nn->router_input_size > 0 ? nn->router_input_size : num_features;
    float router_values[NN_MAX_EXPERT_FEATURES];
    if (nn->router_input_size > 0) {
        nn_compute_selected_expert_features(nn->router_feature_ids, router_in_size, state, perspective, router_values);
    } else {
        for (int i = 0; i < router_in_size; i++) router_values[i] = expert_values[i];
    }

    float gate_logits[NN_MAX_MOE_EXPERTS];
    float max_logit = -1e9f;
    const float temp = nn->moe_gate_temperature > 0 ? nn->moe_gate_temperature : 1.0f;
    const int gate_h = nn->moe_gate_hidden_size;

    if (gate_h > 0) {
        float gate_hidden[NN_MAX_MOE_GATE_HIDDEN];
        for (int gh = 0; gh < gate_h; gh++) {
            float sum = nn->moe_gate_h1_biases[gh];
            for (int ri = 0; ri < router_in_size; ri++) {
                sum += router_values[ri] * nn->moe_gate_h1_weights[gh][ri];
            }
            gate_hidden[gh] = sum > 0.0f ? sum : 0.0f;
        }
        for (int k = 0; k < K; k++) {
            float logit = nn->moe_gate_out_biases[k];
            for (int gh = 0; gh < gate_h; gh++) {
                logit += gate_hidden[gh] * nn->moe_gate_out_weights[k][gh];
            }
            gate_logits[k] = logit / temp;
            if (gate_logits[k] > max_logit) max_logit = gate_logits[k];
        }
    } else {
        for (int k = 0; k < K; k++) {
            float logit = nn->moe_gate_biases[k];
            for (int ri = 0; ri < router_in_size; ri++) {
                logit += router_values[ri] * nn->moe_gate_weights[k][ri];
            }
            gate_logits[k] = logit / temp;
            if (gate_logits[k] > max_logit) max_logit = gate_logits[k];
        }
    }

    float sum_exp = 0.0f;
    for (int k = 0; k < K; k++) {
        gate_probs[k] = expf(gate_logits[k] - max_logit);
        sum_exp += gate_probs[k];
    }
    for (int k = 0; k < K; k++) gate_probs[k] /= sum_exp;

    *selected_expert = 0;
    for (int k = 1; k < K; k++) {
        if (gate_probs[k] > gate_probs[*selected_expert]) *selected_expert = k;
    }
}

#endif  // HWY_ONCE
