#include "expert_primitives.hpp"
#include "../../backgammon.hpp"  // BG_WHITE / BG_BLACK

// Bodies are the canonical pre-decoded forms (formerly the registry's `fast_*`
// statics). The matching BoardState compute_* wrappers in expert_*.cpp decode a
// board and call straight into these, so the math lives in exactly one place.

float ef_prim_pip_count(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    int count = 0;
    for (int pos = 0; pos < 26; pos++) {
        if (colors[pos] == player && pips[pos] > 0) {
            int d = (player == BG_WHITE) ? (25 - pos) : pos;
            count += d * pips[pos];
        }
    }
    return (float)count;
}

float ef_prim_blot_count(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    int count = 0;
    for (int pos = 1; pos <= 24; pos++) {
        if (colors[pos] == player && pips[pos] == 1) count++;
    }
    return (float)count;
}

float ef_prim_prime_length(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    int max_len = 0, cur = 0;
    for (int pos = 1; pos <= 24; pos++) {
        if (pips[pos] >= 2 && colors[pos] == player) {
            cur++;
            if (cur > max_len) max_len = cur;
        } else {
            cur = 0;
        }
    }
    return (float)max_len;
}

float ef_prim_anchor_count(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    // An anchor is a point we hold (2+ of our checkers) in the OPPONENT's home
    // board. White's anchors sit in Black's home (1-6); Black's in White's (19-24).
    int count = 0;
    int hb_start = (player == BG_WHITE) ? 1 : 19;
    int hb_end = (player == BG_WHITE) ? 6 : 24;
    for (int pos = hb_start; pos <= hb_end; pos++) {
        if (pips[pos] >= 2 && colors[pos] == player) count++;
    }
    return (float)count;
}

float ef_prim_contact(const uint8_t* pips, const uint8_t* colors, uint8_t /*perspective*/) {
    int white_back = 25, black_fwd = 0;
    for (int pos = 1; pos <= 24; pos++) {
        if (pips[pos] > 0) {
            if (colors[pos] == BG_WHITE) { if (pos < white_back) white_back = pos; }
            else { if (pos > black_fwd) black_fwd = pos; }
        }
    }
    if (pips[0] > 0 && colors[0] == BG_WHITE) white_back = 0;
    if (pips[25] > 0 && colors[25] == BG_BLACK) black_fwd = 25;
    return (white_back <= black_fwd) ? 1.0f : 0.0f;
}

float ef_prim_race_leader(const uint8_t* pips, const uint8_t* colors, uint8_t perspective) {
    float our = ef_prim_pip_count(pips, colors, perspective);
    float opp = ef_prim_pip_count(pips, colors, 1 - perspective);
    int result = (our < opp) ? 1 : ((our > opp) ? -1 : 0);
    return (float)(result + 1) * 0.5f;
}

float ef_prim_home_board_points(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    int count = 0;
    int hb_start = (player == BG_WHITE) ? 19 : 1;
    int hb_end = (player == BG_WHITE) ? 24 : 6;
    for (int pos = hb_start; pos <= hb_end; pos++) {
        if (pips[pos] >= 2 && colors[pos] == player) count++;
    }
    return (float)count;
}

float ef_prim_has_advanced_anchor(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    // Anchor on opponent's 4-point, 5-point, or bar-point (7-point)
    int pts[3];
    if (player == BG_WHITE) { pts[0] = 4; pts[1] = 5; pts[2] = 7; }
    else { pts[0] = 21; pts[1] = 20; pts[2] = 18; }
    for (int i = 0; i < 3; i++) {
        if (pips[pts[i]] >= 2 && colors[pts[i]] == player) return 1.0f;
    }
    return 0.0f;
}

float ef_prim_has_low_anchor(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    // Anchor on opponent's 1-, 2-, or 3-point (deep — backgame setup)
    int pts[3];
    if (player == BG_WHITE) { pts[0] = 1; pts[1] = 2; pts[2] = 3; }
    else { pts[0] = 24; pts[1] = 23; pts[2] = 22; }
    for (int i = 0; i < 3; i++) {
        if (pips[pts[i]] >= 2 && colors[pts[i]] == player) return 1.0f;
    }
    return 0.0f;
}

float ef_prim_bar_count(const uint8_t* pips, const uint8_t* /*colors*/, uint8_t player) {
    int bar_pos = (player == BG_WHITE) ? 0 : 25;
    return (float)pips[bar_pos];
}

float ef_prim_max_pip_dist(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    int bar_pos = (player == BG_WHITE) ? 0 : 25;
    if (pips[bar_pos] > 0) return 25.0f;
    int max_dist = 0;
    for (int pos = 1; pos <= 24; pos++) {
        if (colors[pos] == player && pips[pos] > 0) {
            int distance = (player == BG_WHITE) ? (25 - pos) : pos;
            if (distance > max_dist) max_dist = distance;
        }
    }
    return (float)max_dist;
}

float ef_prim_borne_off(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    int on_board = 0;
    for (int pos = 0; pos < 26; pos++) {
        if (colors[pos] == player) on_board += pips[pos];
    }
    return (float)(15 - on_board);
}

float ef_prim_anchor_position(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    // Deepest anchor (2+ of our checkers) in the OPPONENT's home board.
    // White scans Black's home (1-6), depth = point number;
    // Black scans White's home (19-24), depth = 25 - point number.
    int hb_start = (player == BG_WHITE) ? 1 : 19;
    int hb_end = (player == BG_WHITE) ? 6 : 24;
    int deepest = 0;
    for (int pos = hb_start; pos <= hb_end; pos++) {
        if (pips[pos] >= 2 && colors[pos] == player) {
            int depth = (player == BG_WHITE) ? pos : (25 - pos);
            if (depth > deepest) deepest = depth;
        }
    }
    return (float)deepest;
}

float ef_prim_builders(const uint8_t* pips, const uint8_t* colors, uint8_t player) {
    int count = 0;
    for (int pos = 1; pos <= 24; pos++) {
        if (colors[pos] == player && pips[pos] > 0) {
            if (pips[pos] == 1) count++;
            else if (pips[pos] == 3) count++;
            else if (pips[pos] > 3) count += (pips[pos] - 2);
        }
    }
    // Bar checkers are potential builders too (must re-enter first).
    int bar_pos = (player == BG_WHITE) ? 0 : 25;
    if (colors[bar_pos] == player && pips[bar_pos] > 0) count += pips[bar_pos];
    return (float)count;
}
