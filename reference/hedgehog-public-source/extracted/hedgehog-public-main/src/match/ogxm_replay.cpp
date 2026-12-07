#include "ogxm_replay.hpp"
#include "ogxm_format.hpp"
#include "match_score.hpp"
#include <cstring>
#include <cstdlib>

namespace ogxm {

// Largest number of distinct legal states reachable from a single roll. Matches
// the engine-wide MAX_SUCCESSOR_STATES cap (the move generator never exceeds
// it); kept local so the replay unit does not pull in the SIMD explorer header.
static constexpr int kMaxLegalSuccessors = 4096;

static BoardState board_from_initial(const int8_t board[26], bool is_default) {
    if (is_default) return bg_initial_state();

    uint8_t white[15], black[15];
    int wi = 0, bi = 0;

    for (int point = 0; point < 26; point++) {
        int val = board[point];
        if (val > 0) {
            for (int j = 0; j < val && wi < 15; j++)
                white[wi++] = static_cast<uint8_t>(point);
        } else if (val < 0) {
            for (int j = 0; j < -val && bi < 15; j++)
                black[bi++] = static_cast<uint8_t>(point);
        }
    }

    while (wi < 15) white[wi++] = OGID_PIP_BORNE_OFF;
    while (bi < 15) black[bi++] = OGID_PIP_BORNE_OFF;

    return bg_set_state(white, black);
}

static BoardState apply_ply_moves(BoardState state, const OgxmPly& ply) {
    for (int i = 0; i < ply.num_moves; i++) {
        uint8_t start = ply.moves[i][0];
        uint8_t pips = ply.moves[i][1];
        if (pips == 0) continue;

        // bg_move convention: white (color=1) moves from+dice (toward 25+),
        // black (color=0) moves from-dice (toward 0, wraps via uint8).
        // position_to >= 26 means bearing off for either color.
        uint8_t dest = start + static_cast<uint8_t>(
            static_cast<int8_t>(pips) * (-1 + 2 * ply.color));

        state = bg_move(state, ply.color, start, dest);
    }

    return state;
}

// Apply a checker ply and verify the result is a legal play of (d1,d2) from
// `before`. bg_move "assumes valid" and underflows the packed board nibbles on
// corrupt input, so the computed result is accepted only if it is a member of
// the legal successor set for the rolled dice. That set is generated under the
// full move rules (both-dice-if-possible, larger-die fallback, doubles
// max-moves, bar entry, bear-off) and every member conserves checkers, so this
// single membership test covers dice usage, legality, AND checker conservation.
// Returns false (leaving *after untouched) for an illegal or corrupt ply so the
// caller can fail the whole replay rather than feed garbage into NN eval / OGID
// formatting. A genuine forced pass (no legal play) is encoded with no moves;
// bg_get_possible_states then returns the unchanged state as the sole legal
// result, so num_moves==0 validates iff the side truly had nothing to play.
static bool apply_and_validate_ply(BoardState before, const OgxmPly& ply,
                                   int d1, int d2, BoardState* after) {
    if (d1 < 1 || d1 > 6 || d2 < 1 || d2 > 6) return false;

    BoardState result = apply_ply_moves(before, ply);

    uint8_t dice[2] = { static_cast<uint8_t>(d1), static_cast<uint8_t>(d2) };
    BoardState* legal = static_cast<BoardState*>(
        malloc(kMaxLegalSuccessors * sizeof(BoardState)));
    if (!legal) return false;
    int n = bg_get_possible_states(before, legal, ply.color, dice);
    bool ok = false;
    for (int i = 0; i < n && i < kMaxLegalSuccessors; i++) {
        if (legal[i] == result) { ok = true; break; }
    }
    free(legal);
    if (ok) *after = result;
    return ok;
}

// A roll entered and then resigned on rather than played. It is stored as a
// dice ply with no moves followed by the resignation, so the roll survives in
// the record. It is exempt from the legality check (the player had plays, they
// just made none) and leaves the board as it was. A genuine dance followed by
// a resignation also matches, harmlessly: it has nothing to validate either.
static bool is_unplayed_roll(const std::vector<OgxmPly>& plies, size_t i) {
    return format::is_dice_action(plies[i].action_id) &&
           plies[i].num_moves == 0 &&
           i + 1 < plies.size() &&
           format::is_resign_action(plies[i + 1].action_id);
}

/**
 * Build an OGIDInfo with full match context for OGID formatting.
 */
static void build_ogid_info(OGIDInfo* info, uint8_t to_move,
                            int d1, int d2,
                            uint8_t cube_owner, int cube_log2,
                            char cube_action, const char* game_state,
                            const ReplayContext& ctx, int move_id,
                            bool is_crawford, bool is_last_game) {
    ogid_info_init(info);
    info->color = to_move;
    info->dice[0] = d1;
    info->dice[1] = d2;
    info->cube.value = cube_log2;
    info->cube.owner = cube_owner;
    info->cube.action = cube_action;
    info->score[0] = ctx.white_score;
    info->score[1] = ctx.black_score;
    info->match_length = ctx.match_length;
    info->move_id = move_id;
    // Crawford / last-game state must reach the formatted OGID so cube analysis
    // of Crawford games (no doubling) and money last-game sessions is correct.
    info->is_crawford = is_crawford;
    info->is_last_game = is_last_game;
    strncpy(info->game_state, game_state, sizeof(info->game_state) - 1);
    info->game_state[sizeof(info->game_state) - 1] = '\0';
}

bool replay_game(const OgxmGame& game, const ReplayContext& ctx, ReplayGame* out) {
    out->game_index = game.game_index;
    out->plies.clear();
    out->plies.reserve(game.plies.size());

    BoardState state = board_from_initial(game.initial_board, game.is_default_board);

    // Per-game cube/match flags (constant for the whole game), threaded into
    // every formatted OGID so cube analysis sees Crawford / last-game state.
    const bool is_crawford = (game.flags & 0x01) != 0;
    const bool is_last_game = (game.flags & 0x02) != 0;

    // Track cube state and game state within the game
    uint8_t cube_owner = OGID_CUBE_CENTERED;
    char cube_action = OGID_ACTION_NONE;
    int cube_log2 = 0;  // 2^0 = 1
    int move_id = 0;
    bool awaiting_response = false;  // a double has been offered, not yet answered

    // Determine initial game state from first ply
    // If first_to_move is explicitly set, use it; otherwise infer from first ply
    const char* cur_state = OGID_STATE_INITIAL_BOTH;
    bool is_first_ply = true;

    // Ensure first_to_move is set (infer from first ply if missing)
    // This is stored in the game struct and used by the frontend to
    // correctly assign player colors during analysis display.
    // Note: we don't modify the game here; the field should be set at parse time.

    for (size_t pi = 0; pi < game.plies.size(); pi++) {
        const OgxmPly& ply = game.plies[pi];
        ReplayPly rp;
        rp.position_before = state;
        rp.color = ply.color;
        rp.action_id = ply.action_id;
        rp.d1 = 0;
        rp.d2 = 0;
        rp.is_opening_roll = 0;
        rp.is_unplayed_roll = is_unplayed_roll(game.plies, pi) ? 1 : 0;

        // --- Action sequencing validation (T15, OGXM R3) ---
        // A take/drop is legal only in response to a standing double offer, and
        // while an offer is pending no other action (roll, double, set-position)
        // may intervene - so is_response must equal awaiting_response. A double
        // is legal only from the cube owner or a centered cube. A malformed
        // sequence fails the whole replay rather than silently mis-tracking the
        // cube (e.g. a TAKE with no DOUBLE used to still increment cube_log2).
        bool is_response = (ply.action_id == format::ACTION_TAKE ||
                            ply.action_id == format::ACTION_DROP);
        if (is_response != awaiting_response) return false;
        if (ply.action_id == format::ACTION_DOUBLE) {
            uint8_t my_cube = (ply.color == BG_WHITE) ? OGID_CUBE_WHITE
                                                      : OGID_CUBE_BLACK;
            if (cube_owner != OGID_CUBE_CENTERED && cube_owner != my_cube)
                return false;
        }

        OGIDInfo info;

        if (format::is_dice_action(ply.action_id)) {
            // Checker move: dice rolled, state is R (or IB for opening)
            const auto& dm = format::DICE_TABLE[ply.action_id];
            rp.d1 = dm.d1;
            rp.d2 = dm.d2;
            rp.is_opening_roll = is_first_ply ? 1 : 0;
            const char* before_state = is_first_ply ? OGID_STATE_INITIAL_BOTH
                                                    : OGID_STATE_ROLLED;
            build_ogid_info(&info, ply.color, dm.d1, dm.d2,
                            cube_owner, cube_log2, cube_action,
                            before_state, ctx, move_id, is_crawford, is_last_game);
        } else if (ply.action_id == format::ACTION_DOUBLE) {
            // Doubling: player's turn, can double → state C (or A after take)
            build_ogid_info(&info, ply.color, 0, 0,
                            cube_owner, cube_log2, cube_action,
                            cur_state, ctx, move_id, is_crawford, is_last_game);
        } else if (ply.action_id == format::ACTION_TAKE ||
                   ply.action_id == format::ACTION_DROP) {
            // Responding to double: state D, cube action O
            build_ogid_info(&info, ply.color, 0, 0,
                            cube_owner, cube_log2, OGID_ACTION_DOUBLE,
                            OGID_STATE_DOUBLE_OFFERED, ctx, move_id, is_crawford, is_last_game);
        } else {
            build_ogid_info(&info, ply.color, 0, 0,
                            cube_owner, cube_log2, cube_action,
                            cur_state, ctx, move_id, is_crawford, is_last_game);
        }
        ogid_format_full(state, &info, rp.ogid_before);

        // Apply the action and compute the state AFTER this ply
        const char* after_state;
        char after_cube_action = OGID_ACTION_NONE;

        if (format::is_dice_action(ply.action_id)) {
            if (!rp.is_unplayed_roll) {
                BoardState next;
                if (!apply_and_validate_ply(state, ply, rp.d1, rp.d2, &next))
                    return false;  // illegal / corrupt checker play
                state = next;
            }
            move_id++;
            is_first_ply = false;
            after_state = OGID_STATE_CHECKER_DONE;  // C
            after_cube_action = OGID_ACTION_NONE;
        } else if (ply.action_id == format::ACTION_DOUBLE) {
            awaiting_response = true;
            after_state = OGID_STATE_DOUBLE_OFFERED;  // D
            after_cube_action = OGID_ACTION_DOUBLE;   // O
        } else if (ply.action_id == format::ACTION_TAKE) {
            awaiting_response = false;
            cube_log2++;
            cube_owner = (ply.color == BG_WHITE) ? OGID_CUBE_WHITE : OGID_CUBE_BLACK;
            after_state = OGID_STATE_AFTER_TAKE;      // A
            after_cube_action = OGID_ACTION_TAKE;      // T
        } else if (ply.action_id == format::ACTION_DROP) {
            awaiting_response = false;
            after_state = OGID_STATE_GAME_OVER;        // G
            after_cube_action = OGID_ACTION_PASS;      // P
        } else if (ply.action_id == format::ACTION_SET_POSITION) {
            // Mid-game position correction: override the reconstructed board.
            // No checker/cube semantics; downstream plies replay from here.
            state = board_from_initial(ply.set_board, false);
            after_state = cur_state;
            after_cube_action = cube_action;
        } else {
            after_state = cur_state;
            after_cube_action = cube_action;
        }

        // Format ogid_after: opponent to move (for a set-position correction,
        // ply.color is the side on roll in the corrected position).
        rp.position_after = state;
        uint8_t next_color = (ply.action_id == format::ACTION_SET_POSITION)
                                 ? ply.color : (1 - ply.color);
        build_ogid_info(&info, next_color, 0, 0,
                        cube_owner, cube_log2, after_cube_action,
                        after_state, ctx, move_id, is_crawford, is_last_game);
        ogid_format_full(state, &info, rp.ogid_after);

        // Carry forward state for the next ply
        cur_state = after_state;
        cube_action = after_cube_action;

        out->plies.push_back(rp);
    }

    out->final_position = state;
    return true;
}

bool replay_match(const OgxmMatch& match, std::vector<ReplayGame>* out) {
    out->clear();
    out->reserve(match.games.size());

    ReplayContext ctx;
    ctx.match_length = match.match_length;
    // A transcription joined part way through starts at the score it was joined
    // at, not 0-0. Seeding the walk here is what puts every replayed ply at the
    // score its players were actually at.
    ctx.white_score = match.white_score_start;
    ctx.black_score = match.black_score_start;

    for (const auto& game : match.games) {
        ReplayGame rg;
        if (!replay_game(game, ctx, &rg)) return false;
        out->push_back(std::move(rg));

        // Update scores for the next game. A game banks only what its winner
        // still needed, so a match-deciding gammon cannot push the score past
        // the target (see match_score.hpp).
        if (game.winner == 0) {
            ctx.white_score += cap_points_won(
                ctx.match_length, ctx.white_score, game.points_won);
        } else if (game.winner == 1) {
            ctx.black_score += cap_points_won(
                ctx.match_length, ctx.black_score, game.points_won);
        }
    }

    return true;
}

}  // namespace ogxm
