#include "../nn_expert_registry.hpp"

// Count checkers that cannot move with ANY single die roll (1-6)
// These are "truly trapped" - no daylight, need doubles or both dice to escape
extern "C" int compute_trapped_no_escape(BoardState state, uint8_t player) {
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);

    uint8_t opponent = 1 - player;
    int trapped = 0;

    // Direction: White moves toward higher points, Black toward lower
    int dir = (player == BG_WHITE) ? 1 : -1;

    // Check each checker on the board (not bar - that's closeout territory)
    for (int pos = 1; pos <= 24; pos++) {
        if (colors[pos] != player || pips[pos] == 0) continue;

        // Can this checker move with any die 1-6?
        bool can_escape = false;
        for (int die = 1; die <= 6 && !can_escape; die++) {
            int target = pos + dir * die;

            // Bearing off counts as escape
            if (player == BG_WHITE && target > 24) {
                can_escape = true;
            } else if (player == BG_BLACK && target < 1) {
                can_escape = true;
            } else if (target >= 1 && target <= 24) {
                // Can move if: empty, friendly, or opponent blot
                if (pips[target] == 0 ||
                    colors[target] == player ||
                    (colors[target] == opponent && pips[target] == 1)) {
                    can_escape = true;
                }
            }
        }

        if (!can_escape) {
            trapped += pips[pos];
        }
    }

    return trapped;
}
