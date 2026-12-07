#pragma once
// The replay view of an OGXM v2 match (docs/documentation/OGXM_JSON_SPEC.md 7): the
// OGID before and after every ply, where each game stops replaying, and which
// game is the Crawford game.
//
// Positions are ogxm2_replay.cpp's; this adds what an OGID carries beyond the
// board: who is on roll, the dice, the cube and its pending action, the game
// state letter, the score, the move number and the Crawford and last-game
// flags. The state machine is v1's replay_game(), so a match converted from v1
// formats every ply exactly as v1 did, and it is extended to the actions v2
// adds.
//
// The stake a ply is played for, the game's score and the cube before the ply,
// reads no board, so it runs past a position failure and stops only at a cube
// action out of sequence. The JSON projection anchors MWC on it (spec 9.10).
//
// A game stops at the first ply the positions fail on (M9), or at the first
// cube action out of sequence: a response with no double pending, anything but
// a response, a resignation or a forfeit while one is, a double from the side
// that does not own the cube. Load
// rejects such a file (M2), so only a document the validator has not seen
// reaches that second case; v1 stopped on it too.

#include "ogxm2_types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ogxm {
namespace v2 {

struct PlyView {
    std::string ogid_before;
    std::string ogid_after;
    bool unplayed_roll = false;   // 5.4.5
};

struct GameView {
    std::vector<PlyView> plies;           // one per ply before failed_at
    std::optional<size_t> failed_at;
    bool crawford = false;
    int score[2] = {0, 0};                // the game's starting score, White then Black
    std::vector<int> cube_log2;           // per ply, the cube before it; past failed_at too
};

// Requires f.mtch.
std::vector<GameView> view_games(const File& f);

}  // namespace v2
}  // namespace ogxm
