/*
 * OGID (OpenGammon ID) Position String Parser/Formatter
 *
 * The OGID format encodes a backgammon position as a colon-separated string:
 *
 *   white_pos:black_pos:cube:dice:color:game_state:w_score:b_score:match_len:move_id[:checkers]
 *
 * Position encoding:
 * -----------------
 * Each checker's position is encoded as a single base-26 character:
 *   '0'-'9' -> pip 0-9
 *   'a'-'p' -> pip 10-25
 *   'q'     -> borne off (pip 26, off the board)
 *
 * Position strings contain up to 15 characters, one per checker.
 * Checkers are sorted by pip number (lowest first).
 *
 * Pip numbering:
 * -------------
 *   0  = White's bar
 *   25 = Black's bar
 *   1-6   = Black's home board (black bears off toward pip 0)
 *   19-24 = White's home board (white bears off toward pip 25)
 *   26    = Borne off (virtual pip, not on board)
 *
 * Cube encoding:
 * -------------
 *   Format: <owner><value><action>
 *   Owner:  'W' = White, 'B' = Black, 'N' = Centered, 'D' = Dead (post-Crawford), '?' = Unknown
 *   Value:  0-15 (log2 of cube value, e.g., 0=1, 1=2, 2=4, 3=8)
 *   Action: 'N' = No action, 'O' = Double offered, 'T' = Take, 'P' = Pass/Drop
 *
 * Match length encoding:
 * ---------------------
 *   Format: <length>[<flag>][<max_games>]
 *   Length: Match length (0 = money game)
 *   Flag:   'C' = Crawford game, 'L' = Last game, 'G' = Max games follows
 *   Example: "7C" = 7-point match, Crawford game
 *            "5G3" = 5-point match, max 3 games remaining
 *
 * Example:
 *   "11jjjjjhhhccccc:ooddddd88866666:N0N::W:IW:0:0:1:0"
 *
 *   White checkers: 1,1,j,j,j,j,j,h,h,h,c,c,c,c,c
 *                   = pips 1,1,19,19,19,19,19,17,17,17,12,12,12,12,12
 *   Black checkers: o,o,d,d,d,d,d,8,8,8,6,6,6,6,6
 *                   = pips 24,24,13,13,13,13,13,8,8,8,6,6,6,6,6
 *   Cube: N0N = Centered, value 1 (2^0), no action
 *   Dice: (empty) = not rolled yet
 *   Color field: W = White reached this position (Black to move)
 *   Game state: IW = Initial, White starts
 */

#ifndef OGID_H
#define OGID_H

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
#include "backgammon.hpp"
#else
/* C code: forward declare the opaque type */
struct BoardState;
typedef struct BoardState BoardState;
#endif

#ifndef BG_BLACK
#define BG_BLACK 0
#endif
#ifndef BG_WHITE
#define BG_WHITE 1
#endif

#define OGID_MAX_LENGTH 128
#define OGID_CHECKERS_PER_PLAYER 15
#define OGID_PIP_BORNE_OFF 26

/* Error codes for ogid_parse */
#define OGID_OK              0
#define OGID_ERR_NULL_INPUT -1
#define OGID_ERR_MALFORMED  -2
#define OGID_ERR_INVALID_CHAR -3
#define OGID_ERR_INVALID_CUBE -4
#define OGID_ERR_INVALID_DICE -5
#define OGID_ERR_INVALID_MATCH -6

/* Cube owner values */
#define OGID_CUBE_WHITE    'W'  /* White owns the cube */
#define OGID_CUBE_BLACK    'B'  /* Black owns the cube */
#define OGID_CUBE_CENTERED 'N'  /* Cube is centered (neither owns) */
#define OGID_CUBE_DEAD     'D'  /* Cube is dead (post-Crawford) */
#define OGID_CUBE_UNKNOWN  '?'  /* Unknown cube state */

/* Cube action values */
#define OGID_ACTION_NONE   'N'  /* No action pending */
#define OGID_ACTION_DOUBLE 'O'  /* Double offered */
#define OGID_ACTION_TAKE   'T'  /* Take (cube was taken) */
#define OGID_ACTION_PASS   'P'  /* Pass/Drop (cube was passed) */

/* Game state values — models the backgammon turn state machine.
 *
 * Normal turn flow:
 *   C → PR (roll) → R (move checkers) → C
 *   C → D (double) → A (taken) → PR → R → C
 *   C → D (double) → P (dropped) → G → IW (new game)
 *
 * Opening:
 *   IW (no dice) → IW (white rolls) → IB (both rolled, first player moves) → C
 */
#define OGID_STATE_INITIAL_WHITE  "IW"  /* Initial position, white's opening roll */
#define OGID_STATE_INITIAL_BOTH   "IB"  /* Opening roll resolved, first player moves */
#define OGID_STATE_ROLLED         "R"   /* Dice rolled, awaiting checker play */
#define OGID_STATE_CHECKER_DONE   "C"   /* Checker play complete, opponent's turn (can double or roll) */
#define OGID_STATE_AFTER_TAKE     "A"   /* After take — like C but cube was just taken */
#define OGID_STATE_DOUBLE_OFFERED "D"   /* Double offered, awaiting take/pass */
#define OGID_STATE_PASSED         "P"   /* Passed/dropped cube, game ending */
#define OGID_STATE_PRE_ROLL       "PR"  /* Pre-roll, dice being rolled */
#define OGID_STATE_GAME_OVER      "G"   /* Game over (not match) */
#define OGID_STATE_MATCH_OVER     "M"   /* Match over */
#define OGID_STATE_FINISHED       "F"   /* Match finished (terminal) */
#define OGID_STATE_RESIGNED_GAME  "RG"  /* Resigned game */
#define OGID_STATE_RESIGNED_MATCH "RM"  /* Resigned match */
#define OGID_STATE_FORFEIT        "FF"  /* Forfeit */

/*
 * Cube information structure
 */
typedef struct OGIDCube {
    char owner;     /* OGID_CUBE_WHITE, BLACK, CENTERED, DEAD, or UNKNOWN */
    int value;      /* Log2 of cube value (0=1, 1=2, 2=4, 3=8, etc.) */
    char action;    /* OGID_ACTION_NONE, DOUBLE, TAKE, or PASS */
} OGIDCube;

/*
 * Complete OGID information structure
 * Contains all parsed fields from an OGID string
 */
typedef struct OGIDInfo {
    /* Position (stored separately in BoardState) */

    /* Cube */
    OGIDCube cube;

    /* Dice (0 if not rolled) */
    int dice[2];

    /* Player to move (BG_WHITE or BG_BLACK).
     * Note: OGID string field 5 indicates who REACHED the position.
     * This is converted internally: 'W' (White reached) → BG_BLACK (Black to move). */
    int color;

    /* Game state */
    char game_state[8]; /* e.g., "IW", "RG", "RM", "G", "M" */

    /* Match information */
    int score[2];       /* score[0] = white score, score[1] = black score */
    int match_length;   /* Match length (0 = money game) */
    bool is_crawford;   /* True if this is the Crawford game */
    /*
     * Money Jacoby rule, for formats that record one.
     *
     * NOT part of the OGID string, which has no field for it: ogid_parse leaves
     * this false and ogid_format never writes it, so it does NOT survive a
     * round trip through an OGID. It exists because other position formats do
     * carry the rule, and dropping it on import silently re-analyses a money
     * session under rules it was never played by. A converter should read it
     * here and put it where its own format keeps rules, e.g. OGXM header bit 1.
     *
     * Meaningless unless match_length == 0.
     */
    bool jacoby;
    bool is_last_game;  /* True if this is the last game */
    int max_games;      /* Max games remaining (-1 if not set) */

    /* Move tracking */
    int move_id;        /* Move number within the game */
    int num_checkers;   /* Number of checkers per player (default 15) */
} OGIDInfo;

/*
 * The two scores from one player's point of view.
 *
 * OGID stores the scores by COLOUR (score[0] white, score[1] black) while every
 * match-equity consumer wants them as (mine, my opponent's) for the player it is
 * reasoning about. Writing `info->score[player]` reads as if it did that and
 * does the opposite: BG_WHITE is 1 while white's score sits at index 0, so the
 * two come back swapped, and swapped scores are not obviously wrong downstream -
 * they are a plausible equity at the mirror-image score. The WASM checker path
 * shipped that way, which is why the mapping lives here now instead of being
 * spelled out at each of its five call sites.
 *
 * `player` is the side to reason for, which for a parsed OGID is info->color
 * (the side to MOVE, already inverted from the string's "who reached this").
 */
static inline void ogid_scores_for(const OGIDInfo* info, int player,
                                   int* my_score, int* opp_score) {
    *my_score  = (player == BG_WHITE) ? info->score[0] : info->score[1];
    *opp_score = (player == BG_WHITE) ? info->score[1] : info->score[0];
}

/*
 * Is a double on the table, still unanswered?
 *
 * Two fields can say so - the cube action char ('O') and the game state ("D") -
 * and producers do not always set both, so either is enough. A cube action of
 * 'T'/'P' means the offer was already answered and wins over a stale "D".
 * Mirrors the same predicate in /static/js/board-svg.js.
 */
static inline int ogid_double_is_pending(const OGIDInfo* info) {
    if (info == NULL) return 0;
    if (info->cube.action == OGID_ACTION_TAKE ||
        info->cube.action == OGID_ACTION_PASS) {
        return 0;
    }
    return info->cube.action == OGID_ACTION_DOUBLE ||
           strcmp(info->game_state, OGID_STATE_DOUBLE_OFFERED) == 0;
}

/*
 * The player ON ROLL, which is NOT always the player to act.
 *
 * `info->color` is who acts next, and for checker play the two are the same.
 * At a pending double they diverge: the recipient is the one who must answer,
 * but the doubler still owns the roll - they doubled *before* rolling, and the
 * recipient's turn only begins once they take. Every evaluation of such a
 * position (and every cube equity derived from it) has to be made from the
 * doubler's seat; scoring it from the recipient's hands them a phantom extra
 * roll, which on the opening 3-1 is worth about half a point of equity.
 */
static inline int ogid_on_roll(const OGIDInfo* info) {
    if (info == NULL) return BG_WHITE;
    return ogid_double_is_pending(info) ? (1 - info->color) : info->color;
}

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Initialize an OGIDInfo structure with default values.
 * Default: centered cube at 1, no dice, white to move, money game.
 */
void ogid_info_init(OGIDInfo* info);

/*
 * Parse an OGID position string into a board state (simple version).
 * Only extracts position and color to move.
 *
 * Parameters:
 *   ogid_str  - The OGID position string to parse
 *   state     - Output: the parsed board state
 *   color     - Output: the color to move (BG_WHITE or BG_BLACK)
 *
 * Returns:
 *   OGID_OK on success, negative error code on failure
 */
int ogid_parse(const char* ogid_str, BoardState* state, int* color);

/*
 * Parse an OGID position string into a board state and full info.
 * Extracts all OGID fields including cube, dice, match info, etc.
 *
 * Parameters:
 *   ogid_str  - The OGID position string to parse
 *   state     - Output: the parsed board state
 *   info      - Output: the parsed OGID information
 *
 * Returns:
 *   OGID_OK on success, negative error code on failure
 */
int ogid_parse_full(const char* ogid_str, BoardState* state, OGIDInfo* info);

/*
 * Format a board state as an OGID position string (simple version).
 * Uses default values for cube, dice, and match info.
 *
 * Parameters:
 *   state     - The board state to format
 *   color     - The color to move (BG_WHITE or BG_BLACK)
 *   buffer    - Output buffer (must be at least OGID_MAX_LENGTH bytes)
 *
 * Returns:
 *   Length of the formatted string, or negative error code on failure
 */
int ogid_format(BoardState state, int color, char* buffer);

/*
 * Format a board state as an OGID position string with full info.
 *
 * Parameters:
 *   state     - The board state to format
 *   info      - The OGID information (cube, dice, match info, etc.)
 *   buffer    - Output buffer (must be at least OGID_MAX_LENGTH bytes)
 *
 * Returns:
 *   Length of the formatted string, or negative error code on failure
 */
int ogid_format_full(BoardState state, const OGIDInfo* info, char* buffer);

/*
 * Format only the position part of an OGID string (positions + cube).
 * Useful for comparing positions without match context.
 *
 * Parameters:
 *   state     - The board state to format
 *   info      - The OGID information (only cube is used)
 *   buffer    - Output buffer (must be at least OGID_MAX_LENGTH bytes)
 *
 * Returns:
 *   Length of the formatted string, or negative error code on failure
 */
int ogid_format_position(BoardState state, const OGIDInfo* info, char* buffer);

/*
 * Parse cube string (e.g., "N0N", "W2O", "B3T").
 *
 * Parameters:
 *   cube_str  - The cube string to parse
 *   cube      - Output: the parsed cube information
 *
 * Returns:
 *   OGID_OK on success, OGID_ERR_INVALID_CUBE on failure
 */
int ogid_parse_cube(const char* cube_str, OGIDCube* cube);

/*
 * Format cube information as a string.
 *
 * Parameters:
 *   cube      - The cube information to format
 *   buffer    - Output buffer (must be at least 16 bytes)
 *
 * Returns:
 *   Length of the formatted string
 */
int ogid_format_cube(const OGIDCube* cube, char* buffer);

/*
 * Parse dice string (e.g., "31", "66", "").
 *
 * Parameters:
 *   dice_str  - The dice string to parse
 *   dice      - Output: array of 2 dice values (0 if not rolled)
 *
 * Returns:
 *   OGID_OK on success, OGID_ERR_INVALID_DICE on failure
 */
int ogid_parse_dice(const char* dice_str, int dice[2]);

/*
 * Format dice as a string.
 *
 * Parameters:
 *   dice      - Array of 2 dice values (0 if not rolled)
 *   buffer    - Output buffer (must be at least 4 bytes)
 *
 * Returns:
 *   Length of the formatted string
 */
int ogid_format_dice(const int dice[2], char* buffer);

/*
 * Parse match length string (e.g., "7", "7C", "5G3", "0").
 *
 * Parameters:
 *   match_str - The match length string to parse
 *   info      - Output: match_length, is_crawford, is_last_game, max_games are set
 *
 * Returns:
 *   OGID_OK on success, OGID_ERR_INVALID_MATCH on failure
 */
int ogid_parse_match_length(const char* match_str, OGIDInfo* info);

/*
 * Format match length as a string.
 *
 * Parameters:
 *   info      - The OGID info containing match information
 *   buffer    - Output buffer (must be at least 16 bytes)
 *
 * Returns:
 *   Length of the formatted string
 */
int ogid_format_match_length(const OGIDInfo* info, char* buffer);

/*
 * Get the actual cube value (2^cube.value).
 *
 * Parameters:
 *   cube      - The cube information
 *
 * Returns:
 *   The cube value (1, 2, 4, 8, 16, ...)
 */
int ogid_cube_actual_value(const OGIDCube* cube);

/*
 * Convert a pip number (0-26) to its base-26 character representation.
 *
 * Parameters:
 *   pip - Pip number (0-26, where 26 = borne off)
 *
 * Returns:
 *   The encoded character ('0'-'9', 'a'-'q')
 */
char ogid_pip_to_char(int pip);

/*
 * Convert a base-26 character to its pip number.
 *
 * Parameters:
 *   c - The encoded character
 *
 * Returns:
 *   Pip number (0-26), or -1 if invalid character
 */
int ogid_char_to_pip(char c);

#ifdef __cplusplus
}
#endif

#endif /* OGID_H */
