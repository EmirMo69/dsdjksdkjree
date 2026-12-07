#include "../nn_expert_registry.hpp"
#include "expert_primitives.hpp"

// Thin BoardState wrapper over the canonical primitive (expert_primitives.cpp).
// Contact is symmetric; the perspective arg is ignored by the primitive.
extern "C" int compute_contact(BoardState state, uint8_t perspective) {
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);
    return (int)ef_prim_contact(pips, colors, perspective);
}
