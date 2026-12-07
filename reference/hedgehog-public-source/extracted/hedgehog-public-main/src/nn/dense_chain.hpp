#ifndef DENSE_CHAIN_HPP
#define DENSE_CHAIN_HPP

#include <cstddef>
#include <cstdint>
#include <vector>

// Cap on the number of hidden layers an MLP chain may carry. Pure sanity
// guard — the chain is heap-allocated and pays no memory cost for unused slots.
#define NN_MAX_DENSE_HIDDEN_LAYERS 8

// Cap on a single layer's width (input/hidden/output). Sanity guard for parsers.
#define NN_MAX_DENSE_LAYER_WIDTH 4096

// Heap-allocated MLP parameter store. Holds the network's post-input MLP and,
// for dense-input networks, the input layer too.
//
// Naming: the file/struct kept the "Dense" prefix to minimize git churn; the
// type is general and used by both dense and sparse-NNUE networks after the
// Task 2b migration.
//
// Layer indexing — total weight matrices = num_hidden_layers + 1 (N transitions
// h_i → h_{i+1} plus the final h_N → output transition):
//
//   layer 0  (input → h_1):
//     DENSE input:  weights[0] is row-major [input_size × hidden_sizes[0]]
//                   (input-major; same layout as the OGXF DINP chunk).
//                   biases[0] holds h_1 biases (hidden_sizes[0] floats).
//     SPARSE input: weights[0] and biases[0] are EMPTY. The sparse input layer
//                   stays in NNEvalNetwork::weights / NNEvalNetwork::biases so
//                   that the NNUE accumulator can index it by sparse feature
//                   indices.
//
//   layer i, 1 ≤ i <  N  (h_i → h_{i+1}):
//     weights[i] is row-major [hidden_sizes[i] × hidden_sizes[i-1]] (out-major
//     — matches the OGXF on-disk layout for hidden→hidden in WGHT).
//     biases[i] has hidden_sizes[i] entries (h_{i+1} biases).
//
//   layer N (h_N → output):
//     weights[N] is row-major [hidden_sizes[N-1] × output_size] (input-major —
//     matches the OGXF on-disk layout for the output layer in WGHT).
//     biases[N] has output_size entries (output biases).
//
// `weights.size() == biases.size() == num_hidden_layers + 1` in all cases.
// Each `weights[i]` is a flat float buffer sized exactly to its layer; each
// `biases[i]` is sized exactly to its layer's output. No padding to legacy
// maxima — the whole point of going to heap allocation is to drop the 2 MB-per-
// network static weight block a fixed `[256][2048]` array would cost.
// Piecewise-linear activation LUT. One LUT per DenseMlpChain (shared by
// hidden + output layers wherever hidden_activation/output_activation ==
// NN_ACT_PIECEWISE_LINEAR). Encodes an arbitrary 1D activation function as
// N consecutive segments. Inside segment i, output is `slope[i] * x +
// intercept[i]`. Outside [x_starts.front(), x_starts.back() + last segment
// width], output saturates to left_sat / right_sat.
//
// The (x_start, slope, intercept) triples per segment match the user-chosen
// "store nodes + slope/intercept" representation. Loaded from the ACTL
// OGXF chunk by a model that needs an activation curve this build does not
// implement natively.
struct PiecewiseLut {
    uint8_t algorithm_code = 0;       // 0 = piecewise linear; reserved for future
    float left_sat = 0.0f;            // value when x < x_starts.front()
    float right_sat = 0.0f;           // value when x > x_starts.back() + last segment width
    float x_step = 0.0f;              // uniform step if > 0 (enables O(1) lookup); 0 = binary search
    std::vector<float> x_starts;      // segment left edges, ascending; size = num_segments
    std::vector<float> slopes;        // per segment
    std::vector<float> intercepts;    // per segment
};

struct DenseMlpChain {
    uint32_t input_size = 0;          // dense: 196/199/etc.; sparse: feature count (informational)
    uint32_t output_size = 0;         // 5 for OGX models; 1 for scalar-equity nets
    uint8_t num_hidden_layers = 0;    // 1..NN_MAX_DENSE_HIDDEN_LAYERS
    uint8_t layout = 0;               // ogx::nn::format::DenseFeatureLayout (dense only)
    uint8_t hidden_activation = 0;    // NN_ACT_*
    uint8_t output_activation = 0;    // NN_ACT_*
    uint8_t sparse_input = 0;         // 1 = layer-0 lives in NNEvalNetwork; 0 = dense, owned here
    std::vector<int> hidden_sizes;    // length = num_hidden_layers
    // weights / biases length = num_hidden_layers + 1. For sparse_input networks
    // entries [0] are empty std::vectors (layer 0 lives outside the chain).
    std::vector<std::vector<float>> weights;
    std::vector<std::vector<float>> biases;
    // Optional per-network activation LUT. Used wherever
    // hidden_activation/output_activation == NN_ACT_PIECEWISE_LINEAR.
    // Empty (x_starts.empty()) when no LUT was supplied.
    PiecewiseLut activation_lut;

    // ------------------------------------------------------------------
    // Quantized parameter store (docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md stage 3)
    // ------------------------------------------------------------------
    // Populated exactly when `quantized` is 1, and then `weights[0..N-1]` are
    // EMPTY: the float weights of a quantized layer are never allocated, since
    // a dual store would cost 25% more memory and buy only speed.
    //
    // Layer indexing is `weights`'s own, which is what lets slot 0 - the one
    // slot the sparse float path leaves empty - hold the sparse input layer's
    // int16 matrix, packed [input_size x hidden1_size] exactly as
    // NNEvalNetwork::input_weights is. Slot N, the output layer, stays float on
    // every tier (plan section 3.4) and has no quantized entry at all, so every
    // vector below has `num_hidden_layers` entries rather than N + 1.
    //
    // Exactly one of qweights16 / qweights8 / qweights_f16 is populated per
    // layer, by its tier; `biases` carries a mode-F layer's float bias
    // unchanged, and `qbiases` carries the int32 bias of layer 0 and of any
    // mode-I layer. A quantized chain is an INFERENCE-ONLY artifact: nothing
    // trains, widens or edits one (plan section 6.3).
    // ------------------------------------------------------------------
    // Sparse-input inference layout (docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md
    // section 9)
    // ------------------------------------------------------------------
    // A TRANSPOSED copy, [in][out] row-major, of the layers a sparse-input
    // GEMV is worth running on. `weights` stays the source of truth and is
    // untouched; this is a derived cache, empty per layer that has none.
    //
    // Two thirds of a hidden vector is exactly zero (measured h1 activation is
    // 33.8% on fox), and skipping those elements computes the same function.
    // Doing so means walking the matrix by INPUT, and one input's contribution
    // is a contiguous row only in this layout.
    //
    // **It is a cache over mutable weights, so it has exactly two doors and
    // both are named here.** It is BUILT by the OGXF loader, on a network whose
    // weights are final; it is DROPPED by `nn_apply_batch_update`, the single
    // mutable-network entry point in the trainer. Any new code that writes
    // `weights` after load must drop it, or the forward pass answers from the
    // weights the model had when it was read. A trained network simply runs the
    // dense kernel from then on, which is correct and slower.
    std::vector<std::vector<float>> weights_t;
    // The same layout over QUANTIZED storage (plan stage 6c). A quantized chain
    // keeps its integer store, so it needs its own transpose rather than the
    // float one above: exactly one of these three is populated per layer, by
    // that layer's tier, and only the layers `weights_t` would have covered get
    // one at all. Without it the browser - the surface that is SERVED the
    // quantized bytes - would pay mode F's slowdown and lose the zero skipping
    // too, which measured 0.52x against fp32 dense at fox's 256x96. With it the
    // same cell is 1.42x.
    std::vector<std::vector<int16_t>>  qweights16_t;
    std::vector<std::vector<int8_t>>   qweights8_t;
    std::vector<std::vector<uint16_t>> qweights_f16_t;
    uint8_t quantized = 0;
    std::vector<uint8_t> layer_tier;                  // ogx::nn::QuantTier per layer
    std::vector<std::vector<int16_t>>  qweights16;
    std::vector<std::vector<int8_t>>   qweights8;
    std::vector<std::vector<uint16_t>> qweights_f16;  // IEEE binary16 bit patterns
    std::vector<std::vector<int32_t>>  qbiases;       // layer 0 and mode I
    std::vector<float> weight_inv_scale;              // 1 / SW(i)
    std::vector<float> act_ceiling;                   // A_max(i), mode I only
    std::vector<float> act_scale;                     // 127 / A_max(i), mode I only
    std::vector<float> inv_act_weight_scale;          // 1 / (SA(i) * SW(i)), mode I
};

// Build the sparse-input transposed layout for every layer that qualifies, and
// return how many were built. A layer qualifies when it is an interior
// hidden->hidden transition (1 <= L < num_hidden_layers, so never the sparse
// input layer and never the output layer), its weights are present, and its
// output width is at least `min_out`.
//
// A quantized chain gets the same treatment in its own storage: the mode-F
// tiers (I16F, F16, I8F) transpose into `qweights*_t`, and mode I does not,
// being refused at load anyway.
//
// `min_out` is not a tuning knob: below one full accumulator block the kernel
// has no ILP to amortise its per-nonzero broadcast and LOSES. Pass
// `nn_sparse_min_out()`, which is that block for the SIMD target actually
// dispatched to. Measured at 256xN: N=16 is 0.61x, N=32 is 1.31x, N=64 1.97x.
int dense_chain_build_sparse(DenseMlpChain* chain, size_t min_out);

// Release the transposed layout. Idempotent, and what a weight write owes.
void dense_chain_drop_sparse(DenseMlpChain* chain);

// Layer L's transposed weights, or null when it has none. The forward path's
// one question: a null answer is not an error, it is the dense kernel.
const float* dense_chain_sparse_weights(const DenseMlpChain* chain, int layer);

// The same question for a quantized chain. The caller already knows the layer's
// tier - it has to, to pick a kernel - so this answers with the raw bytes and
// the tier stays the caller's business, exactly as `qweights16` and friends do
// on the dense side. Null means the dense quantized kernel.
const void* dense_chain_sparse_qweights(const DenseMlpChain* chain, int layer);

// One weight of one layer as a float, whatever the layer's storage.
//
// The one door for a READER that wants a quantized layer's weights without a
// second dequantization written wherever it is needed: introspection dumps, the
// browser's activation panel, anything that walks a matrix rather than
// multiplying by it. `index` is the layer's own flat row-major index, the same
// one `weights[layer]` takes on a float network. Out of range, or a layer with
// no weights at all, answers 0.
//
// It is deliberately per-element and deliberately not on the hot path: the
// forward pass reads a quantized layer through `apply_dense_layer_qf`, which
// widens a whole vector per load. Anything that needs speed uses that.
float dense_chain_weight_at(const DenseMlpChain* chain, int layer, size_t index);

// Allocate an empty chain. Caller fills the fields. Returns nullptr on OOM.
DenseMlpChain* dense_chain_create();

// Release a chain. Nullable.
void dense_chain_destroy(DenseMlpChain* chain);

// Deep-copy clone. Returns nullptr if src is null.
DenseMlpChain* dense_chain_clone(const DenseMlpChain* src);

// Allocate a chain configured for a sparse-NNUE network:
//   - sparse_input = 1
//   - num_hidden_layers = (hidden2_size > 0) ? 2 : 1
//   - hidden_sizes = [hidden1_size]            (single-layer)
//                  | [hidden1_size, hidden2_size]  (two-layer)
//   - weights[0] / biases[0] are EMPTY (input layer lives in NNEvalNetwork::weights)
//   - weights[1..N] / biases[1..N] are allocated and zero-filled with the
//     exact post-h1 sizes so they can host the (formerly) static
//     hidden2_weights / hidden2_biases / output_weights[_h1] / output_biases.
// Layout:
//   - For two-layer (N=2):
//       weights[1] : [hidden2_size × hidden1_size] row-major (h2-major)
//       biases[1]  : hidden2_size
//       weights[2] : [hidden2_size × output_size]  row-major
//       biases[2]  : output_size
//   - For single-layer (N=1):
//       weights[1] : [hidden1_size × output_size]  row-major
//       biases[1]  : output_size
// `output_size` defaults to 5, the STORED width every published model carries
// (scalar-equity networks override it to 1). It is deliberately not NN_OUTPUT_SIZE: that is how wide the
// build's output VECTOR is, which since the cubeful slot landed is a different
// number from how wide a stored output LAYER is.
DenseMlpChain* dense_chain_create_sparse(int hidden1_size, int hidden2_size,
                                         int output_size = 5);

// N-layer generalization of dense_chain_create_sparse. Builds a sparse-input
// chain with `num_hidden` hidden layers (1..NN_MAX_DENSE_HIDDEN_LAYERS) whose
// widths are hidden_sizes[0..num_hidden-1]. Slot 0 stays empty (sparse input
// lives in NNEvalNetwork). Interior transitions weights[i] (1 ≤ i < num_hidden)
// are [hidden_sizes[i] × hidden_sizes[i-1]] out-major; the final layer
// weights[num_hidden] is [hidden_sizes[num_hidden-1] × output_size] row-major.
// The 2-arg dense_chain_create_sparse delegates here, so it is bit-compatible
// for num_hidden ∈ {1,2}. Returns nullptr on invalid input.
DenseMlpChain* dense_chain_create_sparse_deep(const int* hidden_sizes,
                                              int num_hidden,
                                              int output_size = 5);

#endif // DENSE_CHAIN_HPP
