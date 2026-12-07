#include "ogxm2_score.hpp"
#include "ogxm2_validate.hpp"

#include <algorithm>
#include <cstdlib>

namespace ogxm {
namespace v2 {

using namespace schema;

ScoreWalk walk_scores(const File& f) {
    const Mtch& m = *f.mtch;
    const int64_t ml = static_cast<int64_t>(m.match_length) * SCORE_UNIT;
    ScoreWalk w;
    std::array<int64_t, 2>& score = w.final;
    if (m.score_start) {
        score[0] = static_cast<int64_t>((*m.score_start)[0]) * SCORE_UNIT;
        score[1] = static_cast<int64_t>((*m.score_start)[1]) * SCORE_UNIT;
    }
    const bool crawford_rule = m.match_length > 0 && (m.rules.value_or(0) >> Rules_crawford & 1u) &&
                               !m.crawford_before_start;
    bool crawford_seen = false;
    for (const GameSection& g : f.games) {
        const bool at_crawford = crawford_rule && !crawford_seen &&
                                 (score[0] == ml - SCORE_UNIT || score[1] == ml - SCORE_UNIT);
        w.before.push_back(score);
        w.crawford.push_back(at_crawford);
        crawford_seen |= at_crawford;
        if (!g.record.winner || *g.record.winner > Winner_black) continue;
        const uint32_t winner = *g.record.winner;
        if (g.record.points_won) {
            int64_t pts = static_cast<int64_t>(*g.record.points_won) * SCORE_UNIT;
            if (m.match_length > 0) pts = std::min(pts, std::max<int64_t>(0, ml - score[winner]));
            score[winner] += pts;
        } else {
            for (const PlyRecord& p : g.plies)
                if (real_action(p) == Action_settle && p.extras && p.extras->settle_value)
                    score[winner] += std::abs(static_cast<int64_t>(*p.extras->settle_value));
        }
    }
    return w;
}

uint32_t decided_result(const Mtch& m, const ScoreWalk& w) {
    if (m.match_length == 0) return 0;
    const int64_t ml = static_cast<int64_t>(m.match_length) * SCORE_UNIT;
    if (w.final[0] >= ml) return Result_white_won;
    if (w.final[1] >= ml) return Result_black_won;
    return 0;
}

}  // namespace v2
}  // namespace ogxm
