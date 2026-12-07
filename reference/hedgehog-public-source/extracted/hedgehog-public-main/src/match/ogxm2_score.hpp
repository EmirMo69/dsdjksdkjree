#pragma once
// M8 over an OGXM v2 match (docs/documentation/OGXM_FORMAT_SPEC.md 5, 5.4.6): the score
// each game starts at, which game is the Crawford game, and the final score.
// The validator checks `score_final` and `result` against it, and the JSON
// projection derives `result`, `is_crawford` and every OGID's score from it, so
// the two can never disagree about a match.
//
// Scores are in 1e-6 points, because a money-session settlement need not be
// whole. A winner outside 0-1 adds nothing: only a file the validator has not
// seen can hold one.

#include "ogxm2_types.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace ogxm {
namespace v2 {

constexpr int64_t SCORE_UNIT = 1000000;

struct ScoreWalk {
    std::vector<std::array<int64_t, 2>> before;   // per game, White then Black
    std::vector<bool> crawford;                   // per game
    std::array<int64_t, 2> final{};
};

// Requires f.mtch.
ScoreWalk walk_scores(const File& f);

// The result the final score decides (4): White or Black reached the match
// length. 0 in a money session or while neither has.
uint32_t decided_result(const Mtch& m, const ScoreWalk& w);

}  // namespace v2
}  // namespace ogxm
