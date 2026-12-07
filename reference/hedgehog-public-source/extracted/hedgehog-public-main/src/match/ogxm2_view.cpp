#include "ogxm2_view.hpp"
#include "ogxm2_replay.hpp"
#include "ogxm2_score.hpp"
#include "ogxm2_validate.hpp"
#include "../ogid.h"

#include <cstring>

namespace ogxm {
namespace v2 {

using namespace schema;

namespace {

char cube_owner_char(uint32_t seat) {
    if (seat == Seat_white) return OGID_CUBE_WHITE;
    if (seat == Seat_black) return OGID_CUBE_BLACK;
    return OGID_CUBE_CENTERED;
}

int log2_of(uint64_t v) {
    int n = 0;
    while (v > 1) {
        v >>= 1;
        ++n;
    }
    return n;
}

// What a game's OGIDs share, and the cube as it stands.
struct GameState {
    int score[2] = {0, 0};
    uint32_t match_length = 0;
    bool crawford = false;
    bool last_game = false;
    int cube_log2 = 0;
    char cube_owner = OGID_CUBE_CENTERED;
    char cube_action = OGID_ACTION_NONE;
    const char* state = OGID_STATE_INITIAL_BOTH;
    int move_id = 0;

    std::string ogid(BoardState board, uint8_t to_move, int d1, int d2, char action, const char* game_state) const {
        OGIDInfo info;
        ogid_info_init(&info);
        info.color = to_move;
        info.dice[0] = d1;
        info.dice[1] = d2;
        info.cube.value = cube_log2;
        info.cube.owner = cube_owner;
        info.cube.action = action;
        info.score[0] = score[0];
        info.score[1] = score[1];
        info.match_length = static_cast<int>(match_length);
        info.move_id = move_id;
        info.is_crawford = crawford;
        info.is_last_game = last_game;
        strncpy(info.game_state, game_state, sizeof(info.game_state) - 1);
        info.game_state[sizeof(info.game_state) - 1] = '\0';
        char buf[OGID_MAX_LENGTH];
        ogid_format_full(board, &info, buf);
        return buf;
    }
};

bool is_response(uint32_t a) { return a == Action_take || a == Action_drop || a == Action_beaver; }
bool ends_by_choice(uint32_t a) { return a == Action_resign_game || a == Action_resign_match || a == Action_forfeit; }

// Before: the dice on a roll, the offer on an answer to one. An illegal play is
// its roller's roll, where its decisions are taken (7).
std::string ogid_before(const GameState& st, const PlyRecord& p, BoardState before, bool first_roll) {
    const uint32_t a = real_action(p);
    const uint8_t color = engine_color(p.head.seat);
    const char* rolled = first_roll ? OGID_STATE_INITIAL_BOTH : OGID_STATE_ROLLED;
    if (is_dice_action(a)) {
        const DiceEntry& d = DICE_TABLE[a];
        return st.ogid(before, color, d.d1, d.d2, st.cube_action, rolled);
    }
    if (a == Action_set_position && p.extras && p.extras->illegal && p.extras->dice) {
        const Dice& d = *p.extras->dice;
        return st.ogid(before, static_cast<uint8_t>(1 - color), d[0], d[1], st.cube_action, rolled);
    }
    if (is_response(a)) return st.ogid(before, color, 0, 0, OGID_ACTION_DOUBLE, OGID_STATE_DOUBLE_OFFERED);
    return st.ogid(before, color, 0, 0, st.cube_action, st.state);
}

GameView view_game(const GameSection& g, const ReplayedGame& rg, GameState st) {
    GameView out;
    out.failed_at = rg.failed_at;
    st.cube_log2 = log2_of(g.record.initial_cube_value.value_or(1)) + static_cast<int>(g.record.auto_doubles.value_or(0));
    st.cube_owner = cube_owner_char(g.record.initial_cube_owner.value_or(Seat_centred));
    out.score[0] = st.score[0];
    out.score[1] = st.score[1];
    bool pending = false, after_beaver = false, first_roll = true;
    int pre_double = 0;
    // The cube walk runs past a board failure, since it reads only the actions.
    for (size_t i = 0; i < g.plies.size(); ++i) {
        const bool replayed = i < rg.plies.size();
        const PlyRecord& p = g.plies[i];
        const uint32_t a = real_action(p);
        const uint8_t color = engine_color(p.head.seat);
        const char own = color == BG_WHITE ? OGID_CUBE_WHITE : OGID_CUBE_BLACK;
        const bool raccoon = a == Action_raccoon;
        if ((is_response(a) != pending && !(pending && ends_by_choice(a))) || (raccoon && !after_beaver) ||
            (a == Action_double && st.cube_owner != OGID_CUBE_CENTERED && st.cube_owner != own)) {
            if (replayed) out.failed_at = i;
            break;
        }
        out.cube_log2.push_back(st.cube_log2);
        after_beaver = false;
        PlyView v;
        const PlyRecord* next = i + 1 < g.plies.size() ? &g.plies[i + 1] : nullptr;
        v.unplayed_roll = is_unplayed_roll(p, next);

        if (replayed) v.ogid_before = ogid_before(st, p, rg.plies[i].before, first_roll);

        // After: the cube and the state the next ply starts from.
        const char* after_state = st.state;
        char after_action = st.cube_action;
        if (is_dice_action(a) || a == Action_pass) {
            st.move_id++;
            first_roll = false;
            after_state = OGID_STATE_CHECKER_DONE;
            after_action = OGID_ACTION_NONE;
        } else if (a == Action_double) {
            pending = true;
            pre_double = st.cube_log2;
            after_state = OGID_STATE_DOUBLE_OFFERED;
            after_action = OGID_ACTION_DOUBLE;
        } else if (a == Action_take || a == Action_beaver || raccoon) {
            pending = false;
            after_beaver = a == Action_beaver;
            st.cube_log2 = pre_double + (a == Action_take ? 1 : a == Action_beaver ? 2 : 3);
            st.cube_owner = own;
            after_state = OGID_STATE_AFTER_TAKE;
            after_action = OGID_ACTION_TAKE;
        } else if (a == Action_drop) {
            pending = false;
            after_state = OGID_STATE_GAME_OVER;
            after_action = OGID_ACTION_PASS;
        } else if (a == Action_cube_set) {
            st.cube_log2 = log2_of(p.extras->cube_value.value_or(1));
            st.cube_owner = cube_owner_char(p.extras->cube_owner.value_or(Seat_centred));
        }
        // An edit leaves its own seat on roll (M2); every other ply the opponent.
        const bool edit = a == Action_set_position || a == Action_cube_set;
        const uint8_t next_color = edit ? color : static_cast<uint8_t>(1 - color);
        st.state = after_state;
        st.cube_action = after_action;
        if (!replayed) continue;
        v.ogid_after = st.ogid(rg.plies[i].after, next_color, 0, 0, after_action, after_state);
        out.plies.push_back(std::move(v));
    }
    return out;
}

}  // namespace

std::vector<GameView> view_games(const File& f) {
    const std::vector<ReplayedGame> replayed = replay(f);
    const ScoreWalk w = walk_scores(f);
    std::vector<GameView> out;
    for (size_t gi = 0; gi < f.games.size(); ++gi) {
        GameState st;
        st.match_length = f.mtch->match_length;
        st.score[0] = static_cast<int>(w.before[gi][0] / SCORE_UNIT);
        st.score[1] = static_cast<int>(w.before[gi][1] / SCORE_UNIT);
        st.crawford = w.crawford[gi];
        st.last_game = f.games[gi].record.is_last_game;
        out.push_back(view_game(f.games[gi], replayed[gi], st));
        out.back().crawford = w.crawford[gi];
    }
    return out;
}

}  // namespace v2
}  // namespace ogxm
