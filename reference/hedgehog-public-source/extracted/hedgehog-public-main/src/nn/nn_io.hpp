#pragma once

#include "nn_eval.hpp"
#include "nn_ensemble.hpp"
#include "nn_quant.hpp"
#include "nn_format.hpp"
#include <vector>
#include <string>
#include <cstdio>

namespace ogx {
namespace nn {

// Result codes for I/O operations
enum class IOResult {
    SUCCESS = 0,
    FILE_NOT_FOUND = -1,
    READ_ERROR = -2,
    INVALID_MAGIC = -3,
    VERSION_MISMATCH = -4,
    ENCODING_MISMATCH = -5,
    CHECKSUM_MISMATCH = -6,
    CORRUPT_DATA = -7,
    UNSUPPORTED_FEATURE = -8,
    WRITE_ERROR = -9,
    FILE_TOO_LARGE = -10,
    INVALID_CHUNK = -11,
    MISSING_CHUNK = -12,
    WEIGHT_VALIDATION_FAILED = -13,
    SIZE_MISMATCH = -14,
    // The file is well-formed, but names a feature this binary cannot compute:
    // an expert/router feature id absent from the expert registry, or a dense
    // input layout with no extractor linked in. Loading anyway would evaluate
    // the model on zeros for that input and quietly return wrong equities, so
    // the load is refused instead. nn_io_last_error_detail() names the culprit.
    UNSUPPORTED_MODEL_FEATURE = -15
};

// Model metadata (from META chunk)
struct ModelMetadata {
    std::string trainer_version;
    std::string training_games;
    std::string training_date;
    std::string config_file;
    std::string optimizer;
    std::string learning_rate;
    std::string base_model;
    std::string error_rate;
    std::string git_commit;
    // Additional key-value pairs
    std::vector<std::pair<std::string, std::string>> extra;

    // Check if metadata is empty
    bool empty() const {
        return trainer_version.empty() && training_games.empty() &&
               training_date.empty() && config_file.empty() &&
               optimizer.empty() && learning_rate.empty() &&
               base_model.empty() && error_rate.empty() &&
               git_commit.empty() && extra.empty();
    }
};

// Feature encoding configuration (runtime version)
struct FeatureConfig {
    uint8_t encoding_style;         // 0=N-hot, 1=1-hot
    uint8_t pip_levels;             // Checker levels per point (1-15)
    uint8_t bar_levels;             // Checker levels for bar (1-15)
    uint8_t borne_off_levels;       // Levels for borne-off (1-16)
    bool pip_zero_explicit;         // Level-0 feature for empty points
    bool bar_zero_explicit;         // Level-0 feature for empty bar
    uint8_t borne_off_zero_explicit; // Level-0 feature for 0 borne-off (tri-state: 0/1/2, see nn_features.hpp)
    uint8_t aux_blocks;             // Aux feature block bitmask (format::AUX_BLOCK_*)

    // Calculate total feature count. Third of the three counters that must move
    // together; see format::calc_feature_count().
    uint16_t feature_count() const {
        uint16_t pip = 24 * 2 * (pip_levels + (pip_zero_explicit ? 1 : 0));
        uint16_t bar = 2 * (bar_levels + (bar_zero_explicit ? 1 : 0));
        uint16_t boff = 2 * (borne_off_levels + (borne_off_zero_explicit ? 1 : 0));
        return pip + bar + boff + format::aux_block_feature_count(aux_blocks);
    }

    // Default 1-hot configuration (432 features)
    static FeatureConfig default_1hot() {
        return {1, 8, 8, 15, false, false, true, 0};
    }

    // Default N-hot configuration (432 features)
    // N-hot requires explicit level-0 for borne-off (gammon detection)
    static FeatureConfig default_nhot() {
        return {0, 8, 8, 15, false, false, true, 0};
    }

    // Convert to FeatChunk for file writing
    format::FeatChunk to_feat_chunk() const {
        return {
            encoding_style,
            pip_levels,
            bar_levels,
            borne_off_levels,
            static_cast<uint8_t>(pip_zero_explicit ? 1 : 0),
            static_cast<uint8_t>(bar_zero_explicit ? 1 : 0),
            borne_off_zero_explicit,  // tri-state (0/1/2) preserved verbatim
            aux_blocks
        };
    }

    // Create from FeatChunk
    static FeatureConfig from_feat_chunk(const format::FeatChunk& fc) {
        return {
            fc.encoding_style,
            fc.pip_levels,
            fc.bar_levels,
            fc.borne_off_levels,
            fc.pip_zero_explicit != 0,
            fc.bar_zero_explicit != 0,
            fc.borne_off_zero_explicit,  // tri-state (0/1/2) preserved verbatim
            fc.aux_blocks
        };
    }
};

// Extended network info (populated on load)
struct NetworkInfo {
    FeatureConfig features;         // Feature encoding configuration
    uint8_t num_layers;
    format::Activation hidden_activation;
    format::Activation output_activation;
    std::vector<format::LayerDef> layers;
    std::vector<uint16_t> expert_feature_ids;
    std::vector<uint16_t> router_feature_ids;  // MoE gate routing features (if different from expert)
    ModelMetadata metadata;
    bool has_checksum;
    bool checksum_valid;
    format::ChecksumAlgo checksum_algo;  // Algorithm used for checksum
    bool is_legacy_format;          // True if loaded from .bin format
};

// Save options for OGXF format
struct SaveOptions {
    format::ChecksumAlgo checksum_algo = format::ChecksumAlgo::CRC32;
    // Future: signature key, compression, etc.
};

// Save network in OGXF format (default: CRC32 checksum)
IOResult nn_save_ogxf(const NNEvalNetwork* nn,
                      const char* filename,
                      const ModelMetadata* metadata = nullptr);

// Save network in OGXF format with options (e.g., SHA-256 checksum)
IOResult nn_save_ogxf(const NNEvalNetwork* nn,
                      const char* filename,
                      const ModelMetadata* metadata,
                      const SaveOptions& options);

// Load network. OGXF is the only supported model format; the legacy .bin
// raw-struct-dump loader/saver/converter is retired (see nn_load_auto).
IOResult nn_load_auto(NNEvalNetwork* nn,
                      const char* filename,
                      NetworkInfo* info = nullptr);

// Load OGXF format specifically
IOResult nn_load_ogxf(NNEvalNetwork* nn,
                      const char* filename,
                      NetworkInfo* info = nullptr);

// Get human-readable error message
const char* nn_io_error_string(IOResult result);

// Detail for the most recent load failure in this thread, or "" if there is
// none. Set by UNSUPPORTED_MODEL_FEATURE, which is otherwise indistinguishable
// between "expert feature 0x002A" and "dense layout 6" — the two things a
// caller needs to know to pick a different model or a fuller build.
const char* nn_io_last_error_detail();

// Get feature config for current compile-time encoding
FeatureConfig nn_get_current_feature_config();

// ============================================================================
// Ensemble I/O
// ============================================================================

// Save ensemble in OGXF format with ENSR + SUBN chunks
IOResult nn_save_ensemble_ogxf(const NNEnsemble* ensemble, const char* path,
                                const ModelMetadata* metadata = nullptr);

// Load ensemble from OGXF file (requires ENSR chunk)
IOResult nn_load_ensemble_ogxf(NNEnsemble* ensemble, const char* path);

// Auto-detect: if file has ENSR chunk, load as ensemble;
// otherwise load single network and wrap into 1-network ensemble
IOResult nn_load_auto_ensemble(NNEnsemble* ensemble, const char* path);

// Check if an OGXF file contains an ensemble (has ENSR chunk)
bool nn_file_is_ensemble(const char* path);

// ============================================================================
// Quantized I/O (docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md stage 2)
// ============================================================================

// Save the network's ARCHITECTURE with quantized weights in place of its float
// ones: WGHT carries the bytes at each layer's storage width and a QUAN chunk
// says which width and at what scale. `quant` describes the hidden layers in
// order, entry 0 being the sparse input layer; the output layer stays float.
//
// The float model remains the master. A quantized file is an inference-only
// artifact: every reader predating this rejects it loudly (weight_format is not
// FLOAT32), which is the correct outcome for bytes it would misread as floats.
IOResult nn_save_ogxf_quantized(const NNEvalNetwork* nn, const char* filename,
                                const QuantModel& quant,
                                const ModelMetadata* metadata = nullptr);

// The ensemble form. One QuantModel per sub-network, in route-index order,
// since scales are per-network and members differ in width by 4x.
IOResult nn_save_ensemble_ogxf_quantized(const NNEnsemble* ensemble, const char* path,
                                         const std::vector<QuantModel>& quant,
                                         const ModelMetadata* metadata = nullptr);

}  // namespace nn
}  // namespace ogx
