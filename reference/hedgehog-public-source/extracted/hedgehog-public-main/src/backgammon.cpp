#include "backgammon.hpp"
#include <cstdlib>

using namespace ogx;

void print128(BoardState word){
    const uint64_t* state = reinterpret_cast<const uint64_t*>(word.data);
    printf("%016llX|%016llX", (unsigned long long)state[1], (unsigned long long)state[0]);
}

BoardState bg_set_state(uint8_t white[15], uint8_t black[15]){
    /* Given the positions of the white and black stones we construct the
     * board state
     */
    BoardState state = bg_setzero();

    for(int i=0; i < 15; i++){
        if(white[i] < 26){
            state = bg_move(state, BG_WHITE, 255, white[i]);
        }
        if(black[i] < 26){
            state = bg_move(state, BG_BLACK, 255, black[i]);
        }
    }
    return state;
}

BoardState bg_initial_state(){
    /* Set the board state to the initial backgammon state */
    uint8_t white[15] = {1,1,
                         12,12,12,12,12,
                         17,17,17,
                         19,19,19,19,19,
                        };
    uint8_t black[15] = {24,24,
                         13,13,13,13,13,
                         8,8,8,
                         6,6,6,6,6
                        };
    return bg_set_state(white, black);
}

uint32_t bit_zip(uint32_t x){
    /*
     * Bitwise zip: [a b c d A B C D] -> [a A b B c C d D]
     *
     * From Matters Computational 1.15
     *
     * we can also use PDEP for zip which should be around 4CC
     */
    x = ((x & 0x0000ff00) << 8) | ((x >> 8) & 0x0000ff00) | (x & 0xff0000ff);
    x = ((x & 0x00f000f0) << 4) | ((x >> 4) & 0x00f000f0) | (x & 0xf00ff00f);
    x = ((x & 0x0c0c0c0c) << 2) | ((x >> 2) & 0x0c0c0c0c) | (x & 0xc3c3c3c3);
    x = ((x & 0x22222222) << 1) | ((x >> 1) & 0x22222222) | (x & 0x99999999);
    return x;
}

uint32_t bg_extract_occupied_pips(BoardState state, uint8_t min_stones){
    /*
     * Return an integer with the bits set of pips that are occupied by at least
     * min_stones
     *
     * Note: We use XOR with 0x80 to convert signed comparison to unsigned.
     * bg_cmpgt performs signed comparison, but nibble values 8-15 (0x80-0xF0
     * for high nibbles) are negative in signed representation. XORing with 0x80
     * shifts the range so unsigned comparison works correctly.
     */
    BoardState low_nibbles = bg_set1_epi8(0x0F);
    BoardState high_nibbles = bg_set1_epi8((int8_t)0xF0);
    BoardState threshold = bg_set1_epi8(min_stones - 1);
    BoardState threshold_high = bg_set1_epi8((min_stones - 1) << 4);

    // XOR with 0x80 to convert signed comparison to unsigned comparison
    BoardState sign_flip = bg_set1_epi8((int8_t)0x80);

    BoardState low_masked = bg_and(low_nibbles, state);
    BoardState low_flipped = bg_xor(low_masked, sign_flip);
    BoardState threshold_flipped = bg_xor(threshold, sign_flip);
    uint32_t low_pips = bg_cmpgt_epi8_mask(low_flipped, threshold_flipped);

    BoardState high_masked = bg_and(high_nibbles, state);
    BoardState high_flipped = bg_xor(high_masked, sign_flip);
    BoardState threshold_high_flipped = bg_xor(threshold_high, sign_flip);
    uint32_t high_pips = bg_cmpgt_epi8_mask(high_flipped, threshold_high_flipped);

    // low_pips contains pips: 0 2 4 6 8 10 12 14 16 18 20 22 24 C C C
    // high_pips contains pips:1 3 5 7 9 11 13 15 17 19 21 23 25 C C C
    //
    // after zip: 0 1 2 3 4 5 6 7 8 9 ... 24 25 C C C C C C
    //
    // Instead of bit zip we can also use PDEP (latency of 3 Throughput 1
    // so probably worth it)
    uint32_t x = low_pips | (high_pips << 16);
    x = bit_zip(x);
    // mask out the 26 lower bits (the position bits)
    return x & 0x3FFFFFFULL;
}

uint32_t bg_extract_pip_colors(BoardState state){
    uint32_t pip_colors = bg_extract_epi32(state, 3);
    return pip_colors >> 8;
}

uint32_t bg_extract_blocked_pips(BoardState state, uint8_t color, uint8_t min_stones){
    /*
     * Extracts the pips that are blocked by the color, e.g., all pips that
     * contain <min_stones> or more stones of the color
     *
     */

    // get all pips with <min_stones> or more stones
    uint32_t blocked_pips = bg_extract_occupied_pips(state, min_stones);
    uint32_t pip_colors = bg_extract_pip_colors(state);

    // the pip colors don't contain the bar pip
    pip_colors <<= 1;
    pip_colors |= 0x1;
    if(color == BG_BLACK){
        pip_colors = ~pip_colors;
    }

    // We are only interested in the pips occupied by the color
    return blocked_pips & pip_colors;
}

int bg_canmove(BoardState state, uint8_t color, uint8_t from_position,
        uint8_t to_position){
    /*
     * returns if the state can do the move given by position and dice
     *
     * where 1 means that the move is valid, any negative integer is invalid
     * where the value of gives the reason a move is invalid
     *
     * This checks the following:
     * - Check if the position is owned by the color (-1)
     * - Check that the piece is moving in the correct direction (-2)
     * - Check if the to position is not blocked (-3)
     * - If the to_position 255 check that no stones are in the outfields (-4)
     * - If there is a stone on the bar, only the bar can move (-5)
     */
    // Validate position range to avoid undefined behavior
    if (from_position > 25) {
        return -1;  // Invalid source position
    }

    // (-1) first check if the position is owned by color
    uint32_t occupied_pips = bg_extract_blocked_pips(state, color, 1);
    if(! ((occupied_pips >> from_position) & 0x1)){
        // pip is not occupied by color
        return  -1; // return
    }

    int bar_pip_bit = (1-color)*25;
    if((occupied_pips & (0x1 << bar_pip_bit)) && from_position != bar_pip_bit){
        return -5;
    }

    // (-2) check if we are moving into the correct direction
    // When white moves => from_position - to_position < 0 => msb=1
    // When black moves => from_position - to_position > 0 => msb=0
    // color=1 => white moves
    // so color<<7 sets the msb to 1 if white moves
    //printf("F-T = %08X\n", ((from_position- to_position) ^ (color << 7)) &0x80);
    if((((from_position - to_position) ^ (color << 7) ) & 0x80) ){
        return -2;
    }

    // (-3) check that the to position is not blocked (only for board positions 1-24)
    // Bar positions (0 for white, 25 for black) should NOT be checked here
    // as they can be valid bear-off destinations
    if (to_position >= 1 && to_position <= 24) {
        uint32_t blocked_pips = bg_extract_blocked_pips(state, 1-color, 2);
        if(((blocked_pips >> to_position) & 0x1)){
            // pip is not occupied by color
            return  -3; // return
        }
    }

    // (-6) cannot move to opponent's bar
    // white (color=1) cannot move to pip 25, black (color=0) cannot move to pip 0
    // Exception: if moving from home board toward bear-off, this is a bear-off attempt
    uint8_t opponent_bar = color * 25;
    if(to_position == opponent_bar){
        // Check if this is a bear-off from home board (not an invalid move to opponent's bar)
        // White home board: 19-24, Black home board: 1-6
        int is_bearoff_attempt = 0;
        if (color == BG_WHITE && from_position >= 19 && from_position <= 24) {
            is_bearoff_attempt = 1;
        } else if (color == BG_BLACK && from_position >= 1 && from_position <= 6) {
            is_bearoff_attempt = 1;
        }
        if (!is_bearoff_attempt) {
            return -6;
        }
        // Fall through to bear-off validation below
    }

    // (-4) check if there are any stones in the outfield (cannot bear off)
    // Note: to_position >= 26 for over-roll bear-offs,
    //       to_position == opponent_bar (25 for white, 0 for black) for exact one-point bear-offs
    int is_bearoff_dest = (to_position >= 26) ||
                          (color == BG_WHITE && to_position == 25) ||
                          (color == BG_BLACK && to_position == 0);
    if(is_bearoff_dest){
        // Outfield mask: pips where checkers prevent bearing off
        // White (color=1): home board is pips 19-24, outfield is pips 0-18 (including bar at 0)
        // Black (color=0): home board is pips 1-6, outfield is pips 7-25 (including bar at 25)
        uint32_t outfield_mask;
        if(color == BG_WHITE){
            outfield_mask = 0x07FFFF;  // bits 0-18
        }else{
            outfield_mask = 0x3FFFF80; // bits 7-25
        }

        if(outfield_mask & occupied_pips){
            return -4;
        }

        // (-7) Over-roll bearing off: when die exceeds exact distance, must not have
        // checkers on "higher points" (points further from bearing off).
        // Only applies to OVER-ROLLS, not exact bear-offs.
        // For white: exact distance from pip P = 25 - P, over-roll if to_position > 25
        // For black: exact distance from pip P = P, over-roll if to_position < 0 by more than P
        if(color == BG_WHITE){
            // White's home board: 19-24, where 24 is closest to exit
            // Over-roll when die > exact distance (i.e., to_position > 25)
            // Exact bear-off (to_position == 25) is always allowed
            if(to_position > 25 && from_position > 19){
                // "Higher points" = lower pip numbers (further from exit)
                // Mask for bits 19 to from_position-1
                uint32_t higher_mask = ((1U << (from_position - 19)) - 1) << 19;
                if(higher_mask & occupied_pips){
                    return -7;
                }
            }
        }else{
            // Black's home board: 1-6, where 1 is closest to exit
            // For black, to_position wraps around (uint8_t), so check using from_position
            // Exact distance from pip P = P (need die >= P to bear off)
            // Over-roll if die > P, i.e., (from_position - to_position) > from_position
            // which means to_position < 0 (wrapped), i.e., to_position > 200 (approx)
            // Simpler: it's an over-roll if we bear off and from_position < 6
            // Actually: exact bear-off from pip P means die == P (to = 0)
            // Over-roll means to < 0 (wrapped to high value)
            uint8_t die_value = from_position - to_position;  // wraps correctly for black
            if(die_value > from_position && from_position < 6){
                // Over-roll: die exceeds exact distance, check for higher points
                // "Higher points" = higher pip numbers (further from exit)
                // Mask for bits from_position+1 to 6
                uint32_t higher_mask = ((1U << (6 - from_position)) - 1) << (from_position + 1);
                if(higher_mask & occupied_pips){
                    return -7;
                }
            }
        }
    }

    // move is valid
    return 1;
}

BoardState bg_move(BoardState state, uint8_t color, uint8_t position_from, uint8_t position_to){
    /* Applies a move by directly manipulating state.data[] bytes.
     *
     * Pip counts are 4-bit nibbles: pip p is at data[p/2], bits ((p%2)*4)..((p%2)*4+3).
     * Color bits for pips 1-24 start at byte 13: pip p at byte 13+(p-1)/8, bit (p-1)%8.
     * WHITE=1 sets color bit, BLACK=0 clears it.
     *
     * position_to: 0..25 = board/bar, >=26 = bearing off
     * position_from: 0..25 = board/bar, 255 = adding without removing (setup)
     * Assumes the move is valid.
     */

    // Blot detection: check if opponent has a stone at destination (board positions 1-24)
    if (position_to >= 1 && position_to <= 24) {
        uint8_t shift = (position_to % 2) * 4;
        uint8_t dest_count = (state.data[position_to / 2] >> shift) & 0xF;
        if (dest_count > 0) {
            uint8_t cb_byte = 13 + (position_to - 1) / 8;
            uint8_t cb_bit = (position_to - 1) % 8;
            uint8_t color_bit = (state.data[cb_byte] >> cb_bit) & 1;
            if (color_bit != color) {
                // Hit opponent's blot: remove from dest, send to opponent's bar
                state.data[position_to / 2] -= (1 << shift);
                state.data[cb_byte] &= ~(1 << cb_bit);
                uint8_t opp_bar = 25 * color;
                state.data[opp_bar / 2] += (1 << ((opp_bar % 2) * 4));
            }
        }
    }

    // Remove stone from source
    if (position_from < 26) {
        state.data[position_from / 2] -= (1 << ((position_from % 2) * 4));

        // Clear color bit if source pip (1-24) is now empty
        if (position_from >= 1 && position_from <= 24) {
            uint8_t src_count = (state.data[position_from / 2] >> ((position_from % 2) * 4)) & 0xF;
            if (src_count == 0) {
                state.data[13 + (position_from - 1) / 8] &= ~(1 << ((position_from - 1) % 8));
            }
        }
    }

    // Add stone to destination (board positions 1-24 or own bar)
    uint8_t own_bar = (color == BG_WHITE) ? 0 : 25;
    if ((position_to >= 1 && position_to <= 24) || position_to == own_bar) {
        state.data[position_to / 2] += (1 << ((position_to % 2) * 4));
    }

    // Set color bit at destination (board positions 1-24 only)
    if (position_to >= 1 && position_to <= 24) {
        uint8_t cb_byte = 13 + (position_to - 1) / 8;
        uint8_t cb_bit = (position_to - 1) % 8;
        if (color == BG_WHITE) {
            state.data[cb_byte] |= (1 << cb_bit);
        } else {
            state.data[cb_byte] &= ~(1 << cb_bit);
        }
    }

    return state;
}

int bg_get_possible_moves(BoardState state, uint8_t color, uint8_t dice,
        uint8_t *positions_from){
    /*
     *
     */
    uint32_t occupied_pips = bg_extract_blocked_pips(state, color, 1);

    // Candidate source pips are all pips occupied by the moving color; each is
    // validated below via bg_canmove. (A former blocked-pip prefilter computed
    // shifted/masked bitmasks here, but its result was immediately overwritten
    // by `moveable_pips = occupied_pips` before use, so it was dead code with no
    // effect on the generated move set. Removed. search R6.)
    uint32_t moveable_pips = occupied_pips;
    int valid_moves = 0;
    /* This can be rewritten using leading zero count (_lzcnt_u32) to save time
     * when working with sparse positions.
     *
     * We actually only need to check if there is a stone on the bar once,
     * and we can't walk backwards, so using the bg_canmove function every time
     * is a waste of time.
     */
    int8_t steps = ((int8_t)dice)*(-1 + 2*color);
    uint8_t position_to;

    for(int position_from=0; position_from < 26; position_from++){
        position_to = position_from + steps;
        if((moveable_pips >> position_from) & 0x1 &&
            bg_canmove(state, color, position_from, position_to) > 0){
            positions_from[valid_moves] = position_from;
            valid_moves++;
        }
    }
    return valid_moves;
}

// https://stackoverflow.com/a/56346628
int cmp_BoardState(const void* y, const void* x){
    BoardState a = *static_cast<const BoardState*>(y);
    BoardState b = *static_cast<const BoardState*>(x);
    /* Compare 8-bit lanes for ( a < b ), store the bits in the low 16 bits of the
       scalar value: */
    const int less = bg_cmplt_epi8_mask(a, b);

    /* Compare 8-bit lanes for ( a > b ), store the bits in the low 16 bits of the
       scalar value: */
    const int greater = bg_cmpgt_epi8_mask(a, b);

    /* It's counter-intuitive, but this scalar comparison does the right thing.
       Essentially, integer comparison searches for the most significant bit that
       differs... */
    if((less | greater) == 0){
        return 0;
    }else if(less > greater){
        return -1;
    }else{
        return 1;
    }

    //return less > greater;
}

uint64_t bg_unique_states(BoardState *states, uint64_t nrof_states){
    qsort(states, nrof_states, sizeof(BoardState), cmp_BoardState);
    uint64_t last=0;
    for(uint64_t i=1; i < nrof_states; i++){
        if(cmp_BoardState(states+i, states+last)){
            last++;
            states[last] = states[i];
        }
    }
    return last + 1;
}

int bg_apply_dice(BoardState *states, int* points_used, int nrof_states,
        uint8_t color, uint8_t dice, int* truncated){
    /* We apply the dice to all the states in <states> and append the new states
     * to the end of the array
     *
     * we return number of states generated
     *
     * Note: Caller must ensure there's enough space in the arrays.
     * This function will stop if it would exceed BG_MAX_STATES total.
     * If truncation occurs, *truncated is set to 1.
     */
    int current_state = nrof_states;
    uint8_t positions_from[15];
    int nrof_positions;
    int8_t steps = ((int8_t)dice)*(-1 + 2*color);

    for(int state_i=0; state_i < nrof_states; state_i++){
        nrof_positions = bg_get_possible_moves(states[state_i], color, dice,
                positions_from);
        for(uint8_t position_i=0; position_i < nrof_positions; position_i++){
            /* Bounds check to prevent buffer overflow */
            if (current_state >= (int)BG_MAX_STATES) {
                if (truncated) *truncated = 1;
                return current_state - nrof_states;
            }
            states[current_state] = bg_move(states[state_i], color,
                positions_from[position_i], positions_from[position_i]+steps);
            points_used[current_state] = points_used[state_i] + dice;
            current_state++;
        }
    }
    return current_state - nrof_states;
}

int bg_get_possible_states(BoardState state, BoardState *possible_states, uint8_t color,
        uint8_t dice[2]){
    /* Starting at the given state find all legal states with the current dice
     *
     * Uses two separate buffers for non-doubles to avoid overflow when
     * exploring both dice orderings.
     * Note: Using heap allocation to avoid stack overflow with large BG_MAX_STATES.
     */
    BoardState* states = static_cast<BoardState*>(calloc(BG_MAX_STATES, sizeof(BoardState)));
    BoardState* states_2nd_buf = static_cast<BoardState*>(calloc(BG_MAX_STATES, sizeof(BoardState)));
    int* points_used = static_cast<int*>(calloc(BG_MAX_STATES, sizeof(int)));
    int* points_used_2nd_buf = static_cast<int*>(calloc(BG_MAX_STATES, sizeof(int)));
    int current_state=1, current_state_2nd=0;
    int truncated = 0;  /* Track if buffer overflow occurred */

    states[0] = state;

    if(dice[0] == dice[1]){ // double throw, so play the same dice 4 times
        for(int i=0; i < 4; i++){
            current_state += bg_apply_dice(states, points_used, current_state,
                color, dice[0], &truncated);
        }
    }else{
        // first apply the first dice, then the second
        current_state += bg_apply_dice(states, points_used, current_state,
                color, dice[0], &truncated);
        current_state += bg_apply_dice(states, points_used, current_state,
                color, dice[1], &truncated);

        // Now first apply second dice then the first (using separate buffer)
        memset(points_used_2nd_buf, 0, sizeof(int)*BG_MAX_STATES);
        current_state_2nd = 1;
        states_2nd_buf[0] = state;
        current_state_2nd += bg_apply_dice(states_2nd_buf, points_used_2nd_buf,
                current_state_2nd, color, dice[1], &truncated);
        current_state_2nd += bg_apply_dice(states_2nd_buf, points_used_2nd_buf,
                current_state_2nd, color, dice[0], &truncated);
    }

    if (truncated) {
        fprintf(stderr, "WARNING: bg_get_possible_states buffer overflow - "
                "some legal moves may be missing (dice=%d,%d)\n", dice[0], dice[1]);
    }

    /* Find max points used across both buffers */
    int max_points_used = 0;
    for(int i=0; i < current_state; i++){
        if(points_used[i] > max_points_used){
            max_points_used = points_used[i];
        }
    }
    for(int i=0; i < current_state_2nd; i++){
        if(points_used_2nd_buf[i] > max_points_used){
            max_points_used = points_used_2nd_buf[i];
        }
    }

    /* Count states with max points used */
    int nrof_max_point_states=0;
    for(int i=0; i < current_state; i++){
        if(points_used[i] == max_points_used){
            nrof_max_point_states++;
        }
    }
    for(int i=0; i < current_state_2nd; i++){
        if(points_used_2nd_buf[i] == max_points_used){
            nrof_max_point_states++;
        }
    }

    /* Collect all states with max points used */
    BoardState *final_states = static_cast<BoardState*>(calloc(nrof_max_point_states, sizeof(BoardState)));
    int final_states_i = 0;
    for(int i=0; i < current_state; i++){
        if(points_used[i] == max_points_used){
           final_states[final_states_i] = states[i];
           final_states_i++;
        }
    }
    for(int i=0; i < current_state_2nd; i++){
        if(points_used_2nd_buf[i] == max_points_used){
           final_states[final_states_i] = states_2nd_buf[i];
           final_states_i++;
        }
    }

    /* Unique-ify the final_states array */
    uint64_t nrof_unique_elements;
    nrof_unique_elements = bg_unique_states(final_states, nrof_max_point_states);

    memcpy(possible_states, final_states, nrof_unique_elements*sizeof(BoardState));

    free(final_states);
    free(states);
    free(states_2nd_buf);
    free(points_used);
    free(points_used_2nd_buf);

    return nrof_unique_elements;
}

void bg_get_pips(BoardState state, uint8_t *pips, uint8_t *colors){
    uint8_t pip_color, nrof_stones;
    uint8_t s[16];
    std::memcpy(s, state.data, 16);

    uint32_t pip_colors = bg_extract_pip_colors(state);

    for(int i=0; i < 26; i++){
        if(i == 0){
            pip_color = BG_WHITE;
        }else if(i == 25){
            pip_color = BG_BLACK;
        }else{
            pip_color = (pip_colors >> (i-1)) & 0x1;
        }
        nrof_stones = (s[i/2] >> ((i%2)*4)) & 0xF;
        pips[i] = nrof_stones;
        colors[i] = pip_color;
    }
}

void bg_decode(BoardState state, BoardDecode *out){
    // One pip/color scan, then derive both borne-off counts in the same pass.
    // White checkers = white bar (pip 0) + board pips colored white; Black =
    // black bar (pip 25) + board pips colored black. Mirrors bg_checker_count.
    bg_get_pips(state, out->pips, out->colors);
    int white = out->pips[0];
    int black = out->pips[25];
    for (int p = 1; p <= 24; p++) {
        uint8_t n = out->pips[p];
        if (n == 0) continue;
        if (out->colors[p] == BG_WHITE) white += n;
        else black += n;
    }
    out->white_off = 15 - white;
    out->black_off = 15 - black;
    if (out->white_off < 0) out->white_off = 0;
    if (out->black_off < 0) out->black_off = 0;
}

void bg_decode_delta(const BoardDecode *parent, BoardState parent_s,
                     BoardState child_s, BoardDecode *out,
                     uint8_t *touched, int *n_touched){
    /*
     * Start from the parent decode and patch only the points that changed.
     * Changed points are found by XORing the packed parent/child states:
     *   - count nibbles live in bytes 0..12 (point p -> byte p/2, nibble p%2),
     *   - color bits live in bytes 13..15 (point p in [1,24] -> bit p-1).
     * A point is "changed" if its count nibble OR its color bit differs. The
     * XOR is a superset of the truly-changed points (a color flip on an empty
     * point is harmless: the feature-delta emit no-ops on count==0), so the
     * resulting decode is bit-identical to bg_decode(child_s).
     */
    *out = *parent;

    const uint8_t *ps = parent_s.data;
    const uint8_t *cs = child_s.data;

    bool changed[26];
    for (int i = 0; i < 26; i++) changed[i] = false;

    // Count-nibble diffs (points 0..25).
    for (int b = 0; b <= 12; b++) {
        uint8_t x = (uint8_t)(ps[b] ^ cs[b]);
        if (!x) continue;
        if (x & 0x0F) changed[2 * b] = true;
        if ((x & 0xF0) && (2 * b + 1) <= 25) changed[2 * b + 1] = true;
    }

    // Color-bit diffs (points 1..24).
    uint32_t ccol = (uint32_t)cs[13] | ((uint32_t)cs[14] << 8) | ((uint32_t)cs[15] << 16);
    uint32_t pcol = (uint32_t)ps[13] | ((uint32_t)ps[14] << 8) | ((uint32_t)ps[15] << 16);
    uint32_t cdiff = pcol ^ ccol;
    while (cdiff) {
        int bit = __builtin_ctz(cdiff);
        changed[bit + 1] = true;  // bit i -> board point i+1
        cdiff &= cdiff - 1;
    }

    int nt = 0;
    int white_change = 0, black_change = 0;  // change in on-board (incl bar) counts
    for (int p = 0; p <= 25; p++) {
        if (!changed[p]) continue;

        uint8_t old_count = parent->pips[p];
        uint8_t old_color = parent->colors[p];

        uint8_t new_count = (uint8_t)((cs[p / 2] >> ((p % 2) * 4)) & 0xF);
        uint8_t new_color;
        if (p == 0)       new_color = BG_WHITE;   // white bar
        else if (p == 25) new_color = BG_BLACK;   // black bar
        else              new_color = (uint8_t)((ccol >> (p - 1)) & 0x1);

        if (old_count) { if (old_color == BG_WHITE) white_change -= old_count; else black_change -= old_count; }
        if (new_count) { if (new_color == BG_WHITE) white_change += new_count; else black_change += new_count; }

        out->pips[p] = new_count;
        out->colors[p] = new_color;

        if (p >= 1 && p <= 24) touched[nt++] = (uint8_t)p;
    }

    // Borne-off = 15 - on-board count; derive incrementally from the parent's
    // (clamped) off-counts. On-board count never exceeds 15 for a legal board,
    // so this matches bg_decode's clamped 15-count exactly.
    out->white_off = parent->white_off - white_change;
    out->black_off = parent->black_off - black_change;
    if (out->white_off < 0) out->white_off = 0;
    if (out->black_off < 0) out->black_off = 0;

    *n_touched = nt;
}

int16_t bg_pip_count(BoardState state, uint8_t color){
    /* Sum of distance-to-bear-off over every checker of `color`.
     * Distance convention matches ef_prim_pip_count (the validated NNUE
     * feature): BG_WHITE travels toward point 0 so d = 25 - pos, BG_BLACK
     * toward point 25 so d = pos; both bars (pos 0 / 25) are a full 25 pips. */
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);
    int16_t count = 0;
    for (int pos = 0; pos < 26; pos++) {
        if (colors[pos] == color && pips[pos] > 0) {
            int d = (color == BG_WHITE) ? (25 - pos) : pos;
            count += (int16_t)(d * pips[pos]);
        }
    }
    return count;
}

int bg_checker_count(BoardState state, uint8_t color){
    /* Direct byte reads: bar nibble + board pips matching color bits */
    int count = 0;
    if (color == BG_WHITE) {
        count = state.data[0] & 0xF;
    } else {
        count = (state.data[12] >> 4) & 0xF;
    }
    uint32_t colors = (uint32_t)state.data[13] | ((uint32_t)state.data[14] << 8) |
                      ((uint32_t)state.data[15] << 16);
    for (int p = 1; p <= 24; p++) {
        if (((colors >> (p - 1)) & 1) == color) {
            count += (state.data[p / 2] >> ((p % 2) * 4)) & 0xF;
        }
    }
    return count;
}

int bg_is_game_over(BoardState state){
    /* White won: white bar empty AND no color bit set (no white checkers on board).
     * By invariant: color bit 1 → pip has white checkers, cleared when empty. */
    uint32_t colors = (uint32_t)state.data[13] | ((uint32_t)state.data[14] << 8) |
                      ((uint32_t)state.data[15] << 16);
    if ((state.data[0] & 0xF) == 0 && colors == 0) return 1;

    /* Black won: black bar empty AND no occupied pip has color bit 0 */
    if (((state.data[12] >> 4) & 0xF) != 0) return 0;
    for (int p = 1; p <= 24; p++) {
        if (((state.data[p / 2] >> ((p % 2) * 4)) & 0xF) > 0 &&
            !((colors >> (p - 1)) & 1)) {
            return 0;
        }
    }
    return 1;
}

int bg_get_winner(BoardState state){
    /* Returns the winner color, or -1 if game is not over */
    uint32_t colors = (uint32_t)state.data[13] | ((uint32_t)state.data[14] << 8) |
                      ((uint32_t)state.data[15] << 16);

    if ((state.data[0] & 0xF) == 0 && colors == 0) return BG_WHITE;

    if (((state.data[12] >> 4) & 0xF) != 0) return -1;
    for (int p = 1; p <= 24; p++) {
        if (((state.data[p / 2] >> ((p % 2) * 4)) & 0xF) > 0 &&
            !((colors >> (p - 1)) & 1)) {
            return -1;
        }
    }
    return BG_BLACK;
}

int bg_get_points_won(BoardState state, uint8_t winner_color){
    /*
     * Calculate points won based on final position:
     * - 1 point: single game (loser has borne off at least one checker)
     * - 2 points: gammon (loser hasn't borne off any checkers)
     * - 3 points: backgammon (gammon + loser has checkers on bar or in winner's home)
     */
    uint8_t loser_color = 1 - winner_color;
    uint32_t colors = (uint32_t)state.data[13] | ((uint32_t)state.data[14] << 8) |
                      ((uint32_t)state.data[15] << 16);

    /* Count loser's remaining checkers via direct byte reads */
    int loser_remaining = 0;
    int loser_bar = (loser_color == BG_WHITE) ? 0 : 25;
    int loser_on_bar = (state.data[loser_bar / 2] >> ((loser_bar % 2) * 4)) & 0xF;
    loser_remaining += loser_on_bar;

    for (int p = 1; p <= 24; p++) {
        if (((colors >> (p - 1)) & 1) == loser_color) {
            loser_remaining += (state.data[p / 2] >> ((p % 2) * 4)) & 0xF;
        }
    }

    if (loser_remaining < 15) return 1;

    /* Gammon confirmed. Check for backgammon: loser on bar or in winner's home */
    if (loser_on_bar > 0) return 3;

    /* Check loser's checkers in winner's home board (White=19-24, Black=1-6) */
    int home_start = (winner_color == BG_WHITE) ? 19 : 1;
    int home_end = home_start + 5;
    for (int p = home_start; p <= home_end; p++) {
        if (((colors >> (p - 1)) & 1) == loser_color &&
            ((state.data[p / 2] >> ((p % 2) * 4)) & 0xF) > 0) {
            return 3;
        }
    }

    return 2;
}


void bg_print(BoardState state){
    uint8_t pips[26];
    uint8_t colors[26];
    const char *color_codes[2] = {"xxxxxxxx", "0000000"};

    bg_get_pips(state, pips, colors);

    printf("--------------------------------\n");
    for(int i=1; i < 13; i++){
        int j=25-i;

        if(i == 7){ // print the bar
            printf("--------------------------------\n");
            printf("%2d: %-7.*s    |", 0, pips[0], color_codes[colors[0]]);
            printf("    %7.*s :%2d", pips[25], color_codes[colors[25]], 25);
            printf("\n");

            printf("--------------------------------\n");

        }

        printf("%2d: %-7.*s    |", i, pips[i], color_codes[colors[i]]);
        printf("    %7.*s :%2d", pips[j], color_codes[colors[j]], j);
        printf("\n");
    }
    printf("--------------------------------\n");
}
