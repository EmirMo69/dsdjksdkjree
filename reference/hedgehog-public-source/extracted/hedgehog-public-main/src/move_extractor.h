/*
 * Move Extractor Module
 *
 * Extracts the sequence of checker moves that transform one board state
 * into another, given the dice values and player to move.
 *
 * The module finds all legal states reachable from the starting position
 * using the given dice, identifies which one matches the target position,
 * and returns the move sequence that achieves it.
 */

#ifndef MOVE_EXTRACTOR_H
#define MOVE_EXTRACTOR_H

#include <stdint.h>
#include "backgammon.h"

/* Maximum number of moves in a single turn */
#define MAX_MOVES 4

/* Single checker move from point A to point B */
typedef struct {
    int from;  /* Source point (0-25) */
    int to;    /* Destination point (0-25, or >=26 for bearing off) */
    int hit;   /* 1 if this move hits an opponent blot, 0 otherwise */
} Move;

/* List of moves representing a full turn */
typedef struct {
    Move moves[MAX_MOVES];
    int count;  /* Number of moves in the list (0 to MAX_MOVES) */
} MoveList;

/* Internal structure used during state exploration */
typedef struct {
    BoardState state;
    MoveList moves;
    int points_used;
} StateNode;

/*
 * Extract the checker moves that transform ogid_before into ogid_after.
 *
 * Parameters:
 *   ogid_before - OGID string representing the starting position
 *   ogid_after  - OGID string representing the ending position
 *   dice        - Array of 2 dice values [die1, die2]
 *   color       - Player to move (BG_WHITE or BG_BLACK)
 *   result      - Output: MoveList containing the extracted moves
 *
 * Returns:
 *   0 on success, negative error code on failure:
 *   -1: Invalid input parameters
 *   -2: Failed to parse OGID strings
 *   -3: No valid transition found
 *
 * Notes:
 *   - Only extracts checker moves, not cube actions or resignations
 *   - Bear-off moves use to >= 26 (typically 26)
 *   - Moves are returned in the order they should be played
 */
int extract_moves(const char* ogid_before, const char* ogid_after,
                  int dice[2], int color, MoveList* result);

/*
 * Format a MoveList as a human-readable string using relative coordinates.
 *
 * Relative coordinates are from the player's perspective:
 * - Points are numbered 1-24 where 1 is closest to bearing off
 * - White: relative = 25 - absolute (absolute 24 = white's 1-point)
 * - Black: relative = absolute (absolute 1 = black's 1-point)
 *
 * Parameters:
 *   moves   - MoveList to format
 *   color   - Player color (BG_WHITE or BG_BLACK) for coordinate conversion
 *   buffer  - Output buffer
 *   bufsize - Size of output buffer
 *
 * Returns:
 *   Number of characters written (excluding null terminator)
 */
int format_movelist(const MoveList* moves, int color, char* buffer, int bufsize);

/*
 * Format a single Move as a string using relative coordinates.
 *
 * Parameters:
 *   move    - Move to format
 *   color   - Player color (BG_WHITE or BG_BLACK) for coordinate conversion
 *   buffer  - Output buffer
 *   bufsize - Size of output buffer
 *
 * Returns:
 *   Number of characters written (excluding null terminator)
 */
int format_move(const Move* move, int color, char* buffer, int bufsize);

#endif /* MOVE_EXTRACTOR_H */
