/*
 * A board contains 24+2 pips and on each pip there can be up to 15 stones, so
 * we can pack each pip state into a 4-bit value, needing 4*(24+2)=104 bits to
 * store the board state. For each pip we also store if the pip is occupied by
 * white (0) or black (1) stones, which takes 24 bits. Thus in total we need
 * 104+24 = 128 bits to store the state of a backgammon board.
 *
 * |     0 - 103       |  104 - 127 |
 *   #stones per pip      pip b/w
 *
 * 0  -> bar white
 * 25 -> bar black
 *
 * 1 - 6    -> home board black
 * 24 - 19  -> home board white
 *
 * Note that this does not include the doubling cube or the dice, or whose turn
 * it is.
 *
 * We have a couple of methods we can apply to a board
 *
 * bg_move(state, positions[4], dice[4]) -> state
 * bg_get_possible_states(state, dice[4], states) -> nrof_states
 *
 * The 104 least significant bits are used for the stones, while bits 104-128 are
 * used for the black/white state
 */

#ifndef BACKGAMMON_HPP
#define BACKGAMMON_HPP

#include <cstdio>
#include <cstdint>
#include <cstring>
#include "bg_simd.hpp"

// Use the ogx namespace BoardState type
using BoardState = ogx::BoardState;

#define INVALID_STATE ogx::BG_INVALID_STATE()

#define BG_BLACK 0
#define BG_WHITE 1

#define BG_MAX_STATES 20000

#ifdef __cplusplus
extern "C" {
#endif

void print128(BoardState word);
BoardState bg_set_state(uint8_t white[15], uint8_t black[15]);
BoardState bg_initial_state();
uint32_t bit_zip(uint32_t x);
uint32_t bg_extract_occupied_pips(BoardState state, uint8_t min_stones);
uint32_t bg_extract_pip_colors(BoardState state);
uint32_t bg_extract_blocked_pips(BoardState state, uint8_t color, uint8_t min_stones);
int bg_canmove(BoardState state, uint8_t color, uint8_t position, uint8_t dice);
BoardState bg_move(BoardState state, uint8_t color, uint8_t position_from, uint8_t position_to);
void bg_get_pips(BoardState state, uint8_t *pips, uint8_t *colors);

// Single-pass board decode shared across a search node's consumers (board
// accumulator delta, expert feature extraction, ensemble routing). Holds the
// raw pip/color arrays plus BOTH borne-off counts so one decode serves both
// perspectives; the consumer picks ours/opp by perspective. Borne-off is
// 15 - bg_checker_count(color), clamped to >= 0 (matching existing call sites).
typedef struct {
    uint8_t pips[26];
    uint8_t colors[26];
    int white_off;
    int black_off;
} BoardDecode;

void bg_decode(BoardState state, BoardDecode *out);

// Move-driven decode: build the child decode from the (cached) parent decode by
// touching only the board points that actually changed, instead of a full
// bg_get_pips scan of the child. Finds changed points via a 128-bit XOR of the
// parent vs child packed states (count-nibble + color-bit diffs), patches those
// points (and both borne-off counts) into `out` from `parent`, and returns the
// list of changed BOARD points in [1,24] in `touched` (ascending), with the
// count in `*n_touched`. Bar points (0,25) and off-counts are updated in `out`
// but are handled by the caller's delta bar/borne-off blocks, so they are not
// listed in `touched`. `parent` must be the decode of `parent_s`.
void bg_decode_delta(const BoardDecode *parent, BoardState parent_s,
                     BoardState child_s, BoardDecode *out,
                     uint8_t *touched, int *n_touched);

void bg_print(BoardState state);
int bg_get_possible_moves(BoardState state, uint8_t color, uint8_t dice, uint8_t *positions_from);
int bg_apply_dice(BoardState *states, int* points_used, int nrof_states, uint8_t color, uint8_t dice, int* truncated);
int bg_get_possible_states(BoardState state, BoardState *possible_states, uint8_t color, uint8_t dice[2]);
uint64_t bg_unique_states(BoardState *states, uint64_t nrof_states);
int16_t bg_pip_count(BoardState state, uint8_t color);
int bg_checker_count(BoardState state, uint8_t color);
int bg_is_game_over(BoardState state);
int bg_get_winner(BoardState state);
int bg_get_points_won(BoardState state, uint8_t winner_color);
int cmp_BoardState(const void* y, const void* x);

#ifdef __cplusplus
}
#endif

#endif // BACKGAMMON_HPP
