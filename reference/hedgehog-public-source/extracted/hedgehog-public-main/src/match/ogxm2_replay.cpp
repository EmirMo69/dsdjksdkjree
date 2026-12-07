#include "ogxm2_replay.hpp"
#include "ogxm2_validate.hpp"
#include "../ogid.h"

#include <cstdlib>

namespace ogxm {
namespace v2 {

namespace {

// The engine never generates more successors than this from one roll.
constexpr int MAX_SUCCESSORS = 4096;

int checkers_per_side(uint32_t variant) { return variant == schema::Variant_hypergammon ? 3 : 15; }

// A board as the engine's state, or false when a side holds more checkers
// than the variant has (M1). Checkers the board does not place are off.
bool board_state(const Board26& board, uint32_t variant, BoardState* out) {
    const int n = checkers_per_side(variant);
    uint8_t white[15], black[15];
    int wi = 0, bi = 0;
    for (int point = 0; point < 26; ++point) {
        const int v = board[point];
        for (int k = 0; k < (v > 0 ? v : -v); ++k) {
            if ((v > 0 ? wi : bi) >= n) return false;
            (v > 0 ? white[wi++] : black[bi++]) = static_cast<uint8_t>(point);
        }
    }
    while (wi < 15) white[wi++] = OGID_PIP_BORNE_OFF;
    while (bi < 15) black[bi++] = OGID_PIP_BORNE_OFF;
    *out = bg_set_state(white, black);
    return true;
}

bool legal_play(BoardState before, uint8_t seat, uint32_t action, BoardState after) {
    const schema::DiceEntry& d = schema::DICE_TABLE[action];
    uint8_t dice[2] = {static_cast<uint8_t>(d.d1), static_cast<uint8_t>(d.d2)};
    BoardState* legal = static_cast<BoardState*>(malloc(MAX_SUCCESSORS * sizeof(BoardState)));
    if (!legal) return false;
    const int n = bg_get_possible_states(before, legal, engine_color(seat), dice);
    bool ok = false;
    for (int i = 0; i < n && i < MAX_SUCCESSORS && !ok; ++i) ok = legal[i] == after;
    free(legal);
    return ok;
}

ReplayedGame replay_game(const GameSection& g, uint32_t variant) {
    ReplayedGame out;
    BoardState state{};
    Board26 start{};
    if (g.record.initial_board) {
        start = *g.record.initial_board;
    } else if (variant <= schema::Variant_longgammon) {
        const schema::Board open = schema::opening_board(variant);
        for (int i = 0; i < 26; ++i) start[i] = open.points[i];
    } else {
        out.failed_at = 0;
        return out;
    }
    if (!board_state(start, variant, &state)) {
        out.failed_at = 0;
        return out;
    }
    for (size_t i = 0; i < g.plies.size(); ++i) {
        const PlyRecord& p = g.plies[i];
        const uint32_t a = real_action(p);
        ReplayedPly rp;
        rp.before = state;
        if (is_dice_action(a)) {
            const PlyRecord* next = i + 1 < g.plies.size() ? &g.plies[i + 1] : nullptr;
            if (!is_unplayed_roll(p, next)) {
                BoardState after;
                if (!apply_steps(state, p.head.seat, p.head.steps, &after) ||
                    !legal_play(state, p.head.seat, a, after)) {
                    out.failed_at = i;
                    return out;
                }
                state = after;
                if (!out.borne_off_at && bg_checker_count(state, engine_color(p.head.seat)) == 0)
                    out.borne_off_at = i;
            }
        } else if (a == schema::Action_set_position) {
            if (!board_state(*p.extras->board, variant, &state)) {
                out.failed_at = i;
                return out;
            }
        } else if (a > schema::Action_pass) {
            out.failed_at = i;
            return out;
        }
        rp.after = state;
        out.plies.push_back(rp);
    }
    return out;
}

}  // namespace

bool apply_steps(BoardState before, uint8_t seat, const Steps& steps, BoardState* after) {
    const uint8_t color = engine_color(seat);
    BoardState state = before;
    for (const Step& s : steps) {
        const int dest = color == BG_WHITE ? s.from + s.pips : s.from - s.pips;
        const uint8_t to = static_cast<uint8_t>(dest);
        if (bg_canmove(state, color, s.from, to) != 1) return false;
        state = bg_move(state, color, s.from, to);
    }
    *after = state;
    return true;
}

std::vector<ReplayedGame> replay(const File& f) {
    std::vector<ReplayedGame> out;
    const uint32_t variant = f.mtch ? f.mtch->variant : schema::Variant_backgammon;
    for (const GameSection& g : f.games) out.push_back(replay_game(g, variant));
    return out;
}

}  // namespace v2
}  // namespace ogxm
