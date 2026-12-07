/*
 * Backgammon core functionality tests using Unity framework
 *
 * Tests board state representation, move generation, and SIMD operations.
 */

extern "C" {
#include "lib/unity/unity.h"
}

#include "src/backgammon.hpp"
#include "src/bg_simd.hpp"

void setUp(void) {}
void tearDown(void) {}

/* Helper to get uint64_t values from BoardState */
static void get_state_halves(const BoardState& state, uint64_t* lo, uint64_t* hi) {
    const uint64_t* ptr = reinterpret_cast<const uint64_t*>(state.data);
    *lo = ptr[0];
    *hi = ptr[1];
}

/* Helper to extract a single byte from BoardState */
static uint8_t get_byte(const BoardState& state, int idx) {
    return state.data[idx];
}

void test_bit_zip(void) {
    TEST_ASSERT_EQUAL_HEX32(0x0, bit_zip(0x0));
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFF, bit_zip(0xFFFFFFFF));
    TEST_ASSERT_EQUAL_HEX32(0x55555555, bit_zip(0x0000FFFF));
    TEST_ASSERT_EQUAL_HEX32(0xAAAAAAAA, bit_zip(0xFFFF0000));
}

void test_set_state(void) {
    uint8_t white[15] = {
        0, 1, 1, 1, 2,
        3, 4, 5, 6, 7,
        8, 9, 10, 11, 12
    };
    uint8_t black[15] = {
        25, 24, 24, 24, 23,
        22, 21, 20, 19, 18,
        17, 16, 15, 14, 13
    };
    BoardState state = bg_set_state(white, black);

    uint64_t lo, hi;
    get_state_halves(state, &lo, &hi);

    // color starts at nibble 26.
    // NOTE that pip 0 and 25 don't have a color bit
    TEST_ASSERT_EQUAL_HEX64(0x1111111111111131, lo); // from pip 0-15
    TEST_ASSERT_EQUAL_HEX64(0x000FFF1311111111, hi); // pip 16-25 + colors
}

void test_extract_occupied(void) {
    uint8_t white[15] = {
        0, 1, 1, 1, 2,
        3, 4, 5, 6, 7,
        8, 9, 10, 11, 12
    };
    uint8_t black[15] = {
        25, 25, 24, 24, 23,
        23, 22, 22, 19, 18,
        17, 16, 15, 14, 13
    };

    BoardState state = bg_set_state(white, black);
    uint32_t min_one_stone = bg_extract_occupied_pips(state, 1);
    uint32_t min_two_stones = bg_extract_occupied_pips(state, 2);
    uint32_t min_three_stones = bg_extract_occupied_pips(state, 3);

    TEST_ASSERT_EQUAL_HEX32(0x3CFFFFF, min_one_stone);
    TEST_ASSERT_EQUAL_HEX32(0x3C00002, min_two_stones);
    TEST_ASSERT_EQUAL_HEX32(0x0000002, min_three_stones);
}

void test_extract_pip_colors(void) {
    uint8_t white[15] = {
        0, 1, 1, 1, 2,
        3, 3, 5, 6, 7,
        8, 9, 10, 11, 12
    };
    uint8_t black[15] = {
        25, 25, 24, 24, 23,
        23, 22, 22, 19, 18,
        17, 16, 15, 14, 13
    };

    BoardState state = bg_set_state(white, black);
    // Due to the way the colors are stored we can only check if the white
    // pips are set correctly, note that we start counting at the 1-pip (the bar
    // is always of the same colour.)
    uint32_t pip_colors = bg_extract_pip_colors(state);
    TEST_ASSERT_EQUAL_HEX32(0x000FF7, pip_colors);
}

void test_extract_blocked_pips(void) {
    uint8_t white[15] = {
        0, 1, 1, 1, 2,
        2, 4, 4, 6, 7,
        8, 9, 10, 24, 24
    };
    uint8_t black[15] = {
        25, 23, 23, 23, 22,
        22, 21, 20, 19, 18,
        17, 16, 13, 13, 13
    };
    BoardState state = bg_set_state(white, black);

    // First we test WHITE
    uint32_t blocked_1 = bg_extract_blocked_pips(state, BG_WHITE, 1);
    uint32_t blocked_2 = bg_extract_blocked_pips(state, BG_WHITE, 2);
    uint32_t blocked_3 = bg_extract_blocked_pips(state, BG_WHITE, 3);

    TEST_ASSERT_EQUAL_HEX32(0x10007D7, blocked_1);
    TEST_ASSERT_EQUAL_HEX32(0x1000016, blocked_2);
    TEST_ASSERT_EQUAL_HEX32(0x0000002, blocked_3);

    // now BLACK
    blocked_1 = bg_extract_blocked_pips(state, BG_BLACK, 1);
    blocked_2 = bg_extract_blocked_pips(state, BG_BLACK, 2);
    blocked_3 = bg_extract_blocked_pips(state, BG_BLACK, 3);

    TEST_ASSERT_EQUAL_HEX32(0x2FF2000, blocked_1);
    TEST_ASSERT_EQUAL_HEX32(0x0C02000, blocked_2);
    TEST_ASSERT_EQUAL_HEX32(0x0802000, blocked_3);
}

void test_can_move(void) {
    BoardState state = bg_initial_state();

    // WHITE
    TEST_ASSERT_EQUAL_INT(1, bg_canmove(state, BG_WHITE, 1, 2));  // Correct move
    TEST_ASSERT_EQUAL_INT(1, bg_canmove(state, BG_WHITE, 1, 2));  // Correct move [move on top of the other stone]
    TEST_ASSERT_EQUAL_INT(-1, bg_canmove(state, BG_WHITE, 2, 4)); // pip not occupied
    TEST_ASSERT_EQUAL_INT(-2, bg_canmove(state, BG_WHITE, 12, 10)); // wrong direction
    TEST_ASSERT_EQUAL_INT(-3, bg_canmove(state, BG_WHITE, 12, 13)); // pip blocked
    TEST_ASSERT_EQUAL_INT(-4, bg_canmove(state, BG_WHITE, 12, 127)); // bearing off

    // put one of the stones on the bar
    state = bg_move(state, BG_WHITE, 12, 0);
    TEST_ASSERT_EQUAL_INT(-5, bg_canmove(state, BG_WHITE, 12, 15)); // stones on the bar
    TEST_ASSERT_EQUAL_INT(1, bg_canmove(state, BG_WHITE, 0, 12));   // move stone on the bar

    // BLACK
    TEST_ASSERT_EQUAL_INT(1, bg_canmove(state, BG_BLACK, 24, 23));  // Correct move
    TEST_ASSERT_EQUAL_INT(-1, bg_canmove(state, BG_BLACK, 5, 4));   // pip not occupied
    TEST_ASSERT_EQUAL_INT(-2, bg_canmove(state, BG_BLACK, 8, 10));  // wrong direction
    TEST_ASSERT_EQUAL_INT(-3, bg_canmove(state, BG_BLACK, 8, 1));   // pip blocked
    TEST_ASSERT_EQUAL_INT(-4, bg_canmove(state, BG_BLACK, 6, -1));  // bearing off

    // put one of the stones on the bar
    state = bg_move(state, BG_BLACK, 24, 25);
    TEST_ASSERT_EQUAL_INT(-5, bg_canmove(state, BG_BLACK, 13, 11)); // stones on the bar
    TEST_ASSERT_EQUAL_INT(1, bg_canmove(state, BG_BLACK, 25, 24));  // move stone on the bar
}

void test_move(void) {
    BoardState state = bg_initial_state();

    // Since the initial state is set using moves, the basic functionality is
    // tested if the state is correct now.
    uint64_t lo, hi;
    get_state_halves(state, &lo, &hi);
    TEST_ASSERT_EQUAL_HEX64(0x0055000305000020, lo);
    TEST_ASSERT_EQUAL_HEX64(0x0508010200005030, hi);

    // now test some 'special moves'
    state = bg_move(state, BG_WHITE, 1, 4);
    get_state_halves(state, &lo, &hi);
    TEST_ASSERT_EQUAL_HEX64(0x0055000305010010, lo);
    TEST_ASSERT_EQUAL_HEX64(0x0508090200005030, hi);

    // test hitting white
    state = bg_move(state, BG_BLACK, 6, 4);
    get_state_halves(state, &lo, &hi);
    TEST_ASSERT_EQUAL_HEX64(0x0055000304010011, lo);
    TEST_ASSERT_EQUAL_HEX64(0x0508010200005030, hi);

    // move white from the bar and hit black
    state = bg_move(state, BG_WHITE, 0, 4);
    get_state_halves(state, &lo, &hi);
    TEST_ASSERT_EQUAL_HEX64(0x0055000304010010, lo);
    TEST_ASSERT_EQUAL_HEX64(0x0508091200005030, hi);

    // move black from the bar
    state = bg_move(state, BG_BLACK, 25, 24);
    get_state_halves(state, &lo, &hi);
    TEST_ASSERT_EQUAL_HEX64(0x0055000304010010, lo);
    TEST_ASSERT_EQUAL_HEX64(0x0508090300005030, hi);

    // bear off black
    state = bg_move(state, BG_BLACK, 24, 26);
    get_state_halves(state, &lo, &hi);
    TEST_ASSERT_EQUAL_HEX64(0x0055000304010010, lo);
    TEST_ASSERT_EQUAL_HEX64(0x0508090200005030, hi);

    // bear off white
    state = bg_move(state, BG_WHITE, 1, 26);
    get_state_halves(state, &lo, &hi);
    TEST_ASSERT_EQUAL_HEX64(0x0055000304010000, lo);
    TEST_ASSERT_EQUAL_HEX64(0x0508080200005030, hi); // Color bit cleared when pip becomes empty
}

void test_possible_moves(void) {
    BoardState state = bg_initial_state();
    uint8_t positions_from[15];
    int valid_moves;

    valid_moves = bg_get_possible_moves(state, BG_WHITE, 1, positions_from);
    TEST_ASSERT_EQUAL_INT(3, valid_moves);
    TEST_ASSERT_EQUAL_UINT8(1, positions_from[0]);
    TEST_ASSERT_EQUAL_UINT8(17, positions_from[1]);
    TEST_ASSERT_EQUAL_UINT8(19, positions_from[2]);

    valid_moves = bg_get_possible_moves(state, BG_WHITE, 5, positions_from);
    TEST_ASSERT_EQUAL_INT(2, valid_moves);
    TEST_ASSERT_EQUAL_UINT8(12, positions_from[0]);
    TEST_ASSERT_EQUAL_UINT8(17, positions_from[1]);

    valid_moves = bg_get_possible_moves(state, BG_BLACK, 1, positions_from);
    TEST_ASSERT_EQUAL_INT(3, valid_moves);
    TEST_ASSERT_EQUAL_UINT8(6, positions_from[0]);
    TEST_ASSERT_EQUAL_UINT8(8, positions_from[1]);
    TEST_ASSERT_EQUAL_UINT8(24, positions_from[2]);

    valid_moves = bg_get_possible_moves(state, BG_BLACK, 5, positions_from);
    TEST_ASSERT_EQUAL_INT(2, valid_moves);
    TEST_ASSERT_EQUAL_UINT8(8, positions_from[0]);
    TEST_ASSERT_EQUAL_UINT8(13, positions_from[1]);

    // move the 6 point to 5 point
    state = bg_move(state, BG_BLACK, 6, 5);
    valid_moves = bg_get_possible_moves(state, BG_BLACK, 3, positions_from);
    TEST_ASSERT_EQUAL_INT(5, valid_moves);
    TEST_ASSERT_EQUAL_UINT8(5, positions_from[0]);
    TEST_ASSERT_EQUAL_UINT8(6, positions_from[1]);
    TEST_ASSERT_EQUAL_UINT8(8, positions_from[2]);
    TEST_ASSERT_EQUAL_UINT8(13, positions_from[3]);
    TEST_ASSERT_EQUAL_UINT8(24, positions_from[4]);
}

void test_unique_states(void) {
    BoardState states[10];

    states[0] = ogx::bg_set1_epi8(0x0);
    states[1] = ogx::bg_set1_epi8(0xF);
    states[2] = ogx::bg_set1_epi8(0x6);
    states[3] = ogx::bg_set1_epi8(0x0);
    states[4] = ogx::bg_set1_epi8(0x2);
    states[5] = ogx::bg_set1_epi8(0x2);
    states[6] = ogx::bg_set1_epi8(0x1);
    states[7] = ogx::bg_set1_epi8(0xF);
    states[8] = ogx::bg_set1_epi8(0x0);
    states[9] = ogx::bg_set1_epi8(0x9);

    uint64_t nrof_unique_states = bg_unique_states(states, 10);

    TEST_ASSERT_EQUAL_UINT64(6, nrof_unique_states);
    TEST_ASSERT_EQUAL_UINT8(0x0, get_byte(states[0], 0));
    TEST_ASSERT_EQUAL_UINT8(0x1, get_byte(states[1], 0));
    TEST_ASSERT_EQUAL_UINT8(0x2, get_byte(states[2], 0));
    TEST_ASSERT_EQUAL_UINT8(0x6, get_byte(states[3], 0));
    TEST_ASSERT_EQUAL_UINT8(0x9, get_byte(states[4], 0));
    TEST_ASSERT_EQUAL_UINT8(0xF, get_byte(states[5], 0));
}

/*
 * Regression test for one-point bear-off bug.
 *
 * The bug: bearing off from the one-point (pip 24 for white, pip 1 for black)
 * with dice 1 was incorrectly rejected because the calculated to_position
 * (25 for white, 0 for black) equals the opponent's bar position, triggering
 * the "cannot move to opponent's bar" check before bear-off validation.
 */
void test_one_point_bearoff_white(void) {
    // White with all checkers on pip 24 (their one-point)
    uint8_t white[15] = {24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24};
    uint8_t black[15] = {26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26}; // all borne off

    BoardState state = bg_set_state(white, black);

    // Test that white can bear off from pip 24 with dice 1
    // to_position = 24 + 1 = 25 (which is black's bar numerically)
    // This should be valid because it's a bear-off, not a move to opponent's bar
    int can_bearoff = bg_canmove(state, BG_WHITE, 24, 25);
    TEST_ASSERT_GREATER_THAN(0, can_bearoff);

    // Test bg_get_possible_moves finds the bear-off
    uint8_t positions[15];
    int num_moves = bg_get_possible_moves(state, BG_WHITE, 1, positions);
    TEST_ASSERT_EQUAL_INT(1, num_moves);
    TEST_ASSERT_EQUAL_UINT8(24, positions[0]);

    // Also test dice 2-6 from appropriate points
    // pip 23 + dice 2 = 25: should also be valid bear-off
    uint8_t white2[15] = {23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23};
    state = bg_set_state(white2, black);
    can_bearoff = bg_canmove(state, BG_WHITE, 23, 25);
    TEST_ASSERT_GREATER_THAN(0, can_bearoff);
}

void test_one_point_bearoff_black(void) {
    // Black with all checkers on pip 1 (their one-point)
    uint8_t white[15] = {26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26}; // all borne off
    uint8_t black[15] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};

    BoardState state = bg_set_state(white, black);

    // Test that black can bear off from pip 1 with dice 1
    // to_position = 1 - 1 = 0 (which is white's bar numerically)
    // This should be valid because it's a bear-off, not a move to opponent's bar
    int can_bearoff = bg_canmove(state, BG_BLACK, 1, 0);
    TEST_ASSERT_GREATER_THAN(0, can_bearoff);

    // Test bg_get_possible_moves finds the bear-off
    uint8_t positions[15];
    int num_moves = bg_get_possible_moves(state, BG_BLACK, 1, positions);
    TEST_ASSERT_EQUAL_INT(1, num_moves);
    TEST_ASSERT_EQUAL_UINT8(1, positions[0]);

    // Also test dice 2 from pip 2 (exact bear-off to position 0)
    uint8_t black2[15] = {2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2};
    state = bg_set_state(white, black2);
    can_bearoff = bg_canmove(state, BG_BLACK, 2, 0);
    TEST_ASSERT_GREATER_THAN(0, can_bearoff);
}

void test_one_point_bearoff_doubles(void) {
    // Test the specific reported scenario: all checkers on one-point, rolling 1-1
    uint8_t white[15] = {24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24};
    uint8_t black[15] = {26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26};

    BoardState state = bg_set_state(white, black);

    // Rolling 1-1 (doubles), should be able to bear off 4 checkers
    uint8_t dice[2] = {1, 1};
    BoardState possible_states[BG_MAX_STATES];
    int num_states = bg_get_possible_states(state, possible_states, BG_WHITE, dice);

    // Should find at least 1 state (bearing off 4 checkers)
    TEST_ASSERT_GREATER_THAN(0, num_states);
}

/*
 * The over-roll rule, and the dedicated -7 code that carries it.
 *
 * Bearing off with a die LARGER than the exact distance is legal only from the
 * point furthest from the exit: a checker further back has to be played first.
 * bg_canmove() refuses that with -7 specifically, distinct from -4 (a checker
 * still outside the home board) and -6 (a move onto the opponent's bar), so a
 * caller can tell "play something else first" from "you are not bearing off at
 * all".
 *
 * The bear-off tests above assert legality only, via
 * TEST_ASSERT_GREATER_THAN(0, ...), so until these two the refusal itself was
 * pinned nowhere in the repo. Every value below was read off bg_canmove()
 * rather than off the rule as described.
 */
void test_overroll_bearoff_black(void) {
    uint8_t white[15] = {26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26};
    /* Black home board: 6 on pip 5, 1 on pip 2, 3 on pip 1, the rest borne off.
     * Black's exit is pip 0, so pip 5 is the point furthest from it. */
    uint8_t black[15] = {5, 5, 5, 5, 5, 5, 2, 1, 1, 1, 26, 26, 26, 26, 26};
    BoardState state = bg_set_state(white, black);

    /* Legal over-roll: pip 5 IS the furthest occupied point, so a 6 bears off. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, bg_canmove(state, BG_BLACK, 5, 255),
        "5/off with a 6 over-rolls from the furthest point and must be legal");

    /* Refused: both over-roll from a point nearer the exit while pip 5 is still
     * occupied. to_position is from - die, wrapped in uint8_t. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(-7, bg_canmove(state, BG_BLACK, 2, 255),
        "2/off with a 3 over-rolls while pip 5 is occupied: expected -7");
    TEST_ASSERT_EQUAL_INT_MESSAGE(-7, bg_canmove(state, BG_BLACK, 1, 254),
        "1/off with a 3 over-rolls while pips 2 and 5 are occupied: expected -7");

    /* The rule reaches over-rolls only. The EXACT bear-off from those same two
     * points on that same board stays legal, which is what keeps -7 from being a
     * blanket "something is further back" refusal. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, bg_canmove(state, BG_BLACK, 2, 0),
        "2/off with an exact 2 is not an over-roll");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, bg_canmove(state, BG_BLACK, 1, 0),
        "1/off with an exact 1 is not an over-roll");

    /* And -7 is a different refusal from -4: put one checker outside the home
     * board and the same over-roll is rejected for the earlier reason instead. */
    uint8_t black_outfield[15] = {13, 5, 5, 5, 5, 5, 2, 1, 1, 1, 26, 26, 26, 26, 26};
    BoardState outfield = bg_set_state(white, black_outfield);
    TEST_ASSERT_EQUAL_INT_MESSAGE(-4, bg_canmove(outfield, BG_BLACK, 2, 255),
        "a checker on pip 13 makes this -4 (outfield), not -7 (over-roll)");
}

void test_overroll_bearoff_white(void) {
    uint8_t black[15] = {26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26};
    /* White home board: 3 on pip 21, 2 on pip 24. White's exit is past pip 25,
     * so the LOWER pip number is the point furthest from it: pip 21. */
    uint8_t white[15] = {21, 21, 21, 24, 24, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26};
    BoardState state = bg_set_state(white, black);

    /* Legal over-roll from the furthest point: pip 21 needs a 4 exactly, and a 6
     * bears off because pips 19 and 20 are empty. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, bg_canmove(state, BG_WHITE, 21, 27),
        "21/off with a 6 over-rolls from the furthest point and must be legal");

    /* Refused: pip 24 needs a 1, so a 2 or a 4 over-rolls while pip 21 is still
     * occupied. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(-7, bg_canmove(state, BG_WHITE, 24, 26),
        "24/off with a 2 over-rolls while pip 21 is occupied: expected -7");
    TEST_ASSERT_EQUAL_INT_MESSAGE(-7, bg_canmove(state, BG_WHITE, 24, 28),
        "24/off with a 4 over-rolls while pip 21 is occupied: expected -7");

    /* Exact bear-offs on the same board stay legal. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, bg_canmove(state, BG_WHITE, 24, 25),
        "24/off with an exact 1 is not an over-roll");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, bg_canmove(state, BG_WHITE, 21, 25),
        "21/off with an exact 4 is not an over-roll");
}

/*
 * Regression test: Black bearing off with opponent (white) on bar.
 *
 * Bug: When black does exact bear-off (e.g., from pip 4 with die 4), to_position=0.
 * The blocked check incorrectly treats this as "blocked by opponent" when white
 * has 2+ checkers on their bar (position 0), rejecting the valid bear-off move.
 */
void test_bearoff_with_opponent_on_bar(void) {
    // Black in home board (pips 1,3,4), white has 2 checkers on their bar (pip 0)
    // This is the reported bug scenario: dice 54, black at (1,9), (3,3), (4,2)
    uint8_t white[15] = {0, 0, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26}; // 2 on bar, rest borne off
    uint8_t black[15] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 3, 3, 3, 4, 4, 26}; // 9 on pip 1, 3 on pip 3, 2 on pip 4

    BoardState state = bg_set_state(white, black);

    // Test that black can do exact bear-off from pip 4 with die 4
    // to_position = 4 - 4 = 0, which is white's bar position
    // This should NOT be blocked just because white has checkers on bar
    int can_bearoff = bg_canmove(state, BG_BLACK, 4, 0);
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, can_bearoff,
        "Black should be able to bear off from pip 4 with die 4 even when white has checkers on bar");

    // Test that with dice 5,4, black can use both dice
    // The only legal play is: bear off from pip 4 twice (once with each die)
    uint8_t dice[2] = {5, 4};
    BoardState possible_states[BG_MAX_STATES];
    int num_states = bg_get_possible_states(state, possible_states, BG_WHITE, dice);

    // Note: We're testing BLACK's moves, but bg_get_possible_states takes the current player
    num_states = bg_get_possible_states(state, possible_states, BG_BLACK, dice);

    // Should find exactly one resulting state (both checkers borne off from pip 4)
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, num_states,
        "Black with 54 should have legal moves");

    // Verify the resulting state has 0 checkers on pip 4 (both borne off)
    uint8_t pips[26], colors[26];
    bg_get_pips(possible_states[0], pips, colors);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, pips[4],
        "After 54, pip 4 should have 0 checkers (both borne off)");
}

/*
 * Test exact bear-off when opponent has single checker on bar (no blocking).
 */
void test_bearoff_opponent_single_on_bar(void) {
    // White has 1 checker on bar - shouldn't block anything
    uint8_t white[15] = {0, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26}; // 1 on bar
    uint8_t black[15] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}; // 15 on pip 1

    BoardState state = bg_set_state(white, black);

    // Black bearing off from pip 1 should work
    int can_bearoff = bg_canmove(state, BG_BLACK, 1, 0);
    TEST_ASSERT_GREATER_THAN(0, can_bearoff);
}

/*
 * Test white bearing off when black (opponent) has checkers on bar.
 *
 * Bug scenario: White wants to bear off from pip 24 with die 1.
 * to_position = 24 + 1 = 25 (which is black's bar position).
 * If black has 2+ checkers on their bar, move generation might incorrectly
 * consider position 25 as "blocked" and reject the bear-off.
 */
void test_white_bearoff_with_black_on_bar(void) {
    // White has all checkers in home board (pips 19-24)
    // Black has 2 checkers on their bar (pip 25)
    uint8_t white[15] = {19, 19, 19, 20, 20, 20, 21, 21, 22, 22, 23, 23, 24, 24, 24};
    uint8_t black[15] = {25, 25, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26}; // 2 on bar

    BoardState state = bg_set_state(white, black);

    // Test that white can bear off from pip 24 with die 1
    // to_position = 24 + 1 = 25 (which is black's bar)
    // This should be valid because it's a bear-off, not a move to opponent's bar
    int can_bearoff = bg_canmove(state, BG_WHITE, 24, 25);
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, can_bearoff,
        "White should be able to bear off from pip 24 with die 1 even when black has checkers on bar");

    // Test bg_get_possible_moves finds the bear-off
    uint8_t positions[15];
    int num_moves = bg_get_possible_moves(state, BG_WHITE, 1, positions);
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, num_moves,
        "White should have at least one legal move with die 1");

    // Verify pip 24 is in the list of valid moves
    int found_pip24 = 0;
    for (int i = 0; i < num_moves; i++) {
        if (positions[i] == 24) found_pip24 = 1;
    }
    TEST_ASSERT_TRUE_MESSAGE(found_pip24,
        "Bear-off from pip 24 should be in the list of valid moves");

    // Test full move generation with dice 1,1 (doubles)
    uint8_t dice[2] = {1, 1};
    BoardState possible_states[BG_MAX_STATES];
    int num_states = bg_get_possible_states(state, possible_states, BG_WHITE, dice);
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, num_states,
        "White should have legal moves with 1,1 when able to bear off");
}

/*
 * Test white bearing off with exact dice when black has multiple checkers on bar.
 * This is a more comprehensive test checking various dice values.
 */
void test_white_bearoff_various_dice_black_on_bar(void) {
    // White has checkers on pip 19 (6-point from bear-off)
    // Black has 2 checkers on bar
    uint8_t white[15] = {19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19}; // 15 on pip 19
    uint8_t black[15] = {25, 25, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26}; // 2 on bar

    BoardState state = bg_set_state(white, black);

    // With die 6, white can bear off exactly from pip 19 (19 + 6 = 25)
    int can_bearoff = bg_canmove(state, BG_WHITE, 19, 25);
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, can_bearoff,
        "White should be able to bear off from pip 19 with die 6");

    uint8_t positions[15];
    int num_moves = bg_get_possible_moves(state, BG_WHITE, 6, positions);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, num_moves,
        "White should have exactly 1 legal move with die 6 (bear off from pip 19)");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(19, positions[0],
        "The move should be from pip 19");
}

/*
 * Test Black bearing off with 5-2 when White has a checker on bar.
 * Black should be able to bear off 2 checkers.
 */
void test_black_bearoff_52_white_on_bar(void) {
    // Black in home board (pips 1-6), White has 1 on bar + rest in home board
    // OGID: 0mmmmnnnnoo:112223334455566:N0N:52:W:IW:0:0:0:0  (Black to move)
    // Black: 2 on pip 1, 3 on pip 2, 3 on pip 3, 2 on pip 4, 3 on pip 5, 2 on pip 6 = 15
    // White: 1 on bar (pip 0), 4 on pip 22, 4 on pip 23, 2 on pip 24 = 11 (4 borne off)
    uint8_t black[15] = {1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 5, 6, 6};
    uint8_t white[15] = {0, 22, 22, 22, 22, 23, 23, 23, 23, 24, 24, 26, 26, 26, 26};

    BoardState state = bg_set_state(white, black);

    // Verify White has 1 on bar
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(1, pips[0],
        "White should have 1 checker on bar (pip 0)");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(BG_WHITE, colors[0],
        "The checker on pip 0 should be White");

    // Black should be able to bear off from pip 5 with die 5
    int can_5 = bg_canmove(state, BG_BLACK, 5, 0);
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, can_5,
        "Black should be able to bear off from pip 5 with die 5 (White on bar shouldn't block)");

    // Black should be able to bear off from pip 2 with die 2
    int can_2 = bg_canmove(state, BG_BLACK, 2, 0);
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, can_2,
        "Black should be able to bear off from pip 2 with die 2 (White on bar shouldn't block)");

    // Generate all possible states with 5-2
    uint8_t dice[2] = {5, 2};
    BoardState possible_states[BG_MAX_STATES];
    int num_states = bg_get_possible_states(state, possible_states, BG_BLACK, dice);
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, num_states,
        "Black should have legal moves with 5-2");

    // Count states where Black borne off 2 checkers
    int states_with_2_off = 0;
    for (int s = 0; s < num_states; s++) {
        int remaining = bg_checker_count(possible_states[s], BG_BLACK);
        if (15 - remaining == 2) states_with_2_off++;
    }

    TEST_ASSERT_GREATER_THAN_MESSAGE(0, states_with_2_off,
        "Black should have at least 1 state where 2 checkers are borne off (5 from pip 5, 2 from pip 2)");
}

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_bit_zip);
    RUN_TEST(test_set_state);
    RUN_TEST(test_extract_occupied);
    RUN_TEST(test_extract_pip_colors);
    RUN_TEST(test_extract_blocked_pips);
    RUN_TEST(test_can_move);
    RUN_TEST(test_move);
    RUN_TEST(test_possible_moves);
    RUN_TEST(test_unique_states);

    // One-point bear-off regression tests
    RUN_TEST(test_one_point_bearoff_white);
    RUN_TEST(test_one_point_bearoff_black);
    RUN_TEST(test_one_point_bearoff_doubles);
    RUN_TEST(test_overroll_bearoff_black);
    RUN_TEST(test_overroll_bearoff_white);

    // Bear-off with opponent on bar regression tests
    RUN_TEST(test_bearoff_with_opponent_on_bar);
    RUN_TEST(test_bearoff_opponent_single_on_bar);
    RUN_TEST(test_white_bearoff_with_black_on_bar);
    RUN_TEST(test_white_bearoff_various_dice_black_on_bar);
    RUN_TEST(test_black_bearoff_52_white_on_bar);

    return UNITY_END();
}
