#include "dense_chain.hpp"
#include "nn_quant.hpp"

#include "hwy/base.h"   // F32FromF16, for the fp16 storage tier

#include <cstring>

DenseMlpChain* dense_chain_create() {
    return new (std::nothrow) DenseMlpChain();
}

void dense_chain_destroy(DenseMlpChain* chain) {
    delete chain;
}

DenseMlpChain* dense_chain_clone(const DenseMlpChain* src) {
    if (!src) return nullptr;
    return new (std::nothrow) DenseMlpChain(*src);
}

DenseMlpChain* dense_chain_create_sparse(int hidden1_size, int hidden2_size, int output_size) {
    // Delegate to the N-layer builder. num_hidden ∈ {1,2}; the resulting chain
    // is byte-for-byte identical to the pre-generalization layout.
    if (hidden1_size <= 0) return nullptr;
    if (hidden2_size > 0) {
        const int sizes[2] = { hidden1_size, hidden2_size };
        return dense_chain_create_sparse_deep(sizes, 2, output_size);
    }
    const int sizes[1] = { hidden1_size };
    return dense_chain_create_sparse_deep(sizes, 1, output_size);
}

DenseMlpChain* dense_chain_create_sparse_deep(const int* hidden_sizes, int num_hidden,
                                              int output_size) {
    if (!hidden_sizes || num_hidden < 1 || num_hidden > NN_MAX_DENSE_HIDDEN_LAYERS) {
        return nullptr;
    }
    for (int i = 0; i < num_hidden; i++) {
        if (hidden_sizes[i] <= 0 || hidden_sizes[i] > NN_MAX_DENSE_LAYER_WIDTH) return nullptr;
    }
    if (output_size <= 0) return nullptr;

    DenseMlpChain* chain = dense_chain_create();
    if (!chain) return nullptr;

    chain->sparse_input = 1;
    chain->input_size = 0;          // informational only for sparse networks
    chain->output_size = (uint32_t)output_size;
    chain->layout = 0;              // unused for sparse_input=1
    // Activations are stored on NNEvalNetwork::hidden_activation /
    // output_activation; the chain copies are informational and updated
    // by callers that build dense networks.

    chain->num_hidden_layers = (uint8_t)num_hidden;

    chain->hidden_sizes.clear();
    for (int i = 0; i < num_hidden; i++) chain->hidden_sizes.push_back(hidden_sizes[i]);

    // weights / biases length = num_hidden_layers + 1
    chain->weights.assign(num_hidden + 1, std::vector<float>());
    chain->biases.assign(num_hidden + 1, std::vector<float>());

    // Slot 0: empty (input layer lives in NNEvalNetwork::weights for sparse).

    // Interior transitions: layer i (1 ≤ i < num_hidden) maps h_i -> h_{i+1};
    // weights [hidden_sizes[i] × hidden_sizes[i-1]] out-major.
    for (int i = 1; i < num_hidden; i++) {
        chain->weights[i].assign((size_t)hidden_sizes[i] * (size_t)hidden_sizes[i - 1], 0.0f);
        chain->biases[i].assign((size_t)hidden_sizes[i], 0.0f);
    }
    // Final layer num_hidden: h_N -> output; weights [hidden_sizes[N-1] × output_size].
    chain->weights[num_hidden].assign(
        (size_t)hidden_sizes[num_hidden - 1] * (size_t)output_size, 0.0f);
    chain->biases[num_hidden].assign((size_t)output_size, 0.0f);
    return chain;
}

float dense_chain_weight_at(const DenseMlpChain* chain, int layer, size_t index) {
    if (!chain || layer < 0 || (size_t)layer >= chain->weights.size()) return 0.0f;

    // The output layer stays float on every tier and carries no tier entry at
    // all, so "past the tier table" is the float path rather than an error.
    if (!chain->quantized || (size_t)layer >= chain->layer_tier.size()) {
        const std::vector<float>& w = chain->weights[(size_t)layer];
        return index < w.size() ? w[index] : 0.0f;
    }

    const float inv = chain->weight_inv_scale[(size_t)layer];
    switch ((ogx::nn::QuantTier)chain->layer_tier[(size_t)layer]) {
        case ogx::nn::QuantTier::I16F: {
            const std::vector<int16_t>& w = chain->qweights16[(size_t)layer];
            return index < w.size() ? (float)w[index] * inv : 0.0f;
        }
        // Mode I stores its weights exactly as mode F does; what differs is the
        // arithmetic around them, and there is none here.
        case ogx::nn::QuantTier::I8F:
        case ogx::nn::QuantTier::I8I: {
            const std::vector<int8_t>& w = chain->qweights8[(size_t)layer];
            return index < w.size() ? (float)w[index] * inv : 0.0f;
        }
        case ogx::nn::QuantTier::F16: {
            const std::vector<uint16_t>& w = chain->qweights_f16[(size_t)layer];
            if (index >= w.size()) return 0.0f;
            // fp16 carries its own exponent, so there is no scale to undo.
            hwy::float16_t h;
            const uint16_t bits = w[index];
            std::memcpy(&h, &bits, sizeof(h));
            return hwy::F32FromF16(h);
        }
        case ogx::nn::QuantTier::FLOAT:
        default: {
            const std::vector<float>& w = chain->weights[(size_t)layer];
            return index < w.size() ? w[index] : 0.0f;
        }
    }
}

// [out][in] -> [in][out], for whatever element type the layer stores.
template <typename T>
static void transpose_layer(const std::vector<T>& src, std::vector<T>& dst,
                            size_t in, size_t out) {
    dst.resize(in * out);
    const T* w = src.data();
    for (size_t j = 0; j < out; j++)
        for (size_t i = 0; i < in; i++)
            dst[i * out + j] = w[j * in + i];
}

// Does layer L qualify, and what are its dimensions? The one place the rule
// lives, so the float and quantized builders cannot answer it differently.
static bool sparse_layer_dims(const DenseMlpChain* chain, int L, size_t min_out,
                              size_t* in, size_t* out) {
    const size_t li = (size_t)L;
    if (li >= chain->hidden_sizes.size() || li == 0) return false;
    *out = (size_t)chain->hidden_sizes[li];
    *in = (size_t)chain->hidden_sizes[li - 1];
    return *out >= min_out;
}

// The quantized half. Same rule, same dimensions, three storages: a layer's
// tier says which vector holds its weights and therefore which holds its
// transpose. Mode I is not here because it is refused at load (plan section 3.3
// and the I8I arm of section 0), and layer 0 and the output layer are not here
// because `sparse_layer_dims` excludes them for the reason the float builder
// excludes them - one is the accumulator, the other is too narrow for the
// kernel's block.
static int build_sparse_quantized(DenseMlpChain* chain, size_t min_out) {
    const int N = (int)chain->num_hidden_layers;
    chain->qweights16_t.assign(chain->qweights16.size(), std::vector<int16_t>());
    chain->qweights8_t.assign(chain->qweights8.size(), std::vector<int8_t>());
    chain->qweights_f16_t.assign(chain->qweights_f16.size(), std::vector<uint16_t>());

    int built = 0;
    for (int L = 1; L < N; L++) {
        const size_t li = (size_t)L;
        if (li >= chain->layer_tier.size()) continue;
        size_t in = 0, out = 0;
        if (!sparse_layer_dims(chain, L, min_out, &in, &out)) continue;
        switch ((ogx::nn::QuantTier)chain->layer_tier[li]) {
            case ogx::nn::QuantTier::I16F:
                if (li >= chain->qweights16.size() || chain->qweights16[li].size() != in * out) continue;
                transpose_layer(chain->qweights16[li], chain->qweights16_t[li], in, out);
                break;
            case ogx::nn::QuantTier::I8F:
                if (li >= chain->qweights8.size() || chain->qweights8[li].size() != in * out) continue;
                transpose_layer(chain->qweights8[li], chain->qweights8_t[li], in, out);
                break;
            case ogx::nn::QuantTier::F16:
                if (li >= chain->qweights_f16.size() || chain->qweights_f16[li].size() != in * out) continue;
                transpose_layer(chain->qweights_f16[li], chain->qweights_f16_t[li], in, out);
                break;
            default:
                continue;
        }
        built++;
    }
    if (built == 0) {
        chain->qweights16_t.clear();
        chain->qweights8_t.clear();
        chain->qweights_f16_t.clear();
    }
    return built;
}

int dense_chain_build_sparse(DenseMlpChain* chain, size_t min_out) {
    if (!chain) return 0;
    dense_chain_drop_sparse(chain);
    const int N = (int)chain->num_hidden_layers;
    if (N < 2) return 0;   // no interior transition to transpose

    if (chain->quantized) return build_sparse_quantized(chain, min_out);

    chain->weights_t.assign(chain->weights.size(), std::vector<float>());
    int built = 0;
    for (int L = 1; L < N; L++) {
        const size_t li = (size_t)L;
        if (li >= chain->weights.size() || chain->weights[li].empty()) continue;
        size_t in = 0, out = 0;
        if (!sparse_layer_dims(chain, L, min_out, &in, &out)) continue;
        if (chain->weights[li].size() != in * out) continue;   // shape disagreement: leave it alone

        transpose_layer(chain->weights[li], chain->weights_t[li], in, out);
        built++;
    }
    if (built == 0) chain->weights_t.clear();
    return built;
}

void dense_chain_drop_sparse(DenseMlpChain* chain) {
    if (!chain) return;
    chain->weights_t.clear();
    chain->weights_t.shrink_to_fit();
    chain->qweights16_t.clear();
    chain->qweights16_t.shrink_to_fit();
    chain->qweights8_t.clear();
    chain->qweights8_t.shrink_to_fit();
    chain->qweights_f16_t.clear();
    chain->qweights_f16_t.shrink_to_fit();
}

const float* dense_chain_sparse_weights(const DenseMlpChain* chain, int layer) {
    if (!chain || layer < 0) return nullptr;
    const size_t li = (size_t)layer;
    if (li >= chain->weights_t.size() || chain->weights_t[li].empty()) return nullptr;
    return chain->weights_t[li].data();
}

const void* dense_chain_sparse_qweights(const DenseMlpChain* chain, int layer) {
    if (!chain || layer < 0 || !chain->quantized) return nullptr;
    const size_t li = (size_t)layer;
    if (li >= chain->layer_tier.size()) return nullptr;
    switch ((ogx::nn::QuantTier)chain->layer_tier[li]) {
        case ogx::nn::QuantTier::I16F:
            if (li < chain->qweights16_t.size() && !chain->qweights16_t[li].empty())
                return chain->qweights16_t[li].data();
            return nullptr;
        case ogx::nn::QuantTier::I8F:
            if (li < chain->qweights8_t.size() && !chain->qweights8_t[li].empty())
                return chain->qweights8_t[li].data();
            return nullptr;
        case ogx::nn::QuantTier::F16:
            if (li < chain->qweights_f16_t.size() && !chain->qweights_f16_t[li].empty())
                return chain->qweights_f16_t[li].data();
            return nullptr;
        default:
            return nullptr;
    }
}
