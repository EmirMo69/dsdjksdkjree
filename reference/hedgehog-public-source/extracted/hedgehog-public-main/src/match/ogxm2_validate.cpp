#include "ogxm2_validate.hpp"
#include "ogxm2_level.hpp"
#include "ogxm2_replay.hpp"
#include "ogxm2_score.hpp"

#include <algorithm>
#include <cstring>
#include <tuple>

namespace ogxm {
namespace v2 {

using namespace schema;

uint32_t real_action(const PlyRecord& ply) {
    if (ply.head.action == Action_escape && ply.extras && ply.extras->action_ext) return *ply.extras->action_ext;
    return ply.head.action;
}

bool is_dice_action(uint32_t a) { return a < NUM_DICE_ACTIONS; }

bool is_marker(uint32_t a) {
    return a == Action_game_over || a == Action_match_over || a == Action_final || a == Action_null;
}

namespace {

bool is_resign(uint32_t a) { return a == Action_resign_game || a == Action_resign_match; }
bool ends_by_choice(uint32_t a) { return is_resign(a) || a == Action_forfeit; }
bool is_assigned(uint32_t a) { return a <= Action_pass; }
bool is_power_of_two(uint64_t v) { return v && !(v & (v - 1)); }

constexpr int64_t MICRO = SCORE_UNIT;
constexpr int NO_SEAT = -1;

struct Ctx {
    const File& f;
    bool analysis_shape = false;
    uint32_t match_length = 0;
    uint32_t rules = 0;
    std::optional<uint32_t> cube_limit;
    std::vector<const PlyRecord*> plies;   // by ply_ref
    std::vector<PlyModifier> modifiers;    // by ply_ref
    std::vector<bool> crawford;            // by game
    std::vector<ReplayedGame> replayed;    // by game
    std::vector<const ReplayedPly*> positions;  // by ply_ref; null past a game's failed_at

    explicit Ctx(const File& file) : f(file) {}
    uint64_t ply_bound() const { return analysis_shape ? MAX_TOTAL_PLIES : plies.size(); }
    bool rule(uint32_t bit) const { return rules >> bit & 1u; }
};

Error check_cube_value(uint64_t v, const Ctx& c) {
    if (!is_power_of_two(v) || (c.cube_limit && v > *c.cube_limit)) return Error::CUBE;
    return Error::OK;
}

// A context string: absent or non-empty, within its cap, every byte in `ok`.
template <class Ok> bool text_ok(const std::optional<std::string>& s, size_t cap, Ok ok) {
    if (!s) return true;
    if (s->empty() || s->size() > cap) return false;
    return std::all_of(s->begin(), s->end(), [&](char c) { return ok(static_cast<unsigned char>(c)); });
}

bool any_byte(unsigned char) { return true; }
bool upper(unsigned char c) { return c >= 'A' && c <= 'Z'; }
bool lower_or_digit(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
bool host_byte(unsigned char c) { return lower_or_digit(c) || c == '-' || c == '.'; }
bool slug_byte(unsigned char c) { return lower_or_digit(c) || c == '-'; }
bool ref_byte(unsigned char c) { return lower_or_digit(c) || upper(c) || c == '.' || c == '_' || c == '-'; }
bool printable(unsigned char c) { return c > 0x20 && c < 0x7F; }

bool country_ok(const std::optional<std::string>& c) { return !c || (c->size() == 2 && text_ok(c, 2, upper)); }

// Whether `ms` is the first instant (UTC) of its day, month or year (4 bit 14).
bool period_start(uint64_t ms, uint32_t precision) {
    constexpr uint64_t DAY_MS = 86400000;
    if (ms % DAY_MS) return false;
    if (precision == DatePrecision_day) return true;
    // Days since 1970-01-01 to civil date (Hinnant's algorithm).
    const int64_t z = static_cast<int64_t>(ms / DAY_MS) + 719468;
    const int64_t doe = z % 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp < 10 ? mp + 3 : mp - 9;
    if (day != 1) return false;
    return precision == DatePrecision_month || month == 1;
}

Error check_player(const Player& p, bool has_site) {
    if (!p.user_id && !p.rating && !p.rating_system && !p.country && !p.kind && p.ext.empty()) return Error::DEFAULT;
    if (!text_ok(p.user_id, 64, any_byte) || !text_ok(p.rating_system, 32, slug_byte)) return Error::CONTEXT;
    if (p.rating.has_value() != p.rating_system.has_value()) return Error::CONTEXT;
    if (p.user_id && !has_site) return Error::CONTEXT;
    if (!country_ok(p.country)) return Error::CONTEXT;
    return Error::OK;
}

// 4 and 4.1: the event, the venue, the platform and the players.
Error check_context(const Mtch& m) {
    if (!text_ok(m.event, 120, any_byte) || !text_ok(m.stage, 60, any_byte) || !text_ok(m.table, 24, any_byte) ||
        !text_ok(m.city, 80, any_byte))
        return Error::CONTEXT;
    if (m.event_year && !m.event) return Error::CONTEXT;
    if (m.round && (*m.round < 1 || *m.round > 99)) return Error::CONTEXT;
    if (!country_ok(m.country)) return Error::CONTEXT;
    if (!text_ok(m.event_url, 512, printable) || (m.event_url && m.event_url->rfind("https://", 0) != 0))
        return Error::CONTEXT;
    if (!text_ok(m.site, 253, host_byte)) return Error::CONTEXT;
    if (!text_ok(m.match_ref, 64, ref_byte) || (m.match_ref && (*m.match_ref == "." || *m.match_ref == "..")))
        return Error::CONTEXT;
    if (m.match_ref && !m.site) return Error::CONTEXT;
    if (m.date_precision) {
        if (!m.started_at) return Error::CONTEXT;
        if (*m.date_precision <= DatePrecision_year && !period_start(*m.started_at, *m.date_precision))
            return Error::CONTEXT;
    }
    const std::optional<Player>* profiles[2] = {&m.white_profile, &m.black_profile};
    for (const std::optional<Player>* p : profiles)
        if (*p)
            if (Error e = check_player(**p, m.site.has_value()); e != Error::OK) return e;
    if (m.player_seat && *m.player_seat <= Seat_black) {
        const std::optional<Player>& seat = *profiles[*m.player_seat];
        if (seat && seat->kind && *seat->kind != PlayerKind_human) return Error::CONTEXT;
    }
    return Error::OK;
}

Error check_mtch(const Mtch& m) {
    if (m.score_start && (*m.score_start)[0] == 0 && (*m.score_start)[1] == 0) return Error::DEFAULT;
    if (m.cube_limit && !is_power_of_two(*m.cube_limit)) return Error::CUBE;
    if (m.result && *m.result == 0) return Error::RESULT;
    return check_context(m);
}

Error check_game_record(const Game& g, const Ctx& c) {
    const Mtch& m = *c.f.mtch;
    if (g.initial_cube_value) {
        if (*g.initial_cube_value == 1) return Error::DEFAULT;
        if (Error e = check_cube_value(*g.initial_cube_value, c); e != Error::OK) return e;
    }
    if (g.initial_cube_owner && *g.initial_cube_owner == Seat_centred) return Error::DEFAULT;
    if (g.initial_board && m.variant <= Variant_longgammon) {
        const Board open = opening_board(m.variant);
        if (!memcmp(g.initial_board->data(), open.points, 26)) return Error::DEFAULT;
    }
    if (g.auto_doubles) {
        if (*g.auto_doubles == 0) return Error::DEFAULT;
        if (*g.auto_doubles > 30) return Error::CUBE;
        const uint64_t start = uint64_t{g.initial_cube_value.value_or(1)} << *g.auto_doubles;
        if (Error e = check_cube_value(start, c); e != Error::OK) return e;
    }
    if (g.winner && *g.winner > Winner_black) return Error::VALUE;
    if (g.points_won && !g.winner) return Error::GAME;
    const bool money_settlement = m.match_length == 0 && g.termination == Termination_settled;
    if (g.winner && !g.points_won && !money_settlement) return Error::GAME;
    return Error::OK;
}

// b0, the steps and the extras block against the action (5.1, 9.14).
Error check_ply(const PlyRecord& p, const Ctx& c) {
    const uint32_t b0_action = p.head.action;
    const std::optional<Extras>& x = p.extras;
    if (b0_action == Action_reserved) return Error::ACTION;
    if (b0_action == Action_escape) {
        if (!x || !x->action_ext || *x->action_ext < 64) return Error::ACTION;
    } else if (x && x->action_ext) {
        return Error::EXTRAS;
    }
    const uint32_t a = real_action(p);
    if (is_marker(a) && p.head.seat != 0) return Error::MARKER_SEAT;
    if (!is_assigned(a)) return Error::OK;

    const bool has_resign = x && x->resign_value, has_cube = x && x->cube_value, has_settle = x && x->settle_value;
    const bool has_board = x && x->board, has_owner = x && x->cube_owner, has_dice = x && x->dice;
    const bool illegal = x && x->illegal;
    if (is_resign(a) != has_resign) return Error::EXTRAS;
    if ((a == Action_cube_set) != has_cube) return Error::EXTRAS;
    if ((a == Action_settle) != has_settle) return Error::EXTRAS;
    if ((a == Action_set_position) != has_board) return Error::EXTRAS;
    if (has_owner && a != Action_cube_set) return Error::EXTRAS;
    if ((has_dice || illegal) && a != Action_set_position) return Error::EXTRAS;
    if (illegal && !(has_dice && has_board)) return Error::EXTRAS;
    if (is_dice_action(a) && x && x->steps) return Error::EXTRAS;
    if (has_cube)
        if (Error e = check_cube_value(*x->cube_value, c); e != Error::OK) return e;
    if (has_owner && *x->cube_owner == Seat_centred) return Error::DEFAULT;
    if (has_settle && c.match_length > 0 && *x->settle_value % MICRO != 0) return Error::VALUE;
    return Error::OK;
}

// M8: score_final and result against the score after every game.
Error check_scores(Ctx& c) {
    const Mtch& m = *c.f.mtch;
    const ScoreWalk w = walk_scores(c.f);
    c.crawford = w.crawford;
    const std::array<int64_t, 2>& score = w.final;
    const bool whole = score[0] % MICRO == 0 && score[1] % MICRO == 0;
    if (m.score_final) {
        if (!whole || static_cast<int64_t>((*m.score_final)[0]) * MICRO != score[0] ||
            static_cast<int64_t>((*m.score_final)[1]) * MICRO != score[1])
            return Error::SCORE;
    }
    if (m.result && decided_result(m, w)) return Error::RESULT;
    return Error::OK;
}

// M2 and M6 over one game, and the resignation rules of 5.4.5. A game a side
// has borne off from is over at that ply (M7).
Error check_turns(const GameSection& g, bool crawford_game, std::optional<size_t> borne_off_at, const Ctx& c) {
    uint64_t cube = uint64_t{g.record.initial_cube_value.value_or(1)} << g.record.auto_doubles.value_or(0);
    uint32_t owner = g.record.initial_cube_owner.value_or(Seat_centred);
    int on_roll = NO_SEAT, pending = NO_SEAT, beaver_doubler = NO_SEAT;
    uint64_t pre_double = 0;
    bool opened = false, ended = false, resigned = false;
    for (size_t i = 0; i < g.plies.size(); ++i) {
        const PlyRecord& p = g.plies[i];
        const uint32_t a = real_action(p);
        const int s = p.head.seat;
        if (is_marker(a)) continue;
        if (ended) return resigned ? Error::RESIGN : Error::TURN;
        if (!is_assigned(a)) {
            on_roll = pending = beaver_doubler = NO_SEAT;
            continue;
        }
        if (pending != NO_SEAT && a != Action_take && a != Action_drop && a != Action_beaver && !ends_by_choice(a))
            return Error::TURN;
        if (a == Action_raccoon) {
            if (beaver_doubler == NO_SEAT || s != beaver_doubler || !c.rule(Rules_raccoons)) return Error::TURN;
            cube = pre_double * 8;
            owner = static_cast<uint32_t>(s);
            on_roll = s;
            beaver_doubler = NO_SEAT;
            if (Error e = check_cube_value(cube, c); e != Error::OK) return e;
            continue;
        }
        beaver_doubler = NO_SEAT;
        const bool response = a == Action_take || a == Action_drop || a == Action_beaver;
        if (response && (pending == NO_SEAT || s != 1 - pending)) return Error::TURN;
        if (is_dice_action(a) || a == Action_pass) {
            if (on_roll != NO_SEAT && s != on_roll) return Error::TURN;
            opened = true;
            const PlyRecord* next = i + 1 < g.plies.size() ? &g.plies[i + 1] : nullptr;
            on_roll = is_unplayed_roll(p, next) ? s : 1 - s;
        } else if (a == Action_double) {
            if (!opened || crawford_game || (on_roll != NO_SEAT && s != on_roll)) return Error::TURN;
            if (owner != Seat_centred && owner != static_cast<uint32_t>(s)) return Error::TURN;
            pending = s;
            pre_double = cube;
            on_roll = 1 - s;
        } else if (a == Action_take || a == Action_beaver) {
            const bool beaver = a == Action_beaver;
            if (beaver && !c.rule(Rules_beavers)) return Error::TURN;
            cube = pre_double * (beaver ? 4 : 2);
            owner = static_cast<uint32_t>(s);
            on_roll = pending;
            if (beaver) beaver_doubler = pending;
            pending = NO_SEAT;
            if (Error e = check_cube_value(cube, c); e != Error::OK) return e;
        } else if (a == Action_drop || a == Action_forfeit || a == Action_settle) {
            pending = NO_SEAT;
            ended = true;
        } else if (is_resign(a)) {
            if (g.record.winner && *g.record.winner == static_cast<uint32_t>(s)) return Error::RESIGN;
            ended = resigned = true;
        } else if (a == Action_set_position) {
            on_roll = s;
        } else if (a == Action_cube_set) {
            cube = *p.extras->cube_value;
            owner = p.extras->cube_owner.value_or(Seat_centred);
            on_roll = s;
        }
        if (borne_off_at && i == *borne_off_at) ended = true;
    }
    return Error::OK;
}

template <class T> Error check_producer_ref(const T& rec, const Anal& anal) {
    if (rec.producer_ref && (!anal.sources || *rec.producer_ref >= anal.sources->size())) return Error::PRODUCER_REF;
    return Error::OK;
}

// The level a decision tier stores against the block's effective level.
Error check_override(const Level& parent, const std::optional<Level>& over) {
    if (over && !level_override_ok(parent, *over)) return Error::LEVEL;
    return Error::OK;
}

Error check_checker(const Checker& k, const Level& block_level, const Anal& anal) {
    const bool any = !k.alternatives && !k.alternatives_total && !k.best_equity && !k.equity_loss && !k.level &&
                     !k.rollouts_done && !k.deep_searched && !k.position_tags && !k.producer_ref &&
                     !k.source_band && k.ext.empty();
    if (any) return Error::DEFAULT;
    if (Error e = check_producer_ref(k, anal); e != Error::OK) return e;
    if (Error e = check_override(block_level, k.level); e != Error::OK) return e;
    const Level decision_level = resolve_level(block_level, k.level);

    const size_t n = k.alternatives ? k.alternatives->size() : 0;
    size_t played = 0, played_at = 0;
    for (size_t i = 0; i < n; ++i)
        if ((*k.alternatives)[i].is_played) { ++played; played_at = i; }
    if (played > 1) return Error::ALTERNATIVES;
    if (k.best_equity && k.alternatives) return Error::DERIVED;
    if (k.equity_loss && played == 1) return Error::DERIVED;
    if (k.alternatives_total && *k.alternatives_total <= n) return Error::DERIVED;
    if ((k.rollouts_done || k.deep_searched) && !k.alternatives_total) return Error::DERIVED;

    std::vector<Level> effective;
    std::vector<size_t> block_starts;
    for (size_t i = 0; i < n; ++i) {
        const Alternative& alt = (*k.alternatives)[i];
        if (Error e = check_override(decision_level, alt.level); e != Error::OK) return e;
        effective.push_back(resolve_level(decision_level, alt.level));
        if (i > 0 && levels_equal(effective[i], effective[i - 1])) {
            if (alt.equity > (*k.alternatives)[i - 1].equity) return Error::ALTERNATIVES;
            continue;
        }
        for (size_t b : block_starts)
            if (levels_equal(effective[b], effective[i])) return Error::ALTERNATIVES;
        block_starts.push_back(i);
    }
    if (played == 1 && !levels_equal(effective[played_at], effective[0])) return Error::ALTERNATIVES;
    return Error::OK;
}

// A4: the recorded play, when it is in the list, is the one flagged played.
// Two step arrays are one move when they leave the same position (M5).
Error check_played_is_flagged(const Checker& k, const Ctx& c, uint32_t ply_ref) {
    const ReplayedPly* rp = c.positions[ply_ref];
    if (!rp || !k.alternatives) return Error::OK;
    const uint8_t seat = c.plies[ply_ref]->head.seat;
    for (const Alternative& alt : *k.alternatives) {
        BoardState after;
        if (!alt.is_played && apply_steps(rp->before, seat, alt.steps, &after) && after == rp->after)
            return Error::ALTERNATIVES;
    }
    return Error::OK;
}

// A6: on an illegal ply the play made is not legal, so none is played, and the
// loss against the board set is stored or nothing would say there was one.
Error check_illegal_checker(const Checker& k) {
    if (!k.alternatives) return Error::OK;
    for (const Alternative& a : *k.alternatives)
        if (a.is_played) return Error::ALTERNATIVES;
    return k.equity_loss ? Error::OK : Error::ALTERNATIVES;
}

// A forfeit offered nothing and nobody accepted it (7.5): only the error of
// giving up has a meaning there.
Error check_forfeit_resign(const Resign& r) {
    return r.correct_value || r.take_resign_error ? Error::RESIGN : Error::OK;
}

// The placement row of a known kind at a ply; nullptr when the ply cannot hold it.
const PlacementRow* placement_of(uint32_t kind, const Ctx& c, uint32_t ply_ref) {
    return placement(real_action(*c.plies[ply_ref]), c.modifiers[ply_ref], kind);
}

Error check_verdict(const Cube& cube, Role role) {
    const uint32_t v = cube.verdict;
    if (v > Verdict_raccoon) return Error::OK;
    const bool offer_verdict = v == Verdict_no_double || v == Verdict_double || v == Verdict_too_good;
    return (role == Role::offer) == offer_verdict ? Error::OK : Error::VERDICT;
}

// 6.6: a stored table fits its match. K is the most points either side needed
// at the start; the values are the leader's chances, so each is at least 1/2.
// An Analysis-shape file has no match to size it by and keeps the range rule.
Error check_met(const Met& met, const Ctx& c) {
    const auto leads = [](const std::vector<uint32_t>& v) {
        return std::all_of(v.begin(), v.end(), [](uint32_t x) { return x >= 500000 && x <= 1000000; });
    };
    if (!leads(met.pre_crawford) || (met.post_crawford && !leads(*met.post_crawford))) return Error::MET;
    if (c.analysis_shape) return Error::OK;
    const uint64_t k = met_away(*c.f.mtch);
    if (k < 2) return Error::MET;
    if (met.pre_crawford.size() != k * (k - 1) / 2) return Error::MET;
    if (met.post_crawford.has_value() != c.rule(Rules_crawford)) return Error::MET;
    if (met.post_crawford && met.post_crawford->size() != k - 1) return Error::MET;
    return Error::OK;
}

Error check_block(const AnalysisBlock& b, const Ctx& c) {
    const Anal& anal = b.anal;
    if (c.analysis_shape && !anal.match_digest) return Error::MATCH_DIGEST;
    if (anal.level && !level_override_ok(Level{}, *anal.level)) return Error::LEVEL;
    const Level block_level = resolve_level(Level{}, anal.level);
    if (anal.met)
        if (Error e = check_met(*anal.met, c); e != Error::OK) return e;
    if (anal.coverage)
        for (uint32_t r : *anal.coverage)
            if (r >= c.ply_bound()) return Error::PLY_REF;

    const DecisionRecord* prev = nullptr;
    for (const DecisionRecord& d : b.decisions) {
        if (prev && std::tie(prev->ply_ref, prev->kind) >= std::tie(d.ply_ref, d.kind)) return Error::PLACEMENT;
        prev = &d;
        if (d.ply_ref >= c.ply_bound()) return Error::PLY_REF;
        if (anal.coverage && !std::binary_search(anal.coverage->begin(), anal.coverage->end(), d.ply_ref))
            return Error::PLY_REF;
        const PlacementRow* row = nullptr;
        if (!c.analysis_shape && d.kind <= DecisionKind_roll) {
            row = placement_of(d.kind, c, d.ply_ref);
            if (!row) return Error::PLACEMENT;
        }
        switch (d.kind) {
            case DecisionKind_checker:
                if (Error e = check_checker(*d.checker, block_level, anal); e != Error::OK) return e;
                if (row && row->owner == Owner::other)
                    if (Error e = check_illegal_checker(*d.checker); e != Error::OK) return e;
                if (row && row->owner == Owner::seat)
                    if (Error e = check_played_is_flagged(*d.checker, c, d.ply_ref); e != Error::OK) return e;
                break;
            case DecisionKind_cube: {
                const Cube& cube = *d.cube;
                if (Error e = check_producer_ref(cube, anal); e != Error::OK) return e;
                if (Error e = check_override(block_level, cube.level); e != Error::OK) return e;
                if (cube.currency && anal.currency && *cube.currency == *anal.currency) return Error::DEFAULT;
                if (row)
                    if (Error e = check_verdict(cube, row->role); e != Error::OK) return e;
                break;
            }
            case DecisionKind_resign: {
                const Resign& r = *d.resign;
                if (!r.correct_value && !r.resign_error && !r.take_resign_error && !r.probs && !r.equity_loss &&
                    !r.level && !r.producer_ref && r.ext.empty())
                    return Error::DEFAULT;
                if (Error e = check_producer_ref(r, anal); e != Error::OK) return e;
                if (Error e = check_override(block_level, r.level); e != Error::OK) return e;
                if (row && real_action(*c.plies[d.ply_ref]) == Action_forfeit)
                    if (Error e = check_forfeit_resign(r); e != Error::OK) return e;
                break;
            }
            case DecisionKind_roll:
                if (Error e = check_producer_ref(*d.roll, anal); e != Error::OK) return e;
                if (Error e = check_override(block_level, d.roll->level); e != Error::OK) return e;
                break;
        }
    }
    if (b.sign && b.sign->algorithm == 0) return Error::SIGNATURE;
    return Error::OK;
}

// An absent field sorts before any present value (N1).
template <class T> int compare_opt(const std::optional<T>& a, const std::optional<T>& b) {
    if (!a || !b) return a ? 1 : (b ? -1 : 0);
    return *a < *b ? -1 : (*b < *a ? 1 : 0);
}

int compare_target(const Anno& a, const Anno& b) {
    if (a.scope != b.scope) return a.scope < b.scope ? -1 : 1;
    if (a.ref != b.ref) return a.ref < b.ref ? -1 : 1;
    if (int k = compare_opt(a.analysis, b.analysis)) return k;
    if (int k = compare_opt(a.kind, b.kind)) return k;
    return compare_opt(a.alt_index, b.alt_index);
}

// N4: the decision (and alternative) an annotation names exists.
Error check_anno_target(const Anno& a, const Ctx& c) {
    const uint32_t scope = a.scope;
    if (scope > AnnotationScope_alternative) return Error::OK;
    const bool on_decision = scope == AnnotationScope_decision || scope == AnnotationScope_alternative;
    if (a.kind.has_value() != on_decision || a.analysis.has_value() != on_decision) return Error::ANNOTATION;
    if (a.alt_index.has_value() != (scope == AnnotationScope_alternative)) return Error::ANNOTATION;
    if (scope == AnnotationScope_match && a.ref != 0) return Error::ANNOTATION;
    if (scope == AnnotationScope_game && !c.analysis_shape && a.ref >= c.f.games.size()) return Error::ANNOTATION;
    if (a.ref >= c.ply_bound() && scope != AnnotationScope_match) return Error::ANNOTATION;
    if (!on_decision) return Error::OK;
    const AnalysisBlock* block = nullptr;
    for (const AnalysisBlock& b : c.f.analyses)
        if (b.anal.analysis_id == *a.analysis) block = &b;
    if (!block) return Error::ANNOTATION;
    if (*a.kind > DecisionKind_roll) return Error::OK;
    for (const DecisionRecord& d : block->decisions) {
        if (d.ply_ref != a.ref || d.kind != *a.kind) continue;
        if (!a.alt_index) return Error::OK;
        const bool has_alt = d.checker && d.checker->alternatives && *a.alt_index < d.checker->alternatives->size();
        return has_alt ? Error::OK : Error::ANNOTATION;
    }
    return Error::ANNOTATION;
}

Error check_drawings(const Anno& a) {
    if (!a.drawings) return Error::OK;
    if (a.scope == AnnotationScope_match) return Error::DRAWING;
    for (const Drawing& d : *a.drawings) {
        if (d.shape == DrawingShape_arrow && (!d.to || *d.to == d.at)) return Error::DRAWING;
        if (d.shape == DrawingShape_highlight && d.to) return Error::DRAWING;
    }
    return Error::OK;
}

Error check_annotations(const std::vector<Anno>& annos, const Ctx& c) {
    for (size_t i = 0; i < annos.size(); ++i) {
        const Anno& a = annos[i];
        if (Error e = check_anno_target(a, c); e != Error::OK) return e;
        if (Error e = check_drawings(a); e != Error::OK) return e;
        if (i == 0) continue;
        const Anno& p = annos[i - 1];
        const int order = compare_target(p, a);
        if (order > 0) return Error::ANNOTATION;
        if (order < 0) continue;
        // N2: keyed records first, strictly ascending by (key, lang); then prose.
        if (!p.key && a.key) return Error::ANNOTATION;
        if (p.key && a.key && std::make_pair(p.key, p.lang) >= std::make_pair(a.key, a.lang)) return Error::ANNOTATION;
    }
    return Error::OK;
}

}  // namespace

bool is_unplayed_roll(const PlyRecord& ply, const PlyRecord* next) {
    return is_dice_action(real_action(ply)) && ply.head.steps.empty() && next && ends_by_choice(real_action(*next));
}

uint32_t met_away(const Mtch& m) {
    const uint32_t lowest = m.score_start ? std::min((*m.score_start)[0], (*m.score_start)[1]) : 0;
    return m.match_length > lowest ? m.match_length - lowest : 0;
}

bool uses_additive_2_3(const File& f) {
    if (f.clock && (f.clock->rule || f.clock->grants[0] || f.clock->grants[1])) return true;
    for (const AnalysisBlock& b : f.analyses) {
        if (b.anal.currency == Currency_cubeless_match || b.anal.met) return true;
        for (const DecisionRecord& d : b.decisions)
            if (d.cube && d.cube->currency == Currency_cubeless_match) return true;
    }
    return false;
}

uint8_t decision_seat(const PlyRecord& ply, PlyModifier mod) {
    for (uint32_t kind = 0; kind <= DecisionKind_roll; ++kind)
        if (const PlacementRow* r = placement(real_action(ply), mod, kind); r && r->owner == Owner::other)
            return static_cast<uint8_t>(1 - ply.head.seat);
    return ply.head.seat;
}

uint16_t placement_minor(const File& f) {
    std::vector<std::pair<uint32_t, PlyModifier>> at;  // by ply_ref
    for (const GameSection& g : f.games)
        for (size_t i = 0; i < g.plies.size(); ++i)
            at.emplace_back(real_action(g.plies[i]),
                            ply_modifier(g.plies[i], i + 1 < g.plies.size() ? &g.plies[i + 1] : nullptr));
    uint16_t minor = 0;
    for (const AnalysisBlock& b : f.analyses)
        for (const DecisionRecord& d : b.decisions)
            if (d.ply_ref < at.size())
                if (const PlacementRow* r = placement(at[d.ply_ref].first, at[d.ply_ref].second, d.kind))
                    minor = std::max(minor, r->minor);
    return minor;
}

PlyModifier ply_modifier(const PlyRecord& ply, const PlyRecord* next) {
    if (is_unplayed_roll(ply, next)) return PlyModifier::unplayed;
    const bool illegal = ply.extras && ply.extras->illegal;
    return real_action(ply) == Action_set_position && illegal ? PlyModifier::illegal : PlyModifier::none;
}

bool ends_on_pending_double(const File& f) {
    for (const GameSection& g : f.games) {
        uint32_t last = Action_null;
        for (const PlyRecord& p : g.plies) {
            const uint32_t a = real_action(p);
            if (is_marker(a)) continue;
            if (last == Action_double && ends_by_choice(a)) return true;
            last = a;
        }
    }
    return false;
}

Error validate_file(const File& f) {
    Ctx c(f);
    c.analysis_shape = !f.mtch;
    if (f.mtch) {
        if (Error e = check_mtch(*f.mtch); e != Error::OK) return e;
        c.match_length = f.mtch->match_length;
        c.rules = f.mtch->rules.value_or(0);
        c.cube_limit = f.mtch->cube_limit;
    }
    for (const GameSection& g : f.games) {
        for (size_t i = 0; i < g.plies.size(); ++i) {
            c.plies.push_back(&g.plies[i]);
            c.modifiers.push_back(ply_modifier(g.plies[i], i + 1 < g.plies.size() ? &g.plies[i + 1] : nullptr));
        }
    }
    for (const GameSection& g : f.games) {
        if (Error e = check_game_record(g.record, c); e != Error::OK) return e;
        for (const PlyRecord& p : g.plies)
            if (Error e = check_ply(p, c); e != Error::OK) return e;
    }
    c.replayed = replay(f);
    for (size_t gi = 0; gi < f.games.size(); ++gi)
        for (size_t i = 0; i < f.games[gi].plies.size(); ++i)
            c.positions.push_back(i < c.replayed[gi].plies.size() ? &c.replayed[gi].plies[i] : nullptr);
    if (f.mtch) {
        if (Error e = check_scores(c); e != Error::OK) return e;
        for (size_t gi = 0; gi < f.games.size(); ++gi)
            if (Error e = check_turns(f.games[gi], c.crawford[gi], c.replayed[gi].borne_off_at, c); e != Error::OK)
                return e;
    }
    for (size_t i = 0; i < f.analyses.size(); ++i) {
        for (size_t j = 0; j < i; ++j)
            if (f.analyses[j].anal.analysis_id == f.analyses[i].anal.analysis_id) return Error::ANALYSIS_ID;
        if (Error e = check_block(f.analyses[i], c); e != Error::OK) return e;
    }
    if (f.annotations)
        if (Error e = check_annotations(*f.annotations, c); e != Error::OK) return e;
    for (const Msig& m : f.match_signatures) {
        if (m.algorithm == 0) return Error::SIGNATURE;
        if (m.covers && *m.covers == 0) return Error::DEFAULT;
    }
    return Error::OK;
}

Error validate_for_write(const File& f) {
    if (!f.annotations) return Error::OK;
    for (const Anno& a : *f.annotations) {
        if (!a.key || a.key->rfind("x-", 0) == 0) continue;
        for (const FieldRow& row : FIELDS)
            if (*a.key == row.name) return Error::ANNOTATION;
    }
    return Error::OK;
}

}  // namespace v2
}  // namespace ogxm
