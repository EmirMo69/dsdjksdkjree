#ifndef EXPERT_PRIMITIVES_HPP
#define EXPERT_PRIMITIVES_HPP

#include <cstdint>

// Canonical pre-decoded expert-feature primitives — the SINGLE source of truth
// for the simple board-derived experts. Both the registry's compute_fast slot
// (nn_expert_registry.cpp) and the BoardState compute_* wrappers
// (src/nn/experts/expert_*.cpp) delegate here, so each quantity is implemented
// exactly once (previously duplicated as registry `fast_*` vs expert `compute_*`).
//
// Inputs: pips[26] / colors[26] as produced by bg_get_pips(); `player` is
// BG_WHITE / BG_BLACK. Returns the raw (un-normalized) value as float.

float ef_prim_pip_count(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_blot_count(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_prime_length(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_anchor_count(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_contact(const uint8_t* pips, const uint8_t* colors, uint8_t perspective);
float ef_prim_race_leader(const uint8_t* pips, const uint8_t* colors, uint8_t perspective);
float ef_prim_home_board_points(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_has_advanced_anchor(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_has_low_anchor(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_bar_count(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_max_pip_dist(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_borne_off(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_anchor_position(const uint8_t* pips, const uint8_t* colors, uint8_t player);
float ef_prim_builders(const uint8_t* pips, const uint8_t* colors, uint8_t player);

#endif // EXPERT_PRIMITIVES_HPP
