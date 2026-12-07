/*
 * Compatibility header for C code that still uses backgammon.h
 *
 * This header provides the same interface as the old backgammon.h
 * by forwarding to the new C++ implementation.
 */

#ifndef BACKGAMMON_H
#define BACKGAMMON_H

#ifdef __cplusplus
#include "backgammon.hpp"
/* BoardState is defined in backgammon.hpp */
#else
/* Pure C code needs the type definitions */
#include <stdint.h>

/* Board state: 128 bits as a struct for C compatibility */
typedef struct alignas(16) {
    uint8_t data[16];
} BoardState;

#define BG_BLACK 0
#define BG_WHITE 1
#define BG_MAX_STATES 20000

/* Forward declarations for C code */
void print128(BoardState word);
BoardState bg_set_state(uint8_t white[15], uint8_t black[15]);
BoardState bg_initial_state(void);
uint32_t bit_zip(uint32_t x);
uint32_t bg_extract_occupied_pips(BoardState state, uint8_t min_stones);
uint32_t bg_extract_pip_colors(BoardState state);
uint32_t bg_extract_blocked_pips(BoardState state, uint8_t color, uint8_t min_stones);
int bg_canmove(BoardState state, uint8_t color, uint8_t position, uint8_t dice);
BoardState bg_move(BoardState state, uint8_t color, uint8_t position_from, uint8_t position_to);
void bg_get_pips(BoardState state, uint8_t *pips, uint8_t *colors);

/* Single-pass board decode (see backgammon.hpp for full doc) */
typedef struct {
    uint8_t pips[26];
    uint8_t colors[26];
    int white_off;
    int black_off;
} BoardDecode;
void bg_decode(BoardState state, BoardDecode *out);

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

#endif /* __cplusplus */

#endif /* BACKGAMMON_H */
