#ifndef OGX_NN_DENSE_HELPERS_HPP
#define OGX_NN_DENSE_HELPERS_HPP

// Facade over the derived-feature core in src/nn/experts/. The expert registry
// (nn_expert_registry.cpp) includes ONLY this header, so it depends on the
// derived frames without depending on any particular input layout that also
// uses them.

#include "../backgammon.hpp"
#include "experts/board_adapters.hpp"        // board adapters + basic scalars
#include "experts/position_classifiers.hpp"  // position + game-plan classifiers
#include "experts/derived_frames.hpp"        // derived feature frames
#include <cstdint>

namespace ogx::nn::dense {

// ---- Board adapters ------------------------------------------------------
// Signed board: out[0] = opponent bar, out[1..24] = points (positive = us,
// negative = opp), out[25] = our bar. Pip toward our bear-off is i for us,
// 25 - i for opp.
inline void signed_board_from_state(BoardState state, uint8_t perspective, int out[26]) {
    ogx::nn::experts::signed_board_from_state(state, perspective, out);
}
inline void flip_signed_board(const int board[26], int out[26]) {
    ogx::nn::experts::flip_signed_board(board, out);
}

// Per-side half boards: me[k]/opp[k] = checkers at point k+1 (k=0..23),
// index 24 = bar. `me` is the perspective player's side.
inline void decode_sides(BoardState state, uint8_t perspective, int me[25], int opp[25]) {
    ogx::nn::experts::decode_sides(state, perspective, me, opp);
}

// ---- Position-class routers ----------------------------------------------
// 3-way: 0=contact, 1=race, 2=crashed (perspective-independent).
inline int position_class_3(BoardState state) {
    return ogx::nn::experts::position_class_3(state);
}
// 4-way: 0=contact, 1=race, 2=crashed, 3=special (-1=over).
inline int position_class_4(BoardState state, uint8_t perspective) {
    return ogx::nn::experts::position_class_4(state, perspective);
}

// ---- Game-plan classifier + ensemble router indices ----------------------
// Classifier output for the perspective player (0..4).
inline int game_plan_class(const int board[26]) {
    return ogx::nn::experts::game_plan_class(board);
}
// Compact pair-router index (0..16) and its backgame-aware variant (0..18).
inline int game_plan_router_index(const int board[26]) {
    return ogx::nn::experts::game_plan_router_index(board);
}
inline int game_plan_router_index_backgame(const int board[26]) {
    return ogx::nn::experts::game_plan_router_index_backgame_aware(board);
}

// ---- Contact structural frames -------------------------------------------
// Two independent 25-slot frames over (me, opp) half boards. The extended frame
// shares 15 of its 25 slots bit-for-bit with the primary frame; only the 10
// distinct slots are surfaced as separate experts (see the registry).
inline void contact_frame(const int me[25], const int opp[25], float out25[25]) {
    ogx::nn::experts::contact_frame(me, opp, out25);
}
inline void contact_frame_ext(const int me[25], const int opp[25], float out25[25]) {
    ogx::nn::experts::extended_contact_frame(me, opp, out25);
}
// One side's 3 crashed-net OFF features (the menOffAll borne-off ramp). The
// crashed dense layout reuses the contact 22-feature frame above but swaps the
// OFF group to this ramp; only these 3 slots per side are crashed-specific.
inline void crashed_off_frame(const int side[25], float out3[3]) {
    ogx::nn::experts::crashed_off_frame(side, out3);
}

// ---- Race derived scalars -------------------------------------------------
// Crossover-count scalar for one side, and the full 109-slot race side vector
// (indices 106/107/108 carry the tier / pip-weighted / pip+count scalars).
inline float race_ncross_side(BoardState state, uint8_t side) {
    return ogx::nn::experts::race_ncross_side(state, side);
}
inline void race_side_vector(const int side[25], float out109[109]) {
    ogx::nn::experts::race_side_vector(side, out109);
}

// ---- HyperGammon special back-exposure -----------------------------------
inline float special_back_exposure(const int me[25], const int opp[25]) {
    return ogx::nn::experts::special_back_exposure(me, opp);
}

}  // namespace ogx::nn::dense

#endif  // OGX_NN_DENSE_HELPERS_HPP
