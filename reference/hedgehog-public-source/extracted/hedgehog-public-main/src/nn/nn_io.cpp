#include "nn_io.hpp"
#include "nn_config.hpp"
#include "dense_chain.hpp"
#include "nn_expert_registry.hpp"  // nn_is_valid_expert_feature_id
#include "../lib/picosha2.h"  // Header-only SHA-256 library (MIT licensed)
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <algorithm>

namespace ogx {
namespace nn {

// CRC32 lookup table (ISO 3309 polynomial 0x04C11DB7, reflected).
// Function-local static initialized exactly once: C++11+ guarantees
// thread-safe initialization of function-local statics ("magic statics"),
// so concurrent first callers block until the constructor completes. The
// computed table values are identical to the previous namespace-static +
// bool-guard version.
static const uint32_t* crc32_table() {
    static const struct Crc32Table {
        uint32_t entries[256];
        Crc32Table() {
            const uint32_t polynomial = 0xEDB88320;  // Reflected 0x04C11DB7
            for (uint32_t i = 0; i < 256; i++) {
                uint32_t crc = i;
                for (int j = 0; j < 8; j++) {
                    if (crc & 1) {
                        crc = (crc >> 1) ^ polynomial;
                    } else {
                        crc >>= 1;
                    }
                }
                entries[i] = crc;
            }
        }
    } table;
    return table.entries;
}

// Incremental CRC32 for streaming computation
static uint32_t crc32_update(uint32_t crc, const void* data, size_t length) {
    const uint32_t* table = crc32_table();

    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < length; i++) {
        uint8_t index = (crc ^ bytes[i]) & 0xFF;
        crc = (crc >> 8) ^ table[index];
    }
    return crc;
}

// ============================================================================
// Unified checksum context that works with both CRC32 and SHA-256
// Uses PicoSHA2 library for SHA-256 (header-only, MIT licensed)
// ============================================================================

struct ChecksumContext {
    format::ChecksumAlgo algo;
    uint32_t crc;                              // For CRC32
    picosha2::hash256_one_by_one sha_hasher;   // For SHA-256
};

static void checksum_init(ChecksumContext* ctx, format::ChecksumAlgo algo) {
    ctx->algo = algo;
    if (algo == format::ChecksumAlgo::CRC32) {
        ctx->crc = 0xFFFFFFFF;
    }
    // SHA-256 hasher is initialized by its constructor
}

static void checksum_update(ChecksumContext* ctx, const void* data, size_t length) {
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    if (ctx->algo == format::ChecksumAlgo::CRC32) {
        ctx->crc = crc32_update(ctx->crc, data, length);
    } else if (ctx->algo == format::ChecksumAlgo::SHA256) {
        ctx->sha_hasher.process(bytes, bytes + length);
    }
}

static void checksum_final(ChecksumContext* ctx, uint8_t* out, size_t* out_len) {
    if (ctx->algo == format::ChecksumAlgo::CRC32) {
        uint32_t final_crc = ctx->crc ^ 0xFFFFFFFF;
        memcpy(out, &final_crc, 4);
        *out_len = 4;
    } else if (ctx->algo == format::ChecksumAlgo::SHA256) {
        ctx->sha_hasher.finish();
        std::vector<unsigned char> hash(picosha2::k_digest_size);
        ctx->sha_hasher.get_hash_bytes(hash.begin(), hash.end());
        memcpy(out, hash.data(), 32);
        *out_len = 32;
    } else {
        *out_len = 0;
    }
}

// ============================================================================

// Validate a single weight value
static bool validate_weight(float w) {
    // Check for NaN
    if (std::isnan(w)) return false;
    // Check for Inf
    if (std::isinf(w)) return false;
    // Check for unreasonable magnitude
    if (std::fabs(w) > format::MAX_WEIGHT_MAGNITUDE) return false;
    return true;
}

// ============================================================================
// Shared chunk parsing helpers (used by nn_load_ogxf and nn_load_ensemble_ogxf)
// ============================================================================

// Intermediate state for parsed chunks
struct NetworkChunkData {
    bool has_netw = false, has_feat = false, has_layr = false, has_wght = false;
    bool has_expr = false, has_rout = false, has_mxoe = false;
    bool has_dinp = false;

    format::NetwChunk netw = {};
    format::FeatChunk feat = {};
    std::vector<format::LayerDef> layers;

    uint16_t expr_num_features = 0;
    uint16_t expr_hidden_size = 0;
    uint16_t expr_feature_ids[NN_MAX_EXPERT_FEATURES] = {0};

    uint16_t rout_num_features = 0;
    uint16_t rout_feature_ids[NN_MAX_EXPERT_FEATURES] = {0};

    format::MxoeChunkHeader mxoe_hdr = {};
    std::vector<float> mxoe_weights;
    bool has_mxoe_routing = false;
    uint8_t mxoe_router_default_expert = 0;
    uint8_t mxoe_router_num_rules = 0;
    MoeRoutingRule mxoe_routing_rules[NN_MAX_MOE_ROUTING_RULES] = {};

    // DINP chunk: dense input -> hidden1 weight matrix for DENSE_FLOAT networks
    format::DinpChunkHeader dinp_hdr = {};
    std::vector<float> dinp_weights;

    // ACTL chunk: optional piecewise-linear activation LUT (NN_ACT_PIECEWISE_LINEAR).
    bool has_actl = false;
    PiecewiseLut actl_lut = {};

    // QUAN chunk: the quantization descriptor (docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md).
    // Written BEFORE WGHT precisely so it is here by the time parse_wght_chunk
    // meets bytes whose element width it says.
    bool has_quan = false;
    QuantModel quant;

    // EXH1 chunk: expert -> hidden1 projection W_e2h1 (EXPERT_MODE_H1). Presence
    // is authoritative for H1 mode (Section 2.3 conflict rule).
    bool has_exh1 = false;
    uint16_t exh1_input_size = 0;
    uint16_t exh1_hidden1_size = 0;
    std::vector<float> exh1_weights;  // row-major [expert_input_size][hidden1_size]
};

// Parse a single non-WGHT chunk into NetworkChunkData.
// Returns SUCCESS on success, an error code on failure, or INVALID_CHUNK if not handled.
static IOResult parse_network_chunk(uint32_t chunk_type, const uint8_t* data, size_t length,
                                    NetworkChunkData* ncd) {
    if (chunk_type == format::CHUNK_NETW) {
        if (length < sizeof(format::NetwChunk)) return IOResult::CORRUPT_DATA;
        memcpy(&ncd->netw, data, sizeof(ncd->netw));
        // reserved[0] is num_outputs (0 meaning the legacy 5) and it is a
        // uint8_t, so a corrupt or hand-built file can declare a width no struct
        // in this binary has room for. Refuse it HERE, the one place both a
        // single network and every ensemble sub-network parse NETW through,
        // because everything downstream trusts the field: apply_network_chunks
        // takes it verbatim, and nn_init_batch_gradients_sized then memsets
        // num_outputs floats into output_bias_gradients[NN_OUTPUT_SIZE], the
        // FIRST member of BatchGradients, so an over-wide declaration corrupts
        // hidden2_bias_gradients silently rather than crashing. Bounded and not
        // clamped on purpose: a clamp would load the file and then mis-parse its
        // weight stream against a narrower output layer than it was written for.
        if (ncd->netw.reserved[0] > NN_OUTPUT_SIZE) return IOResult::CORRUPT_DATA;
        ncd->has_netw = true;
    } else if (chunk_type == format::CHUNK_FEAT) {
        if (length < sizeof(format::FeatChunk)) return IOResult::CORRUPT_DATA;
        memcpy(&ncd->feat, data, sizeof(ncd->feat));
        ncd->has_feat = true;
    } else if (chunk_type == format::CHUNK_QUAN) {
        if (!quan_chunk_parse(data, length, &ncd->quant)) return IOResult::CORRUPT_DATA;
        ncd->has_quan = true;
    } else if (chunk_type == format::CHUNK_LAYR) {
        if (length < sizeof(format::LayrChunkHeader)) return IOResult::CORRUPT_DATA;
        format::LayrChunkHeader layr_hdr;
        memcpy(&layr_hdr, data, sizeof(layr_hdr));
        size_t expected = sizeof(layr_hdr) + layr_hdr.num_layers * sizeof(format::LayerDef);
        if (length < expected) return IOResult::CORRUPT_DATA;
        ncd->layers.resize(layr_hdr.num_layers);
        for (int i = 0; i < layr_hdr.num_layers; i++) {
            memcpy(&ncd->layers[i], data + sizeof(layr_hdr) + i * sizeof(format::LayerDef),
                   sizeof(format::LayerDef));
        }
        ncd->has_layr = true;
    } else if (chunk_type == format::CHUNK_EXPR) {
        if (length >= sizeof(format::ExprChunkHeader)) {
            format::ExprChunkHeader ehdr;
            memcpy(&ehdr, data, sizeof(ehdr));
            // Reject file-supplied counts that exceed the fixed-size arrays they
            // index (expert_feature_ids[16], expert_weights[16][32],
            // expert_biases[32]) and the stack-allocated expert_values[16] used
            // at eval time. Without this a malformed EXPR is a corruption primitive.
            if (ehdr.num_features > NN_MAX_EXPERT_FEATURES) return IOResult::CORRUPT_DATA;
            if (ehdr.hidden_size > NN_EXPERT_HIDDEN_SIZE) return IOResult::CORRUPT_DATA;
            ncd->expr_num_features = ehdr.num_features;
            ncd->expr_hidden_size = ehdr.hidden_size;
            ncd->has_expr = true;
            size_t off = sizeof(ehdr);
            for (int i = 0; i < ncd->expr_num_features && i < NN_MAX_EXPERT_FEATURES; i++) {
                if (off + 2 > length) break;
                memcpy(&ncd->expr_feature_ids[i], data + off, 2);
                off += 2;
            }
        }
    } else if (chunk_type == format::CHUNK_ROUT) {
        if (length >= sizeof(format::RoutChunkHeader)) {
            format::RoutChunkHeader rhdr;
            memcpy(&rhdr, data, sizeof(rhdr));
            // router_feature_ids[16] / router_values[16] bound.
            if (rhdr.num_features > NN_MAX_EXPERT_FEATURES) return IOResult::CORRUPT_DATA;
            ncd->rout_num_features = rhdr.num_features;
            ncd->has_rout = true;
            size_t off = sizeof(rhdr);
            for (int i = 0; i < ncd->rout_num_features && i < NN_MAX_EXPERT_FEATURES; i++) {
                if (off + 2 > length) break;
                memcpy(&ncd->rout_feature_ids[i], data + off, 2);
                off += 2;
            }
        }
    } else if (chunk_type == format::CHUNK_MXOE) {
        if (length < sizeof(format::MxoeChunkHeader)) return IOResult::SUCCESS;
        memcpy(&ncd->mxoe_hdr, data, sizeof(ncd->mxoe_hdr));

        if (ncd->mxoe_hdr.num_experts < 2 || ncd->mxoe_hdr.num_experts > NN_MAX_MOE_EXPERTS)
            return IOResult::CORRUPT_DATA;
        if (ncd->mxoe_hdr.h1_size > NN_MAX_MOE_H1_SIZE ||
            ncd->mxoe_hdr.h2_size > NN_MAX_MOE_H2_SIZE ||
            ncd->mxoe_hdr.expert_hidden_size > NN_MAX_MOE_EXPERT_HIDDEN ||
            ncd->mxoe_hdr.gate_hidden_size > NN_MAX_MOE_GATE_HIDDEN)
            return IOResult::CORRUPT_DATA;
        // num_gate_features indexes moe_gate_weights[K][NN_MAX_EXPERT_FEATURES]
        // and moe_gate_h1_weights[gh][NN_MAX_EXPERT_FEATURES] in apply_network_chunks.
        if (ncd->mxoe_hdr.num_gate_features > NN_MAX_EXPERT_FEATURES)
            return IOResult::CORRUPT_DATA;

        const int mK = ncd->mxoe_hdr.num_experts, mh1 = ncd->mxoe_hdr.h1_size;
        const int mh2 = ncd->mxoe_hdr.h2_size, mexp_h = ncd->mxoe_hdr.expert_hidden_size;
        const int mgf = ncd->mxoe_hdr.num_gate_features, mgh = ncd->mxoe_hdr.gate_hidden_size;

        size_t exp_w = 0;
        if (mgh == 0) exp_w += mK * mgf + mK;
        else exp_w += mgh * mgf + mgh + mK * mgh + mK;
        // PROB_OUTPUT_SIZE: the MXOE chunk has no output-width field, so its
        // head->output block is the legacy width by definition. Sizing it with
        // NN_OUTPUT_SIZE would make this build compute a different length than
        // the writer used and reject every MoE file ever written.
        exp_w += mK * ((size_t)mh2 * mh1 + mh2 + (size_t)mh2 * mexp_h +
                        (size_t)ogx::nn::PROB_OUTPUT_SIZE * mh2 + ogx::nn::PROB_OUTPUT_SIZE);

        size_t offset = sizeof(ncd->mxoe_hdr);
        size_t weight_bytes = exp_w * sizeof(float);
        if (offset + weight_bytes > length) return IOResult::CORRUPT_DATA;

        ncd->mxoe_weights.resize(exp_w);
        memcpy(ncd->mxoe_weights.data(), data + offset, weight_bytes);

        // Parse routing rules
        size_t routing_offset = offset + weight_bytes;
        if (ncd->mxoe_hdr.router_mode == 1 && routing_offset + 4 <= length) {
            const uint8_t* rd = data + routing_offset;
            size_t rl = length - routing_offset;
            if (rl >= 4) {
                ncd->mxoe_router_default_expert = rd[0];
                ncd->mxoe_router_num_rules = rd[1];
                size_t roff = 4;
                for (int r = 0; r < ncd->mxoe_router_num_rules && r < NN_MAX_MOE_ROUTING_RULES; r++) {
                    if (roff + 4 > rl) break;
                    ncd->mxoe_routing_rules[r].expert = rd[roff];
                    // Clamp the stored count to the conditions[] array bound — it
                    // drives the eval-time loop in nn_evaluate_routing_rule, so a
                    // raw value > MAX is an OOB read of conditions[] (OGXF R5).
                    int nc = rd[roff + 1];
                    if (nc > NN_MAX_MOE_RULE_CONDITIONS) nc = NN_MAX_MOE_RULE_CONDITIONS;
                    ncd->mxoe_routing_rules[r].num_conditions = (uint8_t)nc;
                    roff += 4;
                    for (int c = 0; c < nc; c++) {
                        if (roff + 8 > rl) break;
                        uint16_t fid; memcpy(&fid, rd + roff, 2);
                        ncd->mxoe_routing_rules[r].conditions[c].feature_id = fid;
                        ncd->mxoe_routing_rules[r].conditions[c].op = rd[roff + 2];
                        float th; memcpy(&th, rd + roff + 4, 4);
                        ncd->mxoe_routing_rules[r].conditions[c].threshold = th;
                        roff += 8;
                    }
                }
                ncd->has_mxoe_routing = true;
            }
        }
        ncd->has_mxoe = true;
    } else if (chunk_type == format::CHUNK_DINP) {
        if (length < sizeof(format::DinpChunkHeader)) return IOResult::CORRUPT_DATA;
        memcpy(&ncd->dinp_hdr, data, sizeof(ncd->dinp_hdr));

        if (ncd->dinp_hdr.float_sentinel != 1.0f) return IOResult::CORRUPT_DATA;
        if (ncd->dinp_hdr.weight_format != static_cast<uint32_t>(format::WeightFormat::FLOAT32))
            return IOResult::UNSUPPORTED_FEATURE;
        if (ncd->dinp_hdr.dense_input_size == 0 ||
            ncd->dinp_hdr.dense_input_size > NN_MAX_DENSE_INPUTS)
            return IOResult::CORRUPT_DATA;
        if (ncd->dinp_hdr.hidden1_size == 0 ||
            ncd->dinp_hdr.hidden1_size > NN_MAX_HIDDEN1_SIZE)
            return IOResult::CORRUPT_DATA;

        size_t expected_count =
            static_cast<size_t>(ncd->dinp_hdr.dense_input_size) * ncd->dinp_hdr.hidden1_size;
        if (ncd->dinp_hdr.weight_count != expected_count) return IOResult::CORRUPT_DATA;

        size_t weight_bytes = expected_count * sizeof(float);
        if (length < sizeof(ncd->dinp_hdr) + weight_bytes) return IOResult::CORRUPT_DATA;

        ncd->dinp_weights.resize(expected_count);
        memcpy(ncd->dinp_weights.data(), data + sizeof(ncd->dinp_hdr), weight_bytes);
        ncd->has_dinp = true;
    } else if (chunk_type == format::CHUNK_EXH1) {
        if (length < sizeof(format::Exh1ChunkHeader)) return IOResult::CORRUPT_DATA;
        format::Exh1ChunkHeader eh;
        memcpy(&eh, data, sizeof(eh));

        if (eh.float_sentinel != 1.0f) return IOResult::CORRUPT_DATA;
        if (eh.weight_format != static_cast<uint32_t>(format::WeightFormat::FLOAT32))
            return IOResult::UNSUPPORTED_FEATURE;
        if (eh.expert_input_size == 0 || eh.expert_input_size > NN_MAX_EXPERT_FEATURES)
            return IOResult::CORRUPT_DATA;
        if (eh.hidden1_size == 0 || eh.hidden1_size > NN_MAX_HIDDEN1_SIZE)
            return IOResult::CORRUPT_DATA;

        size_t expected_count =
            static_cast<size_t>(eh.expert_input_size) * eh.hidden1_size;
        if (eh.weight_count != expected_count) return IOResult::CORRUPT_DATA;

        size_t weight_bytes = expected_count * sizeof(float);
        if (length < sizeof(eh) + weight_bytes) return IOResult::CORRUPT_DATA;

        ncd->exh1_input_size = eh.expert_input_size;
        ncd->exh1_hidden1_size = eh.hidden1_size;
        ncd->exh1_weights.resize(expected_count);
        memcpy(ncd->exh1_weights.data(), data + sizeof(eh), weight_bytes);
        ncd->has_exh1 = true;
    } else if (chunk_type == format::CHUNK_ACTL) {
        // ACTL header: float sentinel, uint8 algorithm, uint32 num_segments,
        // float left_sat, float right_sat, float x_step.
        // Followed by num_segments × 3 float (x_start, slope, intercept).
        struct ActlHeader {
            float    float_sentinel;     // 1.0f
            uint8_t  algorithm_code;     // 0 = piecewise linear
            uint8_t  reserved[3];
            uint32_t num_segments;
            float    left_sat;
            float    right_sat;
            float    x_step;             // 0 = non-uniform (binary search)
        };
        if (length < sizeof(ActlHeader)) return IOResult::CORRUPT_DATA;
        ActlHeader hdr;
        memcpy(&hdr, data, sizeof(hdr));
        if (hdr.float_sentinel != 1.0f) return IOResult::CORRUPT_DATA;
        if (hdr.algorithm_code != 0) return IOResult::UNSUPPORTED_FEATURE;
        if (hdr.num_segments == 0 || hdr.num_segments > 65536) return IOResult::CORRUPT_DATA;
        size_t bytes_per_seg = 3 * sizeof(float);
        size_t expected = sizeof(hdr) + (size_t)hdr.num_segments * bytes_per_seg;
        if (length < expected) return IOResult::CORRUPT_DATA;

        ncd->actl_lut.algorithm_code = hdr.algorithm_code;
        ncd->actl_lut.left_sat = hdr.left_sat;
        ncd->actl_lut.right_sat = hdr.right_sat;
        ncd->actl_lut.x_step = hdr.x_step;
        ncd->actl_lut.x_starts.resize(hdr.num_segments);
        ncd->actl_lut.slopes.resize(hdr.num_segments);
        ncd->actl_lut.intercepts.resize(hdr.num_segments);
        const float* segs = reinterpret_cast<const float*>(data + sizeof(hdr));
        for (uint32_t i = 0; i < hdr.num_segments; i++) {
            ncd->actl_lut.x_starts[i]   = segs[3*i + 0];
            ncd->actl_lut.slopes[i]     = segs[3*i + 1];
            ncd->actl_lut.intercepts[i] = segs[3*i + 2];
        }
        ncd->has_actl = true;
    } else {
        return IOResult::INVALID_CHUNK;
    }
    return IOResult::SUCCESS;
}

// The input twin of num_outputs_fits_width(): the width a sparse file DECLARES,
// against the width its own FEAT chunk implies.
//
// On the sparse path nn->input_size is two things at once. It is the row count
// of the input matrix the WGHT stream fills, and it is the bound every feature
// index is generated under, and FEAT is the other statement of that same one
// number. So the test is EQUALITY, and this is the axis where an inequality
// would be wrong in both directions: a file declaring fewer rows than its
// encoding implies has features whose rows were never stored and whose indices
// run past the allocation, and one declaring more has rows no feature index can
// reach. Neither is what the file says it is, and nothing downstream says so.
//
// That is what separates this axis from the output one, where a `<=` is right:
// num_outputs there is a SEPARATE semantic declaration of how many outputs
// carry meaning, and a narrow one over a wide stored layer is how deep_bearoff
// and gammon_race are shipped. There is no second declaration here.
//
// Sparse only, for the reason nn_load_ogxf's own feature-count check is sparse
// only: a DENSE_FLOAT input vector does not follow the pip/bar/borne-off
// decomposition, so there is nothing to count it against. Counted with the
// format layer's calc_feature_count() because what is in hand here is the
// CHUNK, not a populated FeatureEncoding, which apply_network_chunks fills
// later; test_feat_aux_counters_agree pins that counter, its nn_eval.cpp
// sibling nn_encoding_feature_count() and FeatureConfig::feature_count() to one
// value, so all three are the same question.
//
// A file with no FEAT chunk is left to the MISSING_CHUNK it already earns.
// Otherwise FEAT precedes WGHT in every file this writer produces, the ordering
// the dense-input branch in parse_wght_chunk already relies on.
static bool sparse_input_width_matches_encoding(const NetworkChunkData* ncd, int input_size) {
    if (!ncd->has_feat) return true;
    if (ncd->feat.encoding_style == static_cast<uint8_t>(format::EncodingType::DENSE_FLOAT))
        return true;
    return input_size == static_cast<int>(format::calc_feature_count(ncd->feat));
}

// Parse a QUANTIZED WGHT chunk into a network's quantized store.
//
// Stage 3 of docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md, and the inverse of
// build_quantized_wght_payload below: the same layer order, the same element
// widths, the same float tail. What it produces is a network that EVALUATES,
// which is what separates this from nn_quant_read_ogxf (descriptors and
// payloads only, the writer's gate).
//
// The float weights are never allocated. nn->input_weights stays null and
// chain->weights[0..N-1] stay empty, so a reader that wants floats out of a
// quantized model gets a null pointer rather than integers read as floats;
// nn_is_quantized() is the predicate it should have asked first.
static IOResult parse_wght_quantized(const uint8_t* data, size_t length,
                                     const format::WghtChunkHeader& wght_hdr,
                                     const NetworkChunkData* ncd, NNEvalNetwork* nn) {
    if (!ncd->has_quan) return IOResult::MISSING_CHUNK;
    if (!ncd->has_layr || ncd->layers.empty()) return IOResult::MISSING_CHUNK;
    // Section 2 of the plan, enforced at LOAD as well as in the writer and the
    // transform tool, because a quantized file could be hand-built and a file
    // that loads and is quietly wrong is the failure the table exists to
    // prevent (plan risk 5).
    if (ncd->feat.encoding_style == static_cast<uint8_t>(format::EncodingType::DENSE_FLOAT))
        return IOResult::UNSUPPORTED_FEATURE;

    const int N = static_cast<int>(ncd->layers.size()) - 1;  // hidden layers
    if (N < 1 || N > NN_MAX_DENSE_HIDDEN_LAYERS) return IOResult::UNSUPPORTED_FEATURE;

    nn->input_size = ncd->layers[0].input_size;
    nn->hidden1_size = ncd->layers[0].output_size;
    nn->hidden2_size = (ncd->layers.size() >= 3) ? ncd->layers[1].output_size : 0;
    if (nn->input_size <= 0 || nn->input_size > NN_MAX_INPUT_SIZE) return IOResult::CORRUPT_DATA;
    // A quantized file misindexes exactly as a float one does, its int16 rows
    // being indexed by the same feature ids, so it asks the same question.
    if (!sparse_input_width_matches_encoding(ncd, nn->input_size))
        return IOResult::ENCODING_MISMATCH;
    if (nn->hidden1_size <= 0 || nn->hidden1_size > NN_MAX_HIDDEN1_SIZE) return IOResult::CORRUPT_DATA;
    if (nn->hidden2_size < 0 || nn->hidden2_size > NN_MAX_HIDDEN2_SIZE) return IOResult::CORRUPT_DATA;

    int hsizes[NN_MAX_DENSE_HIDDEN_LAYERS];
    for (int i = 0; i < N; i++) {
        hsizes[i] = ncd->layers[i].output_size;
        if (hsizes[i] <= 0 || hsizes[i] > NN_MAX_DENSE_LAYER_WIDTH) return IOResult::CORRUPT_DATA;
    }

    // The descriptor carries tiers and scales; the SHAPES are LAYR's, and are
    // filled in here. That split is deliberate: one place says how wide a layer
    // is, so a QUAN that disagreed with LAYR could not read a different matrix
    // out of the same bytes.
    QuantModel q = ncd->quant;
    if (static_cast<int>(q.layers.size()) != N) return IOResult::CORRUPT_DATA;
    for (int L = 0; L < N; L++) {
        q.layers[L].in = (L == 0) ? nn->input_size : hsizes[L - 1];
        q.layers[L].out = hsizes[L];
        if (q.layers[L].tier == QuantTier::FLOAT) return IOResult::CORRUPT_DATA;
        // Mode I (int8 activations, int32 accumulation) has a kernel but no QAT
        // run to feed it, and its error on every shipped model is 20 to 40 times
        // the transparent bar. Refused LOUDLY rather than evaluated at a cost
        // nothing has measured (plan section 0, stage 3).
        if (quant_tier_is_integer_mode(q.layers[L].tier)) return IOResult::UNSUPPORTED_FEATURE;
    }
    // Layer 0's int32 accumulator is exact only because feature counts are 1,
    // and int16 is the width that argument was made at (plan section 3.1).
    if (q.layers[0].tier != QuantTier::I16F) return IOResult::UNSUPPORTED_FEATURE;

    size_t consumed = 0;
    if (length < sizeof(wght_hdr)) return IOResult::CORRUPT_DATA;
    if (!quant_weights_parse(data + sizeof(wght_hdr), length - sizeof(wght_hdr), &q, &consumed))
        return IOResult::CORRUPT_DATA;

    // The float tail is the output layer, float on every tier (plan §3.4).
    // Its width is what the file's final LAYR entry declares, NOT the build
    // constant: sizing it with NN_OUTPUT_SIZE would compute a longer tail than
    // any quantized file on disk contains and reject every one of them.
    const int q_out = ncd->layers[N].output_size;
    if (q_out <= 0 || q_out > NN_OUTPUT_SIZE) return IOResult::CORRUPT_DATA;
    const size_t tail_w = static_cast<size_t>(hsizes[N - 1]) * static_cast<size_t>(q_out);
    const size_t tail_bytes = (tail_w + static_cast<size_t>(q_out)) * sizeof(float);
    if (length != sizeof(wght_hdr) + consumed + tail_bytes) return IOResult::CORRUPT_DATA;

    if (nn->dense_chain) {
        dense_chain_destroy(nn->dense_chain);
        nn->dense_chain = nullptr;
    }
    nn->dense_chain = dense_chain_create_sparse_deep(hsizes, N, q_out);
    if (!nn->dense_chain) return IOResult::CORRUPT_DATA;
    DenseMlpChain* chain = nn->dense_chain;

    const float* tail = reinterpret_cast<const float*>(data + sizeof(wght_hdr) + consumed);
    for (size_t i = 0; i < tail_w; i++) {
        if (!validate_weight(tail[i])) return IOResult::WEIGHT_VALIDATION_FAILED;
        chain->weights[N][i] = tail[i];
    }
    for (size_t i = 0; i < static_cast<size_t>(q_out); i++) {
        if (!validate_weight(tail[tail_w + i])) return IOResult::WEIGHT_VALIDATION_FAILED;
        chain->biases[N][i] = tail[tail_w + i];
    }

    chain->quantized = 1;
    chain->layer_tier.assign(static_cast<size_t>(N), 0);
    chain->qweights16.resize(static_cast<size_t>(N));
    chain->qweights8.resize(static_cast<size_t>(N));
    chain->qweights_f16.resize(static_cast<size_t>(N));
    chain->qbiases.resize(static_cast<size_t>(N));
    chain->weight_inv_scale.assign(static_cast<size_t>(N), 1.0f);
    chain->act_ceiling.assign(static_cast<size_t>(N), 0.0f);
    chain->act_scale.assign(static_cast<size_t>(N), 0.0f);
    chain->inv_act_weight_scale.assign(static_cast<size_t>(N), 0.0f);

    for (int L = 0; L < N; L++) {
        const QuantLayer& ly = q.layers[static_cast<size_t>(L)];
        chain->layer_tier[static_cast<size_t>(L)] = static_cast<uint8_t>(ly.tier);
        // fp16 needs no scale to undo; the other tiers store q = round(w * SW).
        chain->weight_inv_scale[static_cast<size_t>(L)] =
            (ly.tier == QuantTier::F16 || ly.weight_scale == 0.0f) ? 1.0f : 1.0f / ly.weight_scale;
        chain->qweights16[static_cast<size_t>(L)] = ly.w16;
        chain->qweights8[static_cast<size_t>(L)] = ly.w8;
        chain->qweights_f16[static_cast<size_t>(L)] = ly.wh;
        chain->qbiases[static_cast<size_t>(L)] = ly.qbias;
        if (L == 0) {
            // Layer 0's bias is int32 at S0, in the accumulator's own units.
            if (chain->qbiases[0].size() != static_cast<size_t>(hsizes[0]))
                return IOResult::CORRUPT_DATA;
        } else {
            if (ly.fbias.size() != static_cast<size_t>(hsizes[L]))
                return IOResult::CORRUPT_DATA;
            chain->biases[static_cast<size_t>(L)] = ly.fbias;
            // The float weights of a quantized layer are never allocated.
            chain->weights[static_cast<size_t>(L)].clear();
            chain->weights[static_cast<size_t>(L)].shrink_to_fit();
        }
    }

    // No float input matrix, and no float layer-0 bias: both live in the
    // quantized store now, and leaving stale zeros here would make a float
    // reader look like it had merely loaded an all-zero network.
    free(nn->input_weights);
    nn->input_weights = nullptr;
    nn->input_weights_capacity = 0;
    memset(nn->biases, 0, sizeof(nn->biases));

    // A quantized WGHT carries no legacy expert tail (section 2 refuses the
    // expert hidden layer outright); EXH1, which is float, is applied later
    // from its own chunk.
    nn->expert_input_size = 0;
    nn->expert_hidden_size = 0;
    return IOResult::SUCCESS;
}

// Parse WGHT chunk and write weights into NNEvalNetwork.
static IOResult parse_wght_chunk(const uint8_t* data, size_t length,
                                 const NetworkChunkData* ncd, NNEvalNetwork* nn,
                                 bool do_validate) {
    if (length < sizeof(format::WghtChunkHeader)) return IOResult::CORRUPT_DATA;
    format::WghtChunkHeader wght_hdr;
    memcpy(&wght_hdr, data, sizeof(wght_hdr));

    if (wght_hdr.float_sentinel != 1.0f) return IOResult::CORRUPT_DATA;
    if (wght_hdr.weight_format == static_cast<uint32_t>(format::WeightFormat::INT8_QUANTIZED))
        return parse_wght_quantized(data, length, wght_hdr, ncd, nn);
    if (do_validate && wght_hdr.weight_format != static_cast<uint32_t>(format::WeightFormat::FLOAT32))
        return IOResult::UNSUPPORTED_FEATURE;

    if (do_validate) {
        size_t expected_bytes = wght_hdr.weight_count * sizeof(float);
        if (length != sizeof(wght_hdr) + expected_bytes)
            return IOResult::CORRUPT_DATA;
    }

    const float* wp = reinterpret_cast<const float*>(data + sizeof(wght_hdr));
    size_t wi = 0;
    size_t wc = wght_hdr.weight_count;

    if (!ncd->has_layr || ncd->layers.empty()) return IOResult::MISSING_CHUNK;

    nn->input_size = ncd->layers[0].input_size;
    nn->hidden1_size = ncd->layers[0].output_size;
    nn->hidden2_size = (ncd->layers.size() >= 3) ? ncd->layers[1].output_size : 0;

    // Dense networks store the input->h1 matrix in the DINP chunk, not WGHT.
    // FEAT is required to precede WGHT in the file, so encoding_style is known here.
    const bool dense_input =
        (ncd->feat.encoding_style == static_cast<uint8_t>(format::EncodingType::DENSE_FLOAT));

    // --- Validate file-supplied architecture dimensions BEFORE any weight
    // write. The sizes below come straight from the LAYR chunk; left unchecked
    // they index past the fixed-size nn->weights / nn->biases /
    // hidden2_weights_expert arrays (load-time corruption) or overflow the
    // dense eval scratch buffers buf_a/buf_b[NN_MAX_DENSE_LAYER_WIDTH]
    // (deferred eval-time corruption). See OGXF C1/C4.
    if (dense_input) {
        // Dense path: widths flow through heap chain vectors and the
        // NN_MAX_DENSE_LAYER_WIDTH eval scratch buffers.
        if (nn->input_size <= 0 || nn->input_size > NN_MAX_DENSE_LAYER_WIDTH)
            return IOResult::CORRUPT_DATA;
        for (const auto& ld : ncd->layers) {
            if (ld.output_size == 0 || ld.output_size > NN_MAX_DENSE_LAYER_WIDTH)
                return IOResult::CORRUPT_DATA;
        }
    } else {
        // Sparse NNUE path: the input layer indexes fixed nn->weights
        // [NN_MAX_INPUT_SIZE][NN_MAX_HIDDEN1_SIZE] and nn->biases; h2 indexes the
        // fixed hidden2_weights_expert[NN_MAX_HIDDEN2_SIZE][...].
        if (nn->input_size <= 0 || nn->input_size > NN_MAX_INPUT_SIZE)
            return IOResult::CORRUPT_DATA;
        // In range is not the same as right. The width above is LAYR[0]'s, and
        // it is the one the network is BUILT at; nn_load_ogxf's step 4 checks
        // NETW.input_size, a field no reader reads back. So a file whose LAYR
        // and FEAT disagree loaded and misindexed, and an ensemble sub-network
        // had no feature-count check on any field at all. This line is the door
        // both of them pass through. ENCODING_MISMATCH rather than the
        // CORRUPT_DATA its neighbours return: it is the same fault step 4
        // already names, on the field that is actually used.
        if (!sparse_input_width_matches_encoding(ncd, nn->input_size))
            return IOResult::ENCODING_MISMATCH;
        if (nn->hidden1_size <= 0 || nn->hidden1_size > NN_MAX_HIDDEN1_SIZE)
            return IOResult::CORRUPT_DATA;
        if (nn->hidden2_size < 0 || nn->hidden2_size > NN_MAX_HIDDEN2_SIZE)
            return IOResult::CORRUPT_DATA;
    }
    // (Dense h2 lives in the heap chain and may legitimately exceed
    // NN_MAX_HIDDEN2_SIZE; the expert-tail loop below is index-bounded instead.)

    #define NEXT_W(dst) do { if (wi >= wc) return IOResult::CORRUPT_DATA; \
        float _w = wp[wi++]; \
        if (do_validate && !validate_weight(_w)) return IOResult::WEIGHT_VALIDATION_FAILED; \
        (dst) = _w; } while(0)
    #define NEXT_W_OPT(dst) do { if (wi >= wc) goto done_expert; \
        float _w = wp[wi++]; \
        if (do_validate && !validate_weight(_w)) return IOResult::WEIGHT_VALIDATION_FAILED; \
        (dst) = _w; } while(0)

    // How many of the stored outputs this file says carry meaning. reserved[0]
    // of 0 means the legacy 5, read exactly as apply_network_chunks reads it,
    // and hoisted above the dense/sparse split because the pairing below is a
    // question about two header fields and not about either layout.
    const int declared_outputs = ncd->netw.reserved[0] > 0 ? ncd->netw.reserved[0] : 5;

    // The width fault neither the layer check nor the encoding check can see: a
    // file declaring six outputs with reserved[2] clear makes the cubeful slot a
    // SIGMOID, confined to (0, 1) where the quantity it holds is a signed
    // per-unit equity running to about +-3. Such a net trains, reports a
    // plausible number and is wrong by construction. reserved[2] is read
    // verbatim into output_linear_mask by apply_network_chunks, so the field
    // checked here is the field the network will run on, and CORRUPT_DATA is
    // what every other structural width fault in this function returns.
    if (!linear_mask_fits_num_outputs(declared_outputs, ncd->netw.reserved[2]))
        return IOResult::CORRUPT_DATA;

    if (dense_input) {
        // Dense path (Task 2a, generalised to N hidden layers in Task 8):
        // post-h1 layers live in the heap-owned chain. chain->weights[0] /
        // chain->biases[0] hold layer 0 (input -> h1); the DINP loader
        // populates weights[0], we fill biases[0] here. chain->weights[i] and
        // chain->biases[i] for i in 1..N hold the remaining hidden->hidden
        // and hidden->output layers.
        //
        // Ordering note: parse_wght_chunk runs during chunk iteration; the DINP
        // chunk is buffered into ncd and applied later in apply_network_chunks.
        // So nn->dense_chain may still be null here even though we have a dense
        // network — we allocate it on demand, populate everything except layer
        // 0, and let apply_network_chunks fill weights[0] from ncd->dinp_weights.
        if (!ncd->has_dinp) return IOResult::MISSING_CHUNK;
        // LAYR holds one entry per layer (input->h1, h_i->h_{i+1}, ..., h_N->out).
        // N = num_hidden_layers = layers.size() - 1.
        if (ncd->layers.size() < 2) return IOResult::CORRUPT_DATA;
        const int N = static_cast<int>(ncd->layers.size()) - 1;
        if (N < 1 || N > NN_MAX_DENSE_HIDDEN_LAYERS) return IOResult::UNSUPPORTED_FEATURE;
        // Output size comes from the last LAYR entry (output layer): it is
        // NN_OUTPUT_SIZE (5) for OGX models, 1 for scalar-equity networks.
        const int out_size = ncd->layers[N].output_size;
        if (out_size <= 0) return IOResult::CORRUPT_DATA;

        if (!nn->dense_chain) nn->dense_chain = dense_chain_create();
        DenseMlpChain* chain = nn->dense_chain;
        if (!chain) return IOResult::CORRUPT_DATA;
        chain->input_size = ncd->dinp_hdr.dense_input_size;
        chain->layout = ncd->dinp_hdr.layout;
        chain->hidden_activation = ncd->netw.hidden_activation;
        chain->output_activation = ncd->netw.output_activation;
        chain->sparse_input = 0;

        chain->num_hidden_layers = static_cast<uint8_t>(N);
        chain->hidden_sizes.resize(N);
        for (int i = 0; i < N; i++) chain->hidden_sizes[i] = ncd->layers[i].output_size;
        chain->output_size = out_size;
        chain->weights.assign(N + 1, std::vector<float>{});
        chain->biases.assign(N + 1, std::vector<float>{});

        // weights[0] populated by DINP loader (apply_network_chunks). Read h1
        // biases (layer 0's output biases) into chain->biases[0].
        chain->biases[0].resize(nn->hidden1_size);
        for (int h = 0; h < nn->hidden1_size; h++)
            NEXT_W(chain->biases[0][h]);

        // Layers 1..N: weights [out × in] row-major, then biases [out].
        // Layer i takes hidden_sizes[i-1] inputs and emits hidden_sizes[i]
        // outputs (or `out_size` outputs for the final layer).
        for (int li = 1; li <= N; li++) {
            const int in_dim = chain->hidden_sizes[li - 1];
            const int out_dim = (li == N) ? out_size : chain->hidden_sizes[li];
            chain->weights[li].resize(static_cast<size_t>(out_dim) * in_dim);
            for (size_t i = 0; i < chain->weights[li].size(); i++)
                NEXT_W(chain->weights[li][i]);
            chain->biases[li].resize(out_dim);
            for (int o = 0; o < out_dim; o++)
                NEXT_W(chain->biases[li][o]);
        }
    } else {
        // Sparse NNUE path: input layer stays in nn->input_weights / nn->biases
        // (so the NNUE accumulator can index by sparse feature ids).
        // Post-h1 layers live in nn->dense_chain (sparse_input=1 chain), so we
        // allocate it on demand here. weights[0] / biases[0] are left empty.
        //
        // The input matrix is heap-owned and packed to input_size ×
        // hidden1_size, both of which were read from LAYR above, so it is
        // allocated here rather than being part of the struct. The read order
        // below (input-major) is exactly the packed layout, so the on-disk
        // format is unchanged.
        if (nn_alloc_input_weights(nn) != 0) return IOResult::READ_ERROR;
        for (int i = 0; i < nn->input_size; i++) {
            nn_weight_t* row = nn_input_row_mut(nn, i);
            for (int h = 0; h < nn->hidden1_size; h++)
                NEXT_W(row[h]);
        }
        for (int h = 0; h < nn->hidden1_size; h++)
            NEXT_W(nn->biases[h]);

        // (Re)create the chain to the correct sparse shape from the LAYR entries.
        // N post-h1 (chain) layers = LAYR entry count minus the sparse input
        // layer (layer 0). Widths h1..hN come from layers[0..N-1].output_size,
        // and the output width from layers[N].output_size, the way the dense
        // branch above already reads it. This generalises to deep (N>2) nets and
        // is byte-identical for N∈{1,2}.
        //
        // The width used to be hardcoded to NN_OUTPUT_SIZE here, which DISCARDED
        // what the file said. That was not a round-trip fault within one build:
        // it was a silent cross-version mis-parse. A file written by a wider
        // build declares its width only in this entry (NETW.output_size is
        // always the literal 5), so a narrower build built a narrow output layer
        // and read the rest of the weight stream at the wrong offsets, the
        // surplus falling through into the expert-weights branch below. No
        // length check catches that: WGHT.weight_count is validated against the
        // file's own header alone. Reading the field and REFUSING a width this
        // build has no room for turns that into a loud rejection.
        //
        // What is deliberately not checked here: layers[N].output_size against
        // NETW.reserved[0]. On the sparse path reserved[0] is a LOGICAL count of
        // how many of the stored outputs carry meaning, while the layer is
        // physically the legacy width, and the two legitimately disagree. 52
        // sub-networks across 26 shipped models do exactly that (deep_bearoff
        // declares 1 and gammon_race declares 3 over a physically 5-wide layer),
        // so a rule requiring them equal would reject prod_default.ogxf.
        //
        // What IS checked, one-sidedly, is the guard below: the declared count
        // may sit BELOW the stored width and may never sit above it.
        if (nn->dense_chain) {
            dense_chain_destroy(nn->dense_chain);
            nn->dense_chain = nullptr;
        }
        const int N = static_cast<int>(ncd->layers.size()) - 1;  // post-h1 layers
        if (N < 1 || N > NN_MAX_DENSE_HIDDEN_LAYERS) return IOResult::CORRUPT_DATA;
        int hsizes[NN_MAX_DENSE_HIDDEN_LAYERS];
        for (int i = 0; i < N; i++)
            hsizes[i] = ncd->layers[i].output_size;  // h1, h2, ..., hN
        const int out_size = ncd->layers[N].output_size;
        if (out_size <= 0 || out_size > NN_OUTPUT_SIZE) return IOResult::CORRUPT_DATA;
        // A declared width the stored layer cannot back. Refused here because
        // OGXF 1.3 is the first version that gets far enough to care: a file
        // declaring 6 was previously refused at the header gate for its
        // min_reader_minor stamp, and that stamp now names a version this
        // reader IS, so the half-state arrives at this line instead. Declaring
        // six outputs does not widen the layer, so such a file names a slot
        // with no column behind it and both directions stay quiet: the forward
        // pass bounds its accumulation by nn_output_width() and the slot reads
        // activation(0), while nn_apply_batch_update discards its gradient by
        // the same bound.
        //
        // Same predicate and same refusal as the config path (b91a2e30), and
        // CORRUPT_DATA is the class every other structural width fault in this
        // function returns. NETW precedes WGHT in every file this writer
        // produces, the ordering the branch above already relies on for FEAT.
        if (!num_outputs_fits_width(declared_outputs, out_size)) return IOResult::CORRUPT_DATA;
        nn->dense_chain = dense_chain_create_sparse_deep(hsizes, N, out_size);
        if (!nn->dense_chain) return IOResult::CORRUPT_DATA;
        DenseMlpChain* chain = nn->dense_chain;

        // Read chain layers 1..N in on-disk order: weights then biases per layer.
        for (int li = 1; li <= N; li++) {
            for (size_t k = 0; k < chain->weights[li].size(); k++)
                NEXT_W(chain->weights[li][k]);
            for (size_t k = 0; k < chain->biases[li].size(); k++)
                NEXT_W(chain->biases[li][k]);
        }
    }

    // Expert weights (remaining)
    if (wi < wc) {
        if (ncd->has_expr && ncd->expr_num_features > 0) {
            nn->expert_input_size = ncd->expr_num_features;
            nn->expert_hidden_size = ncd->expr_hidden_size > 0 ? ncd->expr_hidden_size : NN_EXPERT_HIDDEN_SIZE;
        } else {
            nn->expert_input_size = 4;
            nn->expert_hidden_size = NN_EXPERT_HIDDEN_SIZE;
        }
        // Defensive: EXPR counts are rejected at parse time, but a dense net
        // with trailing junk weights can reach here with hidden2_size large.
        // Clamp every loop bound to its destination array maximum (C2/C4).
        if (nn->expert_input_size > NN_MAX_EXPERT_FEATURES)
            nn->expert_input_size = NN_MAX_EXPERT_FEATURES;
        if (nn->expert_hidden_size > NN_EXPERT_HIDDEN_SIZE)
            nn->expert_hidden_size = NN_EXPERT_HIDDEN_SIZE;
        const int h2_cap = (nn->hidden2_size < NN_MAX_HIDDEN2_SIZE)
                               ? nn->hidden2_size : NN_MAX_HIDDEN2_SIZE;
        for (int ei = 0; ei < nn->expert_input_size; ei++)
            for (int eh = 0; eh < nn->expert_hidden_size; eh++)
                NEXT_W_OPT(nn->expert_weights[ei][eh]);
        for (int eh = 0; eh < nn->expert_hidden_size; eh++)
            NEXT_W_OPT(nn->expert_biases[eh]);
        if (nn->hidden2_size > 0)
            for (int h2 = 0; h2 < h2_cap; h2++)
                for (int eh = 0; eh < nn->expert_hidden_size; eh++)
                    NEXT_W_OPT(nn->hidden2_weights_expert[h2][eh]);
    } else {
        nn->expert_input_size = 0;
        nn->expert_hidden_size = 0;
    }
    done_expert:

    #undef NEXT_W
    #undef NEXT_W_OPT

    return IOResult::SUCCESS;
}

// Apply parsed chunk data to NNEvalNetwork
static void apply_network_chunks(const NetworkChunkData* ncd, NNEvalNetwork* nn) {
    nn->output_mode = ncd->netw.output_mode;
    // num_outputs stored in reserved[0]: 0 means legacy (default 5)
    nn->num_outputs = ncd->netw.reserved[0] > 0 ? ncd->netw.reserved[0] : 5;

    // Activation modes: legacy OGXF files always meant clipped_relu + sigmoid.
    // Any value read here is honored at inference time.
    nn->hidden_activation = ncd->netw.hidden_activation;
    nn->output_activation_default = ncd->netw.output_activation;
    // reserved[2] is the per-slot linear mask. Nothing wrote a non-zero value
    // before the field existed, and a file that does carry one stamps a
    // min_reader_minor this reader refuses above, so in practice this reads
    // zero today. It is read anyway, so the round trip through the format is
    // total rather than nearly so. Bits at or above the built output width are
    // simply never consulted: every output loop runs to NN_OUTPUT_SIZE.
    nn->output_linear_mask = ncd->netw.reserved[2];

    // Input mode: DENSE_FLOAT encoding triggers the dense path; everything else
    // goes through the sparse NNUE pipeline (existing behaviour).
    if (ncd->feat.encoding_style == static_cast<uint8_t>(format::EncodingType::DENSE_FLOAT)) {
        nn->input_mode = NN_INPUT_MODE_DENSE_FLOAT;
    } else {
        nn->input_mode = NN_INPUT_MODE_SPARSE;
    }

    // Dense input weights (DINP chunk). The chain itself is normally allocated
    // by parse_wght_chunk (which sees both DINP-buffered ncd and WGHT data),
    // and gets metadata + layers 1..N populated there. This block fills in
    // layer 0 (input -> h1) from the buffered DINP weights, and serves as a
    // defensive fallback for OGXFs whose WGHT was empty or absent.
    if (ncd->has_dinp) {
        if (!nn->dense_chain) {
            nn->dense_chain = dense_chain_create();
        }
        DenseMlpChain* chain = nn->dense_chain;
        const int din = ncd->dinp_hdr.dense_input_size;
        const int dh1 = ncd->dinp_hdr.hidden1_size;
        // Metadata: prefer the values from DINP (authoritative for the input
        // layer); parse_wght_chunk may have set the same values already.
        chain->input_size = static_cast<uint32_t>(din);
        chain->layout = ncd->dinp_hdr.layout;
        chain->hidden_activation = ncd->netw.hidden_activation;
        chain->output_activation = ncd->netw.output_activation;
        if (chain->weights.empty()) {
            chain->weights.resize(1);
            chain->biases.resize(1);
        }
        // DINP is stored row-major [din][dh1] on disk; the dense kernel reads
        // it as a flat input-major buffer of the same shape.
        chain->weights[0].assign(ncd->dinp_weights.begin(), ncd->dinp_weights.end());
        (void)dh1;
    }

    // Per-network activation LUT (ACTL chunk). When present, kicks in for
    // any activation == NN_ACT_PIECEWISE_LINEAR; ignored otherwise. The
    // LUT lives on the dense_chain so the dense forward picks it up.
    if (ncd->has_actl && nn->dense_chain) {
        nn->dense_chain->activation_lut = ncd->actl_lut;
    }

    // Feature encoding
    nn->feature_encoding.encoding_style = ncd->feat.encoding_style;
    nn->feature_encoding.pip_levels = ncd->feat.pip_levels;
    nn->feature_encoding.bar_levels = ncd->feat.bar_levels;
    nn->feature_encoding.borne_off_levels = ncd->feat.borne_off_levels;
    nn->feature_encoding.pip_zero_explicit = ncd->feat.pip_zero_explicit;
    nn->feature_encoding.bar_zero_explicit = ncd->feat.bar_zero_explicit;
    nn->feature_encoding.borne_off_zero_explicit = ncd->feat.borne_off_zero_explicit;
    nn->feature_encoding.aux_blocks = ncd->feat.aux_blocks;

    // Hybrid hidden1 expert pathway (EXPERT_MODE_H1). NETW.reserved[1] is the
    // authoritative mode flag; the EXH1 chunk carries the W_e2h1 matrix. This
    // must run BEFORE the expert-feature-ID block below so expert_input_size is
    // set for the ID population. Conflict rule (Section 2.3): when H1 is in
    // effect, ignore any stray legacy H2 expert weights the WGHT tail produced.
    nn->expert_mode = ncd->netw.reserved[1];
    memset(nn->expert_to_h1, 0, sizeof(nn->expert_to_h1));
    if (ncd->has_exh1) {
        // EXH1 present => H1 is authoritative regardless of the flag value.
        nn->expert_mode = EXPERT_MODE_H1;
        nn->expert_input_size = ncd->exh1_input_size;
        nn->expert_hidden_size = 0;
        // Drop any legacy H2 expert weights to prevent double-counting.
        memset(nn->expert_weights, 0, sizeof(nn->expert_weights));
        memset(nn->expert_biases, 0, sizeof(nn->expert_biases));
        memset(nn->hidden2_weights_expert, 0, sizeof(nn->hidden2_weights_expert));
        const int dh1 = ncd->exh1_hidden1_size;
        for (int e = 0; e < ncd->exh1_input_size && e < NN_MAX_EXPERT_FEATURES; e++)
            for (int h = 0; h < dh1 && h < NN_MAX_HIDDEN1_SIZE; h++)
                nn->expert_to_h1[e][h] = ncd->exh1_weights[static_cast<size_t>(e) * dh1 + h];
    } else if (nn->expert_mode == EXPERT_MODE_H1) {
        // Flag claims H1 but no EXH1 chunk (malformed): demote to NONE (inert).
        nn->expert_mode = EXPERT_MODE_NONE;
    }

    // Expert feature IDs
    if (ncd->has_mxoe && ncd->has_expr && ncd->expr_num_features > 0) {
        nn->expert_input_size = ncd->expr_num_features;
        nn->expert_hidden_size = ncd->expr_hidden_size > 0 ? ncd->expr_hidden_size : nn->expert_hidden_size;
    }
    // Defense in depth (verification N1): expert_input_size sizes the
    // eval-time expert_values[NN_MAX_EXPERT_FEATURES] stack array. EXPR is
    // rejected oversized at parse time, but clamp again so this second
    // assignment site can never seed a stack overflow even if a sub-chunk
    // parse return was ignored.
    if (nn->expert_input_size > NN_MAX_EXPERT_FEATURES)
        nn->expert_input_size = NN_MAX_EXPERT_FEATURES;
    if (nn->expert_hidden_size > NN_EXPERT_HIDDEN_SIZE)
        nn->expert_hidden_size = NN_EXPERT_HIDDEN_SIZE;
    if (nn->expert_input_size > 0) {
        if (ncd->has_expr && ncd->expr_num_features > 0) {
            if (ncd->expr_num_features != nn->expert_input_size)
                nn->expert_input_size = ncd->expr_num_features;
            for (int i = 0; i < nn->expert_input_size && i < NN_MAX_EXPERT_FEATURES; i++) {
                if (i < ncd->expr_num_features) {
                    nn->expert_feature_ids[i] = ncd->expr_feature_ids[i];
                } else {
                    switch (i) {
                        case 0: nn->expert_feature_ids[i] = format::expert_id::PIP_COUNT_US; break;
                        case 1: nn->expert_feature_ids[i] = format::expert_id::PIP_COUNT_OPP; break;
                        case 2: nn->expert_feature_ids[i] = format::expert_id::BLOT_COUNT_US; break;
                        case 3: nn->expert_feature_ids[i] = format::expert_id::BLOT_COUNT_OPP; break;
                        default: nn->expert_feature_ids[i] = format::expert_id::INVALID; break;
                    }
                }
            }
        } else {
            for (int i = 0; i < nn->expert_input_size && i < NN_MAX_EXPERT_FEATURES; i++) {
                switch (i) {
                    case 0: nn->expert_feature_ids[i] = format::expert_id::PIP_COUNT_US; break;
                    case 1: nn->expert_feature_ids[i] = format::expert_id::PIP_COUNT_OPP; break;
                    case 2: nn->expert_feature_ids[i] = format::expert_id::BLOT_COUNT_US; break;
                    case 3: nn->expert_feature_ids[i] = format::expert_id::BLOT_COUNT_OPP; break;
                    default: nn->expert_feature_ids[i] = format::expert_id::INVALID; break;
                }
            }
        }
    }

    // Router feature IDs
    if (ncd->has_rout && ncd->rout_num_features > 0) {
        // router_input_size sizes the eval-time router_values[NN_MAX_EXPERT_FEATURES]
        // stack array; clamp it (verification N1) — ROUT is rejected oversized
        // at parse time, this is the defensive second site.
        nn->router_input_size = (ncd->rout_num_features < NN_MAX_EXPERT_FEATURES)
                                    ? ncd->rout_num_features : NN_MAX_EXPERT_FEATURES;
        for (int i = 0; i < ncd->rout_num_features && i < NN_MAX_EXPERT_FEATURES; i++)
            nn->router_feature_ids[i] = ncd->rout_feature_ids[i];
    } else {
        nn->router_input_size = 0;
        memset(nn->router_feature_ids, 0, sizeof(nn->router_feature_ids));
    }

    // MoE configuration and weights
    if (ncd->has_mxoe) {
        nn->moe_num_experts = ncd->mxoe_hdr.num_experts;
        nn->moe_top_k = ncd->mxoe_hdr.top_k;
        nn->moe_inference_top_k = ncd->mxoe_hdr.inference_top_k;
        nn->moe_straight_through = (ncd->mxoe_hdr.straight_through != 0);
        nn->moe_gate_hidden_size = ncd->mxoe_hdr.gate_hidden_size;
        nn->moe_gate_temperature = ncd->mxoe_hdr.gate_temperature;
        nn->moe_load_balance_lambda = ncd->mxoe_hdr.load_balance_lambda;
        nn->moe_auxiliary_lambda = ncd->mxoe_hdr.auxiliary_lambda;
        nn->moe_selection_lambda = ncd->mxoe_hdr.selection_lambda;

        const int K = ncd->mxoe_hdr.num_experts, h1_size = ncd->mxoe_hdr.h1_size;
        const int h2_size = ncd->mxoe_hdr.h2_size, expert_h = ncd->mxoe_hdr.expert_hidden_size;
        const int gate_features = ncd->mxoe_hdr.num_gate_features;
        const int gate_h = ncd->mxoe_hdr.gate_hidden_size;
        size_t idx = 0;

        if (gate_h == 0) {
            for (int k = 0; k < K && idx < ncd->mxoe_weights.size(); k++)
                for (int f = 0; f < gate_features && idx < ncd->mxoe_weights.size(); f++)
                    nn->moe_gate_weights[k][f] = ncd->mxoe_weights[idx++];
            for (int k = 0; k < K && idx < ncd->mxoe_weights.size(); k++)
                nn->moe_gate_biases[k] = ncd->mxoe_weights[idx++];
        } else {
            for (int gh = 0; gh < gate_h && idx < ncd->mxoe_weights.size(); gh++)
                for (int f = 0; f < gate_features && idx < ncd->mxoe_weights.size(); f++)
                    nn->moe_gate_h1_weights[gh][f] = ncd->mxoe_weights[idx++];
            for (int gh = 0; gh < gate_h && idx < ncd->mxoe_weights.size(); gh++)
                nn->moe_gate_h1_biases[gh] = ncd->mxoe_weights[idx++];
            for (int k = 0; k < K && idx < ncd->mxoe_weights.size(); k++)
                for (int gh = 0; gh < gate_h && idx < ncd->mxoe_weights.size(); gh++)
                    nn->moe_gate_out_weights[k][gh] = ncd->mxoe_weights[idx++];
            for (int k = 0; k < K && idx < ncd->mxoe_weights.size(); k++)
                nn->moe_gate_out_biases[k] = ncd->mxoe_weights[idx++];
        }

        for (int k = 0; k < K; k++) {
            for (int h2 = 0; h2 < h2_size && idx < ncd->mxoe_weights.size(); h2++)
                for (int h1 = 0; h1 < h1_size && idx < ncd->mxoe_weights.size(); h1++)
                    nn->moe_h1_weights[k][h2][h1] = ncd->mxoe_weights[idx++];
            for (int h2 = 0; h2 < h2_size && idx < ncd->mxoe_weights.size(); h2++)
                nn->moe_head_biases[k][h2] = ncd->mxoe_weights[idx++];
            for (int h2 = 0; h2 < h2_size && idx < ncd->mxoe_weights.size(); h2++)
                for (int eh = 0; eh < expert_h && idx < ncd->mxoe_weights.size(); eh++)
                    nn->moe_expert_weights[k][h2][eh] = ncd->mxoe_weights[idx++];
            for (int o = 0; o < ogx::nn::PROB_OUTPUT_SIZE && idx < ncd->mxoe_weights.size(); o++)
                for (int h2 = 0; h2 < h2_size && idx < ncd->mxoe_weights.size(); h2++)
                    nn->moe_output_weights[k][o][h2] = ncd->mxoe_weights[idx++];
            for (int o = 0; o < ogx::nn::PROB_OUTPUT_SIZE && idx < ncd->mxoe_weights.size(); o++)
                nn->moe_output_biases[k][o] = ncd->mxoe_weights[idx++];
        }

        if (ncd->has_mxoe_routing) {
            nn->moe_router_mode = 1;
            nn->moe_default_expert = ncd->mxoe_router_default_expert;
            // Clamp to the moe_rules[NN_MAX_MOE_ROUTING_RULES] bound: the
            // eval-time routing loops in nn_eval.cpp iterate r < moe_num_rules
            // over the fixed array, so a raw count > MAX is an OOB read (OGXF R5).
            nn->moe_num_rules =
                (ncd->mxoe_router_num_rules < NN_MAX_MOE_ROUTING_RULES)
                    ? ncd->mxoe_router_num_rules : NN_MAX_MOE_ROUTING_RULES;
            const uint16_t* r_ids = nn->router_input_size > 0 ? nn->router_feature_ids : nn->expert_feature_ids;
            int r_cnt = nn->router_input_size > 0 ? nn->router_input_size : nn->expert_input_size;
            for (int r = 0; r < nn->moe_num_rules && r < NN_MAX_MOE_ROUTING_RULES; r++) {
                nn->moe_rules[r] = ncd->mxoe_routing_rules[r];
                for (int c = 0; c < nn->moe_rules[r].num_conditions; c++) {
                    uint16_t fid = nn->moe_rules[r].conditions[c].feature_id;
                    nn->moe_rules[r].conditions[c].feature_index = 0;
                    for (int fi = 0; fi < r_cnt; fi++) {
                        if (r_ids[fi] == fid) {
                            nn->moe_rules[r].conditions[c].feature_index = (uint8_t)fi;
                            break;
                        }
                    }
                }
            }
        } else {
            nn->moe_router_mode = 0;
            nn->moe_default_expert = 0;
            nn->moe_num_rules = 0;
        }
    } else {
        nn->moe_num_experts = 1;
        nn->moe_top_k = 1;
        nn->moe_inference_top_k = 0;
        nn->moe_straight_through = false;
        nn->moe_stochastic_routing = false;
        nn->moe_gate_hidden_size = 0;
        nn->moe_gate_temperature = 1.0f;
        nn->moe_load_balance_lambda = 0.0f;
        nn->moe_auxiliary_lambda = 0.0f;
        nn->moe_selection_lambda = 0.0f;
    }
}

// ============================================================================

// Get file size
static long get_file_size(FILE* f) {
    long current = ftell(f);
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, current, SEEK_SET);
    return size;
}

// Write data and accumulate for checksum
static bool write_with_crc(FILE* f, const void* data, size_t size, uint32_t* crc) {
    if (fwrite(data, 1, size, f) != size) return false;
    *crc = crc32_update(*crc, data, size);
    return true;
}

// Write a chunk with header
static bool write_chunk(FILE* f, uint32_t type, uint16_t flags,
                       const void* data, size_t length, uint32_t* crc) {
    format::ChunkHeader header = {
        type,
        static_cast<uint32_t>(length),
        flags,
        0  // reserved
    };

    if (!write_with_crc(f, &header, sizeof(header), crc)) return false;
    if (length > 0 && data != nullptr) {
        if (!write_with_crc(f, data, length, crc)) return false;
    }
    return true;
}

// Calculate total parameter count
// Build the WGHT payload of a quantized network: the QUAN-described layers at
// their storage widths, then the float tail. The order is the float writer's
// own, with element widths substituted and nothing moved, so a quantized file
// and its float master differ in width and in nothing else.
//
// Section 2 of docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md is enforced HERE as well as in
// the transform tool, because a quantized file could be hand-built and a file
// that loads and is quietly wrong is the failure the whole table exists to
// prevent (plan risk 5).
static IOResult build_quantized_wght_payload(const NNEvalNetwork* nn, const QuantModel& quant,
                                             std::vector<uint8_t>* out) {
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) return IOResult::UNSUPPORTED_FEATURE;
    if (nn->expert_hidden_size > 0) return IOResult::UNSUPPORTED_FEATURE;
    if (nn->moe_num_experts >= 2) return IOResult::UNSUPPORTED_FEATURE;
    const DenseMlpChain* chain = nn->dense_chain;
    if (!chain || !chain->sparse_input) return IOResult::CORRUPT_DATA;
    const int N = chain->num_hidden_layers;
    if (N < 1 || static_cast<int>(quant.layers.size()) != N) return IOResult::CORRUPT_DATA;

    // The descriptor's shapes must be the network's own. They are what the
    // reader sizes the payload from (via LAYR), so a mismatch would read a
    // different matrix out of the same bytes rather than fail.
    for (int li = 0; li < N; li++) {
        const QuantLayer& ly = quant.layers[li];
        const int want_in = (li == 0) ? nn->input_size : chain->hidden_sizes[li - 1];
        const int want_out = (li == 0) ? nn->hidden1_size : chain->hidden_sizes[li];
        if (ly.in != want_in || ly.out != want_out) return IOResult::CORRUPT_DATA;
        if (ly.tier == QuantTier::FLOAT) return IOResult::CORRUPT_DATA;
        const size_t n = static_cast<size_t>(want_in) * static_cast<size_t>(want_out);
        const size_t have = (ly.tier == QuantTier::I16F) ? ly.w16.size()
                          : (ly.tier == QuantTier::F16)  ? ly.wh.size()
                                                         : ly.w8.size();
        if (have != n) return IOResult::CORRUPT_DATA;
        const size_t bias_have = (li == 0 || quant_tier_is_integer_mode(ly.tier))
                                     ? ly.qbias.size() : ly.fbias.size();
        if (bias_have != static_cast<size_t>(want_out)) return IOResult::CORRUPT_DATA;
    }
    // Layer 0 is the sparse accumulator's, and its int32 accumulator is exact
    // only because every feature count is 1. int16 is the width that argument
    // was made at (plan section 3.1); nothing else may claim it.
    if (quant.layers[0].tier != QuantTier::I16F) return IOResult::UNSUPPORTED_FEATURE;

    quant_weights_serialize(quant, out);

    // Float tail: the output layer, which is float on every tier (section 3.4).
    auto push_float = [out](float v) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
        out->insert(out->end(), p, p + sizeof(float));
    };
    for (float w : chain->weights[N]) {
        if (!validate_weight(w)) return IOResult::WEIGHT_VALIDATION_FAILED;
        push_float(w);
    }
    for (float b : chain->biases[N]) {
        if (!validate_weight(b)) return IOResult::WEIGHT_VALIDATION_FAILED;
        push_float(b);
    }
    return IOResult::SUCCESS;
}

// The two spellings of the stored output width must not drift apart. One is a
// build constant this file sizes buffers with, the other is what published
// files and every 1.0-1.2 reader have baked in; they are different questions
// with the same answer, and this is the one place that can see both.
static_assert(ogx::nn::PROB_OUTPUT_SIZE == (int)ogx::nn::format::LEGACY_OUTPUT_SIZE,
              "PROB_OUTPUT_SIZE and format::LEGACY_OUTPUT_SIZE have moved apart. "
              "The probability block and the width stamped into every published "
              "file are the same five slots; decide which one actually changed.");

static uint32_t calculate_param_count(const NNEvalNetwork* nn) {
    uint32_t count = 0;

    // Input -> Hidden1
    // Dense networks store input weights separately in the DINP chunk, so the
    // WGHT param count covers biases + downstream layers only.
    if (nn->input_mode != NN_INPUT_MODE_DENSE_FLOAT) {
        count += nn->input_size * nn->hidden1_size;  // weights
    }
    count += nn->hidden1_size;  // biases (h1 biases live in chain->biases[0] for dense)

    if (nn->dense_chain) {
        // Post-h1 layers live in the chain for BOTH dense and sparse nets.
        // Iterating the chain generalises to N>2 hidden layers (deep nets) and
        // output_size != NN_OUTPUT_SIZE (scalar), and is byte-identical to the
        // legacy sparse 1/2-hidden counts for N∈{1,2}.
        const DenseMlpChain* chain = nn->dense_chain;
        const int N = chain->num_hidden_layers;
        for (int li = 1; li <= N; li++) {
            count += static_cast<uint32_t>(chain->weights[li].size());
            count += static_cast<uint32_t>(chain->biases[li].size());
        }
    } else if (nn->hidden2_size > 0) {
        // Legacy fallback (chain null): sparse two-hidden shape.
        count += nn->hidden1_size * nn->hidden2_size;
        count += nn->hidden2_size;

        count += nn->hidden2_size * ogx::nn::PROB_OUTPUT_SIZE;
        count += ogx::nn::PROB_OUTPUT_SIZE;
    } else {
        // Legacy fallback (chain null): sparse single-hidden shape.
        count += nn->hidden1_size * ogx::nn::PROB_OUTPUT_SIZE;
        count += ogx::nn::PROB_OUTPUT_SIZE;
    }

    // Expert features (if enabled)
    if (nn->expert_input_size > 0 && nn->expert_hidden_size > 0) {
        count += nn->expert_input_size * nn->expert_hidden_size;
        count += nn->expert_hidden_size;
        count += nn->hidden2_size * nn->expert_hidden_size;
    }

    return count;
}

// Get current feature config based on compile-time settings
FeatureConfig nn_get_current_feature_config() {
#if NN_FEATURE_ENCODING == 1
    return FeatureConfig::default_1hot();
#else
    return FeatureConfig::default_nhot();
#endif
}

// Detail buffer for UNSUPPORTED_MODEL_FEATURE. Thread-local so a loader running
// on a worker thread cannot overwrite another thread's message.
static thread_local char g_error_detail[192] = {0};

const char* nn_io_last_error_detail() { return g_error_detail; }

static void set_error_detail(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_error_detail, sizeof(g_error_detail), fmt, ap);
    va_end(ap);
}

// Refuse a network naming an input this binary cannot compute.
//
// Both failure modes here used to be silent. An expert or router feature id
// with no registry entry evaluates to 0.0, and a dense layout with no extractor
// evaluates on a zero vector: in either case the network still returns five
// confident-looking probabilities, computed from an input the model was never
// trained on. `name` labels the sub-network in the message.
static IOResult validate_network_features(const NNEvalNetwork* nn, const char* name) {
    const char* label = (name && name[0]) ? name : "network";

    for (int i = 0; i < nn->expert_input_size; i++) {
        uint16_t id = nn->expert_feature_ids[i];
        if (!nn_is_valid_expert_feature_id(id)) {
            set_error_detail("%s: expert feature id 0x%04X is not implemented in this build",
                             label, id);
            return IOResult::UNSUPPORTED_MODEL_FEATURE;
        }
    }
    for (int i = 0; i < nn->router_input_size; i++) {
        uint16_t id = nn->router_feature_ids[i];
        if (!nn_is_valid_expert_feature_id(id)) {
            set_error_detail("%s: MoE gate feature id 0x%04X is not implemented in this build",
                             label, id);
            return IOResult::UNSUPPORTED_MODEL_FEATURE;
        }
    }
    if (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT) {
        uint8_t layout = nn->dense_chain ? nn->dense_chain->layout : 0;
        if (!nn_dense_layout_supported(layout)) {
            set_error_detail("%s: dense input layout %u has no extractor in this build",
                             label, (unsigned)layout);
            return IOResult::UNSUPPORTED_MODEL_FEATURE;
        }
    }
    return IOResult::SUCCESS;
}

// Same check for the ensemble's own routing features, plus every sub-network.
static IOResult validate_ensemble_features(const NNEnsemble* ens) {
    for (int i = 0; i < ens->router_input_size; i++) {
        uint16_t id = ens->router_feature_ids[i];
        if (!nn_is_valid_expert_feature_id(id)) {
            set_error_detail("ensemble router feature id 0x%04X is not implemented in this build",
                             id);
            return IOResult::UNSUPPORTED_MODEL_FEATURE;
        }
    }
    for (int i = 0; i < ens->num_networks; i++) {
        if (!ens->networks[i]) continue;
        IOResult r = validate_network_features(ens->networks[i], ens->network_names[i]);
        if (r != IOResult::SUCCESS) return r;
    }
    return IOResult::SUCCESS;
}

const char* nn_io_error_string(IOResult result) {
    switch (result) {
        case IOResult::SUCCESS:              return "Success";
        case IOResult::FILE_NOT_FOUND:       return "File not found";
        case IOResult::READ_ERROR:           return "Read error";
        case IOResult::INVALID_MAGIC:        return "Invalid magic number";
        case IOResult::VERSION_MISMATCH:     return "Version mismatch";
        case IOResult::ENCODING_MISMATCH:    return "Feature encoding mismatch";
        case IOResult::CHECKSUM_MISMATCH:    return "Checksum mismatch";
        case IOResult::CORRUPT_DATA:         return "Corrupt data";
        case IOResult::UNSUPPORTED_FEATURE:  return "Unsupported feature";
        case IOResult::WRITE_ERROR:          return "Write error";
        case IOResult::FILE_TOO_LARGE:       return "File too large";
        case IOResult::INVALID_CHUNK:        return "Invalid chunk";
        case IOResult::MISSING_CHUNK:        return "Missing required chunk";
        case IOResult::WEIGHT_VALIDATION_FAILED: return "Weight validation failed";
        case IOResult::SIZE_MISMATCH:        return "Size mismatch";
        case IOResult::UNSUPPORTED_MODEL_FEATURE:
            return "Model needs a feature this build does not implement";
        default:                             return "Unknown error";
    }
}

// Write the per-network ACTL chunk if a LUT is attached to the dense_chain.
// No-op when the LUT is empty (e.g. legacy networks using expf sigmoid).
// QUAN goes out BEFORE WGHT so a single-pass reader knows each layer's storage
// width before it meets the bytes.
static bool write_quan_chunk(FILE* f, const QuantModel& quant, uint32_t* crc) {
    std::vector<uint8_t> body = quan_chunk_serialize(quant);
    return write_chunk(f, format::CHUNK_QUAN, format::CHUNK_FLAG_CRITICAL,
                       body.data(), body.size(), crc);
}

static bool write_actl_chunk(FILE* f, const NNEvalNetwork* nn, uint32_t* crc) {
    if (!nn->dense_chain) return true;
    const PiecewiseLut& lut = nn->dense_chain->activation_lut;
    if (lut.x_starts.empty()) return true;
    if (lut.x_starts.size() != lut.slopes.size() ||
        lut.x_starts.size() != lut.intercepts.size()) return false;

    struct ActlHeader {
        float    float_sentinel;
        uint8_t  algorithm_code;
        uint8_t  reserved[3];
        uint32_t num_segments;
        float    left_sat;
        float    right_sat;
        float    x_step;
    };
    ActlHeader hdr = {};
    hdr.float_sentinel = 1.0f;
    hdr.algorithm_code = lut.algorithm_code;
    hdr.num_segments = static_cast<uint32_t>(lut.x_starts.size());
    hdr.left_sat = lut.left_sat;
    hdr.right_sat = lut.right_sat;
    hdr.x_step = lut.x_step;

    const size_t seg_bytes = 3 * sizeof(float) * lut.x_starts.size();
    const size_t data_size = sizeof(hdr) + seg_bytes;

    format::ChunkHeader chunk_hdr = {
        format::CHUNK_ACTL,
        static_cast<uint32_t>(data_size),
        format::CHUNK_FLAG_CRITICAL,
        0
    };
    if (!write_with_crc(f, &chunk_hdr, sizeof(chunk_hdr), crc)) return false;
    if (!write_with_crc(f, &hdr, sizeof(hdr), crc)) return false;
    for (size_t i = 0; i < lut.x_starts.size(); i++) {
        float seg[3] = { lut.x_starts[i], lut.slopes[i], lut.intercepts[i] };
        if (!write_with_crc(f, seg, sizeof(seg), crc)) return false;
    }
    return true;
}

// Write a DINP chunk for a DENSE_FLOAT network. Caller must ensure
// nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT and nn->dense_chain != nullptr.
static bool write_dinp_chunk(FILE* f, const NNEvalNetwork* nn, uint32_t* crc) {
    const DenseMlpChain* chain = nn->dense_chain;
    const uint16_t din = static_cast<uint16_t>(chain->input_size);
    const uint16_t dh1 = static_cast<uint16_t>(nn->hidden1_size);
    const size_t weight_count = static_cast<size_t>(din) * dh1;

    // Layer 0 is stored as a flat input-major buffer of length din*dh1.
    if (chain->weights.empty() || chain->weights[0].size() != weight_count) {
        return false;
    }
    const float* src = chain->weights[0].data();

    format::DinpChunkHeader dinp_hdr = {};
    dinp_hdr.dense_input_size = din;
    dinp_hdr.hidden1_size = dh1;
    dinp_hdr.layout = chain->layout;
    dinp_hdr.weight_format = static_cast<uint32_t>(format::WeightFormat::FLOAT32);
    dinp_hdr.weight_count = static_cast<uint32_t>(weight_count);
    dinp_hdr.float_sentinel = 1.0f;

    size_t dinp_data_size = sizeof(dinp_hdr) + weight_count * sizeof(float);
    format::ChunkHeader dinp_chunk_hdr = {
        format::CHUNK_DINP,
        static_cast<uint32_t>(dinp_data_size),
        format::CHUNK_FLAG_CRITICAL,
        0
    };
    if (!write_with_crc(f, &dinp_chunk_hdr, sizeof(dinp_chunk_hdr), crc)) return false;
    if (!write_with_crc(f, &dinp_hdr, sizeof(dinp_hdr), crc)) return false;
    if (!write_with_crc(f, src, weight_count * sizeof(float), crc)) return false;
    return true;
}

// Write an EXH1 chunk (expert -> hidden1 projection W_e2h1) for an
// EXPERT_MODE_H1 network. Ancillary: old readers skip it. Caller must ensure
// nn->expert_mode == EXPERT_MODE_H1 and nn->expert_input_size > 0.
static bool write_exh1_chunk(FILE* f, const NNEvalNetwork* nn, uint32_t* crc) {
    const uint16_t ein = static_cast<uint16_t>(nn->expert_input_size);
    const uint16_t dh1 = static_cast<uint16_t>(nn->hidden1_size);
    const size_t weight_count = static_cast<size_t>(ein) * dh1;

    std::vector<float> w;
    w.reserve(weight_count);
    for (int e = 0; e < ein; e++)
        for (int h = 0; h < dh1; h++) {
            float v = nn->expert_to_h1[e][h];
            if (!validate_weight(v)) return false;
            w.push_back(v);
        }

    format::Exh1ChunkHeader hdr = {};
    hdr.expert_input_size = ein;
    hdr.hidden1_size = dh1;
    hdr.weight_format = static_cast<uint32_t>(format::WeightFormat::FLOAT32);
    hdr.weight_count = static_cast<uint32_t>(weight_count);
    hdr.float_sentinel = 1.0f;

    size_t data_size = sizeof(hdr) + weight_count * sizeof(float);
    format::ChunkHeader chunk_hdr = {
        format::CHUNK_EXH1,
        static_cast<uint32_t>(data_size),
        0,  // ancillary
        0
    };
    if (!write_with_crc(f, &chunk_hdr, sizeof(chunk_hdr), crc)) return false;
    if (!write_with_crc(f, &hdr, sizeof(hdr), crc)) return false;
    if (!write_with_crc(f, w.data(), weight_count * sizeof(float), crc)) return false;
    return true;
}

// Internal save implementation that accepts options
static IOResult nn_save_ogxf_impl(const NNEvalNetwork* nn,
                                   const char* filename,
                                   const ModelMetadata* metadata,
                                   format::ChecksumAlgo checksum_algo,
                                   const QuantModel* quant = nullptr) {
    // The quantized payload is built (and section 2 enforced) BEFORE the file
    // is opened, so a refused model leaves no truncated file behind.
    std::vector<uint8_t> quant_payload;
    if (quant) {
        IOResult qr = build_quantized_wght_payload(nn, *quant, &quant_payload);
        if (qr != IOResult::SUCCESS) return qr;
    }

    FILE* f = fopen(filename, "w+b");  // Read+write mode for checksum computation at end
    if (!f) return IOResult::WRITE_ERROR;

    const bool dense_input = (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT);
    const uint16_t dense_in_size = (dense_input && nn->dense_chain)
        ? static_cast<uint16_t>(nn->dense_chain->input_size) : 0;
    if (dense_input && (dense_in_size == 0 || dense_in_size > NN_MAX_DENSE_INPUTS)) {
        fclose(f);
        return IOResult::CORRUPT_DATA;
    }

    // Get feature config from network's encoding (supports runtime encoding).
    // For dense networks, encoding_style is forced to DENSE_FLOAT so the loader
    // takes the dense path even if pip/bar/borne-off fields are stale.
    FeatureConfig feat_cfg = {
        nn->feature_encoding.encoding_style,
        nn->feature_encoding.pip_levels,
        nn->feature_encoding.bar_levels,
        nn->feature_encoding.borne_off_levels,
        nn->feature_encoding.pip_zero_explicit != 0,
        nn->feature_encoding.bar_zero_explicit != 0,
        nn->feature_encoding.borne_off_zero_explicit,  // tri-state (0/1/2) preserved
        nn->feature_encoding.aux_blocks
    };
    if (dense_input) {
        feat_cfg.encoding_style = static_cast<uint8_t>(format::EncodingType::DENSE_FLOAT);
    }

    // Checksum is computed at the end after file_size is finalized
    uint32_t crc = 0xFFFFFFFF;  // Dummy value, actual checksum computed at end

    // Determine flags
    uint32_t header_flags = 0;
    if (nn->expert_input_size > 0) {
        header_flags |= format::HEADER_FLAG_HAS_EXPERT;
    }
    if (nn->moe_num_experts >= 2) {
        header_flags |= format::HEADER_FLAG_HAS_MOE;
    }

    // 1. Write file header (placeholder for file_size). min_reader_minor rises
    // for a file an older reader would mis-size or mis-read: one carrying an aux
    // block, whose input vector it would count short; one wider than the legacy
    // output width, whose weight stream it would read at the wrong offsets; or
    // one carrying a per-slot linear mask, whose linear slot it would sigmoid
    // into a plausible probability. min_reader_minor_for() is the one place
    // those axes combine.
    format::FileHeader header = {
        format::OGXF_MAGIC,
        format::VERSION_MAJOR,
        format::VERSION_MINOR,
        format::VERSION_MAJOR,  // min_reader_major
        format::min_reader_minor_for(feat_cfg.aux_blocks, nn->num_outputs,
                                     nn->output_linear_mask),
        0,                      // file_size (placeholder, updated at end)
        header_flags
    };
    if (fwrite(&header, sizeof(header), 1, f) != 1) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }
    // Note: CRC will be computed at the end after file_size is finalized

    // 2. Write NETW chunk
    // Number of LAYR entries = num_hidden_layers + 1 (one per layer including output).
    // Dense networks read it from the chain (supports up to NN_MAX_DENSE_HIDDEN_LAYERS);
    // sparse networks always use 2 (h1->out) or 3 (h1->h2->out) per the legacy layout.
    uint8_t num_layers;
    if (dense_input) {
        if (!nn->dense_chain) { fclose(f); return IOResult::CORRUPT_DATA; }
        num_layers = static_cast<uint8_t>(nn->dense_chain->num_hidden_layers + 1);
    } else {
        // Sparse NNUE: layer 0 (SPARSE input->h1) + the chain's N post-h1 layers.
        // The chain is authoritative for depth (2/3 for legacy 1/2-hidden nets,
        // more for deep N>2 nets).
        if (!nn->dense_chain) { fclose(f); return IOResult::CORRUPT_DATA; }
        num_layers = static_cast<uint8_t>(nn->dense_chain->num_hidden_layers + 1);
    }
    // Honor activation modes stored on the network. Legacy/zero-initialised values
    // map to clipped_relu (hidden) and sigmoid (output).
    uint8_t hidden_act = nn->hidden_activation;
    uint8_t output_act = nn->output_activation_default ? nn->output_activation_default : NN_ACT_SIGMOID;
    const uint16_t netw_input_size = dense_input
        ? dense_in_size
        : static_cast<uint16_t>(nn->input_size);
    // NETW.output_size is FROZEN at the legacy width, which is why it is spelled
    // format::LEGACY_OUTPUT_SIZE here and in the sub-network writer rather than
    // NN_OUTPUT_SIZE. Both are 5 today, so the spelling is a no-op, but they are
    // not the same thing: NN_OUTPUT_SIZE is the width this binary computes,
    // while this field is pinned at 5 for readers outside this code. No C++
    // reader reads it back, but external validators do and require exactly 5,
    // so a widened build must still write 5 here.
    //
    // The two LIVE carriers of the width are reserved[0] (num_outputs) and the
    // final LAYR entry's output_size, and they answer different questions:
    // reserved[0] is how many outputs carry meaning, the LAYR entry is how wide
    // the stored layer physically is. On the sparse path they legitimately
    // disagree, so neither is derivable from the other.
    format::NetwChunk netw = {
        feat_cfg.encoding_style,
        num_layers,
        hidden_act,
        output_act,
        netw_input_size,
        format::LEGACY_OUTPUT_SIZE,
        calculate_param_count(nn),
        nn->output_mode,
        // reserved[0]=num_outputs, reserved[1]=expert_mode,
        // reserved[2]=output_linear_mask (zero on every model shipped to date;
        // a non-zero value raised min_reader_minor in the header above).
        {nn->num_outputs, nn->expert_mode, nn->output_linear_mask}
    };
    if (!write_chunk(f, format::CHUNK_NETW, format::CHUNK_FLAG_CRITICAL,
                    &netw, sizeof(netw), &crc)) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }

    // 3. Write FEAT chunk
    format::FeatChunk feat = feat_cfg.to_feat_chunk();
    if (!write_chunk(f, format::CHUNK_FEAT, format::CHUNK_FLAG_CRITICAL,
                    &feat, sizeof(feat), &crc)) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }

    // 4. Write LAYR chunk
    std::vector<uint8_t> layr_data;
    format::LayrChunkHeader layr_hdr = {num_layers, 0, 0};
    layr_data.insert(layr_data.end(),
                     reinterpret_cast<uint8_t*>(&layr_hdr),
                     reinterpret_cast<uint8_t*>(&layr_hdr) + sizeof(layr_hdr));

    if (dense_input) {
        // N+1 LAYR entries for an N-hidden dense network. Layer 0 is the
        // input->h1 DENSE layer; layers 1..N-1 are hidden->hidden; layer N is
        // the output layer. Output activation is recorded on the last entry,
        // hidden activations inherit from NETW (0xFF sentinel).
        const DenseMlpChain* chain = nn->dense_chain;
        const int N = chain->num_hidden_layers;
        for (int li = 0; li <= N; li++) {
            const uint16_t in_dim = (li == 0)
                ? netw_input_size
                : static_cast<uint16_t>(chain->hidden_sizes[li - 1]);
            const uint16_t out_dim = (li == N)
                ? static_cast<uint16_t>(chain->output_size)
                : static_cast<uint16_t>(chain->hidden_sizes[li]);
            const uint8_t act = (li == N)
                ? output_act
                : static_cast<uint8_t>(0xFF);  // inherit hidden activation
            format::LayerDef ld = {
                in_dim,
                out_dim,
                static_cast<uint8_t>(format::LayerType::DENSE),
                act,
                0
            };
            layr_data.insert(layr_data.end(),
                             reinterpret_cast<uint8_t*>(&ld),
                             reinterpret_cast<uint8_t*>(&ld) + sizeof(ld));
        }
    } else {
        // Sparse NNUE path: layer 0 sparse (input->h1), then either h1->out
        // (single hidden) or h1->h2->out (two hidden).
        format::LayerDef layer0 = {
            netw_input_size,
            static_cast<uint16_t>(nn->hidden1_size),
            static_cast<uint8_t>(format::LayerType::SPARSE),
            0xFF,
            0
        };
        layr_data.insert(layr_data.end(),
                         reinterpret_cast<uint8_t*>(&layer0),
                         reinterpret_cast<uint8_t*>(&layer0) + sizeof(layer0));

        // Chain layers 1..N (hidden->hidden and the output layer), from the chain
        // so arbitrary depth (up to NN_MAX_DENSE_HIDDEN_LAYERS) round-trips. For
        // N∈{1,2} this emits exactly the former 1/2 DENSE entries (byte-identical).
        const DenseMlpChain* chain = nn->dense_chain;
        const int N = chain->num_hidden_layers;
        for (int li = 1; li <= N; li++) {
            const uint16_t in_dim = static_cast<uint16_t>(chain->hidden_sizes[li - 1]);
            // Output width from the chain, as the dense writer above already
            // does, rather than from the build constant. The chain is what the
            // reader will rebuild, so emitting anything else would describe a
            // file the writer did not write.
            const uint16_t out_dim = (li == N)
                ? static_cast<uint16_t>(chain->output_size)
                : static_cast<uint16_t>(chain->hidden_sizes[li]);
            const uint8_t act = (li == N)
                ? static_cast<uint8_t>(format::Activation::SIGMOID)
                : static_cast<uint8_t>(0xFF);  // inherit hidden activation
            format::LayerDef ld = {
                in_dim, out_dim,
                static_cast<uint8_t>(format::LayerType::DENSE),
                act, 0
            };
            layr_data.insert(layr_data.end(),
                             reinterpret_cast<uint8_t*>(&ld),
                             reinterpret_cast<uint8_t*>(&ld) + sizeof(ld));
        }
    }

    if (!write_chunk(f, format::CHUNK_LAYR, format::CHUNK_FLAG_CRITICAL,
                    layr_data.data(), layr_data.size(), &crc)) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }

    // 4b. Write QUAN chunk (quantized models only), before WGHT.
    if (quant && !write_quan_chunk(f, *quant, &crc)) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }

    // 5. Write EXPR chunk BEFORE WGHT (loader needs expert dimensions for weight
    // parsing). EXPR stores feature IDs for BOTH H1 and H2 modes; H1 nets have
    // expert_hidden_size==0, so the gate also accepts expert_mode==H1.
    if (nn->expert_input_size > 0 &&
        (nn->expert_hidden_size > 0 || nn->expert_mode == EXPERT_MODE_H1)) {
        std::vector<uint8_t> expr_data;
        format::ExprChunkHeader expr_hdr = {
            static_cast<uint16_t>(nn->expert_input_size),
            static_cast<uint16_t>(nn->expert_hidden_size)
        };
        expr_data.insert(expr_data.end(),
                         reinterpret_cast<uint8_t*>(&expr_hdr),
                         reinterpret_cast<uint8_t*>(&expr_hdr) + sizeof(expr_hdr));

        // Write feature IDs from the network's expert_feature_ids array
        for (int i = 0; i < nn->expert_input_size; i++) {
            uint16_t id = nn->expert_feature_ids[i];
            if (id == format::expert_id::INVALID || id == 0) {
                fprintf(stderr, "ERROR: expert_feature_ids[%d] is %s - refusing to save corrupt model\n",
                        i, id == 0 ? "0 (uninitialized)" : "INVALID");
                fclose(f);
                return IOResult::CORRUPT_DATA;
            }
            expr_data.insert(expr_data.end(),
                             reinterpret_cast<uint8_t*>(&id),
                             reinterpret_cast<uint8_t*>(&id) + sizeof(id));
        }

        if (!write_chunk(f, format::CHUNK_EXPR, 0,  // ancillary
                        expr_data.data(), expr_data.size(), &crc)) {
            fclose(f);
            return IOResult::WRITE_ERROR;
        }
    }

    // 5b. Write ROUT chunk (if separate router features configured)
    if (nn->router_input_size > 0) {
        std::vector<uint8_t> rout_data;
        format::RoutChunkHeader rout_hdr = {
            static_cast<uint16_t>(nn->router_input_size),
            0  // reserved
        };
        rout_data.insert(rout_data.end(),
                         reinterpret_cast<uint8_t*>(&rout_hdr),
                         reinterpret_cast<uint8_t*>(&rout_hdr) + sizeof(rout_hdr));

        for (int i = 0; i < nn->router_input_size; i++) {
            uint16_t id = nn->router_feature_ids[i];
            rout_data.insert(rout_data.end(),
                             reinterpret_cast<uint8_t*>(&id),
                             reinterpret_cast<uint8_t*>(&id) + sizeof(id));
        }

        if (!write_chunk(f, format::CHUNK_ROUT, 0,  // ancillary
                        rout_data.data(), rout_data.size(), &crc)) {
            fclose(f);
            return IOResult::WRITE_ERROR;
        }
    }

    // 5c. Write DINP chunk for dense networks (before WGHT so the loader
    // has input-layer weights when WGHT arrives).
    if (dense_input) {
        if (!write_dinp_chunk(f, nn, &crc)) {
            fclose(f);
            return IOResult::WRITE_ERROR;
        }
    }

    // 5d. Write ACTL chunk (optional per-network activation LUT).
    if (!write_actl_chunk(f, nn, &crc)) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }

    // 5e. Write EXH1 chunk (expert -> hidden1 projection) for H1-mode networks.
    if (nn->expert_mode == EXPERT_MODE_H1 && nn->expert_input_size > 0) {
        if (!write_exh1_chunk(f, nn, &crc)) {
            fclose(f);
            return IOResult::WRITE_ERROR;
        }
    }

    // 6. Write WGHT chunk
    // Calculate weight count and validate
    uint32_t weight_count = calculate_param_count(nn);

    // Quantized: the payload is bytes at per-layer widths rather than floats,
    // and its length is derived from QUAN + LAYR. weight_count stays the scalar
    // count so it still says how many numbers the file holds.
    if (quant) {
        format::WghtChunkHeader qhdr = {
            static_cast<uint32_t>(format::WeightFormat::INT8_QUANTIZED),
            weight_count,
            1.0f
        };
        format::ChunkHeader qchunk = {
            format::CHUNK_WGHT,
            static_cast<uint32_t>(sizeof(qhdr) + quant_payload.size()),
            format::CHUNK_FLAG_CRITICAL,
            0
        };
        if (!write_with_crc(f, &qchunk, sizeof(qchunk), &crc) ||
            !write_with_crc(f, &qhdr, sizeof(qhdr), &crc) ||
            !write_with_crc(f, quant_payload.data(), quant_payload.size(), &crc)) {
            fclose(f);
            return IOResult::WRITE_ERROR;
        }
    } else {
    // Build weight data
    std::vector<float> weights;
    weights.reserve(weight_count);

    if (dense_input) {
        // Dense path (Task 2a): post-h1 weights live in nn->dense_chain. Order
        // on disk: h1 biases, then per layer (weights, biases) for layers 1..N.
        // chain->weights[0] is layer 0 (input -> h1) and went out via DINP.
        const DenseMlpChain* chain = nn->dense_chain;
        if (!chain) { fclose(f); return IOResult::CORRUPT_DATA; }
        const int N = chain->num_hidden_layers;
        if (N <= 0 || static_cast<int>(chain->weights.size()) != N + 1 ||
            static_cast<int>(chain->biases.size()) != N + 1) {
            fclose(f); return IOResult::CORRUPT_DATA;
        }
        // h1 biases (layer 0 output)
        for (float b : chain->biases[0]) {
            if (!validate_weight(b)) { fclose(f); return IOResult::WEIGHT_VALIDATION_FAILED; }
            weights.push_back(b);
        }
        // Layers 1..N: weights then biases
        for (int i = 1; i <= N; i++) {
            for (float w : chain->weights[i]) {
                if (!validate_weight(w)) { fclose(f); return IOResult::WEIGHT_VALIDATION_FAILED; }
                weights.push_back(w);
            }
            for (float b : chain->biases[i]) {
                if (!validate_weight(b)) { fclose(f); return IOResult::WEIGHT_VALIDATION_FAILED; }
                weights.push_back(b);
            }
        }
    } else {
        // Sparse NNUE path: Layer 0 (input -> h1) via the static input matrix.
        for (int i = 0; i < nn->input_size; i++) {
            const nn_weight_t* row = nn_input_row(nn, i);
            for (int h = 0; h < nn->hidden1_size; h++) {
                float w = row[h];
                if (!validate_weight(w)) {
                    fclose(f);
                    return IOResult::WEIGHT_VALIDATION_FAILED;
                }
                weights.push_back(w);
            }
        }
        // Hidden1 biases
        for (int h = 0; h < nn->hidden1_size; h++) {
            float b = nn->biases[h];
            if (!validate_weight(b)) {
                fclose(f);
                return IOResult::WEIGHT_VALIDATION_FAILED;
            }
            weights.push_back(b);
        }

        // Post-h1 layers live in nn->dense_chain (sparse_input=1). Layer 1 is
        // h1->h2 (two-layer) or h1->output (single). Layer 2 (two-layer only)
        // is h2->output. On-disk order matches the legacy layout exactly:
        // weights then biases, per layer.
        if (!nn->dense_chain) {
            fclose(f);
            return IOResult::WEIGHT_VALIDATION_FAILED;
        }
        const DenseMlpChain* chain = nn->dense_chain;
        const int N = chain->num_hidden_layers;  // authoritative depth (1, 2, or N>2)
        // Per-layer order: weights[li] then biases[li], for li=1..N. This is
        // byte-identical to the former legacy layout for N∈{1,2} (which emitted
        // weights[1],biases[1],weights[2],biases[2]) and generalises cleanly to
        // deep N>2 nets. Matches the loader's per-layer read exactly.
        for (int li = 1; li <= N; li++) {
            for (float w : chain->weights[li]) {
                if (!validate_weight(w)) { fclose(f); return IOResult::WEIGHT_VALIDATION_FAILED; }
                weights.push_back(w);
            }
            for (float b : chain->biases[li]) {
                if (!validate_weight(b)) { fclose(f); return IOResult::WEIGHT_VALIDATION_FAILED; }
                weights.push_back(b);
            }
        }
    }

    // Expert weights (if enabled)
    if (nn->expert_input_size > 0 && nn->expert_hidden_size > 0) {
        // Expert input -> expert hidden
        for (int ei = 0; ei < nn->expert_input_size; ei++) {
            for (int eh = 0; eh < nn->expert_hidden_size; eh++) {
                float w = nn->expert_weights[ei][eh];
                if (!validate_weight(w)) {
                    fclose(f);
                    return IOResult::WEIGHT_VALIDATION_FAILED;
                }
                weights.push_back(w);
            }
        }
        // Expert hidden biases
        for (int eh = 0; eh < nn->expert_hidden_size; eh++) {
            float b = nn->expert_biases[eh];
            if (!validate_weight(b)) {
                fclose(f);
                return IOResult::WEIGHT_VALIDATION_FAILED;
            }
            weights.push_back(b);
        }
        // Expert hidden -> hidden2 (if two-layer)
        if (nn->hidden2_size > 0) {
            for (int h2 = 0; h2 < nn->hidden2_size; h2++) {
                for (int eh = 0; eh < nn->expert_hidden_size; eh++) {
                    float w = nn->hidden2_weights_expert[h2][eh];
                    if (!validate_weight(w)) {
                        fclose(f);
                        return IOResult::WEIGHT_VALIDATION_FAILED;
                    }
                    weights.push_back(w);
                }
            }
        }
    }

    // Write WGHT chunk
    format::WghtChunkHeader wght_hdr = {
        static_cast<uint32_t>(format::WeightFormat::FLOAT32),
        static_cast<uint32_t>(weights.size()),
        1.0f  // float sentinel
    };

    size_t wght_data_size = sizeof(wght_hdr) + weights.size() * sizeof(float);
    format::ChunkHeader wght_chunk_hdr = {
        format::CHUNK_WGHT,
        static_cast<uint32_t>(wght_data_size),
        format::CHUNK_FLAG_CRITICAL,
        0
    };
    if (!write_with_crc(f, &wght_chunk_hdr, sizeof(wght_chunk_hdr), &crc)) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }
    if (!write_with_crc(f, &wght_hdr, sizeof(wght_hdr), &crc)) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }
    if (!write_with_crc(f, weights.data(), weights.size() * sizeof(float), &crc)) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }
    }

    // 7. Write MXOE chunk (if MoE enabled with K>=2 experts)
    if (nn->moe_num_experts >= 2) {
        // Validate MoE dimensions fit within array bounds
        if (nn->hidden1_size > NN_MAX_MOE_H1_SIZE || nn->hidden2_size > NN_MAX_MOE_H2_SIZE) {
            fclose(f);
            return IOResult::CORRUPT_DATA;
        }

        std::vector<uint8_t> mxoe_data;

        // Write header
        format::MxoeChunkHeader mxoe_hdr = {
            static_cast<uint8_t>(nn->moe_num_experts),
            static_cast<uint8_t>(nn->moe_top_k),
            static_cast<uint8_t>(nn->moe_inference_top_k),
            static_cast<uint8_t>(nn->moe_straight_through ? 1 : 0),
            static_cast<uint16_t>(nn->hidden1_size),
            static_cast<uint16_t>(nn->hidden2_size),
            static_cast<uint16_t>(nn->expert_hidden_size),
            static_cast<uint16_t>(nn->moe_gate_hidden_size),
            static_cast<uint16_t>(nn->expert_input_size),  // num_gate_features
            static_cast<uint16_t>(nn->moe_router_mode),   // router_mode: 0=learned, 1=hardcoded
            nn->moe_gate_temperature,
            nn->moe_load_balance_lambda,
            nn->moe_auxiliary_lambda,
            nn->moe_selection_lambda
        };
        mxoe_data.insert(mxoe_data.end(),
                         reinterpret_cast<uint8_t*>(&mxoe_hdr),
                         reinterpret_cast<uint8_t*>(&mxoe_hdr) + sizeof(mxoe_hdr));

        // Helper to append float weights
        auto append_weight = [&mxoe_data](float w) {
            mxoe_data.insert(mxoe_data.end(),
                             reinterpret_cast<uint8_t*>(&w),
                             reinterpret_cast<uint8_t*>(&w) + sizeof(w));
        };

        const int K = nn->moe_num_experts;
        const int h1_size = nn->hidden1_size;
        const int h2_size = nn->hidden2_size;
        const int expert_h = nn->expert_hidden_size;
        const int gate_features = nn->expert_input_size;
        const int gate_h = nn->moe_gate_hidden_size;

        // Write gate weights
        if (gate_h == 0) {
            // Direct linear gate: expert_features -> logits
            for (int k = 0; k < K; k++) {
                for (int f = 0; f < gate_features; f++) {
                    append_weight(nn->moe_gate_weights[k][f]);
                }
            }
            for (int k = 0; k < K; k++) {
                append_weight(nn->moe_gate_biases[k]);
            }
        } else {
            // Gate MLP: expert_features -> gate_hidden -> logits
            // h1 weights: [gate_h][gate_features]
            for (int gh = 0; gh < gate_h; gh++) {
                for (int f = 0; f < gate_features; f++) {
                    append_weight(nn->moe_gate_h1_weights[gh][f]);
                }
            }
            // h1 biases: [gate_h]
            for (int gh = 0; gh < gate_h; gh++) {
                append_weight(nn->moe_gate_h1_biases[gh]);
            }
            // out weights: [K][gate_h]
            for (int k = 0; k < K; k++) {
                for (int gh = 0; gh < gate_h; gh++) {
                    append_weight(nn->moe_gate_out_weights[k][gh]);
                }
            }
            // out biases: [K]
            for (int k = 0; k < K; k++) {
                append_weight(nn->moe_gate_out_biases[k]);
            }
        }

        // Write per-expert head weights
        for (int k = 0; k < K; k++) {
            // moe_h1_weights[k][h2_size][h1_size] (h1 -> head)
            for (int h2 = 0; h2 < h2_size; h2++) {
                for (int h1 = 0; h1 < h1_size; h1++) {
                    append_weight(nn->moe_h1_weights[k][h2][h1]);
                }
            }
            // moe_head_biases[k][h2_size]
            for (int h2 = 0; h2 < h2_size; h2++) {
                append_weight(nn->moe_head_biases[k][h2]);
            }
            // moe_expert_weights[k][h2_size][expert_h] (expert_hidden -> head)
            for (int h2 = 0; h2 < h2_size; h2++) {
                for (int eh = 0; eh < expert_h; eh++) {
                    append_weight(nn->moe_expert_weights[k][h2][eh]);
                }
            }
            // moe_output_weights[k][5][h2_size] (head -> output). The chunk
            // carries the legacy width and no field to say otherwise, so the
            // writer emits exactly that; see the reader's note above.
            for (int o = 0; o < ogx::nn::PROB_OUTPUT_SIZE; o++) {
                for (int h2 = 0; h2 < h2_size; h2++) {
                    append_weight(nn->moe_output_weights[k][o][h2]);
                }
            }
            // moe_output_biases[k][5]
            for (int o = 0; o < ogx::nn::PROB_OUTPUT_SIZE; o++) {
                append_weight(nn->moe_output_biases[k][o]);
            }
        }

        // Append routing rules (if hardcoded mode)
        if (nn->moe_router_mode == 1 && nn->moe_num_rules > 0) {
            auto append_u8 = [&mxoe_data](uint8_t v) { mxoe_data.push_back(v); };
            auto append_u16 = [&mxoe_data](uint16_t v) {
                mxoe_data.insert(mxoe_data.end(),
                                 reinterpret_cast<uint8_t*>(&v),
                                 reinterpret_cast<uint8_t*>(&v) + sizeof(v));
            };
            auto append_f32 = [&mxoe_data](float v) {
                mxoe_data.insert(mxoe_data.end(),
                                 reinterpret_cast<uint8_t*>(&v),
                                 reinterpret_cast<uint8_t*>(&v) + sizeof(v));
            };

            append_u8(nn->moe_default_expert);
            append_u8(nn->moe_num_rules);
            append_u8(0);  // reserved
            append_u8(0);  // reserved

            for (int r = 0; r < nn->moe_num_rules; r++) {
                const MoeRoutingRule& rule = nn->moe_rules[r];
                append_u8(rule.expert);
                append_u8(rule.num_conditions);
                append_u8(0);  // reserved
                append_u8(0);  // reserved

                for (int c = 0; c < rule.num_conditions; c++) {
                    const MoeRoutingCondition& cond = rule.conditions[c];
                    append_u16(cond.feature_id);
                    append_u8(cond.op);
                    append_u8(0);  // reserved
                    append_f32(cond.threshold);
                }
            }
        }

        if (!write_chunk(f, format::CHUNK_MXOE, format::CHUNK_FLAG_CRITICAL,
                        mxoe_data.data(), mxoe_data.size(), &crc)) {
            fclose(f);
            return IOResult::WRITE_ERROR;
        }
    }

    // 8. Write META chunk (if metadata provided)
    if (metadata && !metadata->empty()) {
        std::vector<uint8_t> meta_data;

        // Helper to add key-value pair
        auto add_kv = [&meta_data](const std::string& key, const std::string& value) {
            if (value.empty()) return;
            uint16_t key_len = static_cast<uint16_t>(key.size());
            uint16_t val_len = static_cast<uint16_t>(value.size());
            meta_data.insert(meta_data.end(),
                             reinterpret_cast<uint8_t*>(&key_len),
                             reinterpret_cast<uint8_t*>(&key_len) + 2);
            meta_data.insert(meta_data.end(), key.begin(), key.end());
            meta_data.insert(meta_data.end(),
                             reinterpret_cast<uint8_t*>(&val_len),
                             reinterpret_cast<uint8_t*>(&val_len) + 2);
            meta_data.insert(meta_data.end(), value.begin(), value.end());
        };

        // Count non-empty entries
        uint32_t num_entries = 0;
        if (!metadata->trainer_version.empty()) num_entries++;
        if (!metadata->training_games.empty()) num_entries++;
        if (!metadata->training_date.empty()) num_entries++;
        if (!metadata->config_file.empty()) num_entries++;
        if (!metadata->optimizer.empty()) num_entries++;
        if (!metadata->learning_rate.empty()) num_entries++;
        if (!metadata->base_model.empty()) num_entries++;
        if (!metadata->error_rate.empty()) num_entries++;
        if (!metadata->git_commit.empty()) num_entries++;
        num_entries += static_cast<uint32_t>(metadata->extra.size());

        meta_data.insert(meta_data.end(),
                         reinterpret_cast<uint8_t*>(&num_entries),
                         reinterpret_cast<uint8_t*>(&num_entries) + 4);

        add_kv("trainer_version", metadata->trainer_version);
        add_kv("training_games", metadata->training_games);
        add_kv("training_date", metadata->training_date);
        add_kv("config_file", metadata->config_file);
        add_kv("optimizer", metadata->optimizer);
        add_kv("learning_rate", metadata->learning_rate);
        add_kv("base_model", metadata->base_model);
        add_kv("error_rate", metadata->error_rate);
        add_kv("git_commit", metadata->git_commit);

        for (const auto& kv : metadata->extra) {
            add_kv(kv.first, kv.second);
        }

        if (!write_chunk(f, format::CHUNK_META, 0,  // ancillary
                        meta_data.data(), meta_data.size(), &crc)) {
            fclose(f);
            return IOResult::WRITE_ERROR;
        }
    }

    // 9. Record position where CSUM chunk will start (for checksum coverage calculation)
    long csum_chunk_pos = ftell(f);

    // Determine checksum size based on algorithm
    size_t csum_size = format::checksum_size(checksum_algo);
    if (csum_size == 0) {
        // Unsupported algorithm, fall back to CRC32
        checksum_algo = format::ChecksumAlgo::CRC32;
        csum_size = 4;
    }

    // Write placeholder CSUM chunk (will update checksum value later)
    format::CsumChunkHeader csum_hdr = {
        static_cast<uint32_t>(checksum_algo)
    };
    std::vector<uint8_t> placeholder_checksum(csum_size, 0);
    format::ChunkHeader csum_chunk_hdr = {
        format::CHUNK_CSUM,
        static_cast<uint32_t>(sizeof(csum_hdr) + csum_size),
        format::CHUNK_FLAG_CRITICAL,
        0
    };
    if (fwrite(&csum_chunk_hdr, sizeof(csum_chunk_hdr), 1, f) != 1) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }
    long csum_value_pos = ftell(f) + sizeof(csum_hdr);  // Position of the checksum value itself
    if (fwrite(&csum_hdr, sizeof(csum_hdr), 1, f) != 1) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }
    if (fwrite(placeholder_checksum.data(), 1, csum_size, f) != csum_size) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }

    // 10. Write end marker
    uint32_t file_size = static_cast<uint32_t>(ftell(f)) + sizeof(format::EndMarker);
    format::EndMarker end = {
        format::END_MAGIC,
        file_size
    };
    if (fwrite(&end, sizeof(end), 1, f) != 1) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }

    // 11. Update file size in header
    fseek(f, offsetof(format::FileHeader, file_size), SEEK_SET);
    if (fwrite(&file_size, sizeof(file_size), 1, f) != 1) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }

    // 12. Now compute checksum over the final file content [0, csum_chunk_pos)
    fseek(f, 0, SEEK_SET);
    ChecksumContext ctx;
    checksum_init(&ctx, checksum_algo);
    std::vector<uint8_t> buffer(4096);
    long bytes_to_read = csum_chunk_pos;
    while (bytes_to_read > 0) {
        size_t chunk_size = std::min(static_cast<size_t>(bytes_to_read), buffer.size());
        size_t read_count = fread(buffer.data(), 1, chunk_size, f);
        if (read_count != chunk_size) {
            fclose(f);
            return IOResult::WRITE_ERROR;
        }
        checksum_update(&ctx, buffer.data(), read_count);
        bytes_to_read -= read_count;
    }
    uint8_t final_checksum[32];  // Max size for SHA-256
    size_t final_checksum_len;
    checksum_final(&ctx, final_checksum, &final_checksum_len);

    // 13. Update the checksum value in the CSUM chunk
    fseek(f, csum_value_pos, SEEK_SET);
    if (fwrite(final_checksum, 1, final_checksum_len, f) != final_checksum_len) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }

    fclose(f);
    return IOResult::SUCCESS;
}

// Public wrapper with default options (CRC32)
IOResult nn_save_ogxf(const NNEvalNetwork* nn,
                      const char* filename,
                      const ModelMetadata* metadata) {
    return nn_save_ogxf_impl(nn, filename, metadata, format::ChecksumAlgo::CRC32);
}

// Public wrapper with SaveOptions
IOResult nn_save_ogxf(const NNEvalNetwork* nn,
                      const char* filename,
                      const ModelMetadata* metadata,
                      const SaveOptions& options) {
    return nn_save_ogxf_impl(nn, filename, metadata, options.checksum_algo);
}

// Quantized save: same architecture chunks, quantized WGHT, plus QUAN.
IOResult nn_save_ogxf_quantized(const NNEvalNetwork* nn, const char* filename,
                                const QuantModel& quant, const ModelMetadata* metadata) {
    return nn_save_ogxf_impl(nn, filename, metadata, format::ChecksumAlgo::CRC32, &quant);
}

IOResult nn_load_ogxf(NNEvalNetwork* nn,
                      const char* filename,
                      NetworkInfo* info) {
    // Defensive null of dense_chain BEFORE we touch any other state. Callers
    // sometimes pre-populate `nn` with garbage (e.g. tests memset(0xAB, ...))
    // and we must not interpret that pattern as a live heap pointer when
    // apply_network_chunks calls dense_chain_destroy below. Any live chain
    // previously owned by `nn` is leaked — the contract is that the caller
    // must nn_destroy() before reloading into a populated network.
    nn->dense_chain = nullptr;
    FILE* f = fopen(filename, "rb");
    if (!f) return IOResult::FILE_NOT_FOUND;

    // Check actual file size
    long actual_size = get_file_size(f);
    if (actual_size < 0) {
        fclose(f);
        return IOResult::READ_ERROR;
    }
    if (static_cast<size_t>(actual_size) > format::MAX_FILE_SIZE) {
        fclose(f);
        return IOResult::FILE_TOO_LARGE;
    }

    // Initialize CRC computation
    uint32_t crc = 0xFFFFFFFF;

    // 1. Read and validate file header
    format::FileHeader header;
    if (fread(&header, sizeof(header), 1, f) != 1) {
        fclose(f);
        return IOResult::READ_ERROR;
    }
    crc = crc32_update(crc, &header, sizeof(header));

    // Validate magic
    if (header.magic != format::OGXF_MAGIC) {
        fclose(f);
        return IOResult::INVALID_MAGIC;
    }

    // Check version - reject if file's major version is newer than we support
    if (header.version_major > format::VERSION_MAJOR) {
        fclose(f);
        return IOResult::VERSION_MISMATCH;
    }

    // Check min_reader_version - reject if file requires a newer reader
    if (header.min_reader_major > format::VERSION_MAJOR ||
        (header.min_reader_major == format::VERSION_MAJOR &&
         header.min_reader_minor > format::VERSION_MINOR)) {
        fclose(f);
        return IOResult::VERSION_MISMATCH;
    }

    // Verify file size matches
    if (header.file_size != static_cast<uint32_t>(actual_size)) {
        fclose(f);
        return IOResult::SIZE_MISMATCH;
    }

    // Track parsed chunk data
    NetworkChunkData ncd;
    bool has_csum = false;
    uint8_t stored_checksum[32] = {0};
    size_t stored_checksum_len = 0;
    format::ChecksumAlgo csum_algo = format::ChecksumAlgo::CRC32;

    // 2. Read chunks
    size_t chunk_count = 0;

    while (true) {
        if (chunk_count >= format::MAX_CHUNKS) {
            fclose(f);
            return IOResult::INVALID_CHUNK;
        }

        // Check for end marker
        long current_pos = ftell(f);
        if (current_pos + 8 == actual_size) {
            // Read end marker
            format::EndMarker end;
            if (fread(&end, sizeof(end), 1, f) != 1) {
                fclose(f);
                return IOResult::READ_ERROR;
            }
            if (end.magic != format::END_MAGIC) {
                fclose(f);
                return IOResult::CORRUPT_DATA;
            }
            if (end.file_size != header.file_size) {
                fclose(f);
                return IOResult::SIZE_MISMATCH;
            }
            break;
        }

        // Read chunk header
        format::ChunkHeader chunk_hdr;
        if (fread(&chunk_hdr, sizeof(chunk_hdr), 1, f) != 1) {
            fclose(f);
            return IOResult::READ_ERROR;
        }

        // Validate chunk length
        if (chunk_hdr.length > format::MAX_CHUNK_SIZE) {
            fclose(f);
            return IOResult::INVALID_CHUNK;
        }
        if (ftell(f) + chunk_hdr.length > actual_size) {
            fclose(f);
            return IOResult::CORRUPT_DATA;
        }

        // Process chunk based on type
        if (chunk_hdr.type == format::CHUNK_CSUM) {
            // Don't include CSUM chunk in CRC computation
            (void)current_pos;  // Not needed for CRC but could be useful for debugging

            // Read checksum header
            format::CsumChunkHeader csum_hdr;
            if (fread(&csum_hdr, sizeof(csum_hdr), 1, f) != 1) {
                fclose(f);
                return IOResult::READ_ERROR;
            }
            csum_algo = static_cast<format::ChecksumAlgo>(csum_hdr.algorithm);

            // Read checksum value based on algorithm
            stored_checksum_len = format::checksum_size(csum_algo);
            if (stored_checksum_len > 0 && stored_checksum_len <= 32) {
                if (fread(stored_checksum, 1, stored_checksum_len, f) != stored_checksum_len) {
                    fclose(f);
                    return IOResult::READ_ERROR;
                }
            } else {
                // Reject unknown CSUM algorithm rather than silently loading
                // unverified weights (OGXF R1). A real OGX file always uses a
                // known algorithm (CRC32 by default).
                fclose(f);
                return IOResult::CORRUPT_DATA;
            }
            has_csum = true;
        } else {
            // Include chunk in CRC
            crc = crc32_update(crc, &chunk_hdr, sizeof(chunk_hdr));

            // Read chunk data
            std::vector<uint8_t> chunk_data(chunk_hdr.length);
            if (chunk_hdr.length > 0) {
                if (fread(chunk_data.data(), 1, chunk_hdr.length, f) != chunk_hdr.length) {
                    fclose(f);
                    return IOResult::READ_ERROR;
                }
                crc = crc32_update(crc, chunk_data.data(), chunk_hdr.length);
            }

            // Parse known chunk types - try shared parser first (NETW/FEAT/LAYR/EXPR/ROUT/MXOE)
            IOResult pres = parse_network_chunk(chunk_hdr.type, chunk_data.data(), chunk_hdr.length, &ncd);
            if (pres == IOResult::SUCCESS) {
                // Chunk was handled by shared parser
            } else if (pres != IOResult::INVALID_CHUNK) {
                fclose(f);
                return pres;
            } else if (chunk_hdr.type == format::CHUNK_WGHT) {
                IOResult wres = parse_wght_chunk(chunk_data.data(), chunk_hdr.length, &ncd, nn, true);
                if (wres != IOResult::SUCCESS) { fclose(f); return wres; }
                ncd.has_wght = true;
            } else if (chunk_hdr.type == format::CHUNK_META && info != nullptr) {
                // Parse metadata
                if (chunk_hdr.length >= 4) {
                    uint32_t num_entries;
                    memcpy(&num_entries, chunk_data.data(), 4);
                    size_t offset = 4;

                    for (uint32_t e = 0; e < num_entries && offset < chunk_data.size(); e++) {
                        if (offset + 2 > chunk_data.size()) break;
                        uint16_t key_len;
                        memcpy(&key_len, chunk_data.data() + offset, 2);
                        offset += 2;

                        if (offset + key_len > chunk_data.size()) break;
                        std::string key(reinterpret_cast<const char*>(chunk_data.data() + offset), key_len);
                        offset += key_len;

                        if (offset + 2 > chunk_data.size()) break;
                        uint16_t val_len;
                        memcpy(&val_len, chunk_data.data() + offset, 2);
                        offset += 2;

                        if (offset + val_len > chunk_data.size()) break;
                        std::string val(reinterpret_cast<const char*>(chunk_data.data() + offset), val_len);
                        offset += val_len;

                        if (key == "trainer_version") info->metadata.trainer_version = val;
                        else if (key == "training_games") info->metadata.training_games = val;
                        else if (key == "training_date") info->metadata.training_date = val;
                        else if (key == "config_file") info->metadata.config_file = val;
                        else if (key == "optimizer") info->metadata.optimizer = val;
                        else if (key == "learning_rate") info->metadata.learning_rate = val;
                        else if (key == "base_model") info->metadata.base_model = val;
                        else if (key == "error_rate") info->metadata.error_rate = val;
                        else if (key == "git_commit") info->metadata.git_commit = val;
                        else info->metadata.extra.push_back({key, val});
                    }
                }
            } else if (chunk_hdr.flags & format::CHUNK_FLAG_CRITICAL) {
                // Unknown critical chunk - must reject
                fclose(f);
                return IOResult::UNSUPPORTED_FEATURE;
            }
            // Unknown ancillary chunks are silently skipped
        }

        chunk_count++;
    }

    // Populate info with expert feature IDs from parsed EXPR chunk
    if (info != nullptr && ncd.has_expr) {
        for (int i = 0; i < ncd.expr_num_features && i < NN_MAX_EXPERT_FEATURES; i++) {
            info->expert_feature_ids.push_back(ncd.expr_feature_ids[i]);
        }
    }

    // 3. Verify required chunks
    if (!ncd.has_netw || !ncd.has_feat || !ncd.has_layr || !ncd.has_wght || !has_csum) {
        fclose(f);
        return IOResult::MISSING_CHUNK;
    }

    const bool dense_input =
        (ncd.feat.encoding_style == static_cast<uint8_t>(format::EncodingType::DENSE_FLOAT));
    if (dense_input && !ncd.has_dinp) {
        fclose(f);
        return IOResult::MISSING_CHUNK;
    }

    // 4. Validate feature count (sparse networks only; dense input vectors
    // don't follow the bar/pip/borne-off feature decomposition).
    if (!dense_input) {
        // An aux bit this build does not know names a block whose size it
        // cannot count, so the input vector cannot be sized at all. Refuse
        // rather than guess a width.
        if (!format::aux_blocks_known(ncd.feat.aux_blocks)) {
            fclose(f);
            return IOResult::UNSUPPORTED_FEATURE;
        }
        uint16_t expected_features = format::calc_feature_count(ncd.feat);
        if (ncd.netw.input_size != expected_features) {
            fclose(f);
            return IOResult::ENCODING_MISMATCH;
        }
    } else {
        // Dense: NETW.input_size must agree with DINP.dense_input_size and LAYR[0].input_size
        if (ncd.netw.input_size != ncd.dinp_hdr.dense_input_size ||
            (!ncd.layers.empty() && ncd.layers[0].input_size != ncd.dinp_hdr.dense_input_size)) {
            fclose(f);
            return IOResult::ENCODING_MISMATCH;
        }
    }

    // 4b. Validate MoE weights
    if (ncd.has_mxoe) {
        for (size_t i = 0; i < ncd.mxoe_weights.size(); i++) {
            if (!validate_weight(ncd.mxoe_weights[i])) {
                fclose(f);
                return IOResult::WEIGHT_VALIDATION_FAILED;
            }
        }
    }

    // 4c. Apply all parsed chunk data to network
    apply_network_chunks(&ncd, nn);

    // 5. Verify checksum
    bool checksum_valid = false;
    if (stored_checksum_len > 0) {
        if (csum_algo == format::ChecksumAlgo::CRC32) {
            uint32_t computed_crc = crc ^ 0xFFFFFFFF;
            uint32_t stored_crc;
            memcpy(&stored_crc, stored_checksum, 4);
            checksum_valid = (stored_crc == computed_crc);
        } else if (csum_algo == format::ChecksumAlgo::SHA256) {
            // Re-compute SHA-256 over [0, CSUM chunk start) using PicoSHA2
            // Save current position
            long save_pos = ftell(f);
            fseek(f, 0, SEEK_SET);

            // Use PicoSHA2's incremental hasher
            picosha2::hash256_one_by_one sha_hasher;

            std::vector<uint8_t> buffer(4096);
            // Read file header
            format::FileHeader tmp_header;
            if (fread(&tmp_header, sizeof(tmp_header), 1, f) == 1) {
                const uint8_t* hdr_bytes = reinterpret_cast<const uint8_t*>(&tmp_header);
                sha_hasher.process(hdr_bytes, hdr_bytes + sizeof(tmp_header));

                // Read chunks until we hit CSUM
                while (true) {
                    format::ChunkHeader tmp_chunk_hdr;
                    if (fread(&tmp_chunk_hdr, sizeof(tmp_chunk_hdr), 1, f) != 1) break;

                    if (tmp_chunk_hdr.type == format::CHUNK_CSUM) {
                        // Don't include CSUM chunk, we're done
                        break;
                    }

                    // Include this chunk header in SHA-256
                    const uint8_t* chunk_hdr_bytes = reinterpret_cast<const uint8_t*>(&tmp_chunk_hdr);
                    sha_hasher.process(chunk_hdr_bytes, chunk_hdr_bytes + sizeof(tmp_chunk_hdr));

                    // Read and hash chunk data
                    size_t remaining = tmp_chunk_hdr.length;
                    while (remaining > 0) {
                        size_t to_read = std::min(remaining, buffer.size());
                        if (fread(buffer.data(), 1, to_read, f) != to_read) break;
                        sha_hasher.process(buffer.begin(), buffer.begin() + to_read);
                        remaining -= to_read;
                    }
                }
            }

            sha_hasher.finish();
            std::vector<unsigned char> computed_sha(picosha2::k_digest_size);
            sha_hasher.get_hash_bytes(computed_sha.begin(), computed_sha.end());
            checksum_valid = (memcmp(stored_checksum, computed_sha.data(), 32) == 0);

            // Restore position
            fseek(f, save_pos, SEEK_SET);
        }

        if (!checksum_valid) {
            fclose(f);
            return IOResult::CHECKSUM_MISMATCH;
        }
    }

    // 5b. Refuse a model naming an expert feature or dense layout this build
    // cannot compute, since it would otherwise run on zeros for that input.
    // AFTER the checksum: a corrupted EXPR chunk decodes to arbitrary feature
    // ids, and reporting those as "not implemented in this build" sends the
    // reader looking for a missing extractor instead of a damaged file.
    {
        IOResult vres = validate_network_features(nn, nullptr);
        if (vres != IOResult::SUCCESS) { fclose(f); return vres; }
    }

    // 6. Populate info if requested
    if (info) {
        info->features = FeatureConfig::from_feat_chunk(ncd.feat);
        info->num_layers = ncd.netw.num_layers;
        info->hidden_activation = static_cast<format::Activation>(ncd.netw.hidden_activation);
        info->output_activation = static_cast<format::Activation>(ncd.netw.output_activation);
        info->layers = ncd.layers;
        info->has_checksum = (stored_checksum_len > 0);
        info->checksum_valid = checksum_valid;
        info->checksum_algo = csum_algo;
        info->is_legacy_format = false;
    }

    // The sparse-input inference layout, built here because this is where a
    // network's weights become final (docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md section
    // 9). Building it anywhere else would mean building it over weights that
    // can still move; dense_chain.hpp names the two doors that keep it honest.
    nn_build_sparse_layout(nn);

    fclose(f);
    return IOResult::SUCCESS;
}

IOResult nn_load_auto(NNEvalNetwork* nn,
                      const char* filename,
                      NetworkInfo* info) {
    FILE* f = fopen(filename, "rb");
    if (!f) return IOResult::FILE_NOT_FOUND;

    uint32_t magic;
    if (fread(&magic, sizeof(magic), 1, f) != 1) {
        fclose(f);
        return IOResult::READ_ERROR;
    }
    fclose(f);

    // OGXF only. The legacy .bin format (a raw dump of NNEvalNetwork, magics
    // NNF6/NNF8/NNF9) is retired: it pinned the on-disk layout to the in-memory
    // struct, so every field added or removed silently changed the file format,
    // and nothing has written one since nn_save switched to OGXF. A .bin file
    // now gets INVALID_MAGIC rather than a best-effort reinterpretation.
    if (magic == format::OGXF_MAGIC) {
        return nn_load_ogxf(nn, filename, info);
    }
    return IOResult::INVALID_MAGIC;
}

// ============================================================================
// Ensemble I/O
// ============================================================================

bool nn_file_is_ensemble(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;

    // Read magic
    uint32_t magic;
    if (fread(&magic, sizeof(magic), 1, f) != 1) {
        fclose(f);
        return false;
    }
    if (magic != format::OGXF_MAGIC) {
        fclose(f);
        return false;
    }

    // Check flags in header
    format::FileHeader header;
    fseek(f, 0, SEEK_SET);
    if (fread(&header, sizeof(header), 1, f) != 1) {
        fclose(f);
        return false;
    }
    fclose(f);

    return (header.flags & format::HEADER_FLAG_HAS_ENSEMBLE) != 0;
}

// Helper: write a single network's chunks (NETW, FEAT, LAYR, EXPR, ROUT, WGHT, MXOE)
// into the file, updating CRC. Used by both single-network and ensemble save.
static IOResult write_network_chunks(FILE* f, const NNEvalNetwork* nn, uint32_t* crc,
                                     const QuantModel* quant = nullptr) {
    // As in nn_save_ogxf_impl: build (and refuse) before anything is written.
    std::vector<uint8_t> quant_payload;
    if (quant) {
        IOResult qr = build_quantized_wght_payload(nn, *quant, &quant_payload);
        if (qr != IOResult::SUCCESS) return qr;
    }
    const bool dense_input = (nn->input_mode == NN_INPUT_MODE_DENSE_FLOAT);
    const uint16_t dense_in_size = (dense_input && nn->dense_chain)
        ? static_cast<uint16_t>(nn->dense_chain->input_size) : 0;
    if (dense_input && (dense_in_size == 0 || dense_in_size > NN_MAX_DENSE_INPUTS))
        return IOResult::CORRUPT_DATA;

    // Get feature config from network's encoding
    FeatureConfig feat_cfg = {
        nn->feature_encoding.encoding_style,
        nn->feature_encoding.pip_levels,
        nn->feature_encoding.bar_levels,
        nn->feature_encoding.borne_off_levels,
        nn->feature_encoding.pip_zero_explicit != 0,
        nn->feature_encoding.bar_zero_explicit != 0,
        nn->feature_encoding.borne_off_zero_explicit,  // tri-state (0/1/2) preserved
        nn->feature_encoding.aux_blocks
    };
    if (dense_input) {
        feat_cfg.encoding_style = static_cast<uint8_t>(format::EncodingType::DENSE_FLOAT);
    }

    // NETW chunk
    // Dense networks: num_layers from chain (supports up to NN_MAX_DENSE_HIDDEN_LAYERS).
    // Layer count from the chain for BOTH dense and sparse nets (sparse layer 0
    // is the SPARSE input->h1, layers 1..N are the chain). Supports deep N>2.
    uint8_t num_layers;
    if (!nn->dense_chain) return IOResult::CORRUPT_DATA;
    num_layers = static_cast<uint8_t>(nn->dense_chain->num_hidden_layers + 1);
    const uint16_t netw_input_size = dense_input
        ? dense_in_size
        : static_cast<uint16_t>(nn->input_size);
    uint8_t hidden_act = nn->hidden_activation;
    uint8_t output_act = nn->output_activation_default ? nn->output_activation_default : NN_ACT_SIGMOID;
    // output_size frozen at the legacy width, the same as the single-network
    // writer: see the comment there for the two python validators that pin it.
    format::NetwChunk netw = {
        feat_cfg.encoding_style,
        num_layers,
        hidden_act,
        output_act,
        netw_input_size,
        format::LEGACY_OUTPUT_SIZE,
        calculate_param_count(nn),
        nn->output_mode,
        // reserved[0]=num_outputs, reserved[1]=expert_mode,
        // reserved[2]=output_linear_mask, this sub-network's own mask. The
        // FILE header takes the OR across members, which is stricter.
        {nn->num_outputs, nn->expert_mode, nn->output_linear_mask}
    };
    if (!write_chunk(f, format::CHUNK_NETW, format::CHUNK_FLAG_CRITICAL,
                    &netw, sizeof(netw), crc)) return IOResult::WRITE_ERROR;

    // FEAT chunk
    format::FeatChunk feat = feat_cfg.to_feat_chunk();
    if (!write_chunk(f, format::CHUNK_FEAT, format::CHUNK_FLAG_CRITICAL,
                    &feat, sizeof(feat), crc)) return IOResult::WRITE_ERROR;

    // LAYR chunk
    std::vector<uint8_t> layr_data;
    format::LayrChunkHeader layr_hdr = {num_layers, 0, 0};
    layr_data.insert(layr_data.end(),
                     reinterpret_cast<uint8_t*>(&layr_hdr),
                     reinterpret_cast<uint8_t*>(&layr_hdr) + sizeof(layr_hdr));

    if (dense_input) {
        // N+1 LAYR entries for an N-hidden dense network (see nn_save_ogxf_impl
        // for the canonical layout description).
        const DenseMlpChain* chain = nn->dense_chain;
        const int N = chain->num_hidden_layers;
        for (int li = 0; li <= N; li++) {
            const uint16_t in_dim = (li == 0)
                ? netw_input_size
                : static_cast<uint16_t>(chain->hidden_sizes[li - 1]);
            const uint16_t out_dim = (li == N)
                ? static_cast<uint16_t>(chain->output_size)
                : static_cast<uint16_t>(chain->hidden_sizes[li]);
            const uint8_t act = (li == N) ? output_act : static_cast<uint8_t>(0xFF);
            format::LayerDef ld = {
                in_dim,
                out_dim,
                static_cast<uint8_t>(format::LayerType::DENSE),
                act,
                0
            };
            layr_data.insert(layr_data.end(),
                             reinterpret_cast<uint8_t*>(&ld),
                             reinterpret_cast<uint8_t*>(&ld) + sizeof(ld));
        }
    } else {
        format::LayerDef layer0 = {
            netw_input_size,
            static_cast<uint16_t>(nn->hidden1_size),
            static_cast<uint8_t>(format::LayerType::SPARSE),
            0xFF, 0
        };
        layr_data.insert(layr_data.end(),
                         reinterpret_cast<uint8_t*>(&layer0),
                         reinterpret_cast<uint8_t*>(&layer0) + sizeof(layer0));

        // Chain layers 1..N from the chain (byte-identical to the former 1/2
        // DENSE entries for N∈{1,2}; supports deep N>2).
        const DenseMlpChain* chain = nn->dense_chain;
        const int Nl = chain->num_hidden_layers;
        for (int li = 1; li <= Nl; li++) {
            const uint16_t in_dim = static_cast<uint16_t>(chain->hidden_sizes[li - 1]);
            // From the chain, not the build constant: same reason as the single
            // network writer, and this is the sub-network half of it.
            const uint16_t out_dim = (li == Nl)
                ? static_cast<uint16_t>(chain->output_size)
                : static_cast<uint16_t>(chain->hidden_sizes[li]);
            const uint8_t act = (li == Nl)
                ? static_cast<uint8_t>(format::Activation::SIGMOID)
                : static_cast<uint8_t>(0xFF);
            format::LayerDef ld = {
                in_dim, out_dim,
                static_cast<uint8_t>(format::LayerType::DENSE),
                act, 0
            };
            layr_data.insert(layr_data.end(),
                             reinterpret_cast<uint8_t*>(&ld),
                             reinterpret_cast<uint8_t*>(&ld) + sizeof(ld));
        }
    }
    if (!write_chunk(f, format::CHUNK_LAYR, format::CHUNK_FLAG_CRITICAL,
                    layr_data.data(), layr_data.size(), crc)) return IOResult::WRITE_ERROR;

    // QUAN chunk (quantized sub-networks only), before WGHT. Each SUBN carries
    // its own, because scales are per-network and the members differ in width.
    if (quant && !write_quan_chunk(f, *quant, crc)) return IOResult::WRITE_ERROR;

    // EXPR chunk (if expert features). H1 nets have expert_hidden_size==0, so
    // the gate also accepts expert_mode==H1 (EXPR carries feature IDs for both).
    if (nn->expert_input_size > 0 &&
        (nn->expert_hidden_size > 0 || nn->expert_mode == EXPERT_MODE_H1)) {
        std::vector<uint8_t> expr_data;
        format::ExprChunkHeader expr_hdr = {
            static_cast<uint16_t>(nn->expert_input_size),
            static_cast<uint16_t>(nn->expert_hidden_size)
        };
        expr_data.insert(expr_data.end(),
                         reinterpret_cast<uint8_t*>(&expr_hdr),
                         reinterpret_cast<uint8_t*>(&expr_hdr) + sizeof(expr_hdr));

        for (int i = 0; i < nn->expert_input_size; i++) {
            uint16_t id = nn->expert_feature_ids[i];
            expr_data.insert(expr_data.end(),
                             reinterpret_cast<uint8_t*>(&id),
                             reinterpret_cast<uint8_t*>(&id) + sizeof(id));
        }
        if (!write_chunk(f, format::CHUNK_EXPR, 0, expr_data.data(), expr_data.size(), crc))
            return IOResult::WRITE_ERROR;
    }

    // ROUT chunk (if separate router features)
    if (nn->router_input_size > 0) {
        std::vector<uint8_t> rout_data;
        format::RoutChunkHeader rout_hdr = {
            static_cast<uint16_t>(nn->router_input_size),
            0
        };
        rout_data.insert(rout_data.end(),
                         reinterpret_cast<uint8_t*>(&rout_hdr),
                         reinterpret_cast<uint8_t*>(&rout_hdr) + sizeof(rout_hdr));
        for (int i = 0; i < nn->router_input_size; i++) {
            uint16_t id = nn->router_feature_ids[i];
            rout_data.insert(rout_data.end(),
                             reinterpret_cast<uint8_t*>(&id),
                             reinterpret_cast<uint8_t*>(&id) + sizeof(id));
        }
        if (!write_chunk(f, format::CHUNK_ROUT, 0, rout_data.data(), rout_data.size(), crc))
            return IOResult::WRITE_ERROR;
    }

    // DINP chunk (dense input weights, only for DENSE_FLOAT networks)
    if (dense_input) {
        if (!write_dinp_chunk(f, nn, crc))
            return IOResult::WRITE_ERROR;
    }

    // ACTL chunk (optional per-network activation LUT)
    if (!write_actl_chunk(f, nn, crc))
        return IOResult::WRITE_ERROR;

    // EXH1 chunk (expert -> hidden1 projection) for H1-mode subnets.
    if (nn->expert_mode == EXPERT_MODE_H1 && nn->expert_input_size > 0) {
        if (!write_exh1_chunk(f, nn, crc))
            return IOResult::WRITE_ERROR;
    }

    // WGHT chunk. Quantized: bytes at per-layer widths, length derived from
    // QUAN + LAYR; weight_count stays the scalar count either way.
    uint32_t weight_count = calculate_param_count(nn);
    if (quant) {
        format::WghtChunkHeader qhdr = {
            static_cast<uint32_t>(format::WeightFormat::INT8_QUANTIZED),
            weight_count,
            1.0f
        };
        format::ChunkHeader qchunk = {
            format::CHUNK_WGHT,
            static_cast<uint32_t>(sizeof(qhdr) + quant_payload.size()),
            format::CHUNK_FLAG_CRITICAL,
            0
        };
        if (!write_with_crc(f, &qchunk, sizeof(qchunk), crc)) return IOResult::WRITE_ERROR;
        if (!write_with_crc(f, &qhdr, sizeof(qhdr), crc)) return IOResult::WRITE_ERROR;
        if (!write_with_crc(f, quant_payload.data(), quant_payload.size(), crc)) return IOResult::WRITE_ERROR;
    } else {
    std::vector<float> weights;
    weights.reserve(weight_count);

    if (dense_input) {
        // Dense path (Task 2a): post-h1 weights from chain.
        const DenseMlpChain* chain = nn->dense_chain;
        if (!chain) return IOResult::CORRUPT_DATA;
        const int N = chain->num_hidden_layers;
        if (N <= 0 || static_cast<int>(chain->weights.size()) != N + 1 ||
            static_cast<int>(chain->biases.size()) != N + 1)
            return IOResult::CORRUPT_DATA;
        weights.insert(weights.end(), chain->biases[0].begin(), chain->biases[0].end());
        for (int i = 1; i <= N; i++) {
            weights.insert(weights.end(), chain->weights[i].begin(), chain->weights[i].end());
            weights.insert(weights.end(), chain->biases[i].begin(), chain->biases[i].end());
        }
    } else {
        // Sparse NNUE path: input layer in nn->weights / nn->biases,
        // post-h1 layers in nn->dense_chain (sparse_input=1 chain).
        for (int i = 0; i < nn->input_size; i++) {
            const nn_weight_t* row = nn_input_row(nn, i);
            for (int h = 0; h < nn->hidden1_size; h++)
                weights.push_back(row[h]);
        }
        for (int h = 0; h < nn->hidden1_size; h++)
            weights.push_back(nn->biases[h]);

        if (!nn->dense_chain) return IOResult::CORRUPT_DATA;
        const DenseMlpChain* chain = nn->dense_chain;
        const int N = chain->num_hidden_layers;  // authoritative depth (1, 2, or N>2)
        if (static_cast<int>(chain->weights.size()) != N + 1 ||
            static_cast<int>(chain->biases.size()) != N + 1)
            return IOResult::CORRUPT_DATA;

        // Per-layer order: weights[li] then biases[li], for li=1..N. Byte-identical
        // to the legacy layout for N∈{1,2} (weights[1],biases[1],weights[2],
        // biases[2]); generalises to deep N>2.
        for (int li = 1; li <= N; li++) {
            weights.insert(weights.end(), chain->weights[li].begin(), chain->weights[li].end());
            weights.insert(weights.end(), chain->biases[li].begin(), chain->biases[li].end());
        }
    }

    // Expert weights
    if (nn->expert_input_size > 0 && nn->expert_hidden_size > 0) {
        for (int ei = 0; ei < nn->expert_input_size; ei++)
            for (int eh = 0; eh < nn->expert_hidden_size; eh++)
                weights.push_back(nn->expert_weights[ei][eh]);
        for (int eh = 0; eh < nn->expert_hidden_size; eh++)
            weights.push_back(nn->expert_biases[eh]);
        if (nn->hidden2_size > 0)
            for (int h2 = 0; h2 < nn->hidden2_size; h2++)
                for (int eh = 0; eh < nn->expert_hidden_size; eh++)
                    weights.push_back(nn->hidden2_weights_expert[h2][eh]);
    }

    // Validate weights
    for (size_t i = 0; i < weights.size(); i++)
        if (!validate_weight(weights[i])) return IOResult::WEIGHT_VALIDATION_FAILED;

    format::WghtChunkHeader wght_hdr = {
        static_cast<uint32_t>(format::WeightFormat::FLOAT32),
        static_cast<uint32_t>(weights.size()),
        1.0f
    };
    size_t wght_data_size = sizeof(wght_hdr) + weights.size() * sizeof(float);
    format::ChunkHeader wght_chunk_hdr = {
        format::CHUNK_WGHT,
        static_cast<uint32_t>(wght_data_size),
        format::CHUNK_FLAG_CRITICAL,
        0
    };
    if (!write_with_crc(f, &wght_chunk_hdr, sizeof(wght_chunk_hdr), crc)) return IOResult::WRITE_ERROR;
    if (!write_with_crc(f, &wght_hdr, sizeof(wght_hdr), crc)) return IOResult::WRITE_ERROR;
    if (!write_with_crc(f, weights.data(), weights.size() * sizeof(float), crc)) return IOResult::WRITE_ERROR;
    }

    // MXOE chunk (if MoE with K>=2)
    if (nn->moe_num_experts >= 2) {
        // Validate MoE dimensions fit within array bounds
        if (nn->hidden1_size > NN_MAX_MOE_H1_SIZE || nn->hidden2_size > NN_MAX_MOE_H2_SIZE)
            return IOResult::CORRUPT_DATA;

        std::vector<uint8_t> mxoe_data;

        format::MxoeChunkHeader mxoe_hdr = {
            static_cast<uint8_t>(nn->moe_num_experts),
            static_cast<uint8_t>(nn->moe_top_k),
            static_cast<uint8_t>(nn->moe_inference_top_k),
            static_cast<uint8_t>(nn->moe_straight_through ? 1 : 0),
            static_cast<uint16_t>(nn->hidden1_size),
            static_cast<uint16_t>(nn->hidden2_size),
            static_cast<uint16_t>(nn->expert_hidden_size),
            static_cast<uint16_t>(nn->moe_gate_hidden_size),
            static_cast<uint16_t>(nn->expert_input_size),
            static_cast<uint16_t>(nn->moe_router_mode),
            nn->moe_gate_temperature,
            nn->moe_load_balance_lambda,
            nn->moe_auxiliary_lambda,
            nn->moe_selection_lambda
        };
        mxoe_data.insert(mxoe_data.end(),
                         reinterpret_cast<uint8_t*>(&mxoe_hdr),
                         reinterpret_cast<uint8_t*>(&mxoe_hdr) + sizeof(mxoe_hdr));

        auto append_weight = [&mxoe_data](float w) {
            mxoe_data.insert(mxoe_data.end(),
                             reinterpret_cast<uint8_t*>(&w),
                             reinterpret_cast<uint8_t*>(&w) + sizeof(w));
        };

        const int K = nn->moe_num_experts;
        const int h1_size = nn->hidden1_size;
        const int h2_size = nn->hidden2_size;
        const int expert_h = nn->expert_hidden_size;
        const int gate_features = nn->expert_input_size;
        const int gate_h = nn->moe_gate_hidden_size;

        if (gate_h == 0) {
            for (int k = 0; k < K; k++)
                for (int fi = 0; fi < gate_features; fi++)
                    append_weight(nn->moe_gate_weights[k][fi]);
            for (int k = 0; k < K; k++)
                append_weight(nn->moe_gate_biases[k]);
        } else {
            for (int gh = 0; gh < gate_h; gh++)
                for (int fi = 0; fi < gate_features; fi++)
                    append_weight(nn->moe_gate_h1_weights[gh][fi]);
            for (int gh = 0; gh < gate_h; gh++)
                append_weight(nn->moe_gate_h1_biases[gh]);
            for (int k = 0; k < K; k++)
                for (int gh = 0; gh < gate_h; gh++)
                    append_weight(nn->moe_gate_out_weights[k][gh]);
            for (int k = 0; k < K; k++)
                append_weight(nn->moe_gate_out_biases[k]);
        }

        for (int k = 0; k < K; k++) {
            for (int h2 = 0; h2 < h2_size; h2++)
                for (int h1 = 0; h1 < h1_size; h1++)
                    append_weight(nn->moe_h1_weights[k][h2][h1]);
            for (int h2 = 0; h2 < h2_size; h2++)
                append_weight(nn->moe_head_biases[k][h2]);
            for (int h2 = 0; h2 < h2_size; h2++)
                for (int eh = 0; eh < expert_h; eh++)
                    append_weight(nn->moe_expert_weights[k][h2][eh]);
            for (int o = 0; o < ogx::nn::PROB_OUTPUT_SIZE; o++)
                for (int h2 = 0; h2 < h2_size; h2++)
                    append_weight(nn->moe_output_weights[k][o][h2]);
            for (int o = 0; o < ogx::nn::PROB_OUTPUT_SIZE; o++)
                append_weight(nn->moe_output_biases[k][o]);
        }

        // Routing rules (if hardcoded)
        if (nn->moe_router_mode == 1 && nn->moe_num_rules > 0) {
            auto append_u8 = [&mxoe_data](uint8_t v) { mxoe_data.push_back(v); };
            auto append_u16 = [&mxoe_data](uint16_t v) {
                mxoe_data.insert(mxoe_data.end(),
                                 reinterpret_cast<uint8_t*>(&v),
                                 reinterpret_cast<uint8_t*>(&v) + sizeof(v));
            };
            auto append_f32 = [&mxoe_data](float v) {
                mxoe_data.insert(mxoe_data.end(),
                                 reinterpret_cast<uint8_t*>(&v),
                                 reinterpret_cast<uint8_t*>(&v) + sizeof(v));
            };
            append_u8(nn->moe_default_expert);
            append_u8(nn->moe_num_rules);
            append_u8(0); append_u8(0);
            for (int r = 0; r < nn->moe_num_rules; r++) {
                const MoeRoutingRule& rule = nn->moe_rules[r];
                append_u8(rule.expert);
                append_u8(rule.num_conditions);
                append_u8(0); append_u8(0);
                for (int c = 0; c < rule.num_conditions; c++) {
                    const MoeRoutingCondition& cond = rule.conditions[c];
                    append_u16(cond.feature_id);
                    append_u8(cond.op);
                    append_u8(0);
                    append_f32(cond.threshold);
                }
            }
        }

        if (!write_chunk(f, format::CHUNK_MXOE, format::CHUNK_FLAG_CRITICAL,
                        mxoe_data.data(), mxoe_data.size(), crc))
            return IOResult::WRITE_ERROR;
    }

    return IOResult::SUCCESS;
}

static IOResult nn_save_ensemble_ogxf_impl(const NNEnsemble* ensemble, const char* path,
                                           const ModelMetadata* metadata,
                                           const std::vector<QuantModel>* quant) {
    if (!ensemble || ensemble->num_networks == 0) return IOResult::CORRUPT_DATA;
    if (quant && static_cast<int>(quant->size()) != ensemble->num_networks)
        return IOResult::CORRUPT_DATA;

    FILE* f = fopen(path, "w+b");
    if (!f) return IOResult::WRITE_ERROR;

    uint32_t crc = 0xFFFFFFFF;

    // The file's min_reader is the strictest any sub-network needs: one subnet
    // carrying an aux block, one wider than the legacy output width, or one
    // carrying a per-slot linear mask, is enough for an older reader to get the
    // whole file wrong. All three axes take the max across members for the same
    // reason.
    uint8_t ens_aux_blocks = 0;
    uint8_t ens_num_outputs = 0;
    uint8_t ens_linear_mask = 0;
    for (int i = 0; i < ensemble->num_networks; i++) {
        if (ensemble->networks[i]) {
            ens_aux_blocks |= ensemble->networks[i]->feature_encoding.aux_blocks;
            ens_linear_mask |= ensemble->networks[i]->output_linear_mask;
            if (ensemble->networks[i]->num_outputs > ens_num_outputs)
                ens_num_outputs = ensemble->networks[i]->num_outputs;
        }
    }

    // File header with ensemble flag
    format::FileHeader header = {
        format::OGXF_MAGIC,
        format::VERSION_MAJOR,
        format::VERSION_MINOR,
        format::VERSION_MAJOR,
        format::min_reader_minor_for(ens_aux_blocks, ens_num_outputs,
                                     ens_linear_mask),
        0,  // file_size placeholder
        format::HEADER_FLAG_HAS_ENSEMBLE
    };
    if (fwrite(&header, sizeof(header), 1, f) != 1) { fclose(f); return IOResult::WRITE_ERROR; }

    // ENSR chunk - ensemble router
    std::vector<uint8_t> ensr_data;
    format::EnsrChunkHeader ensr_hdr = {
        static_cast<uint8_t>(ensemble->num_networks),
        ensemble->default_network,
        ensemble->num_rules,
        static_cast<uint8_t>(ensemble->router_input_size),
        {0, 0, 0, 0}
    };
    ensr_data.insert(ensr_data.end(),
                     reinterpret_cast<uint8_t*>(&ensr_hdr),
                     reinterpret_cast<uint8_t*>(&ensr_hdr) + sizeof(ensr_hdr));

    // Router feature IDs
    for (int i = 0; i < ensemble->router_input_size; i++) {
        uint16_t id = ensemble->router_feature_ids[i];
        ensr_data.insert(ensr_data.end(),
                         reinterpret_cast<uint8_t*>(&id),
                         reinterpret_cast<uint8_t*>(&id) + sizeof(id));
    }

    // Routing rules (same binary format as MXOE routing)
    for (int r = 0; r < ensemble->num_rules; r++) {
        const MoeRoutingRule& rule = ensemble->rules[r];
        ensr_data.push_back(rule.expert);
        ensr_data.push_back(rule.num_conditions);
        ensr_data.push_back(0); ensr_data.push_back(0);

        for (int c = 0; c < rule.num_conditions; c++) {
            const MoeRoutingCondition& cond = rule.conditions[c];
            uint16_t fid = cond.feature_id;
            ensr_data.insert(ensr_data.end(),
                             reinterpret_cast<uint8_t*>(&fid),
                             reinterpret_cast<uint8_t*>(&fid) + sizeof(fid));
            ensr_data.push_back(cond.op);
            ensr_data.push_back(0);
            float thresh = cond.threshold;
            ensr_data.insert(ensr_data.end(),
                             reinterpret_cast<uint8_t*>(&thresh),
                             reinterpret_cast<uint8_t*>(&thresh) + sizeof(thresh));
        }
    }

    if (!write_chunk(f, format::CHUNK_ENSR, format::CHUNK_FLAG_CRITICAL,
                    ensr_data.data(), ensr_data.size(), &crc)) {
        fclose(f); return IOResult::WRITE_ERROR;
    }

    // SUBN chunks - one per sub-network
    for (int n = 0; n < ensemble->num_networks; n++) {
        // Build SUBN content: header + name + embedded network chunks
        // We write the SUBN chunk header first, then the name, then the network chunks
        // The network chunks are written into a temporary buffer
        std::vector<uint8_t> subn_content;

        // SubnChunkHeader
        const char* name = ensemble->network_names[n];
        uint8_t name_len = static_cast<uint8_t>(strlen(name));
        format::SubnChunkHeader subn_hdr = {
            static_cast<uint8_t>(n),
            name_len,
            {0, 0, 0, 0, 0, 0}
        };
        subn_content.insert(subn_content.end(),
                            reinterpret_cast<uint8_t*>(&subn_hdr),
                            reinterpret_cast<uint8_t*>(&subn_hdr) + sizeof(subn_hdr));

        // Name
        subn_content.insert(subn_content.end(), name, name + name_len);

        // Write the SUBN chunk header to file (but we need to know the total size first)
        // So we'll write the network chunks to a temp file and measure size

        // Write a temporary file for network chunks to measure their size
        // Alternative: write to memory buffer. Let's use a simpler approach:
        // Write the SUBN outer chunk header with a placeholder, then the content,
        // then go back and fix the size.

        // Write placeholder SUBN chunk header
        long subn_start = ftell(f);
        format::ChunkHeader subn_chunk_hdr = {
            format::CHUNK_SUBN,
            0,  // placeholder length
            format::CHUNK_FLAG_CRITICAL,
            0
        };
        if (fwrite(&subn_chunk_hdr, sizeof(subn_chunk_hdr), 1, f) != 1) {
            fclose(f); return IOResult::WRITE_ERROR;
        }

        // Write SubnChunkHeader + name
        long subn_data_start = ftell(f);
        if (fwrite(subn_content.data(), 1, subn_content.size(), f) != subn_content.size()) {
            fclose(f); return IOResult::WRITE_ERROR;
        }

        // Write embedded network chunks (using a dummy CRC that we'll discard)
        uint32_t sub_crc = 0xFFFFFFFF;
        IOResult res = write_network_chunks(f, ensemble->networks[n], &sub_crc,
                                            quant ? &(*quant)[n] : nullptr);
        if (res != IOResult::SUCCESS) { fclose(f); return res; }

        // Calculate total SUBN data length and fix the header
        long subn_data_end = ftell(f);
        uint32_t subn_length = static_cast<uint32_t>(subn_data_end - subn_data_start);
        subn_chunk_hdr.length = subn_length;

        // Go back and fix the chunk header
        fseek(f, subn_start, SEEK_SET);
        if (fwrite(&subn_chunk_hdr, sizeof(subn_chunk_hdr), 1, f) != 1) {
            fclose(f); return IOResult::WRITE_ERROR;
        }
        fseek(f, subn_data_end, SEEK_SET);

        // Include entire SUBN chunk in CRC
        fseek(f, subn_start, SEEK_SET);
        std::vector<uint8_t> subn_bytes(sizeof(subn_chunk_hdr) + subn_length);
        if (fread(subn_bytes.data(), 1, subn_bytes.size(), f) != subn_bytes.size()) {
            fclose(f); return IOResult::WRITE_ERROR;
        }
        crc = crc32_update(crc, subn_bytes.data(), subn_bytes.size());
        fseek(f, subn_data_end, SEEK_SET);
    }

    // META chunk (if metadata provided)
    if (metadata && !metadata->empty()) {
        std::vector<uint8_t> meta_data;
        auto add_kv = [&meta_data](const std::string& key, const std::string& value) {
            if (value.empty()) return;
            uint16_t key_len = static_cast<uint16_t>(key.size());
            uint16_t val_len = static_cast<uint16_t>(value.size());
            meta_data.insert(meta_data.end(),
                             reinterpret_cast<uint8_t*>(&key_len),
                             reinterpret_cast<uint8_t*>(&key_len) + 2);
            meta_data.insert(meta_data.end(), key.begin(), key.end());
            meta_data.insert(meta_data.end(),
                             reinterpret_cast<uint8_t*>(&val_len),
                             reinterpret_cast<uint8_t*>(&val_len) + 2);
            meta_data.insert(meta_data.end(), value.begin(), value.end());
        };

        uint32_t num_entries = 0;
        if (!metadata->trainer_version.empty()) num_entries++;
        if (!metadata->training_games.empty()) num_entries++;
        if (!metadata->training_date.empty()) num_entries++;
        if (!metadata->config_file.empty()) num_entries++;
        if (!metadata->optimizer.empty()) num_entries++;
        if (!metadata->learning_rate.empty()) num_entries++;
        if (!metadata->base_model.empty()) num_entries++;
        if (!metadata->error_rate.empty()) num_entries++;
        if (!metadata->git_commit.empty()) num_entries++;
        num_entries += static_cast<uint32_t>(metadata->extra.size());

        meta_data.insert(meta_data.end(),
                         reinterpret_cast<uint8_t*>(&num_entries),
                         reinterpret_cast<uint8_t*>(&num_entries) + 4);

        add_kv("trainer_version", metadata->trainer_version);
        add_kv("training_games", metadata->training_games);
        add_kv("training_date", metadata->training_date);
        add_kv("config_file", metadata->config_file);
        add_kv("optimizer", metadata->optimizer);
        add_kv("learning_rate", metadata->learning_rate);
        add_kv("base_model", metadata->base_model);
        add_kv("error_rate", metadata->error_rate);
        add_kv("git_commit", metadata->git_commit);
        for (const auto& kv : metadata->extra) add_kv(kv.first, kv.second);

        if (!write_chunk(f, format::CHUNK_META, 0, meta_data.data(), meta_data.size(), &crc)) {
            fclose(f); return IOResult::WRITE_ERROR;
        }
    }

    // CSUM chunk
    long csum_chunk_pos = ftell(f);
    format::CsumChunkHeader csum_hdr = { static_cast<uint32_t>(format::ChecksumAlgo::CRC32) };
    uint8_t placeholder[4] = {0};
    format::ChunkHeader csum_chunk_hdr = {
        format::CHUNK_CSUM,
        static_cast<uint32_t>(sizeof(csum_hdr) + 4),
        format::CHUNK_FLAG_CRITICAL, 0
    };
    if (fwrite(&csum_chunk_hdr, sizeof(csum_chunk_hdr), 1, f) != 1) { fclose(f); return IOResult::WRITE_ERROR; }
    long csum_value_pos = ftell(f) + sizeof(csum_hdr);
    if (fwrite(&csum_hdr, sizeof(csum_hdr), 1, f) != 1) { fclose(f); return IOResult::WRITE_ERROR; }
    if (fwrite(placeholder, 1, 4, f) != 4) { fclose(f); return IOResult::WRITE_ERROR; }

    // END marker
    uint32_t file_size = static_cast<uint32_t>(ftell(f)) + sizeof(format::EndMarker);
    format::EndMarker end = { format::END_MAGIC, file_size };
    if (fwrite(&end, sizeof(end), 1, f) != 1) { fclose(f); return IOResult::WRITE_ERROR; }

    // Update file size in header
    fseek(f, offsetof(format::FileHeader, file_size), SEEK_SET);
    if (fwrite(&file_size, sizeof(file_size), 1, f) != 1) { fclose(f); return IOResult::WRITE_ERROR; }

    // Compute checksum over [0, csum_chunk_pos)
    fseek(f, 0, SEEK_SET);
    ChecksumContext ctx;
    checksum_init(&ctx, format::ChecksumAlgo::CRC32);
    std::vector<uint8_t> buffer(4096);
    long bytes_to_read = csum_chunk_pos;
    while (bytes_to_read > 0) {
        size_t chunk_size = std::min(static_cast<size_t>(bytes_to_read), buffer.size());
        size_t read_count = fread(buffer.data(), 1, chunk_size, f);
        if (read_count != chunk_size) { fclose(f); return IOResult::WRITE_ERROR; }
        checksum_update(&ctx, buffer.data(), read_count);
        bytes_to_read -= read_count;
    }
    uint8_t final_checksum[32];
    size_t final_checksum_len;
    checksum_final(&ctx, final_checksum, &final_checksum_len);

    fseek(f, csum_value_pos, SEEK_SET);
    if (fwrite(final_checksum, 1, final_checksum_len, f) != final_checksum_len) {
        fclose(f); return IOResult::WRITE_ERROR;
    }

    fclose(f);
    return IOResult::SUCCESS;
}

IOResult nn_save_ensemble_ogxf(const NNEnsemble* ensemble, const char* path,
                               const ModelMetadata* metadata) {
    return nn_save_ensemble_ogxf_impl(ensemble, path, metadata, nullptr);
}

IOResult nn_save_ensemble_ogxf_quantized(const NNEnsemble* ensemble, const char* path,
                                         const std::vector<QuantModel>& quant,
                                         const ModelMetadata* metadata) {
    return nn_save_ensemble_ogxf_impl(ensemble, path, metadata, &quant);
}

IOResult nn_load_ensemble_ogxf(NNEnsemble* ensemble, const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return IOResult::FILE_NOT_FOUND;

    long actual_size = get_file_size(f);
    if (actual_size < 0) { fclose(f); return IOResult::READ_ERROR; }
    if (static_cast<size_t>(actual_size) > format::MAX_FILE_SIZE) { fclose(f); return IOResult::FILE_TOO_LARGE; }

    // Read file header
    format::FileHeader header;
    if (fread(&header, sizeof(header), 1, f) != 1) { fclose(f); return IOResult::READ_ERROR; }
    if (header.magic != format::OGXF_MAGIC) { fclose(f); return IOResult::INVALID_MAGIC; }
    // Same version gate as the single-network loader: a file that declares a
    // newer reader is refused rather than parsed with fields this build would
    // mis-size (an aux block is exactly such a field).
    if (header.version_major > format::VERSION_MAJOR) { fclose(f); return IOResult::VERSION_MISMATCH; }
    if (header.min_reader_major > format::VERSION_MAJOR ||
        (header.min_reader_major == format::VERSION_MAJOR &&
         header.min_reader_minor > format::VERSION_MINOR)) {
        fclose(f);
        return IOResult::VERSION_MISMATCH;
    }
    if (!(header.flags & format::HEADER_FLAG_HAS_ENSEMBLE)) { fclose(f); return IOResult::UNSUPPORTED_FEATURE; }
    if (header.file_size != static_cast<uint32_t>(actual_size)) { fclose(f); return IOResult::SIZE_MISMATCH; }

    nn_ensemble_init(ensemble);

    // Track ENSR parsing and checksum (mirrors the single-network loader).
    bool has_ensr = false;
    bool has_csum = false;
    bool past_csum = false;
    long csum_chunk_pos = 0;
    format::ChecksumAlgo csum_algo = format::ChecksumAlgo::CRC32;
    uint8_t stored_checksum[32] = {0};
    size_t stored_checksum_len = 0;

    // Parse chunks
    size_t chunk_count = 0;
    while (true) {
        if (chunk_count >= format::MAX_CHUNKS) { fclose(f); nn_ensemble_free(ensemble); return IOResult::INVALID_CHUNK; }

        long current_pos = ftell(f);
        if (current_pos + 8 == actual_size) {
            format::EndMarker end;
            if (fread(&end, sizeof(end), 1, f) != 1) { fclose(f); nn_ensemble_free(ensemble); return IOResult::READ_ERROR; }
            if (end.magic != format::END_MAGIC) { fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA; }
            if (end.file_size != header.file_size) { fclose(f); nn_ensemble_free(ensemble); return IOResult::SIZE_MISMATCH; }
            break;
        }

        format::ChunkHeader chunk_hdr;
        if (fread(&chunk_hdr, sizeof(chunk_hdr), 1, f) != 1) { fclose(f); nn_ensemble_free(ensemble); return IOResult::READ_ERROR; }
        if (chunk_hdr.length > format::MAX_CHUNK_SIZE) { fclose(f); nn_ensemble_free(ensemble); return IOResult::INVALID_CHUNK; }
        if (static_cast<long>(ftell(f)) + static_cast<long>(chunk_hdr.length) > actual_size) {
            fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA;
        }
        // CSUM must be the last chunk: nothing after it is covered by the
        // checksum, so a post-CSUM chunk would bypass integrity (OGXF B3).
        if (past_csum) { fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA; }

        if (chunk_hdr.type == format::CHUNK_CSUM) {
            // Verify (no longer deferred). Record the chunk-header offset; the
            // checksum covers [0, csum_chunk_pos) exactly as the writer computes it.
            csum_chunk_pos = current_pos;
            has_csum = true;
            past_csum = true;
            if (chunk_hdr.length < sizeof(format::CsumChunkHeader)) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA;
            }
            format::CsumChunkHeader csum_hdr;
            if (fread(&csum_hdr, sizeof(csum_hdr), 1, f) != 1) { fclose(f); nn_ensemble_free(ensemble); return IOResult::READ_ERROR; }
            csum_algo = static_cast<format::ChecksumAlgo>(csum_hdr.algorithm);
            stored_checksum_len = format::checksum_size(csum_algo);
            // Reject unknown algorithm rather than silently skipping verification (OGXF R1).
            if (stored_checksum_len == 0 || stored_checksum_len > 32 ||
                chunk_hdr.length != sizeof(csum_hdr) + stored_checksum_len) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA;
            }
            if (fread(stored_checksum, 1, stored_checksum_len, f) != stored_checksum_len) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::READ_ERROR;
            }
        } else if (chunk_hdr.type == format::CHUNK_ENSR) {
            // Parse ensemble router
            std::vector<uint8_t> data(chunk_hdr.length);
            if (fread(data.data(), 1, chunk_hdr.length, f) != chunk_hdr.length) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::READ_ERROR;
            }

            if (chunk_hdr.length < sizeof(format::EnsrChunkHeader)) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA;
            }

            format::EnsrChunkHeader ensr_hdr;
            memcpy(&ensr_hdr, data.data(), sizeof(ensr_hdr));

            ensemble->default_network = ensr_hdr.default_network;
            // Clamp file-supplied counts to the fixed arrays they drive:
            // num_rules bounds the rules[NN_MAX_ENSEMBLE_ROUTING_RULES] loop in
            // nn_ensemble_route; router_input_size sizes the eval-time
            // router_values[NN_MAX_EXPERT_FEATURES] stack array (nn_ensemble.hpp).
            ensemble->num_rules =
                (ensr_hdr.num_rules < NN_MAX_ENSEMBLE_ROUTING_RULES)
                    ? ensr_hdr.num_rules : NN_MAX_ENSEMBLE_ROUTING_RULES;
            ensemble->router_input_size =
                (ensr_hdr.num_router_features < NN_MAX_EXPERT_FEATURES)
                    ? ensr_hdr.num_router_features : NN_MAX_EXPERT_FEATURES;

            size_t offset = sizeof(ensr_hdr);

            // Router feature IDs
            for (int i = 0; i < ensr_hdr.num_router_features && i < NN_MAX_EXPERT_FEATURES; i++) {
                if (offset + 2 > data.size()) break;
                uint16_t id;
                memcpy(&id, data.data() + offset, 2);
                ensemble->router_feature_ids[i] = id;
                offset += 2;
            }

            // Routing rules (same binary format as MXOE routing)
            for (int r = 0; r < ensr_hdr.num_rules && r < NN_MAX_ENSEMBLE_ROUTING_RULES; r++) {
                if (offset + 4 > data.size()) break;
                ensemble->rules[r].expert = data[offset];
                // Clamp the stored count: nn_evaluate_routing_rule loops
                // c < num_conditions over conditions[NN_MAX_MOE_RULE_CONDITIONS],
                // so a raw value > MAX is an eval-time OOB read (OGXF R5).
                int nc = data[offset + 1];
                if (nc > NN_MAX_MOE_RULE_CONDITIONS) nc = NN_MAX_MOE_RULE_CONDITIONS;
                ensemble->rules[r].num_conditions = (uint8_t)nc;
                offset += 4;
                for (int c = 0; c < nc; c++) {
                    if (offset + 8 > data.size()) break;
                    uint16_t fid;
                    memcpy(&fid, data.data() + offset, 2);
                    ensemble->rules[r].conditions[c].feature_id = fid;
                    ensemble->rules[r].conditions[c].op = data[offset + 2];
                    float thresh;
                    memcpy(&thresh, data.data() + offset + 4, 4);
                    ensemble->rules[r].conditions[c].threshold = thresh;
                    offset += 8;

                    // Resolve feature_id to feature_index
                    ensemble->rules[r].conditions[c].feature_index = 0;
                    for (int fi = 0; fi < ensemble->router_input_size; fi++) {
                        if (ensemble->router_feature_ids[fi] == fid) {
                            ensemble->rules[r].conditions[c].feature_index = (uint8_t)fi;
                            break;
                        }
                    }
                }
            }
            has_ensr = true;

        } else if (chunk_hdr.type == format::CHUNK_SUBN) {
            // Parse sub-network
            long subn_data_start = ftell(f);
            long subn_data_end = subn_data_start + chunk_hdr.length;

            // Read SubnChunkHeader
            if (chunk_hdr.length < sizeof(format::SubnChunkHeader)) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA;
            }
            format::SubnChunkHeader subn_hdr;
            if (fread(&subn_hdr, sizeof(subn_hdr), 1, f) != 1) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::READ_ERROR;
            }

            // Read name
            char name[32] = {0};
            int name_len = std::min((int)subn_hdr.name_length, 31);
            if (name_len > 0) {
                if (fread(name, 1, name_len, f) != (size_t)name_len) {
                    fclose(f); nn_ensemble_free(ensemble); return IOResult::READ_ERROR;
                }
                // Skip any extra name bytes beyond what we read
                if (subn_hdr.name_length > 31) {
                    fseek(f, subn_hdr.name_length - 31, SEEK_CUR);
                }
            }

            // Allocate network
            NNEvalNetwork* nn = nn_ensemble_add_network(ensemble, name);
            if (!nn) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA;
            }
            memset(nn, 0, sizeof(NNEvalNetwork));

            // Parse embedded sub-chunks using shared helpers
            NetworkChunkData ncd;

            while (ftell(f) < subn_data_end) {
                format::ChunkHeader sub_chunk_hdr;
                if (fread(&sub_chunk_hdr, sizeof(sub_chunk_hdr), 1, f) != 1) break;
                if (ftell(f) + sub_chunk_hdr.length > subn_data_end) break;

                std::vector<uint8_t> sub_data(sub_chunk_hdr.length);
                if (sub_chunk_hdr.length > 0) {
                    if (fread(sub_data.data(), 1, sub_chunk_hdr.length, f) != sub_chunk_hdr.length) break;
                }

                if (sub_chunk_hdr.type == format::CHUNK_WGHT) {
                    // do_validate=true: enforce weight_format, the exact
                    // length == sizeof(hdr) + weight_count*4 invariant, and
                    // per-weight finiteness — closing the SUBN heap over-read
                    // (OGXF C5). The single-network loader has always validated.
                    IOResult wres = parse_wght_chunk(sub_data.data(), sub_chunk_hdr.length, &ncd, nn, true);
                    if (wres != IOResult::SUCCESS) {
                        fclose(f); nn_ensemble_free(ensemble); return wres;
                    }
                    ncd.has_wght = true;
                } else {
                    IOResult pres = parse_network_chunk(sub_chunk_hdr.type, sub_data.data(),
                                                        sub_chunk_hdr.length, &ncd);
                    // A structurally corrupt sub-chunk (e.g. oversized EXPR/MXOE
                    // dims) must fail the load, not be silently ignored.
                    if (pres != IOResult::SUCCESS && pres != IOResult::INVALID_CHUNK) {
                        fclose(f); nn_ensemble_free(ensemble); return pres;
                    }
                    // An UNRECOGNIZED sub-chunk (INVALID_CHUNK) that is marked
                    // CRITICAL cannot be safely skipped — the sub-network would
                    // be parsed without a feature the writer deemed mandatory
                    // (OGXF R2). Unknown ancillary sub-chunks remain skippable.
                    if (pres == IOResult::INVALID_CHUNK &&
                        (sub_chunk_hdr.flags & format::CHUNK_FLAG_CRITICAL)) {
                        fclose(f); nn_ensemble_free(ensemble); return IOResult::UNSUPPORTED_FEATURE;
                    }
                }
                // Unknown ancillary chunks inside SUBN are silently skipped
            }

            // Verify required sub-chunks
            if (!format::aux_blocks_known(ncd.feat.aux_blocks)) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::UNSUPPORTED_FEATURE;
            }
            if (!ncd.has_netw || !ncd.has_feat || !ncd.has_layr || !ncd.has_wght) {
                fclose(f); nn_ensemble_free(ensemble); return IOResult::MISSING_CHUNK;
            }

            // Apply all parsed chunk data to sub-network
            apply_network_chunks(&ncd, nn);

            // Ensure file pointer is at end of SUBN chunk
            fseek(f, subn_data_end, SEEK_SET);

        } else if (chunk_hdr.type == format::CHUNK_META) {
            // Skip metadata for now (could parse if needed)
            fseek(f, chunk_hdr.length, SEEK_CUR);
        } else if (chunk_hdr.flags & format::CHUNK_FLAG_CRITICAL) {
            // Unknown critical chunk
            fclose(f); nn_ensemble_free(ensemble); return IOResult::UNSUPPORTED_FEATURE;
        } else {
            // Unknown ancillary, skip
            fseek(f, chunk_hdr.length, SEEK_CUR);
        }

        chunk_count++;
    }

    if (!has_ensr) {
        fclose(f); nn_ensemble_free(ensemble); return IOResult::MISSING_CHUNK;
    }
    if (!has_csum) {
        fclose(f); nn_ensemble_free(ensemble); return IOResult::MISSING_CHUNK;
    }

    // Validate router targets against the actual loaded sub-network count (OGXF
    // B2). ENSR is parsed before the SUBN chunks, so num_networks is only known
    // here. An out-of-range default_network is an OOB read in nn_ensemble_eval
    // (the net_idx>=num_networks fallback lands on default_network itself); an
    // out-of-range rule target routes to a non-existent network. The JSON build
    // path already validates these; the binary path did not.
    if (ensemble->num_networks <= 0 ||
        ensemble->default_network >= ensemble->num_networks) {
        fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA;
    }
    for (int r = 0; r < ensemble->num_rules; r++) {
        if (ensemble->rules[r].expert >= ensemble->num_networks) {
            fclose(f); nn_ensemble_free(ensemble); return IOResult::CORRUPT_DATA;
        }
    }

    // Verify the checksum over [0, csum_chunk_pos) — re-read the covered prefix
    // independently of the chunk parse so it works for both CRC32 and SHA-256
    // (OGXF B1). Matches the byte range the writer hashes.
    {
        if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); nn_ensemble_free(ensemble); return IOResult::READ_ERROR; }
        ChecksumContext ctx;
        checksum_init(&ctx, csum_algo);
        std::vector<uint8_t> buffer(4096);
        long remaining = csum_chunk_pos;
        while (remaining > 0) {
            size_t want = std::min(static_cast<size_t>(remaining), buffer.size());
            size_t got = fread(buffer.data(), 1, want, f);
            if (got != want) { fclose(f); nn_ensemble_free(ensemble); return IOResult::READ_ERROR; }
            checksum_update(&ctx, buffer.data(), got);
            remaining -= static_cast<long>(got);
        }
        uint8_t computed[32];
        size_t computed_len = 0;
        checksum_final(&ctx, computed, &computed_len);
        if (computed_len != stored_checksum_len ||
            memcmp(computed, stored_checksum, stored_checksum_len) != 0) {
            fclose(f); nn_ensemble_free(ensemble); return IOResult::CHECKSUM_MISMATCH;
        }
    }

    // Every routing and expert feature the file names must resolve in this
    // build's expert registry, and every dense sub-network must have an
    // extractor linked in. An unresolved id silently computes 0.0 and an
    // unimplemented layout silently feeds a zero vector, so either one produces
    // an evaluation that looks fine and is wrong. Refuse the model instead.
    // Checked AFTER the checksum, so a damaged file is reported as damaged
    // rather than as naming features this build happens not to implement.
    {
        IOResult vres = validate_ensemble_features(ensemble);
        if (vres != IOResult::SUCCESS) {
            fclose(f); nn_ensemble_free(ensemble); return vres;
        }
    }

    // Per member, for the same reason as the single-network loader above.
    for (int i = 0; i < ensemble->num_networks; i++) {
        nn_build_sparse_layout(ensemble->networks[i]);
    }

    fclose(f);
    return IOResult::SUCCESS;
}

IOResult nn_load_auto_ensemble(NNEnsemble* ensemble, const char* path) {
    if (nn_file_is_ensemble(path)) {
        return nn_load_ensemble_ogxf(ensemble, path);
    }

    // Single network - load and wrap
    NNEvalNetwork* nn = (NNEvalNetwork*)calloc(1, sizeof(NNEvalNetwork));
    if (!nn) return IOResult::READ_ERROR;

    IOResult res = nn_load_auto(nn, path);
    if (res != IOResult::SUCCESS) {
        free(nn);
        return res;
    }

    nn_ensemble_init(ensemble);
    nn_ensemble_wrap_single(ensemble, nn, "default");
    return IOResult::SUCCESS;
}

}  // namespace nn
}  // namespace ogx
