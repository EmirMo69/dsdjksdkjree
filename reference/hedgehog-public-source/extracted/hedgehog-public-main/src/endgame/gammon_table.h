/*
 * gammon_table.h - High-level API for gammon/backgammon probability computation
 *
 * This module wraps the first bearoff and BG escape tables to provide exact
 * gammon and backgammon probabilities for non-contact positions where a gammon
 * is still possible. The first-bearoff half is read from disk; the BG escape
 * half is solved here at create(), which is why only one path is required.
 *
 * Usage:
 *   GammonTable* gt = gammon_table_create("/path/to/first_bearoff.bin", NULL);
 *   if (gt && gammon_table_applicable(gt, state)) {
 *       float gw, gl, bgw, bgl;
 *       gammon_table_eval(gt, state, to_move, &gw, &gl);
 *       gammon_table_eval_bg(gt, state, to_move, &bgw, &bgl);
 *   }
 *   gammon_table_free(gt);
 *
 * The table is applicable when:
 *   - Position is non-contact (bars empty, no opposing checkers in contact)
 *   - At least one player has NOT borne off any checker (gammon is possible)
 *   - Outer checkers are within table coverage (limit set by the backend)
 *
 * "Exact" here means exact under the two clocks' own policies, which are fewest
 * expected rolls and are not the gammon-optimal ones. Phase 3c of
 * docs/plans/RACE_JOIN_AND_REAL_RULES_BEAROFF.md measured what that costs
 * against an exact two-sided gammon-maximising recursion
 * (docs/analysis/race_policy_gap_gammon_2026-09-15.md): 3e-05 while the
 * FINISHER is inside its home board, 1.6e-03 to 1.8e-03 once it has two
 * checkers outside, and a one-way UNDERSTATEMENT rather than noise. How far out
 * the loser sits does not move it. Ranking a sibling set with it costs 1e-20 to
 * 3e-08, so the gap matters to a value that is read, such as a cube decision,
 * and not to a play that is chosen.
 */

#ifndef GAMMON_TABLE_H
#define GAMMON_TABLE_H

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

/*
 * Opaque gammon table structure.
 */
typedef struct GammonTable GammonTable;

/*
 * Default cache for the 6-pip homeboard bearoff database, matching the path
 * endgame_table_create() is given by every tool that loads one. The same file
 * serves both, so the second reader gets it for free.
 */
#define GAMMON_TABLE_DEFAULT_BEAROFF6_PATH "bearoff.bin"

/*
 * Default finish-all-with-laggers database. OPTIONAL: absent, a direction whose
 * finisher has checkers outside its home board has no exact finish-all
 * distribution and stays unreliable, which is how the table behaved before this
 * file existed. Present, those directions become exact up to the lagger count
 * the file was built for.
 *
 * Pass "" to gammon_table_create_ex() to decline it explicitly.
 *
 * NULL selects the DEEPEST rung present rather than one fixed name, because a
 * rung is a separate file and a fleet is upgraded one host at a time: a box that
 * has only lagger_2.bin must keep answering exactly as it did, not lose its
 * table because a deeper one was named. The candidates are tried deepest first
 * and the first that loads wins; `summary.tables.laggers` then says which rung
 * answered, so two hosts on different rungs are told apart by their stamp rather
 * than by their numbers. A caller naming a path explicitly gets that path.
 */
#define GAMMON_TABLE_DEFAULT_LAGGER_PATH "data/lagger_2.bin"
#define GAMMON_TABLE_LAGGER_CANDIDATES \
    { "data/lagger_4.bin", "data/lagger_3.bin", GAMMON_TABLE_DEFAULT_LAGGER_PATH }

/*
 * Create a gammon table from precomputed databases.
 *
 * The first-bearoff database is NOT generated on demand: it is 750 MB and takes
 * minutes, so a missing or unreadable file returns NULL rather than stalling the
 * process. Callers must treat the table as optional - every consumer in
 * eval_endgame.h already skips a NULL table and keeps its NN/search estimate.
 *
 * @param first_bearoff_path Path to first bearoff database (required, must exist)
 * @param bg_escape_path IGNORED since 2026-08-07. The BG escape values are
 *                       solved in memory at create() - 924 states, about 20 ms,
 *                       next to a first-bearoff table of 750 MB - so there is no
 *                       longer a file to name. The parameter stays only because
 *                       src/wasm/endgame_stub.cpp declares the same signature;
 *                       pass NULL. Backgammon probabilities are now always
 *                       available, where passing NULL used to decline them.
 * @return Allocated table, or NULL on failure
 */
GammonTable* gammon_table_create(const char* first_bearoff_path, const char* bg_escape_path);

/*
 * As gammon_table_create(), with the homeboard bearoff cache named explicitly.
 *
 * The 6-pip database is identical for every caller, and generating it costs
 * seconds of CPU on every process start - which is what this table did until
 * 2026-07-30, while the very same file sat on disk for endgame_table_create().
 * A missing or unreadable cache still generates (and saves) it, so the only
 * thing a bad path costs is the old behaviour.
 *
 * @param bearoff6_path Cache for the 6-pip homeboard database; NULL selects
 *                      GAMMON_TABLE_DEFAULT_BEAROFF6_PATH.
 * @param lagger_path   Finish-all-with-laggers database; NULL selects
 *                      GAMMON_TABLE_DEFAULT_LAGGER_PATH, "" declines it. Unlike
 *                      the 6-pip cache this is never generated on demand: it is
 *                      over a gigabyte, and a missing file only costs coverage.
 */
GammonTable* gammon_table_create_ex(const char* first_bearoff_path,
                                    const char* bg_escape_path,
                                    const char* bearoff6_path,
                                    const char* lagger_path);

/*
 * Free a gammon table.
 *
 * @param gt Table to free (may be NULL)
 */
void gammon_table_free(GammonTable* gt);

/*
 * Check if gammon table is applicable for a position.
 *
 * Returns true when:
 *   - Position is non-contact (bars empty, middle section empty)
 *   - At least one player has NOT borne off any checker (gammon possible)
 *   - Both players' outer checkers are within table coverage
 *
 * @param gt Gammon table
 * @param state Board state to check
 * @return true if gammon table can evaluate this position
 */
bool gammon_table_applicable(const GammonTable* gt, BoardState state);

/*
 * Compute gammon probabilities for a position.
 *
 * Gammon probability = P(player finishes all checkers before opponent bears off any)
 *
 * @param gt Gammon table
 * @param state Board state
 * @param to_move Player to move (BG_WHITE or BG_BLACK)
 * @param gammon_win Output: P(to_move wins a gammon)
 * @param gammon_loss Output: P(to_move loses a gammon)
 * @return true on success, false if position not applicable
 */
bool gammon_table_eval(const GammonTable* gt, BoardState state, uint8_t to_move,
                       float* gammon_win, float* gammon_loss);

/*
 * Like gammon_table_eval, but with per-direction gating and a reliability mask.
 * A gammon direction is EXACT when its finishing side has a tabulated
 * finish-all-15 distribution: from the 6-pip bearoff DB when that side is
 * entirely in its home board, and from the lagger DB when it has up to
 * `gammon_table_max_laggers()` checkers outside it. Deeper than that no table
 * knows how long the finisher takes, and the direction is UNRELIABLE.
 *
 * Does NOT pre-zero the outputs: *gammon_win / *gammon_loss are overwritten only
 * for reliable directions, so callers should pass in their own estimate and keep
 * it for the unreliable direction(s).
 *
 * @return mask: bit0 set ⇒ *gammon_win reliable, bit1 set ⇒ *gammon_loss reliable.
 */
uint8_t gammon_table_eval_masked(const GammonTable* gt, BoardState state, uint8_t to_move,
                                 float* gammon_win, float* gammon_loss);

/*
 * Compute backgammon probabilities for a position.
 *
 * Backgammon probability = P(player finishes all before opponent escapes BG zone)
 * The BG zone is the opponent's home board (points 1-6 for black, 19-24 for white).
 *
 * Requires BG escape table to be loaded.
 *
 * @param gt Gammon table
 * @param state Board state
 * @param to_move Player to move (BG_WHITE or BG_BLACK)
 * @param bg_win Output: P(to_move wins a backgammon)
 * @param bg_loss Output: P(to_move loses a backgammon)
 * @return true on success, false if position not applicable or no BG escape table
 */
bool gammon_table_eval_bg(const GammonTable* gt, BoardState state, uint8_t to_move,
                          float* bg_win, float* bg_loss);

/*
 * Like gammon_table_eval_bg, but with the same per-direction gating and
 * reliability mask as gammon_table_eval_masked, plus the BG escape table's own
 * zone-size limit. Does NOT pre-zero outputs.
 *
 * @return mask: bit0 set ⇒ *bg_win reliable, bit1 set ⇒ *bg_loss reliable.
 */
uint8_t gammon_table_eval_bg_masked(const GammonTable* gt, BoardState state, uint8_t to_move,
                                    float* bg_win, float* bg_loss);

/*
 * Get the coverage limits of the gammon table.
 *
 * @param gt Gammon table
 * @param out_outer_points Output: number of outer points covered
 * @param out_max_checkers Output: max checkers on outer points
 */
void gammon_table_get_coverage(const GammonTable* gt, int* out_outer_points, int* out_max_checkers);

/*
 * Check if the gammon table has BG escape table loaded.
 *
 * @param gt Gammon table
 * @return true if backgammon probabilities can be computed
 */
bool gammon_table_has_bg_escape(const GammonTable* gt);

/*
 * Largest number of checkers a finishing side may have outside its own home
 * board and still get an exact finish-all distribution. 0 when no lagger
 * database is loaded, which is the pre-lagger behaviour.
 *
 * @param gt Gammon table
 * @return Lagger count the loaded database covers, 0 if there is none
 */
int gammon_table_max_laggers(const GammonTable* gt);

/*
 * A side's exact finish-all-15 distribution from this table's bearoff and lagger
 * databases, through exact_finish_dist.hpp. `own[0]` is the borne-off count and
 * `own[p]` the checkers p pips from bearing off, p = 1..24.
 *
 * @param gt   Gammon table
 * @param own  Own-point counts
 * @param dist Output: P(finish in exactly n rolls), uint32 fixed point
 * @param len  Output: valid slots in *dist
 * @return false when no loaded table answers the side
 */
bool gammon_table_finish_dist(const GammonTable* gt, const uint8_t own[25],
                              const uint32_t** dist, int* len);

/*
 * Did the first-off path hold the exact-count table (first_off_table.h) rather
 * than the saturated 0/1/2+ first_bearoff_db? Both load from the same path and
 * report the same coverage, so this is the only thing that tells them apart.
 *
 * @param gt Gammon table
 * @return true if the exact table is loaded
 */
bool gammon_table_first_off_exact(const GammonTable* gt);

/*
 * Check if BG-only overlay is applicable for a position.
 *
 * Broader than gammon_table_applicable(): does NOT require first_db or <=4 outer
 * checkers. Only needs one player fully in home board (exact bearoff) and the
 * other player with zone checkers (for BG escape probability).
 *
 * Returns true when:
 *   - bg_escape_db and full_bearoff_db are loaded
 *   - Position is non-contact
 *   - At least one player has ALL checkers in home board
 *   - The other player has 0 borne off, >=1 BG zone checker, <= max_checkers zone checkers
 *
 * @param gt Gammon table
 * @param state Board state to check
 * @return true if BG-only overlay can evaluate this position
 */
bool gammon_table_bg_overlay_applicable(const GammonTable* gt, BoardState state);

/*
 * Compute backgammon probabilities using only bearoff DB + BG escape DB.
 *
 * Unlike gammon_table_eval_bg(), this works when one player is fully in home
 * board (no outer checker limit) and the other has zone checkers.
 *
 * @param gt Gammon table
 * @param state Board state
 * @param to_move Player to move (BG_WHITE or BG_BLACK)
 * @param bg_win Output: P(to_move wins a backgammon)
 * @param bg_loss Output: P(to_move loses a backgammon)
 * @return true on success
 */
bool gammon_table_eval_bg_only(const GammonTable* gt, BoardState state, uint8_t to_move,
                                float* bg_win, float* bg_loss);

/*
 * Debug: print all intermediate values for gammon table computation.
 */
void gammon_table_eval_debug(const GammonTable* gt, BoardState state, uint8_t to_move);

#ifdef __cplusplus
}
#endif

#endif /* GAMMON_TABLE_H */
