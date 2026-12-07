#pragma once

// The quantization descriptor, and the bytes it describes.
//
// Stage 2 of docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md. A quantized .ogxf carries its
// weights in WGHT at a per-layer storage width, and a QUAN chunk that says what
// that width is and what scale it was chosen at. This header is the one place
// the two agree: the writer (nn_io.cpp) and the reader below both go through
// `quan_chunk_serialize` / `quan_chunk_parse` and `quant_weights_serialize` /
// `quant_weights_parse`, so a field added here reaches both sides or neither.
//
// The numeric contract is section 3 of the plan. Two independent choices per
// layer, storage width and arithmetic mode, spelled as one `QuantTier`:
//
//   i16f  int16 storage, float arithmetic. Error is weight rounding only.
//   f16   fp16 storage, float arithmetic. No scale and no clip.
//   i8f   int8 storage, float arithmetic.
//   i8i   int8 storage, int8 activations at a calibrated ceiling, int32
//         accumulation, dequantize-activate in float.
//
// Layer 0, the sparse input layer, is always i16f with an int32 bias: feature
// counts are always 1, so its int32 accumulator is EXACT and the only error is
// the weight rounding. The output layer is float on every tier and carries no
// entry at all (section 3.4).
//
// A quantized model is an inference-only artifact (section 6.3). This file
// describes and transports it; it does not train, widen or edit one.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ogx {
namespace nn {

// Storage width and arithmetic mode as one value. Persisted in QUAN as
// QuanLayerEntry::tier, so these numbers are a binary contract.
enum class QuantTier : uint8_t {
    FLOAT = 0,  // not quantized (the output layer, and any layer left alone)
    I16F  = 1,
    I8F   = 2,
    I8I   = 3,
    F16   = 4
};

const char* quant_tier_name(QuantTier t);

// The tier a spelling names, or FLOAT when it names none.
QuantTier quant_tier_from_name(const char* s);

// Bytes one stored weight costs at this tier.
size_t quant_tier_width(QuantTier t);

// True when this tier quantizes its input activations too (mode I), which is
// the only case with an activation ceiling and an int32 bias in a hidden layer.
inline bool quant_tier_is_integer_mode(QuantTier t) { return t == QuantTier::I8I; }

// One layer's tier, scales and stored weights. Exactly one of w16 / w8 / wh is
// populated, and exactly one of qbias / fbias.
struct QuantLayer {
    QuantTier tier = QuantTier::FLOAT;
    int32_t in = 0;                 // layer 0: input_size; hidden: previous width
    int32_t out = 0;
    float weight_scale = 1.0f;      // q = round(w * weight_scale)
    float act_ceiling = 0.0f;       // A_max, mode I only
    float clip_percentile = 100.0f;
    float clip_abs = 0.0f;          // Wmax after clipping
    uint32_t saturated = 0;         // weights clamped at +-QMAX

    // Layer 0 is stored input-major ([in][out], the packed layout the sparse
    // accumulator indexes by feature id); a hidden layer is stored [out][in],
    // exactly as the float chain holds it. Both orders are the float file's,
    // so a tier change never reorders anything.
    std::vector<int16_t>  w16;
    std::vector<int8_t>   w8;
    std::vector<uint16_t> wh;       // fp16 bit patterns
    std::vector<int32_t>  qbias;    // layer 0 and mode I
    std::vector<float>    fbias;    // mode F
};

// One network's quantization. `layers` holds one entry per HIDDEN layer, in
// order, entry 0 being the sparse input layer; the output layer is float and
// stays in the float tail of WGHT.
struct QuantModel {
    uint16_t version = 1;
    std::string corpus;             // calibration corpus, for provenance
    std::string excluded;           // the excluded set it was kept disjoint from
    uint32_t positions = 0;         // calibration positions
    uint32_t date = 0;              // YYYYMMDD, 0 = unknown
    std::vector<QuantLayer> layers;
};

// True when every layer is FLOAT, i.e. there is nothing to write a QUAN for.
bool quant_model_is_empty(const QuantModel& q);

// --- QUAN chunk body ---------------------------------------------------------

std::vector<uint8_t> quan_chunk_serialize(const QuantModel& q);

// Fills version, provenance, and every layer's tier and scales. Layer widths
// are NOT in the chunk (they are in LAYR), so `in` and `out` are left at zero
// for the caller to fill before parsing the weight payload.
bool quan_chunk_parse(const uint8_t* data, size_t length, QuantModel* out);

// --- The quantized prefix of the WGHT payload --------------------------------

// Bytes the layers below occupy, weights and biases together.
size_t quant_weights_bytes(const QuantModel& q);

// Append, per layer in order, the stored weights then the bias vector. This is
// the float writer's own order with the widths substituted, so the quantized
// and float files differ in element width and in nothing else.
void quant_weights_serialize(const QuantModel& q, std::vector<uint8_t>* out);

// The inverse. Every layer's `tier`, `in` and `out` must already be set (from
// QUAN and LAYR); the vectors are sized and filled here. `*consumed` receives
// the bytes read, so the caller can continue with the float tail.
bool quant_weights_parse(const uint8_t* data, size_t length, QuantModel* q, size_t* consumed);

// --- Reading a quantized file ------------------------------------------------

// Every QuantModel in an OGXF: one per SUBN for an ensemble, one for a single
// network, in file order, with `names` receiving the SUBN names (empty for a
// single network). Descriptor and payload only - this does NOT build an
// NNEvalNetwork, which is what the stage-3 load path adds. It exists so the
// writer has an inverse to be gated against.
//
// Returns false for a file that is not OGXF, carries no QUAN, or whose WGHT
// disagrees with its QUAN about how many bytes there should be.
bool nn_quant_read_ogxf(const char* path, std::vector<QuantModel>* out,
                        std::vector<std::string>* names);

// What went wrong in the last nn_quant_read_ogxf that returned false.
const char* nn_quant_last_error();

// --- The inference-only rule -------------------------------------------------

// The refusal a tool that needs FLOAT weights owes a user who hands it a
// quantized model, and the one place its wording lives. A quantized model is an
// inference-only artifact (plan section 6.3): training it, widening it,
// deepening it or extracting a sub-net from it are all errors, and the fix is
// always the same one, so the message says it once. Call it beside
// nn_is_quantized():
//
//   if (nn_is_quantized(nn)) { fprintf(stderr, "%s: %s\n", path, nn_quant_inference_only_message()); return 1; }
//
// Without the guard the tool reads nn->input_weights, which a quantized network
// does not have, and dies with a null dereference instead of a sentence.
const char* nn_quant_inference_only_message();

}  // namespace nn
}  // namespace ogx
