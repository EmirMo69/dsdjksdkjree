#ifndef NN_EXPERT_HPP
#define NN_EXPERT_HPP

#include "../backgammon.hpp"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Maximum number of expert features (for array allocation)
// Must match nn_eval.hpp / nn_expert_registry.hpp / nn_config.hpp (see
// nn_eval.hpp for the legacy-.bin caveat).
#define NN_MAX_EXPERT_FEATURES 64

// Expert hidden layer size (fixed for now)
#define NN_EXPERT_HIDDEN_SIZE 32

// Current number of expert features in use (Phase 1: minimal set)
#define NN_EXPERT_FEATURES 4

// Feature indices for Phase 1 minimal set
#define EXPERT_PIP_COUNT_US   0
#define EXPERT_PIP_COUNT_OPP  1
#define EXPERT_BLOT_COUNT_US  2
#define EXPERT_BLOT_COUNT_OPP 3

// Normalization constants
#define MAX_PIP_COUNT 375.0f   // Maximum possible pip count (15 checkers on bar × 25 distance)
#define MAX_BLOT_COUNT 15.0f   // Maximum blots (all checkers exposed)

// Expert feature vector (dense, not sparse)
typedef struct {
    float values[NN_MAX_EXPERT_FEATURES];
    int num_features;
} ExpertFeatures;

// Compute expert features from board state
// state: the board state to analyze
// perspective: which player's perspective (0=White, 1=Black)
// out: output expert feature vector
void nn_compute_expert_features(BoardState state, uint8_t perspective, ExpertFeatures* out);

// Individual feature computation functions (exposed for testing)
// Returns pip count for the specified player (0=White, 1=Black)
int compute_pip_count(BoardState state, uint8_t player);

// Returns number of blots (single checkers on points) for the specified player
int compute_blot_count(BoardState state, uint8_t player);

// Check if expert features are enabled via environment variable
// Returns 1 if OG_EXPERT_FEATURES=1, 0 otherwise
// Result is cached after first call
int nn_expert_features_enabled(void);

#ifdef __cplusplus
}
#endif

#endif // NN_EXPERT_HPP
