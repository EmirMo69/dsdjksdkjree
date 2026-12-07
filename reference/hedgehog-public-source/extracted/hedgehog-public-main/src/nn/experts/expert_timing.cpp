#include "../nn_expert_registry.hpp"

extern "C" float compute_timing(BoardState state, uint8_t player) {
    // Timing is a complex concept in backgammon representing how well-positioned
    // a player is to maintain a holding game or prime.
    //
    // Simplified metric:
    // - More builders = better timing
    // - More made points in outer board = better timing
    // - Fewer checkers stacked deep (> 3 on a point) = better timing
    //
    // This is a simplified approximation. Real timing evaluation is much more nuanced.

    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);

    float timing = 0.0f;

    // Builders contribute to timing
    timing += (float)compute_builder_count(state, player) * 0.5f;

    // Made points in outer board (not home board)
    int outer_start, outer_end;
    if (player == BG_WHITE) {
        // White's outer board is points 7-12
        outer_start = 7;
        outer_end = 12;
    } else {
        // Black's outer board is points 13-18
        outer_start = 13;
        outer_end = 18;
    }

    for (int pos = outer_start; pos <= outer_end; pos++) {
        if (colors[pos] == player && pips[pos] >= 2) {
            timing += 1.0f;
        }
    }

    // Penalty for heavy stacks (> 3 checkers on one point)
    for (int pos = 1; pos <= 24; pos++) {
        if (colors[pos] == player && pips[pos] > 3) {
            timing -= (float)(pips[pos] - 3) * 0.3f;
        }
    }

    // Ensure non-negative
    if (timing < 0.0f) {
        timing = 0.0f;
    }

    return timing;
}
