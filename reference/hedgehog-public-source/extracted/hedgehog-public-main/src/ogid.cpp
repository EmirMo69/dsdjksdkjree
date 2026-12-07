/*
 * OGID (OpenGammon ID) Position String Parser/Formatter
 *
 * See ogid.h for format documentation.
 */

#include "backgammon.hpp"
#include "ogid.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>

extern "C" {

/* ============================================================================
 * Character conversion utilities
 * ============================================================================ */

char ogid_pip_to_char(int pip) {
    if (pip >= 0 && pip <= 9) {
        return '0' + pip;
    } else if (pip >= 10 && pip <= 26) {
        /* 10-25 = 'a'-'p', 26 (borne off) = 'q' */
        return 'a' + (pip - 10);
    }
    return '?';  /* Invalid pip */
}

int ogid_char_to_pip(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    } else if (c >= 'a' && c <= 'q') {
        return 10 + (c - 'a');
    }
    return -1;  /* Invalid character */
}

/* ============================================================================
 * OGIDInfo initialization
 * ============================================================================ */

void ogid_info_init(OGIDInfo* info) {
    if (info == NULL) return;

    /* Cube: centered at 1, no action */
    info->cube.owner = OGID_CUBE_CENTERED;
    info->cube.value = 0;  /* 2^0 = 1 */
    info->cube.action = OGID_ACTION_NONE;

    /* Dice: not rolled */
    info->dice[0] = 0;
    info->dice[1] = 0;

    /* Color: white to move */
    info->color = BG_WHITE;

    /* Game state: in play */
    strncpy(info->game_state, "IW", sizeof(info->game_state) - 1);
    info->game_state[sizeof(info->game_state) - 1] = '\0';

    /* Match: money game */
    info->score[0] = 0;
    info->score[1] = 0;
    info->match_length = 0;
    info->is_crawford = false;
    info->jacoby = false;
    info->is_last_game = false;
    info->max_games = -1;

    /* Move tracking */
    info->move_id = 0;
    info->num_checkers = OGID_CHECKERS_PER_PLAYER;
}

/* ============================================================================
 * Cube parsing/formatting
 * ============================================================================ */

int ogid_parse_cube(const char* cube_str, OGIDCube* cube) {
    if (cube_str == NULL || cube == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    int len = strlen(cube_str);
    if (len < 2) {
        return OGID_ERR_INVALID_CUBE;
    }

    /* Parse owner */
    char owner = cube_str[0];
    if (owner != OGID_CUBE_WHITE && owner != OGID_CUBE_BLACK &&
        owner != OGID_CUBE_CENTERED && owner != OGID_CUBE_DEAD &&
        owner != OGID_CUBE_UNKNOWN) {
        return OGID_ERR_INVALID_CUBE;
    }
    cube->owner = owner;

    /* Parse value (may be multi-digit) */
    int value = 0;
    int i = 1;
    while (i < len && isdigit(cube_str[i])) {
        value = value * 10 + (cube_str[i] - '0');
        i++;
    }
    cube->value = value;

    /* Parse action */
    if (i < len) {
        char action = cube_str[i];
        if (action != OGID_ACTION_NONE && action != OGID_ACTION_DOUBLE &&
            action != OGID_ACTION_TAKE && action != OGID_ACTION_PASS) {
            return OGID_ERR_INVALID_CUBE;
        }
        cube->action = action;
    } else {
        cube->action = OGID_ACTION_NONE;
    }

    return OGID_OK;
}

int ogid_format_cube(const OGIDCube* cube, char* buffer) {
    if (cube == NULL || buffer == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    return snprintf(buffer, 16, "%c%d%c", cube->owner, cube->value, cube->action);
}

int ogid_cube_actual_value(const OGIDCube* cube) {
    if (cube == NULL) return 1;
    return 1 << cube->value;  /* 2^value */
}

/* ============================================================================
 * Dice parsing/formatting
 * ============================================================================ */

int ogid_parse_dice(const char* dice_str, int dice[2]) {
    if (dice == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    dice[0] = 0;
    dice[1] = 0;

    if (dice_str == NULL || strlen(dice_str) == 0) {
        return OGID_OK;  /* No dice rolled */
    }

    int len = strlen(dice_str);
    if (len != 2) {
        return OGID_ERR_INVALID_DICE;
    }

    /* Parse first die */
    if (!isdigit(dice_str[0]) || dice_str[0] < '1' || dice_str[0] > '6') {
        return OGID_ERR_INVALID_DICE;
    }
    dice[0] = dice_str[0] - '0';

    /* Parse second die */
    if (!isdigit(dice_str[1]) || dice_str[1] < '1' || dice_str[1] > '6') {
        return OGID_ERR_INVALID_DICE;
    }
    dice[1] = dice_str[1] - '0';

    return OGID_OK;
}

int ogid_format_dice(const int dice[2], char* buffer) {
    if (dice == NULL || buffer == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    if (dice[0] == 0 || dice[1] == 0) {
        buffer[0] = '\0';
        return 0;
    }

    /* 4, not 8: the documented contract is a 4-byte buffer and every caller
     * passes one (`char dice_str[4]` in ogid_format_full, and the tests). Two
     * digits plus the terminator is exactly 4. The 8 was a lie about someone
     * else's stack: harmless for valid dice, a real overflow for any pair that
     * formats past three characters, and an unconditional abort under
     * _FORTIFY_SOURCE=3, which compares the size argument against the object
     * rather than against the output. */
    return snprintf(buffer, 4, "%d%d", dice[0], dice[1]);
}

/* ============================================================================
 * Match length parsing/formatting
 * ============================================================================ */

int ogid_parse_match_length(const char* match_str, OGIDInfo* info) {
    if (info == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    /* Reset match fields */
    info->match_length = 0;
    info->is_crawford = false;
    info->is_last_game = false;
    info->max_games = -1;

    if (match_str == NULL || strlen(match_str) == 0) {
        return OGID_OK;
    }

    /* Parse match length (digits at the start) */
    int i = 0;
    int len = strlen(match_str);
    int match_length = 0;

    while (i < len && isdigit(match_str[i])) {
        match_length = match_length * 10 + (match_str[i] - '0');
        i++;
    }
    info->match_length = match_length;

    /* Parse optional flag */
    if (i < len) {
        char flag = match_str[i];
        if (flag == 'C') {
            info->is_crawford = true;
            i++;
        } else if (flag == 'L') {
            info->is_last_game = true;
            i++;
        } else if (flag == 'G') {
            i++;
            /* Parse max games */
            int max_games = 0;
            while (i < len && isdigit(match_str[i])) {
                max_games = max_games * 10 + (match_str[i] - '0');
                i++;
            }
            info->max_games = max_games;
        }
    }

    return OGID_OK;
}

int ogid_format_match_length(const OGIDInfo* info, char* buffer) {
    if (info == NULL || buffer == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    int len = snprintf(buffer, 16, "%d", info->match_length);

    if (info->is_crawford) {
        buffer[len++] = 'C';
        buffer[len] = '\0';
    } else if (info->is_last_game) {
        buffer[len++] = 'L';
        buffer[len] = '\0';
    } else if (info->max_games >= 0) {
        len += snprintf(buffer + len, 16 - len, "G%d", info->max_games);
    }

    return len;
}

/* ============================================================================
 * Position parsing helpers
 * ============================================================================ */

static int parse_checker_positions(const char* str, uint8_t positions[OGID_CHECKERS_PER_PLAYER]) {
    int count = 0;

    if (str == NULL) {
        /* Fill all with borne off */
        for (int i = 0; i < OGID_CHECKERS_PER_PLAYER; i++) {
            positions[i] = OGID_PIP_BORNE_OFF;
        }
        return OGID_CHECKERS_PER_PLAYER;
    }

    for (int i = 0; str[i] != '\0' && count < OGID_CHECKERS_PER_PLAYER; i++) {
        int pip = ogid_char_to_pip(str[i]);
        if (pip < 0) {
            return OGID_ERR_INVALID_CHAR;
        }
        positions[count++] = (uint8_t)pip;
    }

    /* Fill remaining positions with "borne off" */
    while (count < OGID_CHECKERS_PER_PLAYER) {
        positions[count++] = OGID_PIP_BORNE_OFF;
    }

    return count;
}

/* Custom string splitting that preserves empty fields */
static int split_ogid_string(const char* str, char* parts[], int max_parts) {
    if (str == NULL || parts == NULL) return 0;

    char* copy = strdup(str);
    if (copy == NULL) return 0;

    int count = 0;
    char* start = copy;
    char* end;

    while (count < max_parts) {
        end = strchr(start, ':');
        if (end != NULL) {
            *end = '\0';
            parts[count++] = strdup(start);
            start = end + 1;
        } else {
            parts[count++] = strdup(start);
            break;
        }
    }

    free(copy);
    return count;
}

static void free_parts(char* parts[], int count) {
    for (int i = 0; i < count; i++) {
        if (parts[i] != NULL) {
            free(parts[i]);
            parts[i] = NULL;
        }
    }
}

/* ============================================================================
 * Full OGID parsing
 * ============================================================================ */

int ogid_parse_full(const char* ogid_str, BoardState* state, OGIDInfo* info) {
    if (ogid_str == NULL || state == NULL || info == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    /* Initialize info with defaults */
    ogid_info_init(info);

    /* Split the OGID string */
    char* parts[12] = {0};
    int part_count = split_ogid_string(ogid_str, parts, 12);

    if (part_count < 2) {
        free_parts(parts, part_count);
        return OGID_ERR_MALFORMED;
    }

    /* Parse white and black checker positions */
    uint8_t white_positions[OGID_CHECKERS_PER_PLAYER];
    uint8_t black_positions[OGID_CHECKERS_PER_PLAYER];

    int result = parse_checker_positions(parts[0], white_positions);
    if (result < 0) {
        free_parts(parts, part_count);
        return result;
    }

    result = parse_checker_positions(parts[1], black_positions);
    if (result < 0) {
        free_parts(parts, part_count);
        return result;
    }

    /* Build the board state */
    *state = bg_set_state(white_positions, black_positions);

    /* Parse cube (part 2) */
    if (part_count > 2 && strlen(parts[2]) > 0) {
        result = ogid_parse_cube(parts[2], &info->cube);
        if (result < 0) {
            free_parts(parts, part_count);
            return result;
        }
    }

    /* Parse dice (part 3) */
    if (part_count > 3) {
        result = ogid_parse_dice(parts[3], info->dice);
        if (result < 0) {
            free_parts(parts, part_count);
            return result;
        }
    }

    /* Parse color field (part 4)
     * Per OGID spec: color indicates who REACHED this position (who made the last move).
     * 'W' = White reached, so Black is to move
     * 'B' = Black reached, so White is to move
     * Internally, info->color stores the player TO MOVE (inverted from the field). */
    if (part_count > 4 && strlen(parts[4]) > 0) {
        info->color = (parts[4][0] == 'W') ? BG_BLACK : BG_WHITE;
    }

    /* Parse game state (part 5) */
    if (part_count > 5 && strlen(parts[5]) > 0) {
        strncpy(info->game_state, parts[5], sizeof(info->game_state) - 1);
        info->game_state[sizeof(info->game_state) - 1] = '\0';
    }

    /* Parse white score (part 6) */
    if (part_count > 6 && strlen(parts[6]) > 0) {
        info->score[0] = atoi(parts[6]);
    }

    /* Parse black score (part 7) */
    if (part_count > 7 && strlen(parts[7]) > 0) {
        info->score[1] = atoi(parts[7]);
    }

    /* Parse match length (part 8) */
    if (part_count > 8) {
        result = ogid_parse_match_length(parts[8], info);
        if (result < 0) {
            free_parts(parts, part_count);
            return result;
        }
    }

    /* Parse move id (part 9) */
    if (part_count > 9 && strlen(parts[9]) > 0) {
        info->move_id = atoi(parts[9]);
    }

    /* Parse number of checkers (part 10) */
    if (part_count > 10 && strlen(parts[10]) > 0) {
        info->num_checkers = atoi(parts[10]);
    }

    free_parts(parts, part_count);
    return OGID_OK;
}

/* ============================================================================
 * Simple OGID parsing (backward compatible)
 * ============================================================================ */

int ogid_parse(const char* ogid_str, BoardState* state, int* color) {
    if (ogid_str == NULL || state == NULL || color == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    OGIDInfo info;
    int result = ogid_parse_full(ogid_str, state, &info);
    if (result != OGID_OK) {
        return result;
    }

    *color = info.color;
    return OGID_OK;
}

/* ============================================================================
 * Position formatting helpers
 * ============================================================================ */

static int compare_uint8(const void* a, const void* b) {
    return (*(const uint8_t*)a) - (*(const uint8_t*)b);
}

static int format_positions(BoardState state, char* white_str, char* black_str, int max_checkers) {
    /* Extract pip counts and colors from the state */
    uint8_t pips[26], pip_colors[26];
    bg_get_pips(state, pips, pip_colors);

    /* Build position arrays for each player */
    uint8_t white_positions[OGID_CHECKERS_PER_PLAYER];
    uint8_t black_positions[OGID_CHECKERS_PER_PLAYER];
    int white_count = 0;
    int black_count = 0;

    /* Extract checker positions from pip data */
    for (int pip = 0; pip < 26; pip++) {
        int count = pips[pip];
        if (count > 0) {
            if (pip_colors[pip] == BG_WHITE) {
                for (int i = 0; i < count && white_count < max_checkers; i++) {
                    white_positions[white_count++] = pip;
                }
            } else {
                for (int i = 0; i < count && black_count < max_checkers; i++) {
                    black_positions[black_count++] = pip;
                }
            }
        }
    }

    /* Sort positions (borne off checkers are not included in the string) */
    qsort(white_positions, white_count, sizeof(uint8_t), compare_uint8);
    qsort(black_positions, black_count, sizeof(uint8_t), compare_uint8);

    /* Build position strings (excluding borne off) */
    int white_len = 0;
    for (int i = 0; i < white_count; i++) {
        if (white_positions[i] != OGID_PIP_BORNE_OFF) {
            white_str[white_len++] = ogid_pip_to_char(white_positions[i]);
        }
    }
    white_str[white_len] = '\0';

    int black_len = 0;
    for (int i = 0; i < black_count; i++) {
        if (black_positions[i] != OGID_PIP_BORNE_OFF) {
            black_str[black_len++] = ogid_pip_to_char(black_positions[i]);
        }
    }
    black_str[black_len] = '\0';

    return OGID_OK;
}

/* ============================================================================
 * Full OGID formatting
 * ============================================================================ */

int ogid_format_full(BoardState state, const OGIDInfo* info, char* buffer) {
    if (info == NULL || buffer == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    /* Format positions */
    char white_str[OGID_CHECKERS_PER_PLAYER + 1];
    char black_str[OGID_CHECKERS_PER_PLAYER + 1];
    format_positions(state, white_str, black_str, info->num_checkers);

    /* Format cube */
    char cube_str[16];
    ogid_format_cube(&info->cube, cube_str);

    /* Format dice */
    char dice_str[4];
    ogid_format_dice(info->dice, dice_str);

    /* Format match length */
    char match_str[16];
    ogid_format_match_length(info, match_str);

    /* Color character: per OGID spec, indicates who REACHED (not who is to move).
     * If White is to move (info->color == BG_WHITE), Black reached → 'B'
     * If Black is to move (info->color == BG_BLACK), White reached → 'W' */
    char color_char = (info->color == BG_WHITE) ? 'B' : 'W';

    /* Build the full OGID string */
    int len;
    if (info->num_checkers != OGID_CHECKERS_PER_PLAYER) {
        len = snprintf(buffer, OGID_MAX_LENGTH, "%s:%s:%s:%s:%c:%s:%d:%d:%s:%d:%d",
                       white_str, black_str, cube_str, dice_str,
                       color_char, info->game_state,
                       info->score[0], info->score[1],
                       match_str, info->move_id, info->num_checkers);
    } else {
        len = snprintf(buffer, OGID_MAX_LENGTH, "%s:%s:%s:%s:%c:%s:%d:%d:%s:%d",
                       white_str, black_str, cube_str, dice_str,
                       color_char, info->game_state,
                       info->score[0], info->score[1],
                       match_str, info->move_id);
    }

    return len;
}

/* ============================================================================
 * Position-only OGID formatting
 * ============================================================================ */

int ogid_format_position(BoardState state, const OGIDInfo* info, char* buffer) {
    if (buffer == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    /* Format positions */
    char white_str[OGID_CHECKERS_PER_PLAYER + 1];
    char black_str[OGID_CHECKERS_PER_PLAYER + 1];
    int num_checkers = (info != NULL) ? info->num_checkers : OGID_CHECKERS_PER_PLAYER;
    format_positions(state, white_str, black_str, num_checkers);

    /* Format cube */
    char cube_str[16];
    if (info != NULL) {
        ogid_format_cube(&info->cube, cube_str);
    } else {
        strcpy(cube_str, "N0N");
    }

    /* Build position-only string */
    int len = snprintf(buffer, OGID_MAX_LENGTH, "%s:%s:%s",
                       white_str, black_str, cube_str);

    return len;
}

/* ============================================================================
 * Simple OGID formatting (backward compatible)
 * ============================================================================ */

int ogid_format(BoardState state, int color, char* buffer) {
    if (buffer == NULL) {
        return OGID_ERR_NULL_INPUT;
    }

    /* Create default info */
    OGIDInfo info;
    ogid_info_init(&info);
    info.color = color;

    return ogid_format_full(state, &info, buffer);
}

}  // extern "C"
