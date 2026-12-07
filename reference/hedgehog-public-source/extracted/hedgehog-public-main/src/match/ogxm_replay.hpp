#pragma once

#include "ogxm_types.hpp"
#include "../backgammon.h"
#include "../ogid.h"
#include <vector>
#include <string>

namespace ogxm {

// A single reconstructed ply with full position context
struct ReplayPly {
    BoardState position_before;
    BoardState position_after;
    char ogid_before[OGID_MAX_LENGTH];
    char ogid_after[OGID_MAX_LENGTH];
    uint8_t color;      // who moved
    uint8_t action_id;  // from ply
    uint8_t d1, d2;     // dice (0 if not a dice action)
    // The game's opening roll (OGID state IB): both players threw one die and
    // the winner plays that combination. No cube decision precedes it, so an
    // analyser must not look for one there. 0 on every non-dice ply.
    uint8_t is_opening_roll;
    // A roll the player resigned on instead of playing: a dice ply with no
    // moves whose next ply is a resignation. It keeps the dice in the record
    // but is no checker decision, so an analyser must skip it. See
    // is_unplayed_roll() in ogxm_replay.cpp.
    uint8_t is_unplayed_roll;
};

// Reconstructed game
struct ReplayGame {
    uint8_t game_index;
    std::vector<ReplayPly> plies;
    BoardState final_position;
};

// Match context for OGID formatting (scores, match length, cube)
struct ReplayContext {
    uint16_t match_length;
    int white_score;
    int black_score;
};

// Replay all plies in a game, reconstructing positions with full OGIDs
bool replay_game(const OgxmGame& game, const ReplayContext& ctx, ReplayGame* out);

// Replay all games in a match (tracks scores across games)
bool replay_match(const OgxmMatch& match, std::vector<ReplayGame>* out);

}  // namespace ogxm
