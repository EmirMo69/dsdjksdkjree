#ifndef NN_EXPERT_REGISTRY_HPP
#define NN_EXPERT_REGISTRY_HPP

#include "../backgammon.hpp"
#include "nn_format.hpp"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Maximum number of expert features (for array allocation)
// Must match nn_eval.hpp / nn_expert.hpp / nn_config.hpp.
#define NN_MAX_EXPERT_FEATURES 64

// Expert hidden layer size (fixed for now)
#define NN_EXPERT_HIDDEN_SIZE 32

// Number of registered expert features
// 37 structural/router experts (36 base + attack_contain 0x0031)
// + 50 primary contact-family experts (25 frame slots x us/opp)
// + 20 extended contact experts (10 slots x us/opp; the 15 slots that are
//   bit-identical to the primary frame are NOT re-registered — see
//   nn_expert_registry.cpp)
// + 8 race derived-scalar experts (4 metrics x us/opp)
// + 2 HyperGammon back-exposure experts (us/opp)
// + 6 crashed OFF-ramp experts (3 slots x us/opp)
#define NN_NUM_REGISTERED_FEATURES 123

// Function type for computing an expert feature
// Returns the raw (un-normalized) feature value
typedef float (*ExpertFeatureComputeFn)(BoardState state, uint8_t perspective);

// Fast variant that takes pre-decoded board (avoids redundant bg_get_pips calls)
// pips[26]: checker counts, colors[26]: checker colors
typedef float (*ExpertFeaturePredecodedFn)(const uint8_t* pips, const uint8_t* colors, uint8_t perspective);

// Expert feature information
typedef struct {
    uint16_t id;                    // Feature ID from nn_format.hpp expert_id namespace
    const char* name;               // Short name (e.g., "pip_count_us")
    const char* description;        // Human-readable description
    float normalization;            // Normalization divisor (raw_value / normalization -> [0,1])
    ExpertFeatureComputeFn compute; // Compute function
    ExpertFeaturePredecodedFn compute_fast;  // Pre-decoded variant (NULL = use compute)
} ExpertFeatureInfo;

// Get feature info by ID
// Returns nullptr if ID is unknown
const ExpertFeatureInfo* nn_get_expert_feature(uint16_t id);

// Get feature info by name
// Returns nullptr if name is unknown
const ExpertFeatureInfo* nn_get_expert_feature_by_name(const char* name);

// Get all registered features
// Returns pointer to static array of NN_NUM_REGISTERED_FEATURES features
const ExpertFeatureInfo* nn_get_all_expert_features(void);

// Compute a single expert feature
// Returns normalized value in [0,1] range
// Returns 0.0 if feature ID is unknown
float nn_compute_expert_feature(uint16_t id, BoardState state, uint8_t perspective);

// Compute selected features into array
// feature_ids: array of feature IDs to compute
// num_features: number of features to compute
// state: board state to analyze
// perspective: player perspective (0=White, 1=Black)
// out_values: output array (must be at least num_features floats)
// Features are computed in the order specified by feature_ids
void nn_compute_selected_expert_features(
    const uint16_t* feature_ids, int num_features,
    BoardState state, uint8_t perspective,
    float* out_values);

// Pre-decoded variant: compute selected features from already-decoded pip/color
// arrays (e.g. a shared BoardDecode in the search hot path), avoiding a fresh
// bg_get_pips. Any feature lacking a compute_fast variant falls back to its
// state-based compute(); pass the matching `state` for that fallback. When all
// selected features have fast variants, `state` is unused.
void nn_compute_selected_expert_features_decoded(
    const uint16_t* feature_ids, int num_features,
    const uint8_t* pips, const uint8_t* colors,
    BoardState state, uint8_t perspective,
    float* out_values);

// Check if a feature ID is valid (registered in the registry)
int nn_is_valid_expert_feature_id(uint16_t id);

// Get the default set of expert feature IDs (Phase 1: pip count + blot count)
// Returns the number of features (4)
// out_ids: output array (must be at least 4 elements)
int nn_get_default_expert_feature_ids(uint16_t* out_ids);

// Resolve comma-separated feature names to IDs
// Returns count of resolved features, -1 on error
// names: comma-separated feature names (e.g., "pip_count_us,blot_count_opp")
// out_ids: output array for resolved IDs
// max_ids: maximum number of IDs to resolve
int nn_resolve_expert_feature_names(const char* names, uint16_t* out_ids, int max_ids);

// Individual feature computation functions (exposed for testing)
// All return raw (un-normalized) values

// Pip count: sum of (distance * checkers) for all positions
// player: which player's checkers to count
int compute_pip_count(BoardState state, uint8_t player);

// Blot count: number of single checkers on board (vulnerable to hits)
int compute_blot_count(BoardState state, uint8_t player);

// Prime length: longest consecutive sequence of owned points
int compute_prime_length(BoardState state, uint8_t player);

// Anchor count: number of points with 2+ checkers in opponent's home board
int compute_anchor_count(BoardState state, uint8_t player);

// Contact: returns 1 if the position is a contact position (pieces can interact), 0 if pure race
int compute_contact(BoardState state, uint8_t perspective);

// Attack/contain: 1 if active blitz or a >=4 prime with an opponent checker trapped
// behind it (is_blitz OR is_primegame). Perspective-independent. Routes the contact
// domain into the attack vs positional sub-nets.
int compute_attack_contain(BoardState state, uint8_t perspective);

// Race leader: returns +1 if perspective player is leading, -1 if trailing, 0 if tied
// Based on pip count comparison
int compute_race_leader(BoardState state, uint8_t perspective);

// Builder count: checkers that can help make points (spare checkers not in stacks of 2+)
int compute_builder_count(BoardState state, uint8_t player);

// Home board points: number of owned points in home board (points 1-6 for White, 19-24 for Black)
int compute_home_board_points(BoardState state, uint8_t player);

// Timing: simplified timing metric based on spare checkers and position
// Higher values indicate better timing for containing opponent
float compute_timing(BoardState state, uint8_t player);

// Anchor position: highest (deepest) anchor in opponent's home board
// Returns the depth (1-6) of the deepest anchor, or 0 if no anchors
int compute_anchor_position(BoardState state, uint8_t player);

// Trapped checkers: count of checkers that cannot move with any single die (1-6)
// These are truly trapped - no daylight, need doubles or both dice to escape
int compute_trapped_no_escape(BoardState state, uint8_t player);

// Has advanced anchor: 1 if player has 2+ checkers on opponent's 4-point, 5-point, or 7-point
int compute_has_advanced_anchor(BoardState state, uint8_t player);

// Has low anchor: 1 if player has 2+ checkers on opponent's 1-, 2-, or 3-point (deep / backgame)
int compute_has_low_anchor(BoardState state, uint8_t player);

// Bar count: number of checkers on the player's bar (0-15)
int compute_bar_count(BoardState state, uint8_t player);

// Borne off: number of checkers already borne off (0-15)
int compute_borne_off(BoardState state, uint8_t player);

// Maximum pip distance across on-board checkers (incl. bar=25). 0 if none on board.
int compute_max_pip_dist(BoardState state, uint8_t player);

#ifdef __cplusplus
}
#endif

#endif // NN_EXPERT_REGISTRY_HPP
