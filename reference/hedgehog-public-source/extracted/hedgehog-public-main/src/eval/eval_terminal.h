// eval_terminal.h - Terminal position detection
//
// Checks if a position is a finished game (one side has all 15 borne off)
// and returns exact win/gammon/backgammon result.
//
// Separated from leaf_evaluators.h to avoid circular dependency with
// eval_endgame.h.

#ifndef EVAL_TERMINAL_H
#define EVAL_TERMINAL_H

#include "eval_types.h"
#include "../backgammon.h"

// Check if position is a finished game and return exact result.
// Returns 1 if terminal (result filled), 0 otherwise.
static inline int eval_terminal_position(BoardState state, uint8_t root_color, EvalResult* result) {
    int winner = bg_get_winner(state);
    if (winner < 0) return 0;

    int points = bg_get_points_won(state, (uint8_t)winner);
    // Exact terminal probabilities are nested-mode: equity must come from the
    // nested formula (a gammon win is worth 2, a backgammon 3), so tag NESTED
    // explicitly. The caller's EvalResult is often a fresh stack value, so a
    // missing tag would leave output_mode garbage and could spuriously trip the
    // SCALAR_EQUITY short-circuit in eval_equity/eval_flip.
    result->output_mode = NN_OUTPUT_MODE_NESTED;
    if (winner == (int)root_color) {
        result->win = 1.0f;
        result->gammon_win = (points >= 2) ? 1.0f : 0.0f;
        result->bg_win = (points >= 3) ? 1.0f : 0.0f;
        result->gammon_loss = 0.0f;
        result->bg_loss = 0.0f;
    } else {
        result->win = 0.0f;
        result->gammon_win = 0.0f;
        result->bg_win = 0.0f;
        result->gammon_loss = (points >= 2) ? 1.0f : 0.0f;
        result->bg_loss = (points >= 3) ? 1.0f : 0.0f;
    }
    // A finished game has no cube action left, so its per-unit cubeful value is
    // the signed points; an N-ply average over a C net's slot 5 sums this in.
    result->cubeful = (winner == (int)root_color) ? (float)points : -(float)points;
    return 1;
}

// Is a gammon already off the table for one side or both? A side that has
// borne off a checker can no longer be gammoned (bg_get_points_won scores 1).
static inline int eval_gammon_rule_applies(BoardState state) {
    return bg_checker_count(state, BG_WHITE) < 15 || bg_checker_count(state, BG_BLACK) < 15;
}

// A side that has borne off a checker cannot be gammoned, so zero the loss
// gammons of a side with a checker off and the win gammons against one. `r` is
// from `color`'s perspective. Exact and independent of whose turn it is, so it
// holds for any perspective a caller evaluates from. The network does not know
// it: its gammon heads extrapolate freely where it has never seen a position
// (five checkers on the bar behind ten borne off read as a 75% gammon). Win is
// left alone, since zeroing a nested gammon keeps gw <= win and gl <= 1 - win.
// Training targets get the same rule from clamp_impossible_outcomes_single()
// (training/game_result.hpp), clamped to the band floor rather than to zero.
// A SCALAR_EQUITY result carries one equity in `win` and no probabilities, so
// there is nothing to zero.
static inline void eval_zero_impossible_gammons(BoardState state, uint8_t color, EvalResult* r) {
    if (r->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return;
    if (bg_checker_count(state, color) < 15) {
        r->gammon_loss = 0.0f;
        r->bg_loss = 0.0f;
    }
    if (bg_checker_count(state, (uint8_t)(1 - color)) < 15) {
        r->gammon_win = 0.0f;
        r->bg_win = 0.0f;
    }
}

// The one bridge from a network's output vector to an inference EvalResult:
// the six-wide conversion (see eval_types.h) plus the rule above. Every
// inference leaf uses this rather than eval_result_from_output_wide_with_mode,
// so no surface reads a gammon the rules forbid. Training forwards do not: a
// loss gradient is taken against the raw head, and the rule reaches training
// through its targets instead.
static inline EvalResult eval_result_from_nn(const float output[6], unsigned char output_mode,
                                             BoardState state, uint8_t color) {
    EvalResult r = eval_result_from_output_wide_with_mode(output, output_mode);
    eval_zero_impossible_gammons(state, color, &r);
    return r;
}

#endif // EVAL_TERMINAL_H
