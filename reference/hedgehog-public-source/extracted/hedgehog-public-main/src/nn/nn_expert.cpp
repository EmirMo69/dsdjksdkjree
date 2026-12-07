#include "nn_expert.hpp"
#include "nn_expert_registry.hpp"
#include <cstdlib>
#include <cstring>

// Cached result of environment variable check
static int expert_features_enabled_cached = -1;

extern "C" int nn_expert_features_enabled(void) {
    if (expert_features_enabled_cached < 0) {
        const char* env = std::getenv("OG_EXPERT_FEATURES");
        expert_features_enabled_cached = (env != nullptr && std::strcmp(env, "1") == 0) ? 1 : 0;
    }
    return expert_features_enabled_cached;
}

// Note: compute_pip_count and compute_blot_count are now implemented in nn_expert_registry.cpp
// They are still declared in nn_expert.hpp for backward compatibility

extern "C" void nn_compute_expert_features(BoardState state, uint8_t perspective,
                                            ExpertFeatures* out) {
    // Compute the default set of expert features (Phase 1: pip count + blot count)
    // This function is kept for backward compatibility with existing code.
    // New code should use nn_compute_selected_expert_features with explicit feature IDs.

    uint16_t default_ids[NN_MAX_EXPERT_FEATURES];
    int num_features = nn_get_default_expert_feature_ids(default_ids);

    out->num_features = num_features;

    // Compute selected features using the registry
    nn_compute_selected_expert_features(default_ids, num_features, state, perspective, out->values);

    // Zero out unused features
    for (int i = num_features; i < NN_MAX_EXPERT_FEATURES; i++) {
        out->values[i] = 0.0f;
    }
}
