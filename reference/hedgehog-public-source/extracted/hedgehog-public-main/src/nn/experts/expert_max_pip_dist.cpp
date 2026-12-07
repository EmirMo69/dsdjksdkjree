#include "../nn_expert_registry.hpp"
#include "expert_primitives.hpp"

// Maximum pip-distance to bear-off across all on-board checkers (including bar).
// Returns 0 if the player has no on-board checkers (all 15 borne off); 25 = bar.
// Thin BoardState wrapper over the canonical primitive (expert_primitives.cpp).
extern "C" int compute_max_pip_dist(BoardState state, uint8_t player) {
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);
    return (int)ef_prim_max_pip_dist(pips, colors, player);
}
