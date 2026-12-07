#ifndef OGX_NN_EXPERTS_POSITION_CLASSIFIERS_HPP
#define OGX_NN_EXPERTS_POSITION_CLASSIFIERS_HPP

// OGX position-class routers — the engine-neutral home for the board-class
// classifiers (3-way contact/race/crashed and 4-way contact/race/crashed/
// special) and the game-plan classifier + ensemble router indices. Single
// source per quantity: the per-engine classifiers keep their historical
// entry-point names as thin forwarders to these, and the ensemble router
// indices are persisted in OGXF expert features — their integer values are a
//
// Header-only (inline, pure). Builds on the neutral board adapters + scalars.

#include "../../backgammon.hpp"
#include "board_adapters.hpp"
#include <cstdint>
#include <cstdlib>

namespace ogx::nn::experts {

// ==========================================================================
// 3-way position class: 0 = contact, 1 = race, 2 = crashed.
// ==========================================================================
//
// A side is CRASHED when it is stuck deep with too few active checkers; the
// exact rule combines a `tot <= 6` threshold with two "held on the 1-/2-point"
// refinements. RACE is when the two sides' rear checkers have passed each other
// (no further contact possible). Otherwise CONTACT.
namespace detail {

struct ClassHalf {
    unsigned int board[25];
    int nBack;
    unsigned int tot;
};

inline ClassHalf decode_class_half(const uint8_t pips[26], const uint8_t colors[26],
                                   uint8_t side) {
    ClassHalf h{};
    int my_bar = (side == BG_WHITE) ? 0 : 25;
    h.board[24] = pips[my_bar];
    h.tot = pips[my_bar];
    for (int p = 1; p <= 24; p++) {
        if (pips[p] == 0 || colors[p] != side) continue;
        int side_pt = (side == BG_WHITE) ? (25 - p) : p;
        h.board[side_pt - 1] = pips[p];
        h.tot += pips[p];
    }
    h.nBack = -1;
    for (int i = 24; i >= 0; --i) {
        if (h.board[i]) { h.nBack = i; break; }
    }
    return h;
}

inline bool half_is_crashed(const ClassHalf& s) {
    if (s.tot <= 6) return true;
    if (s.board[0] > 1) {
        if (s.tot <= 6 + s.board[0]) return true;
        if (s.board[1] > 1) {
            int residue = 1 + (int)s.tot - (int)s.board[0] - (int)s.board[1];
            if (residue <= 6) return true;
        }
    } else {
        if (s.board[1] >= 1 && s.tot <= 6 + (s.board[1] - 1)) return true;
    }
    return false;
}

}  // namespace detail

inline int position_class_3(BoardState state) {
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);

    detail::ClassHalf side0 = detail::decode_class_half(pips, colors, BG_WHITE);
    detail::ClassHalf side1 = detail::decode_class_half(pips, colors, BG_BLACK);

    if (side0.nBack < 0 || side1.nBack < 0) {
        // Endgame fallback — OGX endgame tables intercept before NN dispatch.
        return 1;  // race
    }

    if (side0.nBack + side1.nBack > 22) {
        if (detail::half_is_crashed(side0) || detail::half_is_crashed(side1)) {
            return 2;  // crashed
        }
        return 0;  // contact
    }
    return 1;  // race
}

// ==========================================================================
// 4-way position class: 0 = contact, 1 = race, 2 = crashed, 3 = special,
// -1 = over (a side has borne off all checkers).
// ==========================================================================
namespace detail {

struct ClassSideScalars { int count; int pip; int rearmost; };

inline ClassSideScalars precompute_class_side(const int* side) {
    ClassSideScalars s;
    s.count = 0;
    s.pip = 0;
    s.rearmost = -1;
    for (int i = 0; i < 24; i++) {
        int c = side[i];
        if (c) {
            s.rearmost = i;
            s.count += c;
            s.pip += (c < 2) ? i : (c * i);
        }
    }
    int c = side[24];
    if (c) {
        s.rearmost = 24;
        s.count += c;
        s.pip += (c < 2) ? 24 : (c * 24);
    }
    return s;
}

inline bool side_is_crashed_4(int cnt, const int* bd) {
    if (cnt <= 6) return true;
    int ace = bd[0];
    if (ace >= 2) {
        if (cnt - ace <= 6) return true;
        if (bd[1] >= 2 && (cnt + 1 - ace - bd[1]) <= 6) return true;
    } else {
        if ((cnt - bd[1] + 1) <= 6) return true;
    }
    return false;
}

// Raw class 0..7 (before collapsing to the 4-way router value).
inline int classify_class_raw(const int* sideA, const int* sideB) {
    ClassSideScalars preA = precompute_class_side(sideA);
    ClassSideScalars preB = precompute_class_side(sideB);
    int rA = preA.rearmost, rB = preB.rearmost;
    int cA = preA.count, cB = preB.count;
    int pA = preA.pip, pB = preB.pip;

    if (rB < 0 || rA < 0) return 0;

    if (rB + rA > 0x16) {                       // contact region
        if (side_is_crashed_4(cA, sideA)) return 5;
        if (side_is_crashed_4(cB, sideB)) return 5;
        if (rB + rA == 0x18) {
            if (sideB[rB] > 1 && sideA[rA] > 1) return 6;
        }
        if (std::abs(pA - pB) >= 0x2d) {
            int madeA = 0, madeB = 0;
            for (int i = 19; i < 24; i++) {
                if (sideA[i] > 1) madeA++;
                if (sideB[i] > 1) madeB++;
            }
            return (madeA >= 2 || madeB >= 2) ? 7 : 4;
        }
        return 4;
    }

    // race region
    if (rB > 5 || rA > 5) return 3;
    return 3;                                   // deep bear-off -> race fallback
}

}  // namespace detail

inline int position_class_4(BoardState state, uint8_t perspective) {
    int me[25], opp[25];
    decode_sides(state, perspective, me, opp);
    int raw = detail::classify_class_raw(me, opp);
    switch (raw) {
        case 0:                 return -1;  // over
        case 1: case 2: case 3: return 1;   // race
        case 4: case 6: case 7: return 0;   // contact
        case 5:                 return 2;   // crashed
        default:                return 0;   // contact
    }
}

// ==========================================================================
// Game-plan classifier + ensemble router indices.
// ==========================================================================
//
// Integer values are persisted in OGXF expert features — do not renumber.
enum class GamePlan : int {
    PURERACE  = 0,
    RACING    = 1,
    ATTACKING = 2,
    PRIMING   = 3,
    ANCHORING = 4,
};

namespace detail {
inline int our_back_checkers(const int board[26]) {
    int n = board[25];
    for (int pt = 19; pt <= 24; ++pt) if (board[pt] > 0) n += board[pt];
    return n;
}
inline double pip_diff_ratio(const PipCounts& pc) {
    const double sum = (double)(pc.player + pc.opponent);
    return sum > 0.0 ? 2.0 * (pc.player - pc.opponent) / sum : 0.0;
}
}  // namespace detail

inline GamePlan classify_game_plan(const int board[26]) {
    using detail::our_back_checkers;
    using detail::pip_diff_ratio;
    if (is_race(board)) return GamePlan::PURERACE;

    const PipCounts pc = pip_counts(board);

    // Opponent checkers trapped in our home board (+ their bar).
    int opp_back = board[0];
    for (int i = 1; i <= 6; ++i) if (board[i] < 0) opp_back += -board[i];

    if (opp_back == 0) {
        // Nothing of the opponent's to attack or prime.
        if (pc.player < pc.opponent) return GamePlan::RACING;
        if (our_back_checkers(board) > 1) return GamePlan::ANCHORING;

        int opp_offside = board[0];
        for (int i = 1; i <= 13; ++i) if (board[i] < 0) opp_offside += -board[i];
        if (opponent_borne_off(board) > player_borne_off(board) && opp_offside == 0)
            return GamePlan::ATTACKING;
        return GamePlan::RACING;
    }

    if (pc.player < pc.opponent) {
        // Ahead in the race with the opponent still back.
        int outfield = 0;
        for (int i = 7; i <= 12; ++i) if (board[i] > 0) outfield += board[i];
        int behind = board[25];
        for (int i = 13; i <= 24; ++i) if (board[i] > 0) behind += board[i];
        if (behind == 0 && outfield < 4) return GamePlan::RACING;

        int zone = 0;
        for (int i = 1; i <= 12; ++i) if (board[i] > 0) zone += board[i];
        if (zone < 8) return GamePlan::RACING;

        int opp_home_anchors = 0;
        for (int i = 1; i <= 6; ++i) if (board[i] < -1) ++opp_home_anchors;
        if (opp_home_anchors >= 2) return GamePlan::RACING;
        if (board[0] > 0) return GamePlan::ATTACKING;  // opp on the bar

        int opp_blot = -1;
        for (int i = 1; i <= 6; ++i) if (board[i] == -1) { opp_blot = i; break; }
        if (opp_blot >= 0) {
            for (int i = opp_blot + 1; i <= 6; ++i)
                if (board[i] > 0) return GamePlan::ATTACKING;
            return GamePlan::RACING;
        }

        if (our_back_checkers(board) < 2) {
            int opp_max = board[0] > 0 ? 0 : -1;
            for (int i = 1; i <= 5; ++i) if (board[i] < 0) opp_max = i;
            if (opp_max != -1) {
                int run = 0, longest = 0;
                for (int i = opp_max + 1; i <= 11; ++i) {
                    if (board[i] > 1) { ++run; longest = std::max(longest, run); }
                    else run = 0;
                }
                if (longest >= 3) return GamePlan::PRIMING;
            }
            return GamePlan::RACING;
        }
        return GamePlan::ATTACKING;
    }

    // Behind in (or level on) the race, opponent still has back checkers.
    int our_offside = board[25];
    for (int i = 13; i <= 24; ++i) if (board[i] > 0) our_offside += board[i];
    if (player_borne_off(board) > opponent_borne_off(board) && our_offside == 0)
        return GamePlan::RACING;

    int home_anchors = 0;
    for (int i = 1; i <= 6; ++i) if (board[i] > 1) ++home_anchors;
    bool deep_point = false;
    for (int i = 1; i <= 3; ++i) if (board[i] >= 2) { deep_point = true; break; }
    bool home_gap = false;
    for (int i = 4; i <= 6; ++i) if (board[i] <= 0) { home_gap = true; break; }

    if (home_anchors < 4 && deep_point && home_gap) {
        if (pip_diff_ratio(pc) <= 0.1) return GamePlan::ATTACKING;
        return (our_back_checkers(board) < 2) ? GamePlan::RACING : GamePlan::ANCHORING;
    }

    bool opp_high_anchor = false;
    for (int i = 4; i <= 6; ++i) if (board[i] <= -2) { opp_high_anchor = true; break; }
    if (opp_high_anchor) {
        if (our_back_checkers(board) >= 2) return GamePlan::ANCHORING;
        int opp_blots = board[0] > 0 ? 1 : 0;
        for (int i = 1; i <= 12; ++i) if (board[i] == -1) ++opp_blots;
        if (opp_blots > 0 && pip_diff_ratio(pc) <= 0.1) return GamePlan::ATTACKING;
        return GamePlan::RACING;
    }

    int primers = 0;
    for (int i = 4; i <= 12; ++i) if (board[i] >= 1) ++primers;
    int bar_primers = 0;
    for (int i = 5; i <= 8; ++i) if (board[i] >= 1) ++bar_primers;
    if (primers >= 4 || bar_primers >= 3) return GamePlan::PRIMING;

    int opp_blots = board[0] > 0 ? 1 : 0;
    for (int i = 1; i <= 12; ++i) if (board[i] == -1) ++opp_blots;
    if (opp_blots > 0 && pip_diff_ratio(pc) <= 0.1) return GamePlan::ATTACKING;

    return (our_back_checkers(board) >= 2) ? GamePlan::ANCHORING : GamePlan::PRIMING;
}

inline int game_plan_pair_index(GamePlan player, GamePlan opponent) {
    return ((int)player - 1) * 4 + ((int)opponent - 1);
}

namespace detail {
// Opponent's plan with the PureRace edge case folded to RACING (a PureRace
// opponent routes through the racing pair when the player still has contact).
inline GamePlan opponent_plan(const int board[26]) {
    int flipped[26];
    flip_signed_board(board, flipped);
    GamePlan gp = classify_game_plan(flipped);
    return gp == GamePlan::PURERACE ? GamePlan::RACING : gp;
}
}  // namespace detail

// Classifier output for the perspective player, as an int (0..4).
inline int game_plan_class(const int board[26]) {
    return static_cast<int>(classify_game_plan(board));
}

// Compact pair-router index: 0 for PureRace, else 1..16.
inline int game_plan_router_index(const int board[26]) {
    const GamePlan ours = classify_game_plan(board);
    if (ours == GamePlan::PURERACE) return 0;
    return 1 + game_plan_pair_index(ours, detail::opponent_plan(board));
}

// Backgame-aware pair-router index: 0..18 (17/18 are the two back-game nets).
inline int game_plan_router_index_backgame_aware(const int board[26]) {
    const GamePlan ours = classify_game_plan(board);
    if (ours == GamePlan::PURERACE) return 0;
    const GamePlan theirs = detail::opponent_plan(board);

    if (ours == GamePlan::ANCHORING && theirs == GamePlan::RACING) {
        const PipCounts pc = pip_counts(board);
        if (pc.player > pc.opponent) {
            int anchors = 0;
            for (int pt = 19; pt <= 24; ++pt) if (board[pt] >= 2) ++anchors;
            if (anchors >= 2) return 17;
        }
    }
    if (ours == GamePlan::RACING && theirs == GamePlan::ANCHORING) {
        const PipCounts pc = pip_counts(board);
        if (pc.opponent > pc.player) {
            int anchors = 0;
            for (int pt = 1; pt <= 6; ++pt) if (board[pt] <= -2) ++anchors;
            if (anchors >= 2) return 18;
        }
    }

    return 1 + game_plan_pair_index(ours, theirs);
}

}  // namespace ogx::nn::experts

#endif  // OGX_NN_EXPERTS_POSITION_CLASSIFIERS_HPP
