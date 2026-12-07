// eval_endgame.h - Endgame table evaluation helper
//
// Consolidates the endgame + gammon table lookup pattern used across
// eval and strategy files into a single function.

#ifndef EVAL_ENDGAME_H
#define EVAL_ENDGAME_H

#include "eval_types.h"
#include "eval_terminal.h"
#include "../endgame/endgame_table.h"
#include "../endgame/gammon_table.h"

// Reconcile an exact gammon pair with the win probability it has to sit inside.
//
// win must satisfy gammon_win <= win <= 1 - gammon_loss. Two independent clamps
// in sequence cannot deliver that: raising win to gammon_win and then lowering
// it to 1 - gammon_loss leaves gammon_win > win exactly as it was, so whenever
// both fire the second silently undoes the first.
//
// The band is empty when the two exact values sum past 1, which the table does
// not rule out (they are computed by independent convolutions and the win
// estimate they are being fitted to comes from elsewhere). Neither value can be
// trusted whole in that case, so the excess is split evenly between them - the
// smallest correction that makes the band non-empty - and win lands on the
// single point that remains. BG follows its gammon down.
static inline void eval_reconcile_win_with_gammons(EvalResult* r)
{
    const float excess = r->gammon_win + r->gammon_loss - 1.0f;
    if (excess > 0.0f) {
        r->gammon_win -= excess * 0.5f;
        r->gammon_loss -= excess * 0.5f;
    }
    if (r->win < r->gammon_win)
        r->win = r->gammon_win;
    if (r->win > 1.0f - r->gammon_loss)
        r->win = 1.0f - r->gammon_loss;
    if (r->bg_win > r->gammon_win)
        r->bg_win = r->gammon_win;
    if (r->bg_loss > r->gammon_loss)
        r->bg_loss = r->gammon_loss;
}

// Try to evaluate a position using endgame tables.
// Returns 1 if tables are applicable (result is filled), 0 otherwise.
static inline int eval_endgame_tables(
    const EndgameTable* endgame_table,
    const GammonTable* gammon_table,
    BoardState state, uint8_t color,
    EvalResult* result)
{
    // Check terminal position FIRST (one side has all 15 borne off)
    if (eval_terminal_position(state, color, result))
        return 1;

    if (!endgame_table || !endgame_table_applicable(endgame_table, state))
        return 0;

    // The win table carries no gammon/BG information - endgame_table_eval()
    // hardcodes those four fields to 0 - so claiming a position we cannot fill
    // in would report "gammon impossible" and, because this helper short-circuits
    // the NN entirely, silently discard the caller's estimate. Only claim it when
    // gammon is genuinely off the table (both sides have borne off, which is what
    // endgame_table_applicable_for_training() tests) or when the gammon table
    // covers the position. Otherwise decline and let the NN answer.
    //
    // This is reachable in normal operation: the win table is small and is
    // generated on demand, while the gammon table needs a 750 MB file that is
    // deliberately not generated on demand (see gammon_table_create).
    const int gammon_impossible =
        endgame_table_applicable_for_training(endgame_table, state, nullptr, nullptr);
    const int gammon_covered =
        gammon_table && gammon_table_applicable(gammon_table, state);

    if (!gammon_impossible && !gammon_covered)
        return 0;  // *result deliberately left untouched

    *result = endgame_table_eval(endgame_table, state, color);

    if (gammon_covered) {
        gammon_table_eval(gammon_table, state, color,
                          &result->gammon_win, &result->gammon_loss);
        gammon_table_eval_bg(gammon_table, state, color,
                             &result->bg_win, &result->bg_loss);

        // Enforce nested constraints against endgame table win
        eval_reconcile_win_with_gammons(result);
    }
    return 1;
}

// Is it safe to answer this whole set of sibling successors from the tables?
//
// eval_endgame_tables() answers one position, and hoisting it above a search is
// how a tool reaches an exact bearoff value at any ply: the search itself only
// consults the tables at interior nodes, so internal depth 1 has no site to fire
// from and internal depth 0 has no search at all. But a tool ranking moves calls
// that evaluation once per successor, and eligibility can split a successor set.
// From a position where the opponent has borne off and we have not, the move
// that bears a checker off is covered by the tables and its siblings are not.
// Answering only that one exactly compares an exact value against an estimated
// one, and the network is uniformly optimistic in this class, so the estimated
// siblings win on a bias the exact one no longer shares.
//
// Measured (tools/probe_boundary_mixing.cpp, browser model, internal depth 1,
// 4,000 self-play games, with exact gammons from the first-bearoff database as
// the oracle): on the 1.5% of non-forced decisions whose successor set is split,
// hoisting costs 0.0034 of mean equity against 0.0006 for leaving the tables
// alone, and loses the disagreement 542 times against 34. On the 6.6% whose
// successor set is covered whole it removes the loss outright, 0.0021 to 0.
//
// So: hoist freely for a value query, which has no siblings to be inconsistent
// with, and for a set of successors only when this returns true.
static inline int endgame_covers_every(
    const EndgameTable* endgame_table,
    const GammonTable* gammon_table,
    const BoardState* successors, int count, uint8_t color)
{
    if (!endgame_table || count <= 0)
        return 0;
    for (int i = 0; i < count; i++) {
        EvalResult scratch;
        if (!eval_endgame_tables(endgame_table, gammon_table, successors[i], color, &scratch))
            return 0;
    }
    return 1;
}

// Overlay exact gammon/BG probabilities from gammon table onto an existing result.
// Used when endgame table doesn't apply but gammon table does.
// Returns 1 if overlay was applied, 0 otherwise.
static inline int eval_gammon_table_overlay(
    const GammonTable* gammon_table,
    BoardState state, uint8_t color,
    EvalResult* result)
{
    // SCALAR_EQUITY (equity-mode) results carry a single scalar in
    // result->win; the other four fields are unused. Overlaying nested gammon/BG
    // probabilities onto them corrupts the result (eval L3). Skip.
    if (result->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY)
        return 0;
    if (!gammon_table || !gammon_table_applicable(gammon_table, state))
        return 0;

    // Masked variants only overwrite a direction when its finishing side has an
    // exact finish-all-15 distribution: the 6-pip bearoff table when that side is
    // fully home, the lagger table when it has a few checkers outside. Deeper
    // than the lagger table reaches, the direction is left at the caller's
    // NN/search estimate. The gate used to be "fully home" outright, because the
    // alternative was dumping the outer checkers onto the 6-point and charging
    // zero rolls for the journey, which over-predicted gammon by up to +0.43.
    // The lagger table replaces that guess with a computation, so the gate now
    // narrows to what no table covers rather than to what the 6-pip table does.
    uint8_t gm = gammon_table_eval_masked(gammon_table, state, color,
                                          &result->gammon_win, &result->gammon_loss);
    uint8_t bm = gammon_table_eval_bg_masked(gammon_table, state, color,
                                             &result->bg_win, &result->bg_loss);
    if (!gm && !bm)
        return 0;  // nothing reliable here — leave the NN/search result untouched

    // Enforce nested constraints: exact table gammon values may exceed the
    // NN/search win estimate, creating targets that violate gammon_win <= win.
    // In nested mode the network cannot represent gammon_win > win (p[1]=r[0]*r[1] <= r[0]),
    // so these targets create conflicting gradients that destabilize training.
    // Trust the exact table values and adjust win accordingly.
    eval_reconcile_win_with_gammons(result);

    return 1;
}

// Overlay exact BG probabilities onto NN result.
// Broader applicability than eval_gammon_table_overlay:
// applies when one side is fully in home board and other has zone checkers.
// Also enforces consistency: bg_loss <= gammon_loss, bg_win <= gammon_win.
static inline int eval_bg_only_overlay(
    const GammonTable* gammon_table,
    BoardState state, uint8_t color,
    EvalResult* result)
{
    // SCALAR_EQUITY results have no probability fields to overlay (see
    // eval_gammon_table_overlay).
    if (result->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY)
        return 0;
    if (!gammon_table || !gammon_table_bg_overlay_applicable(gammon_table, state))
        return 0;

    float bg_win, bg_loss;
    if (!gammon_table_eval_bg_only(gammon_table, state, color, &bg_win, &bg_loss))
        return 0;

    result->bg_win = bg_win;
    result->bg_loss = bg_loss;

    // Enforce consistency: can't have BG without gammon
    if (result->bg_loss > result->gammon_loss)
        result->gammon_loss = result->bg_loss;
    if (result->bg_win > result->gammon_win)
        result->gammon_win = result->bg_win;

    // Enforce nested constraints against win
    if (result->gammon_win > result->win)
        result->win = result->gammon_win;
    if (result->gammon_loss > 1.0f - result->win)
        result->win = 1.0f - result->gammon_loss;

    return 1;
}

// Inject exact endgame/gammon DB values into a TRAINING TARGET.
//
// Single source of truth for how the ENSEMBLE training pipeline (self-play TD
// targets in self_play_ensemble.hpp and supervised targets in
// generate_supervised_ensemble.hpp) folds the exact tables into its targets.
// It mirrors the single-network logic in td_learning.cpp (Tier 1/2/3) — keep
// the two in sync.
//
//   Tier 1 (endgame win DB): when the bearoff table applies *for training*
//     (both sides have borne off >=1 checker, so gammon/backgammon are
//     impossible), the win probability is known exactly and gammon/bg are
//     exactly 0. The exact win fully replaces the NN/search estimate. Zeroing
//     gammon/bg does NOT suppress learning signal here — gammon is genuinely
//     impossible in this regime.
//   Tier 2/3 (gammon/bg DB): otherwise overlay exact gammon/bg probabilities
//     onto *result, leaving the caller's win estimate (adjusted for the nested
//     gammon<=win constraint by the overlay helpers).
//
// *result must already hold the caller's NN/search EvalResult on entry (other
// fields, e.g. output_mode, are preserved).
// Returns: 2 if the endgame-win tier was applied, 1 if only a gammon/bg overlay
// was applied, 0 if nothing applied.
static inline int eval_endgame_training_overlay(
    const EndgameTable* endgame_table,
    const GammonTable* gammon_table,
    BoardState state, uint8_t color,
    EvalResult* result)
{
    // SCALAR_EQUITY targets hold a single equity scalar in result->win; folding
    // exact win/gammon/bg probabilities into them corrupts the target (N3).
    if (result->output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY)
        return 0;
    if (endgame_table &&
        endgame_table_applicable_for_training(endgame_table, state, nullptr, nullptr)) {
        EvalResult eg = endgame_table_eval(endgame_table, state, color);
        result->win         = eg.win;
        result->gammon_win  = 0.0f;
        result->bg_win      = 0.0f;
        result->gammon_loss = 0.0f;
        result->bg_loss     = 0.0f;
        return 2;
    }

    int overlaid = eval_gammon_table_overlay(gammon_table, state, color, result);
    overlaid    |= eval_bg_only_overlay(gammon_table, state, color, result);
    return overlaid ? 1 : 0;
}

#endif // EVAL_ENDGAME_H
