#include "ogxm2_v1.hpp"
#include "ogxm2_level.hpp"
#include "ogxm2_replay.hpp"
#include "ogxm2_score.hpp"
#include "ogxm2_validate.hpp"
#include "ogxm_format.hpp"
#include "../cube/cube_types.h"
#include "picosha2.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <unordered_map>

namespace ogxm {
namespace v2 {

using namespace schema;

namespace {

// v1 stores an equity or a loss at 1e-4, v2 at 1e-6.
constexpr int32_t V1_SCALE = 100;
constexpr size_t V1_MAX_STEPS = 4;
constexpr uint32_t V1_MAX_ACTION = format::ACTION_SET_POSITION;
constexpr uint32_t V1_RULES = 1u << Rules_crawford | 1u << Rules_jacoby;

uint8_t seat_of(uint8_t color) { return color == BG_WHITE ? Seat_white : Seat_black; }

bool any_prob(const uint16_t p[5]) {
    for (int i = 0; i < 5; ++i)
        if (p[i]) return true;
    return false;
}

Probs probs_of(const uint16_t p[5]) {
    Probs out{};
    for (int i = 0; i < 5; ++i) out[i] = p[i];
    return out;
}

// v1 has no analysis_id, so a converted block gets one computed from what
// survives the round trip: its position and its header. The same v1 block
// always converts to the same id, and two blocks of one file never share one.
Ident block_id(const OgxmAnalysis& a, size_t index) {
    std::vector<uint8_t> in;
    const char tag[] = "OGXM-v1-block";
    in.insert(in.end(), tag, tag + sizeof(tag) - 1);
    auto put = [&](uint64_t v, int n) {
        for (int i = 0; i < n; ++i) in.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    uint32_t efficiency = 0;
    static_assert(sizeof(efficiency) == sizeof(a.cube_efficiency), "float width");
    memcpy(&efficiency, &a.cube_efficiency, sizeof(efficiency));
    put(index, 4);
    put(a.ply, 1);
    put(a.currency, 1);
    put(efficiency, 4);
    put(a.timestamp, 4);
    put(a.duration_ms, 4);
    in.insert(in.end(), a.model_id.begin(), a.model_id.end());
    std::vector<uint8_t> hash(picosha2::k_digest_size);
    picosha2::hash256(in.begin(), in.end(), hash.begin(), hash.end());
    Ident id{};
    std::copy(hash.begin(), hash.begin() + id.size(), id.begin());
    id[6] = static_cast<uint8_t>((id[6] & 0x0F) | 0x80);  // UUID version 8: derived, not random
    id[8] = static_cast<uint8_t>((id[8] & 0x3F) | 0x80);
    return id;
}

// ---------------------------------------------------------------------------
// v1 -> v2
// ---------------------------------------------------------------------------

Mtch mtch_from_v1(const OgxmMatch& m) {
    Mtch t;
    t.match_length = m.match_length;
    t.variant = Variant_backgammon;
    t.white_name = m.player_white;
    t.black_name = m.player_black;
    uint32_t rules = 0;
    if (m.flags & 0x01) rules |= 1u << Rules_crawford;
    if (m.flags & 0x02) rules |= 1u << Rules_jacoby;
    // Correction list: a match with a Crawford game follows the Crawford rule,
    // which is what lets v2 derive the game instead of storing a flag.
    for (const OgxmGame& g : m.games)
        if (m.match_length > 0 && (g.flags & 0x01)) rules |= 1u << Rules_crawford;
    t.rules = rules;
    if (m.cube_limit > 0) t.cube_limit = static_cast<uint32_t>(m.cube_limit);
    if (m.white_score_start || m.black_score_start) t.score_start = ScorePair{m.white_score_start, m.black_score_start};
    t.source = m.source;
    if (m.timestamp) t.started_at = uint64_t{m.timestamp} * 1000;
    if (m.result) t.result = m.result;
    t.crawford_before_start = (m.flags & 0x04) != 0;
    return t;
}

PlyRecord ply_from_v1(const OgxmPly& p) {
    PlyRecord r;
    r.head.action = p.action_id;
    r.head.seat = is_marker(p.action_id) ? 0 : seat_of(p.color);
    if (is_dice_action(p.action_id))
        for (uint8_t i = 0; i < p.num_moves && i < V1_MAX_STEPS; ++i)
            r.head.steps.push_back(Step{p.moves[i][0], p.moves[i][1]});
    if (p.action_id == Action_set_position) {
        Extras& x = r.extras.emplace();
        Board26 b{};
        std::copy(p.set_board, p.set_board + 26, b.begin());
        x.board = b;
        if (p.set_d1 >= 1 && p.set_d1 <= 6 && p.set_d2 >= 1 && p.set_d2 <= 6) x.dice = Dice{p.set_d1, p.set_d2};
    }
    return r;
}

bool is_resign(uint32_t action) { return action == Action_resign_game || action == Action_resign_match; }

// v1 records no resign value, so it is the factor of M7 the game's points
// reach over the cube at the resignation, which v1 can only have raised by
// doubles taken: the smallest that reaches them, at most a backgammon, since
// points_won is primary and a recorded overshoot is kept. A resignation in a
// game with no winner stays without one, and the v2 writer refuses the game.
void derive_resign_values(GameSection* g) {
    if (!g->record.points_won) return;
    const uint32_t points = *g->record.points_won;
    uint32_t cube = 1;
    for (PlyRecord& p : g->plies) {
        if (p.head.action == Action_take) cube *= 2;
        if (!is_resign(p.head.action)) continue;
        const uint32_t factor = std::clamp<uint32_t>((points + cube - 1) / cube, ResignValue_single,
                                                     ResignValue_backgammon);
        (p.extras ? *p.extras : p.extras.emplace()).resign_value = factor;
    }
}

GameSection game_from_v1(const OgxmGame& g, uint32_t variant) {
    GameSection out;
    Game& r = out.record;
    if (g.winner != format::WINNER_INCOMPLETE) r.winner = g.winner;
    r.points_won = g.points_won;
    r.is_last_game = (g.flags & 0x02) != 0;
    if (!g.is_default_board) {
        Board26 b{};
        std::copy(g.initial_board, g.initial_board + 26, b.begin());
        const Board open = opening_board(variant);
        if (memcmp(b.data(), open.points, 26) != 0) r.initial_board = b;
    }
    for (const OgxmPly& p : g.plies) out.plies.push_back(ply_from_v1(p));
    return out;
}

Clock clock_from_v1(const OgxmClock& c) {
    Clock out;
    out.reserve_ms = c.reserve_ms;
    out.delay_ms = c.delay_ms;
    out.increment_ms = c.increment_ms;
    out.start_timestamp = c.start_timestamp;
    out.flags = c.flags;
    out.timestamps.assign(c.timestamps.begin(), c.timestamps.end());
    return out;
}

Video video_from_v1(const OgxmVideo& v) {
    Video out;
    out.kind = v.kind;
    out.is_live = v.is_live;
    out.offset_ms = v.offset_ms;
    out.url = v.url;
    for (const OgxmVideoMark& m : v.marks) {
        VideoMark k;
        k.game_index = m.game_index;
        k.ply_index = m.ply_index;
        k.hand_anchored = m.hand_anchored;
        k.video_ms = m.video_ms;
        if (m.wall_ms) k.wall_ms = m.wall_ms;
        if (m.behind_live_ms >= 0) k.behind_live_ms = static_cast<uint32_t>(m.behind_live_ms);
        out.marks.push_back(k);
    }
    return out;
}

// Where each (game_index, ply_index) a v1 decision names sits in the file.
struct PlyIndex {
    std::vector<uint32_t> first_ref;              // per game position
    std::unordered_map<uint32_t, size_t> game;    // v1 game_index -> position
    const OgxmMatch& m;

    explicit PlyIndex(const OgxmMatch& match) : m(match) {
        uint32_t ref = 0;
        for (size_t i = 0; i < m.games.size(); ++i) {
            first_ref.push_back(ref);
            game.emplace(m.games[i].game_index, i);
            ref += static_cast<uint32_t>(m.games[i].plies.size());
        }
    }

    // False when the address names no ply.
    bool find(uint8_t game_index, uint16_t ply_index, uint32_t* ref, uint8_t* action) const {
        const auto it = game.find(game_index);
        if (it == game.end() || ply_index >= m.games[it->second].plies.size()) return false;
        *ref = first_ref[it->second] + ply_index;
        *action = m.games[it->second].plies[ply_index].action_id;
        return true;
    }
};

std::optional<Level> cube_ply_level(uint8_t ply) {
    if (!ply) return std::nullopt;
    Level l;
    l.cube_ply = ply;
    return l;
}

Checker checker_from_v1(const OgxmCheckerEval& ev, const Level& block) {
    Checker c;
    if (ev.ply && block.checker_ply != std::optional<uint32_t>(ev.ply)) c.level.emplace().checker_ply = ev.ply;
    const Level decision = resolve_level(block, c.level);
    const int32_t best = int32_t{ev.best_equity} * V1_SCALE;
    std::optional<int32_t> played;
    if (!ev.alternatives.empty()) {
        std::vector<Alternative>& alts = c.alternatives.emplace();
        for (const OgxmAlt& a : ev.alternatives) {
            Alternative x;
            for (uint8_t i = 0; i < a.num_moves && i < V1_MAX_STEPS; ++i)
                x.steps.push_back(Step{a.moves[i][0], a.moves[i][1]});
            x.equity = int32_t{a.equity} * V1_SCALE;
            if (any_prob(a.probs)) x.probs = probs_of(a.probs);
            x.is_played = a.is_played;
            if (a.is_played && !played) played = x.equity;
            Level target = decision;
            if (ev.shortlisted && a.rolled_out && !target.rollout) target.rollout = Rollout{};
            if (a.ply) target.checker_ply = a.ply;
            diff_level(decision, target, &x.level);
            alts.push_back(std::move(x));
        }
    }
    // Correction list: stored only where the alternatives cannot give them
    // (R1). A v1 producer rounding each figure separately stored a best equity
    // or a loss one unit off the alternatives', and keeping it refuses the
    // whole analysis.
    if (!c.alternatives) c.best_equity = best;
    if (!played) c.equity_loss = static_cast<uint32_t>(int64_t{ev.equity_loss} * V1_SCALE);
    return c;
}

Cube cube_from_v1(const OgxmCubeEval& ce, bool with_loss) {
    Cube c;
    c.verdict = ce.correct_action;
    c.no_double_equity = int32_t{ce.no_double_eq} * V1_SCALE;
    c.double_take_equity = int32_t{ce.double_take_eq} * V1_SCALE;
    c.double_pass_equity = int32_t{ce.double_pass_eq} * V1_SCALE;
    if (any_prob(ce.probs)) c.probs = probs_of(ce.probs);
    if (with_loss) c.equity_loss = uint32_t{ce.equity_loss} * V1_SCALE;
    if (ce.window_flags & format::CUBE_WINDOW_VALID) {
        c.take_point = ce.take_point;
        c.window_searched = (ce.window_flags & format::CUBE_WINDOW_STATIC) != 0;
    }
    c.level = cube_ply_level(ce.ply);
    return c;
}

Resign resign_from_v1(const OgxmCubeEval& ce) {
    Resign r;
    r.resign_error = int32_t{ce.no_double_eq} * V1_SCALE;
    r.take_resign_error = int32_t{ce.double_take_eq} * V1_SCALE;
    r.equity_loss = uint32_t{ce.equity_loss} * V1_SCALE;
    if (any_prob(ce.probs)) r.probs = probs_of(ce.probs);
    r.level = cube_ply_level(ce.ply);
    return r;
}

// The decisions v1's own projection shows, one per (ply_ref, kind); where v1
// holds two for one slot the one it displayed wins, which is the later one,
// and a missed double over a live cube record.
std::vector<DecisionRecord> decisions_from_v1(const OgxmAnalysis& a, const PlyIndex& index, const Level& block) {
    std::map<uint32_t, const OgxmCheckerEval*> checker;
    std::map<uint32_t, const OgxmCubeEval*> missed, live, cube, resign;
    uint32_t ref = 0;
    uint8_t action = 0;
    for (const OgxmCheckerEval& ev : a.checker_evals)
        if (index.find(ev.game_index, ev.ply_index, &ref, &action) && is_dice_action(action)) checker[ref] = &ev;
    for (const OgxmCubeEval& ce : a.cube_evals) {
        if (!index.find(ce.game_index, ce.ply_index, &ref, &action)) continue;
        if (is_dice_action(action)) {
            if (ce.type == format::CUBE_TYPE_MISSED_DOUBLE) missed[ref] = &ce;
            if (ce.type == format::CUBE_TYPE_LIVE_CHECKER) live[ref] = &ce;
        } else if (action == Action_double || action == Action_take || action == Action_drop) {
            if (ce.type == format::CUBE_TYPE_DOUBLE_DECISION || ce.type == format::CUBE_TYPE_TAKE_PASS) cube[ref] = &ce;
        } else if (action == Action_resign_game || action == Action_resign_match) {
            if (ce.type == format::CUBE_TYPE_RESIGN) resign[ref] = &ce;
        }
    }
    for (const auto& [r, ce] : live) missed.emplace(r, ce);  // a missed double is kept over a live one

    std::vector<DecisionRecord> out;
    auto record = [&](uint32_t r, uint32_t kind) -> DecisionRecord& {
        DecisionRecord& d = out.emplace_back();
        d.ply_ref = r;
        d.kind = kind;
        return d;
    };
    std::map<uint32_t, int> refs;
    for (const auto& e : checker) refs[e.first];
    for (const auto& e : missed) refs[e.first];
    for (const auto& e : cube) refs[e.first];
    for (const auto& e : resign) refs[e.first];
    for (const auto& e : refs) {
        const uint32_t r = e.first;
        if (auto it = checker.find(r); it != checker.end())
            record(r, DecisionKind_checker).checker = checker_from_v1(*it->second, block);
        if (auto it = missed.find(r); it != missed.end())
            record(r, DecisionKind_cube).cube =
                cube_from_v1(*it->second, it->second->type == format::CUBE_TYPE_MISSED_DOUBLE);
        if (auto it = cube.find(r); it != cube.end()) record(r, DecisionKind_cube).cube = cube_from_v1(*it->second, true);
        if (auto it = resign.find(r); it != resign.end()) record(r, DecisionKind_resign).resign = resign_from_v1(*it->second);
    }
    return out;
}

AnalysisBlock block_from_v1(const OgxmAnalysis& a, size_t i, const PlyIndex& index) {
    AnalysisBlock b;
    Anal& an = b.anal;
    an.analysis_id = block_id(a, i);
    if (a.ply) an.level.emplace().checker_ply = a.ply;
    if (a.currency != format::ANAL_CURRENCY_CUBELESS) an.currency = a.currency;
    if (a.cube_efficiency != 0.0f)
        an.cube_efficiency = static_cast<uint16_t>(std::lround(std::clamp(a.cube_efficiency, 0.0f, 1.0f) * 10000.0f));
    if (a.timestamp) an.started_at = uint64_t{a.timestamp} * 1000;
    if (a.duration_ms) an.duration_ms = a.duration_ms;
    if (!a.model_id.empty()) an.model_id = a.model_id;
    b.decisions = decisions_from_v1(a, index, resolve_level(Level{}, an.level));
    if (a.signature.has_value()) {
        Sign& s = b.sign.emplace();
        s.algorithm = a.signature.algorithm;
        s.signature = a.signature.signature;
        if (!a.signature.key_id.empty()) s.key_id = a.signature.key_id;
        if (!a.signature.public_key.empty()) s.public_key = a.signature.public_key;
    }
    return b;
}

// ---------------------------------------------------------------------------
// v2 -> v1
// ---------------------------------------------------------------------------

int16_t v1_equity(int64_t v) {
    const int64_t q = v >= 0 ? (v + V1_SCALE / 2) / V1_SCALE : -((-v + V1_SCALE / 2) / V1_SCALE);
    return static_cast<int16_t>(std::clamp<int64_t>(q, -30000, 30000));
}

uint16_t v1_loss(int64_t v) {
    return static_cast<uint16_t>(std::clamp<int64_t>((v + V1_SCALE / 2) / V1_SCALE, 0, 60000));
}

void v1_probs(const std::optional<Probs>& p, uint16_t out[5]) {
    for (int i = 0; i < 5; ++i) out[i] = p ? (*p)[i] : 0;
}

bool steps_to_v1(const Steps& steps, uint8_t moves[4][2], uint8_t* n) {
    if (steps.size() > V1_MAX_STEPS) return false;
    *n = 0;
    for (const Step& s : steps) {
        if (s.from > 0x1F || s.pips > 0x07) return false;
        moves[*n][0] = s.from;
        moves[*n][1] = s.pips;
        ++*n;
    }
    return true;
}

// A decision tier's ply as v1 stored it: the resolved value where it differs
// from the block's, else 0 ("the block's").
uint8_t tier_ply(const std::optional<uint32_t>& tier, const std::optional<uint32_t>& block) {
    if (!tier || tier == block || *tier > 0xFF) return 0;
    return static_cast<uint8_t>(*tier);
}

struct V1Ply {
    uint8_t game_index;
    uint16_t ply_index;
    uint32_t action;
};

void checker_to_v1(const Checker& c, const Level& block, const V1Ply& at, OgxmAnalysis* a) {
    OgxmCheckerEval ev{};
    ev.game_index = at.game_index;
    ev.ply_index = at.ply_index;
    const Level decision = resolve_level(block, c.level);
    ev.ply = tier_ply(decision.checker_ply, block.checker_ply);
    const std::vector<Alternative> none;
    const std::vector<Alternative>& alts = c.alternatives ? *c.alternatives : none;
    std::vector<Level> levels;
    for (const Alternative& x : alts) levels.push_back(resolve_level(decision, x.level));
    bool split = false;
    for (const Level& l : levels) split |= l.checker_ply != levels.front().checker_ply;
    std::optional<int64_t> played;
    for (size_t i = 0; i < alts.size(); ++i) {
        const Alternative& x = alts[i];
        OgxmAlt alt{};
        if (!steps_to_v1(x.steps, alt.moves, &alt.num_moves)) continue;
        alt.equity = v1_equity(x.equity);
        v1_probs(x.probs, alt.probs);
        alt.is_played = x.is_played;
        alt.rolled_out = levels[i].rollout.has_value();
        const uint32_t ply = levels[i].checker_ply.value_or(0);
        alt.ply = split && ply >= 1 && ply <= format::ALT_PLY_MAX ? static_cast<uint8_t>(ply) : 0;
        ev.shortlisted |= alt.rolled_out;
        if (x.is_played && !played) played = x.equity;
        ev.alternatives.push_back(alt);
    }
    const int64_t best = c.best_equity ? *c.best_equity : (alts.empty() ? 0 : alts.front().equity);
    ev.best_equity = v1_equity(best);
    ev.equity_loss = v1_loss(c.equity_loss ? int64_t{*c.equity_loss} : (played ? best - *played : 0));
    ev.expected_alts = static_cast<uint8_t>(std::min<size_t>(ev.alternatives.size(), 0xFF));
    a->checker_evals.push_back(std::move(ev));
}

void cube_to_v1(const Cube& c, const Level& block, const V1Ply& at, OgxmAnalysis* a) {
    if (c.verdict > 0xFF) return;
    OgxmCubeEval ce{};
    ce.game_index = at.game_index;
    ce.ply_index = at.ply_index;
    if (is_dice_action(at.action)) {
        ce.type = c.equity_loss ? format::CUBE_TYPE_MISSED_DOUBLE : format::CUBE_TYPE_LIVE_CHECKER;
        ce.played_action = format::CUBE_ACTION_NO_DOUBLE;
    } else if (at.action == Action_double) {
        ce.type = format::CUBE_TYPE_DOUBLE_DECISION;
        ce.played_action = format::CUBE_ACTION_DOUBLE;
    } else if (at.action == Action_take || at.action == Action_drop) {
        ce.type = format::CUBE_TYPE_TAKE_PASS;
        ce.played_action = at.action == Action_take ? format::CUBE_ACTION_TAKE : format::CUBE_ACTION_PASS;
    } else {
        return;
    }
    ce.correct_action = static_cast<uint8_t>(c.verdict);
    ce.no_double_eq = v1_equity(c.no_double_equity.value_or(0));
    ce.double_take_eq = v1_equity(c.double_take_equity.value_or(0));
    ce.double_pass_eq = v1_equity(c.double_pass_equity.value_or(0));
    v1_probs(c.probs, ce.probs);
    ce.equity_loss = v1_loss(c.equity_loss.value_or(0));
    ce.ply = tier_ply(resolve_level(block, c.level).cube_ply, block.cube_ply);
    if (c.take_point) {
        ce.take_point = *c.take_point;
        ce.window_flags = format::CUBE_WINDOW_VALID | (c.window_searched ? format::CUBE_WINDOW_STATIC : 0);
    }
    if (ce.type == format::CUBE_TYPE_MISSED_DOUBLE && !a->checker_evals.empty()) {
        OgxmCheckerEval& ev = a->checker_evals.back();
        if (ev.game_index == at.game_index && ev.ply_index == at.ply_index) ev.has_missed_double = true;
    }
    a->cube_evals.push_back(ce);
}

void resign_to_v1(const Resign& r, const Level& block, const V1Ply& at, OgxmAnalysis* a) {
    if (at.action != Action_resign_game && at.action != Action_resign_match) return;
    OgxmCubeEval ce{};
    ce.game_index = at.game_index;
    ce.ply_index = at.ply_index;
    ce.type = format::CUBE_TYPE_RESIGN;
    ce.correct_action = format::CUBE_ACTION_NO_DOUBLE;
    ce.played_action = format::CUBE_ACTION_NO_DOUBLE;
    ce.no_double_eq = v1_equity(r.resign_error.value_or(0));
    ce.double_take_eq = v1_equity(r.take_resign_error.value_or(0));
    v1_probs(r.probs, ce.probs);
    ce.equity_loss = v1_loss(r.equity_loss.value_or(0));
    ce.ply = tier_ply(resolve_level(block, r.level).cube_ply, block.cube_ply);
    a->cube_evals.push_back(ce);
}

IOResult analysis_to_v1(const AnalysisBlock& b, const std::vector<V1Ply>& plies, OgxmAnalysis* a) {
    const Anal& an = b.anal;
    const Level block = resolve_level(Level{}, an.level);
    a->ply = static_cast<uint8_t>(tier_ply(block.checker_ply, std::nullopt));
    a->currency = !an.currency ? format::ANAL_CURRENCY_CUBELESS
                : *an.currency <= Currency_cubeful ? static_cast<uint8_t>(*an.currency)
                                                   : format::ANAL_CURRENCY_UNKNOWN;
    a->cube_efficiency = an.cube_efficiency ? *an.cube_efficiency / 10000.0f : 0.0f;
    a->timestamp = static_cast<uint32_t>(std::min<uint64_t>(an.started_at.value_or(0) / 1000, 0xFFFFFFFFu));
    a->duration_ms = an.duration_ms.value_or(0);
    a->model_id = an.model_id.value_or("");
    if (b.sign && b.sign->algorithm <= 0xFF) {
        a->signature.algorithm = static_cast<uint8_t>(b.sign->algorithm);
        a->signature.signature = b.sign->signature;
        a->signature.key_id = b.sign->key_id.value_or("");
        a->signature.public_key = b.sign->public_key.value_or(Bytes{});
    }
    for (const DecisionRecord& d : b.decisions) {
        if (d.ply_ref >= plies.size()) continue;
        const V1Ply& at = plies[d.ply_ref];
        if (d.checker) {
            if (d.checker->alternatives && d.checker->alternatives->size() > format::MAX_ALTS_PER_DECISION)
                return IOResult::LIMIT_EXCEEDED;
            checker_to_v1(*d.checker, block, at, a);
        }
        if (d.cube) cube_to_v1(*d.cube, block, at, a);
        if (d.resign) resign_to_v1(*d.resign, block, at, a);
    }
    return IOResult::SUCCESS;
}

IOResult ply_to_v1(const PlyRecord& p, OgxmPly* out) {
    const uint32_t a = real_action(p);
    if (a > V1_MAX_ACTION || a == Action_escape || !p.head.ext.empty()) return IOResult::UNREPRESENTABLE;
    *out = OgxmPly{};
    out->action_id = static_cast<uint8_t>(a);
    out->color = engine_color(p.head.seat);
    if (!steps_to_v1(p.head.steps, out->moves, &out->num_moves)) return IOResult::UNREPRESENTABLE;
    if (!p.extras) return IOResult::SUCCESS;
    const Extras& x = *p.extras;
    // A resignation's value is v1's points_won over the cube, so dropping it
    // loses nothing v1 could hold.
    if (x.cube_value || x.settle_value || x.steps || x.cube_owner || x.action_ext || !x.ext.empty())
        return IOResult::UNREPRESENTABLE;
    if ((x.board || x.dice) && a != Action_set_position) return IOResult::UNREPRESENTABLE;
    if (x.board) std::copy(x.board->begin(), x.board->end(), out->set_board);
    if (x.dice) {
        out->set_d1 = (*x.dice)[0];
        out->set_d2 = (*x.dice)[1];
    }
    return IOResult::SUCCESS;
}

IOResult game_to_v1(const GameSection& g, size_t index, bool crawford, OgxmGame* out) {
    const Game& r = g.record;
    if (r.initial_cube_value || r.initial_cube_owner || r.auto_doubles || r.termination || !r.ext.empty())
        return IOResult::UNREPRESENTABLE;
    if ((r.winner && *r.winner >= format::WINNER_INCOMPLETE) || r.points_won.value_or(0) > 0xFF)
        return IOResult::UNREPRESENTABLE;
    *out = OgxmGame{};
    out->game_index = static_cast<uint8_t>(index);
    out->winner = r.winner ? static_cast<uint8_t>(*r.winner) : format::WINNER_INCOMPLETE;
    out->points_won = static_cast<uint8_t>(r.points_won.value_or(0));
    out->flags = static_cast<uint8_t>((crawford ? 0x01 : 0) | (r.is_last_game ? 0x02 : 0));
    out->is_default_board = !r.initial_board;
    if (r.initial_board) std::copy(r.initial_board->begin(), r.initial_board->end(), out->initial_board);
    for (const PlyRecord& p : g.plies) {
        OgxmPly ply;
        if (IOResult e = ply_to_v1(p, &ply); e != IOResult::SUCCESS) return e;
        out->plies.push_back(ply);
    }
    out->first_to_move = out->plies.empty() ? 0xFF : out->plies.front().color;
    return IOResult::SUCCESS;
}

// A v1 producer ranked a move list on its equities as printed, at 1e-4, then on
// cubeless equity and checkers borne off, and stored the floats under that order.
// So within one printed value a later alternative can sit above an earlier one by
// less than a printed unit, which A1 refuses. The rank is the producer's, and
// A2 makes the first alternative the baseline, so the later value is lowered to
// the one ranked above it. An MWC block (9.10) was ranked at 1e-6, the stored
// grain, and is read as stored.
void rank_v1_alternatives(AnalysisBlock* b) {
    const std::optional<uint32_t> currency = b->anal.currency;
    if (currency && (*currency == Currency_cubeful_match || *currency == Currency_cubeless_match)) return;
    const Level block = resolve_level(Level{}, b->anal.level);
    for (DecisionRecord& d : b->decisions) {
        if (!d.checker || !d.checker->alternatives) continue;
        std::vector<Alternative>& alts = *d.checker->alternatives;
        const Level decision = resolve_level(block, d.checker->level);
        for (size_t i = 1; i < alts.size(); ++i) {
            const int64_t rise = int64_t{alts[i].equity} - alts[i - 1].equity;
            if (rise > 0 && rise <= V1_SCALE &&
                levels_equal(resolve_level(decision, alts[i].level), resolve_level(decision, alts[i - 1].level)))
                alts[i].equity = alts[i - 1].equity;
        }
    }
}

}  // namespace

void from_v1(const OgxmMatch& m, File* out) {
    *out = File{};
    out->mtch = mtch_from_v1(m);
    for (const OgxmGame& g : m.games) out->games.push_back(game_from_v1(g, out->mtch->variant));
    const PlyIndex index(m);
    for (size_t i = 0; i < m.analyses.size(); ++i) out->analyses.push_back(block_from_v1(m.analyses[i], i, index));
    if (m.clock) out->clock = clock_from_v1(*m.clock);
    if (m.video && m.video->has_value()) out->video = video_from_v1(*m.video);
    apply_v1_corrections(out);
}

void apply_v1_corrections(File* f) {
    if (f->mtch) {
        Mtch& m = *f->mtch;
        // v1 always records the rules and the source.
        if (!m.rules) m.rules = 0u;
        if (!m.source) m.source = 0u;
        // v1 stores an empty string and a zero for "not recorded".
        if (m.white_name && m.white_name->empty()) m.white_name.reset();
        if (m.black_name && m.black_name->empty()) m.black_name.reset();
        if (m.cube_limit && !cube_limit_valid(static_cast<int>(std::min<uint32_t>(*m.cube_limit, 0x7FFFFFFF))))
            m.cube_limit.reset();
    }
    for (GameSection& g : f->games) {
        Game& r = g.record;
        if (!r.winner && r.points_won == 0u) r.points_won.reset();
        // A resignation is the loser's; an old importer filed a game-ending one
        // against the side that won it.
        if (r.winner && *r.winner <= Winner_black)
            for (PlyRecord& p : g.plies)
                if (is_resign(p.head.action) && p.head.seat == *r.winner) p.head.seat = static_cast<uint8_t>(1 - *r.winner);
        // v1 records the dice of a corrected play only where the play was illegal.
        for (PlyRecord& p : g.plies)
            if (p.head.action == Action_set_position && p.extras && p.extras->dice) p.extras->illegal = true;
        derive_resign_values(&g);
    }
    if (f->mtch) {
        Mtch& m = *f->mtch;
        const ScoreWalk w = walk_scores(*f);
        // The final score is the games' (M8). v1 stored its own, which a match
        // saved before its last game was scored leaves behind.
        if (w.final[0] % SCORE_UNIT == 0 && w.final[1] % SCORE_UNIT == 0)
            m.score_final = ScorePair{static_cast<uint32_t>(w.final[0] / SCORE_UNIT),
                                      static_cast<uint32_t>(w.final[1] / SCORE_UNIT)};
        if (m.result && decided_result(m, w)) m.result.reset();
    }
    // v1 recorders anchored the clock when it was configured, so the series can
    // open on the first move's think time; v2's starts at 0 (CLCK). A series
    // that dips below its first reading is left for the validator to refuse.
    if (f->clock && !f->clock->timestamps.empty()) {
        std::vector<uint64_t>& t = f->clock->timestamps;
        const uint64_t t0 = t[0];
        if (std::all_of(t.begin(), t.end(), [t0](uint64_t v) { return v >= t0; }))
            for (uint64_t& v : t) v -= t0;
    }
    // v1 has no per-decision currency: every decision is in its block's.
    for (AnalysisBlock& b : f->analyses) {
        for (DecisionRecord& d : b.decisions)
            if (d.cube) d.cube->currency.reset();
        rank_v1_alternatives(&b);
    }
}

IOResult to_v1(const File& f, OgxmMatch* out) {
    if (!f.mtch) return IOResult::UNREPRESENTABLE;
    const Mtch& t = *f.mtch;
    const uint32_t rules = t.rules.value_or(0);
    if (t.variant != Variant_backgammon || (rules & ~V1_RULES) || !t.ext.empty() || t.completed_at ||
        t.player_seat || t.match_length > 0xFFFF)
        return IOResult::UNREPRESENTABLE;
    if (f.annotations || !f.match_signatures.empty() || !f.unknown_sections.empty()) return IOResult::UNREPRESENTABLE;
    const ScorePair start = t.score_start.value_or(ScorePair{0, 0});
    const ScorePair final = t.score_final.value_or(ScorePair{0, 0});
    for (uint32_t s : {start[0], start[1], final[0], final[1]})
        if (s > 0xFFFF) return IOResult::UNREPRESENTABLE;
    if (t.cube_limit && !cube_limit_valid(static_cast<int>(std::min<uint32_t>(*t.cube_limit, 0x7FFFFFFF))))
        return IOResult::UNREPRESENTABLE;
    const ScoreWalk w = walk_scores(f);
    const uint32_t result = t.result ? *t.result : decided_result(t, w);
    if (result > 0xFF || t.source.value_or(0) > 0xFF || t.started_at.value_or(0) / 1000 > 0xFFFFFFFFu)
        return IOResult::UNREPRESENTABLE;

    *out = OgxmMatch{};
    out->match_length = static_cast<uint16_t>(t.match_length);
    out->flags = static_cast<uint8_t>(((rules >> Rules_crawford) & 1u) | ((rules >> Rules_jacoby) & 1u) << 1 |
                                      (t.crawford_before_start ? 0x04 : 0));
    out->result = static_cast<uint8_t>(result);
    out->source = static_cast<uint8_t>(t.source.value_or(0));
    out->white_score_final = static_cast<uint16_t>(final[0]);
    out->black_score_final = static_cast<uint16_t>(final[1]);
    out->white_score_start = static_cast<uint16_t>(start[0]);
    out->black_score_start = static_cast<uint16_t>(start[1]);
    out->cube_limit = static_cast<uint8_t>(t.cube_limit.value_or(CUBE_LIMIT_UNSET));
    out->timestamp = static_cast<uint32_t>(t.started_at.value_or(0) / 1000);
    out->player_white = t.white_name.value_or("");
    out->player_black = t.black_name.value_or("");

    std::vector<V1Ply> plies;
    for (size_t gi = 0; gi < f.games.size(); ++gi) {
        OgxmGame g;
        if (IOResult e = game_to_v1(f.games[gi], gi, w.crawford[gi], &g); e != IOResult::SUCCESS) return e;
        for (size_t pi = 0; pi < g.plies.size(); ++pi)
            plies.push_back(V1Ply{static_cast<uint8_t>(gi), static_cast<uint16_t>(pi), g.plies[pi].action_id});
        out->games.push_back(std::move(g));
    }
    for (const AnalysisBlock& b : f.analyses) {
        OgxmAnalysis a{};
        if (IOResult e = analysis_to_v1(b, plies, &a); e != IOResult::SUCCESS) return e;
        out->analyses.push_back(std::move(a));
    }
    if (f.clock) {
        OgxmClock c{};
        c.reserve_ms = f.clock->reserve_ms;
        c.delay_ms = f.clock->delay_ms;
        c.increment_ms = f.clock->increment_ms;
        c.start_timestamp = f.clock->start_timestamp;
        c.flags = f.clock->flags;
        for (uint64_t ts : f.clock->timestamps) {
            if (ts > 0xFFFFFFFFu) return IOResult::UNREPRESENTABLE;
            c.timestamps.push_back(static_cast<uint32_t>(ts));
        }
        out->clock = std::move(c);
    }
    if (f.video) {
        OgxmVideo v;
        v.url = f.video->url;
        v.kind = f.video->kind;
        v.is_live = f.video->is_live;
        v.offset_ms = f.video->offset_ms;
        for (const VideoMark& k : f.video->marks) {
            OgxmVideoMark m{};
            m.game_index = k.game_index;
            m.ply_index = k.ply_index;
            m.video_ms = k.video_ms;
            m.wall_ms = k.wall_ms.value_or(0);
            m.behind_live_ms = k.behind_live_ms ? static_cast<int32_t>(std::min<uint32_t>(*k.behind_live_ms, 0x7FFFFFFF)) : -1;
            m.hand_anchored = k.hand_anchored;
            v.marks.push_back(m);
        }
        out->video = std::move(v);
    }
    return IOResult::SUCCESS;
}

}  // namespace v2
}  // namespace ogxm
