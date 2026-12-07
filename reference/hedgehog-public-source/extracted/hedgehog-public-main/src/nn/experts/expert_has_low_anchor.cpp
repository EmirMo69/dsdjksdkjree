#include "../nn_expert_registry.hpp"
#include "expert_primitives.hpp"

// Thin BoardState wrapper over the canonical primitive (expert_primitives.cpp).
extern "C" int compute_has_low_anchor(BoardState state, uint8_t player) {
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);
    return (int)ef_prim_has_low_anchor(pips, colors, player);
}
