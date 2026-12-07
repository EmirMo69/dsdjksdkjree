#include "../nn_expert_registry.hpp"

// attack_contain: 1 if the position is an active attack/containment battle, i.e.
//   is_blitz  : a player has a checker on the bar AND the opponent has >=3 home-board points, OR
//   is_prime  : one side holds a >=4 prime (1-gap tolerant, in its blocking zone) with the
//               opponent's furthest-back checker trapped behind it.
// Perspective-independent (a property of the position). These are the is_blitz /
// is_primegame predicates used to split the contact corpus into the attack vs
// positional routes. Coordinate map (OGX absolute):
//   White home 19-24, moves low->high, furthest-back = lowest point (bar=0).
//   Black home  1-6,  moves high->low, furthest-back = highest point (bar=25).
//   Relative points 2-10 -> White abs [15,23], Black abs [2,10].

// Longest 1-gap-tolerant run over a sorted ascending list of made-point
// positions. Faithful port of PositionClassifier.longest_consequtive_sequence
// with max_hole_size=1. Returns the run length (number of made points) and, via
// out_min/out_max, the smallest/largest position in that run.
static int longest_run_1gap(const int* pts, int n, int* out_min, int* out_max) {
    if (n == 0) { *out_min = 0; *out_max = 0; return 0; }
    int best_len = 1, best_start = 0, best_end = 0;  // [start,end] inclusive indices
    int start = 0, end = 0, hole = 0;
    for (int i = 1; i < n; i++) {
        end = i;
        hole += (pts[i] - pts[i - 1] - 1);
        if (hole > 1) {
            if (best_len < end - start) { best_len = end - start; best_start = start; best_end = end - 1; }
            start = end = i;
            hole = 0;
        }
    }
    if (best_len < end - start + 1) { best_len = end - start + 1; best_start = start; best_end = end; }
    *out_min = pts[best_start];
    *out_max = pts[best_end];
    return best_len;
}

extern "C" int compute_attack_contain(BoardState state, uint8_t perspective) {
    (void)perspective;  // symmetric: a property of the position, not a side

    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);

    // --- is_blitz: bar checker + opponent >=3 home-board points ---
    if (compute_bar_count(state, BG_WHITE) >= 1 && compute_home_board_points(state, BG_BLACK) >= 3) return 1;
    if (compute_bar_count(state, BG_BLACK) >= 1 && compute_home_board_points(state, BG_WHITE) >= 3) return 1;

    // --- is_primegame: collect made points in each side's blocking zone ---
    int w_pts[26], b_pts[26], nw = 0, nb = 0;
    for (int pos = 15; pos <= 23; pos++)            // White blocking zone (abs)
        if (colors[pos] == BG_WHITE && pips[pos] >= 2) w_pts[nw++] = pos;
    for (int pos = 2; pos <= 10; pos++)             // Black blocking zone (abs)
        if (colors[pos] == BG_BLACK && pips[pos] >= 2) b_pts[nb++] = pos;

    int w_min, w_max, b_min, b_max;
    int w_len = longest_run_1gap(w_pts, nw, &w_min, &w_max);  // White's prime
    int b_len = longest_run_1gap(b_pts, nb, &b_min, &b_max);  // Black's prime

    // Furthest-back checker for each side (bar counts as furthest back).
    int white_back = 25;                            // min white point, bar=0
    for (int pos = 1; pos <= 24; pos++)
        if (pips[pos] > 0 && colors[pos] == BG_WHITE) { white_back = pos; break; }
    if (pips[0] > 0 && colors[0] == BG_WHITE) white_back = 0;

    int black_back = 0;                             // max black point, bar=25
    for (int pos = 24; pos >= 1; pos--)
        if (pips[pos] > 0 && colors[pos] == BG_BLACK) { black_back = pos; break; }
    if (pips[25] > 0 && colors[25] == BG_BLACK) black_back = 25;

    // Black trapped behind White's prime: Black descends toward 1-6, blocked
    // only if its furthest-back checker is above the TOP of White's wall (must
    // still clear the whole wall). Matches Python's min(prime_w) after the
    // White relative->absolute flip (white-relative min == absolute max).
    if (w_len >= 4 && black_back > w_max) return 1;
    // White trapped behind Black's prime: White ascends toward 19-24, blocked
    // only if its furthest-back checker is below the BOTTOM of Black's wall.
    if (b_len >= 4 && white_back < b_min) return 1;

    return 0;
}
