#pragma once
// Replay over the OGXM v2 model (docs/documentation/OGXM_FORMAT_SPEC.md 5.4): the board
// before and after every ply, and where each game stops replaying.
//
// A game that does not replay is flagged, never rejected (M9): the first ply
// with no reconstructed position is `failed_at`, and no later ply of that game
// has one. The causes are a play M4 rejects (steps M3 cannot apply included),
// a board holding more checkers than the variant has (M1), an unknown variant,
// and an action this version does not know, whose effect on the board it
// cannot apply.
//
// Positions only: the turn, the cube and the score are ogxm2_validate.cpp's,
// and an OGID is the JSON layer's to format.

#include "ogxm2_types.hpp"
#include "../backgammon.hpp"

#include <optional>
#include <vector>

namespace ogxm {
namespace v2 {

struct ReplayedPly {
    BoardState before{};
    BoardState after{};
};

struct ReplayedGame {
    std::vector<ReplayedPly> plies;       // one per ply before failed_at
    std::optional<size_t> failed_at;      // M9
    std::optional<size_t> borne_off_at;   // the ply after which a side has borne everything off (M7)
};

std::vector<ReplayedGame> replay(const File& f);

// The engine's colour for a Seat: v2's seat 0 is White, the engine's BG_WHITE is 1.
inline uint8_t engine_color(uint8_t seat) { return seat == schema::Seat_white ? BG_WHITE : BG_BLACK; }

// Apply steps in stored order, each one legal from the position it starts in
// (M3). False when a step cannot be applied.
bool apply_steps(BoardState before, uint8_t seat, const Steps& steps, BoardState* after);

}  // namespace v2
}  // namespace ogxm
