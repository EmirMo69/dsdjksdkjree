#ifndef OGX_NN_EXPERTS_BOARD_ADAPTERS_HPP
#define OGX_NN_EXPERTS_BOARD_ADAPTERS_HPP

// OGX board adapters + basic position scalars — the engine-neutral home for the
// board-shape conversions and the few whole-board scalar quantities the derived
// frames, classifiers, and dense-import extractors all build on. Single source
// per quantity: the per-engine extractors keep their historical entry-point
// names as thin forwarders to these, so a value and its dense-layout twin are
//
// Header-only (inline, pure): every TU that needs them gets one shared
// definition — no separate object to link.
//
// Signed-board convention (int[26]):
//   board[0]     = opponent bar count (>= 0)
//   board[1..24] = points; positive = us (on-roll player), negative = opponent
//   board[25]    = our bar count (>= 0)
// Point i counts pips toward our bear-off as i for us, as (25 - i) for opp.

#include "../../backgammon.hpp"
#include <cstdint>
#include <cstring>
#include <algorithm>

namespace ogx::nn::experts {

// ---- BoardState -> signed board ------------------------------------------
// When WHITE is on roll the OGX board is mirrored (point p ↔ 25-p) so the
// on-roll player always bears off toward point 1. Our checkers positive, the
// opponent's negative; our bar at [25], opponent's at [0].
inline void signed_board_from_state(BoardState state, uint8_t perspective, int out[26]) {
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);

    for (int i = 0; i < 26; ++i) out[i] = 0;

    for (int p = 1; p <= 24; ++p) {
        const int cnt = pips[p];
        if (!cnt) continue;
        const int dst = (perspective == BG_WHITE) ? (25 - p) : p;
        out[dst] = (colors[p] == perspective) ? cnt : -cnt;
    }

    const int white_bar = pips[0], black_bar = pips[25];
    out[25] = (perspective == BG_WHITE) ? white_bar : black_bar;  // our bar
    out[0]  = (perspective == BG_WHITE) ? black_bar : white_bar;  // opp bar
}

// Flip a signed board to the opponent's perspective.
inline void flip_signed_board(const int board[26], int out[26]) {
    int src[26];
    std::memcpy(src, board, sizeof(src));
    out[0]  = src[25];
    out[25] = src[0];
    for (int i = 1; i <= 24; ++i) out[i] = -src[25 - i];
}

// ---- BoardState -> per-side own-frame half boards ------------------------
// me[k]/opp[k] = checkers at that side's (k+1)-point (k=0..23), index 24 = bar.
// `me` is the perspective player's side. Each side is in its OWN orientation
// (0 = ace .. 23 = 24-point).
inline void decode_sides(BoardState state, uint8_t perspective, int me[25], int opp[25]) {
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);

    int us[26], op[26];
    std::memset(us, 0, sizeof(us));
    std::memset(op, 0, sizeof(op));

    for (int p = 1; p <= 24; p++) {
        int count = pips[p];
        if (count == 0) continue;
        uint8_t owner = colors[p];
        int side_pt = (owner == BG_WHITE) ? (25 - p) : p;   // 1..24
        if (owner == perspective) us[side_pt] = count;
        else                      op[side_pt] = count;
    }
    int our_bar, opp_bar;
    if (perspective == BG_WHITE) { our_bar = pips[0]; opp_bar = pips[25]; }
    else                         { our_bar = pips[25]; opp_bar = pips[0]; }

    for (int i = 0; i < 24; i++) { me[i] = us[i + 1]; opp[i] = op[i + 1]; }
    me[24] = our_bar;
    opp[24] = opp_bar;
}

// ---- Basic whole-board scalars -------------------------------------------
inline int player_borne_off(const int board[26]) {
    int still_on = board[25];  // our bar
    for (int i = 1; i <= 24; ++i)
        if (board[i] > 0) still_on += board[i];
    return 15 - still_on;
}

inline int opponent_borne_off(const int board[26]) {
    int still_on = board[0];  // opp bar
    for (int i = 1; i <= 24; ++i)
        if (board[i] < 0) still_on += -board[i];
    return 15 - still_on;
}

// Highest point (1..24) carrying opponent checkers; 0 if none.
inline int find_opp_back_checker(const int board[26]) {
    for (int i = 24; i >= 1; --i)
        if (board[i] < 0) return i;
    return 0;
}

struct PipCounts { int player; int opponent; };
inline PipCounts pip_counts(const int board[26]) {
    PipCounts pc{25 * board[25], 25 * board[0]};  // bar checkers are 25 pips
    for (int i = 1; i <= 24; ++i) {
        if (board[i] > 0)      pc.player   += i * board[i];
        else if (board[i] < 0) pc.opponent += (25 - i) * (-board[i]);
    }
    return pc;
}

// No contact possible: no checker on either bar and our rear is ahead of the
// opponent's front.
inline bool is_race(const int board[26]) {
    if (board[0] || board[25]) return false;
    int our_rear = 0, their_front = 25;
    for (int i = 1; i <= 24; ++i) {
        if (board[i] > 0) our_rear = std::max(our_rear, i);
        else if (board[i] < 0) their_front = std::min(their_front, i);
    }
    return our_rear < their_front;
}

}  // namespace ogx::nn::experts

#endif  // OGX_NN_EXPERTS_BOARD_ADAPTERS_HPP
