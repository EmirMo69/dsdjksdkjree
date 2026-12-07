// equity_util.h - Unified equity computation for backgammon
//
// This header provides correct equity computation for the neural network's
// NESTED probability representation.
//
// NN Output Representation (NESTED/CONDITIONAL):
//   output[0] = P(any win)           - includes gammon and backgammon wins
//   output[1] = P(gammon win)        - includes backgammon wins
//   output[2] = P(backgammon win)
//   output[3] = P(gammon loss)       - includes backgammon losses
//   output[4] = P(backgammon loss)
//
// These satisfy: bg_win <= gammon_win <= win, bg_loss <= gammon_loss <= 1-win
//
// Point Values (money game, no cube):
//   Single win:      +1 point
//   Gammon win:      +2 points
//   Backgammon win:  +3 points
//   Single loss:     -1 point
//   Gammon loss:     -2 points
//   Backgammon loss: -3 points

#ifndef EQUITY_UTIL_H
#define EQUITY_UTIL_H

#include "eval_types.h"  /* for NN_OUTPUT_MODE_* */

#ifdef __cplusplus
extern "C" {
#endif

// Compute equity from nested probability outputs (5 floats from NN)
//
// Derivation for nested probabilities:
//   P(single win only)       = win - gammon_win
//   P(gammon win, not bg)    = gammon_win - bg_win
//   P(backgammon win)        = bg_win
//   P(single loss only)      = (1 - win) - gammon_loss
//   P(gammon loss, not bg)   = gammon_loss - bg_loss
//   P(backgammon loss)       = bg_loss
//
// Equity = 1*(win - gwin) + 2*(gwin - bgwin) + 3*bgwin
//        - 1*((1-win) - gloss) - 2*(gloss - bgloss) - 3*bgloss
//
// Simplifies to: 2*win + gwin + bgwin - 1 - gloss - bgloss
//
static inline float equity_from_nested(
    float win,          // P(any win)
    float gammon_win,   // P(gammon win including bg)
    float bg_win,       // P(backgammon win)
    float gammon_loss,  // P(gammon loss including bg)
    float bg_loss       // P(backgammon loss)
) {
    return 2.0f * win + gammon_win + bg_win - 1.0f - gammon_loss - bg_loss;
}

// Compute equity directly from NN output array.
// Assumes NESTED probability layout; for SCALAR_EQUITY use
// equity_from_nn_output_with_mode() to short-circuit to output[0].
static inline float equity_from_nn_output(const float output[5]) {
    return equity_from_nested(output[0], output[1], output[2], output[3], output[4]);
}

// Mode-aware variant: short-circuits for SCALAR_EQUITY (equity-mode
// models, where output[0] is a per-unit equity scalar and output[1..4]=0).
// All other modes use the nested-probability equity formula.
static inline float equity_from_nn_output_with_mode(const float output[5], unsigned char output_mode) {
    if (output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) return output[0];
    return equity_from_nested(output[0], output[1], output[2], output[3], output[4]);
}

/*
 * Match-aware equity calculation using adjusted gammon/backgammon values.
 *
 * In money game, the equity formula is:
 *   E = (win - gwin)*1 + (gwin - bgwin)*2 + bgwin*3
 *     - (loss - gloss)*1 - (gloss - bgloss)*2 - bgloss*3
 *   Simplified: 2*win + gwin + bgwin - 1 - gloss - bgloss
 *
 * In match play, gammon and backgammon values are adjusted by MET:
 *   gammon_win_value (gv_w) = relative value of extra gammon point for wins
 *   backgammon_win_value (bv_w) = relative value of extra bg point for wins
 *   gammon_loss_value (gv_l) = relative value of extra gammon point for losses
 *   backgammon_loss_value (bv_l) = relative value of extra bg point for losses
 *
 * The match-adjusted equity formula becomes:
 *   E = (win - gwin)*1 + (gwin - bgwin)*(1 + gv_w) + bgwin*(1 + gv_w + bv_w)
 *     - (loss - gloss)*1 - (gloss - bgloss)*(1 + gv_l) - bgloss*(1 + gv_l + bv_l)
 *
 * Expanding:
 *   Win side:  win - gwin + gwin + gv_w*gwin - bgwin - gv_w*bgwin
 *            + bgwin + gv_w*bgwin + bv_w*bgwin
 *            = win + gv_w*gwin + bv_w*bgwin
 *
 *   Loss side: loss - gloss + gloss + gv_l*gloss - bgloss - gv_l*bgloss
 *            + bgloss + gv_l*bgloss + bv_l*bgloss
 *            = loss + gv_l*gloss + bv_l*bgloss
 *            = (1-win) + gv_l*gloss + bv_l*bgloss
 *
 *   E = win + gv_w*gwin + bv_w*bgwin - (1-win) - gv_l*gloss - bv_l*bgloss
 *     = 2*win - 1 + gv_w*gwin + bv_w*bgwin - gv_l*gloss - bv_l*bgloss
 *
 * @param win P(any win)
 * @param gammon_win P(gammon win including bg)
 * @param bg_win P(backgammon win)
 * @param gammon_loss P(gammon loss including bg)
 * @param bg_loss P(backgammon loss)
 * @param gammon_win_value Relative value of gammon wins (0-1, from MET)
 * @param bg_win_value Relative extra value of backgammon wins (0-1, from MET)
 * @param gammon_loss_value Relative value of gammon losses (0-1, from MET)
 * @param bg_loss_value Relative extra value of backgammon losses (0-1, from MET)
 * @return Match-adjusted equity
 */
static inline float equity_from_nested_match(
    float win,
    float gammon_win,
    float bg_win,
    float gammon_loss,
    float bg_loss,
    float gammon_win_value,
    float bg_win_value,
    float gammon_loss_value,
    float bg_loss_value
) {
    return 2.0f * win - 1.0f
         + gammon_win_value * gammon_win
         + bg_win_value * bg_win
         - gammon_loss_value * gammon_loss
         - bg_loss_value * bg_loss;
}

#ifdef __cplusplus
}
#endif

#endif // EQUITY_UTIL_H
