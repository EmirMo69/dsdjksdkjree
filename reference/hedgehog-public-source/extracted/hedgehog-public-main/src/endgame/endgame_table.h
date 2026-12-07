/*
 * endgame_table.h - Endgame table ABI for OGX backgammon engine
 *
 * This is the high-level interface for exact endgame (bearoff) position
 * evaluation. The public engine ships a no-op stub implementation; a
 * caller can replace the stub with a real bearoff-table backend that
 * satisfies this ABI.
 *
 * Supports configurable pip counts from 6 to 15.
 */

#ifndef ENDGAME_TABLE_H
#define ENDGAME_TABLE_H

/*
 * Progress callback type for bearoff DB generation. The stub implementation
 * never invokes it; a real backend may report progress through this callback.
 */
typedef void (*BearoffProgressCallback)(int percent, void* user_data);

/* Opaque here: only a real bearoff backend defines it. */
typedef struct BearoffDatabase BearoffDatabase;
#include "../eval/eval_types.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * Forward declaration of BoardState.
 * This header is C-compatible but BoardState is defined in backgammon.hpp.
 * Include backgammon.hpp in the implementation file.
 */
#ifdef __cplusplus
#include "../backgammon.hpp"
#else
/* For C code: BoardState is a 128-bit type (two 64-bit values) */
typedef struct { uint64_t lo; uint64_t hi; } BoardState;
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque endgame table structure */
typedef struct EndgameTable EndgameTable;

/*
 * Create or load an endgame table with specified pip coverage.
 *
 * @param cache_path Path to cache file. If file exists with matching config, load from cache.
 *                   If NULL or file doesn't exist/match, generate table.
 * @param pips Number of pip points to cover (6-15). Use 6 for standard home board only.
 * @param progress_callback Optional callback for generation progress (0-100). May be NULL.
 * @param user_data User data passed to progress callback.
 * @return Pointer to EndgameTable, or NULL on failure.
 */
EndgameTable* endgame_table_create_ex(const char* cache_path, int pips,
                                       BearoffProgressCallback progress_callback,
                                       void* user_data);

/*
 * Create or load an endgame table with default 6-pip configuration.
 * Convenience wrapper around endgame_table_create_ex.
 *
 * @param cache_path Path to cache file. If file exists, load from cache.
 *                   If NULL or file doesn't exist, generate table.
 * @return Pointer to EndgameTable, or NULL on failure.
 */
EndgameTable* endgame_table_create(const char* cache_path);

/*
 * Free an endgame table.
 *
 * @param et EndgameTable to free (may be NULL).
 */
void endgame_table_free(EndgameTable* et);

/*
 * Get the pip count configured for this endgame table.
 *
 * @param et EndgameTable (must not be NULL).
 * @return Pip count (6-15).
 */
int endgame_table_get_pips(const EndgameTable* et);

/*
 * The one-sided bearoff database behind this table, or NULL.
 *
 * Exposed for the one-sided ranking device (src/endgame/race_finish_order.hpp),
 * which needs a position's whole rolls-to-finish DISTRIBUTION rather than the
 * mutual win probability every other consumer here asks for. The table's own API
 * is deliberately all-or-nothing on the mutual race class, and that is exactly
 * what makes it decline a position where one side is a solved bearoff and the
 * other still has a straggler. Read-only: a loaded database may be a shared
 * PROT_READ mapping.
 */
const BearoffDatabase* endgame_table_db(const EndgameTable* et);

/*
 * Check if a position is applicable for endgame table lookup.
 *
 * A position is applicable if it is a non-contact bearoff position
 * where all checkers are within the table's pip range:
 * - No checkers on either bar
 * - No checkers outside the table's coverage area
 * - White's checkers only on points (25-pips) to 24 or borne off
 * - Black's checkers only on points 1 to pips or borne off
 *
 * @param et EndgameTable (must not be NULL).
 * @param state Board position to check.
 * @return true if position can be evaluated by endgame table.
 */
bool endgame_table_applicable(const EndgameTable* et, BoardState state);

/*
 * Get exact evaluation for a non-contact bearoff position.
 *
 * @param et EndgameTable (must not be NULL).
 * @param state Board position (must be applicable per endgame_table_applicable).
 * @param to_move Player to move: BG_WHITE (1) or BG_BLACK (0).
 * @return EvalResult with win probability from perspective of to_move.
 *         Phase 1: gammon_win, gammon_loss, bg_win, bg_loss are all 0.
 */
EvalResult endgame_table_eval(const EndgameTable* et, BoardState state, uint8_t to_move);

/*
 * Get raw win probability for a bearoff position.
 *
 * @param et EndgameTable (must not be NULL).
 * @param idx_a Bearoff index for player A.
 * @param idx_b Bearoff index for player B.
 * @param a_moves_first true if player A moves first.
 * @return Probability that player A wins the race.
 */
float endgame_table_win_prob(const EndgameTable* et, uint32_t idx_a, uint32_t idx_b, bool a_moves_first);

/*
 * Check if a position is applicable for endgame table use in training.
 *
 * This is stricter than endgame_table_applicable() - it also requires that
 * gammon/backgammon is no longer possible (both sides have borne off at least
 * one checker).
 *
 * Uses fast bit-mask operations for performance.
 *
 * @param et EndgameTable (must not be NULL).
 * @param state Board position to check.
 * @param white_borne_off Output: number of white checkers borne off (may be NULL).
 * @param black_borne_off Output: number of black checkers borne off (may be NULL).
 * @return true if position can be evaluated by endgame table for training.
 */
bool endgame_table_applicable_for_training(const EndgameTable* et, BoardState state,
                                           uint8_t* white_borne_off, uint8_t* black_borne_off);

#ifdef __cplusplus
}
#endif

#endif /* ENDGAME_TABLE_H */
