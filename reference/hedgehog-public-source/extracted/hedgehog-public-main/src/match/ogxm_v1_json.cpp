// The OGXM v1 JSON projection, frozen (docs/plans/OGXM_V2.md phase 1).
//
// `to_json` is the projection every v1 consumer read, kept so the v1 golden
// corpus and phase 4's conversion equivalence (spec 13.8) have the v1 half to
// compare against. `from_json` builds the v1 model from that projection, for
// the corpus generator; a document without `ogxm` (J1) is read by the v2
// parser, not here, so its equities keep v2's precision. Neither changes except for a reading defect on the correction list of
// OGXM_V2.md phase 4.

#include "ogxm_v1_json.hpp"
#include "ogxm_format.hpp"
#include "ogxm_schema.hpp"
#include "ogxm_json_util.hpp"
#include "ogxm_replay.hpp"
#include "match_score.hpp"
#include "../cube/cube_types.h"     /* cube_opponent_takes: one take/pass rule */
#include <json.hpp>
#include <cstring>
#include <cmath>
#include <unordered_map>

using json = nlohmann::json;

namespace ogxm {
namespace v1 {

using json_util::add_norm_eq;
using json_util::base64_decode;
using json_util::base64_encode;
using json_util::NormAnchors;
using json_util::norm_anchors;

// ============================================================================
// Classification from equity loss (computed, not stored)
// ============================================================================

static json classify_equity_loss(float loss) {
    if (loss >= 0.200f) return "double_whopper";
    if (loss >= 0.120f) return "whopper";
    if (loss >= 0.080f) return "blunder";
    if (loss >= 0.050f) return "error";
    if (loss >= 0.020f) return "inaccuracy";
    if (loss >= 0.010f) return "minor";
    return json(nullptr);
}

static const char* cube_action_string(uint8_t action) {
    switch (action) {
        case format::CUBE_ACTION_NO_DOUBLE: return "no_double";
        case format::CUBE_ACTION_DOUBLE:    return "double";
        case format::CUBE_ACTION_TAKE:      return "take";
        case format::CUBE_ACTION_PASS:      return "pass";
        default: return "unknown";
    }
}

// Video source kinds travel as names in JSON (the clients are JS) and as a
// uint8 in the chunk. An unrecognised name reads back as "unknown", which is a
// source the client will not try to embed.
static const char* video_kind_string(uint8_t kind) {
    switch (kind) {
        case format::VIDEO_KIND_YOUTUBE: return "youtube";
        case format::VIDEO_KIND_TWITCH:  return "twitch";
        case format::VIDEO_KIND_FILE:    return "file";
        default: return "unknown";
    }
}

static uint8_t video_kind_from_string(const std::string& s) {
    if (s == "youtube") return format::VIDEO_KIND_YOUTUBE;
    if (s == "twitch")  return format::VIDEO_KIND_TWITCH;
    if (s == "file")    return format::VIDEO_KIND_FILE;
    return format::VIDEO_KIND_UNKNOWN;
}

// Inverse of the above, plus the two suffixed spellings the analyser writes.
//
// `analyze_match` reports a missed double as "double_take" or "double_pass",
// naming the response it expects. The binary action is a 4-value enum with no
// room for that suffix, and it needs none: the take/pass side is re-derived
// from the stored equities wherever it is displayed. What it must NOT do is
// fall through to no_double, which is what happened before - a stored missed
// double reloaded as "should not double", rendering "No double" beside the
// error record saying the player missed one.
//
// Canonical output is the unsuffixed "double" (see cube_action_string), so a
// round trip normalises the spelling. That is deliberate, and the JSON spec
// says so.
static uint8_t cube_action_from_string(const std::string& s) {
    if (s == "no_double")   return format::CUBE_ACTION_NO_DOUBLE;
    if (s == "double")      return format::CUBE_ACTION_DOUBLE;
    if (s == "double_take") return format::CUBE_ACTION_DOUBLE;
    if (s == "double_pass") return format::CUBE_ACTION_DOUBLE;
    if (s == "take")        return format::CUBE_ACTION_TAKE;
    if (s == "pass")        return format::CUBE_ACTION_PASS;
    return format::CUBE_ACTION_NO_DOUBLE;
}

// ============================================================================
// Eval object helpers
// ============================================================================

static json probs_to_eval_json(const uint16_t probs[5]) {
    float win = format::decode_probability(probs[0]);
    float g_win = format::decode_probability(probs[1]);
    float bg_win = format::decode_probability(probs[2]);
    float g_loss = format::decode_probability(probs[3]);
    float bg_loss = format::decode_probability(probs[4]);
    float equity = win + g_win + bg_win - g_loss - bg_loss;

    return {
        {"win", win},
        {"gammon_win", g_win},
        {"bg_win", bg_win},
        {"gammon_loss", g_loss},
        {"bg_loss", bg_loss},
        {"equity", equity}
    };
}

// Read one field of a producer-written analysis object, tolerating a null.
//
// `.value()` throws a type_error on a JSON null, and from_json's catch-all turns
// that into CORRUPT_DATA for the ENTIRE document - so a single null number in a
// single ply used to cost a whole match its binary encoding. Producers do emit
// them: a producer writes null for a decision that carried no usable eval, or
// for the half of a resignation it never scored. A null
// means "no value", which is precisely what the caller's default expresses.
template <typename T>
static T json_num(const json& j, const char* key, T fallback) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number()) return fallback;
    return it->get<T>();
}

static bool json_flag(const json& j, const char* key, bool fallback) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_boolean()) return fallback;
    return it->get<bool>();
}

static std::string json_str(const json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return std::string();
    return it->get<std::string>();
}

static void eval_json_to_probs(const json& j, uint16_t probs[5]) {
    // An `eval` key may be present but null - the API emits null when a decision
    // carried no usable eval - and reading a field off a null throws. Treat any
    // non-object as "no eval", which is what a zeroed prob vector means.
    if (!j.is_object()) {
        memset(probs, 0, 5 * sizeof(uint16_t));
        return;
    }
    probs[0] = format::encode_probability(json_num(j, "win", 0.0f));
    probs[1] = format::encode_probability(json_num(j, "gammon_win", 0.0f));
    probs[2] = format::encode_probability(json_num(j, "bg_win", 0.0f));
    probs[3] = format::encode_probability(json_num(j, "gammon_loss", 0.0f));
    probs[4] = format::encode_probability(json_num(j, "bg_loss", 0.0f));
}

// ============================================================================
// Structured checker move <-> JSON ([{from, pips}, ...])
// ============================================================================
// Shared by played plies and alternative moves. `notation` is NOT stored; it is
// a display view a consumer renders from these (e.g. the frontend's
// movesToNotation), so both a played move and an alt move serialize identically.

static json moves_to_json(const uint8_t moves[4][2], uint8_t num_moves) {
    json arr = json::array();
    for (uint8_t m = 0; m < num_moves && m < 4; m++)
        arr.push_back({{"from", moves[m][0]}, {"pips", moves[m][1]}});
    return arr;
}

static void moves_from_json(const json& arr, uint8_t moves[4][2], uint8_t* num_moves) {
    *num_moves = 0;
    if (!arr.is_array()) return;
    for (const auto& mj : arr) {
        if (*num_moves >= 4) break;
        moves[*num_moves][0] = json_num(mj, "from", static_cast<uint8_t>(0));
        moves[*num_moves][1] = json_num(mj, "pips", static_cast<uint8_t>(0));
        (*num_moves)++;
    }
}

static std::string move_notation(const uint8_t moves[4][2], uint8_t num_moves,
                                 uint8_t color, const char* ogid_before) {
    json_util::MoveStep steps[4];
    const uint8_t n = num_moves < 4 ? num_moves : 4;
    for (uint8_t i = 0; i < n; i++) steps[i] = {moves[i][0], moves[i][1]};
    return json_util::move_notation(steps, n, color, ogid_before);
}

// ============================================================================
// Lookup key helper: pack (game_index, ply_index) into uint32
// ============================================================================

static uint32_t eval_key(uint8_t game_index, uint16_t ply_index) {
    return (static_cast<uint32_t>(game_index) << 16) | static_cast<uint32_t>(ply_index);
}

// ============================================================================
// Signature <-> JSON
// ============================================================================

static json signature_to_json(const OgxmSignature& sig) {
    json j;
    if (sig.algorithm == format::SIG_ALGO_ED25519) j["algorithm"] = "ed25519";
    else j["algorithm"] = sig.algorithm;  // numeric for any future/unknown algorithm
    if (!sig.key_id.empty()) j["key_id"] = sig.key_id;
    if (!sig.public_key.empty()) j["public_key"] = base64_encode(sig.public_key);
    j["signature"] = base64_encode(sig.signature);
    return j;
}

static void signature_from_json(const json& sj, OgxmSignature& sig) {
    if (!sj.is_object()) return;
    if (sj.contains("algorithm")) {
        const auto& a = sj["algorithm"];
        if (a.is_string()) {
            std::string s = a.get<std::string>();
            sig.algorithm = (s == "ed25519") ? format::SIG_ALGO_ED25519 : format::SIG_ALGO_NONE;
        } else if (a.is_number_unsigned()) {
            sig.algorithm = static_cast<uint8_t>(a.get<unsigned>());
        }
    }
    sig.key_id = sj.value("key_id", "");
    if (sj.contains("public_key") && sj["public_key"].is_string())
        sig.public_key = base64_decode(sj["public_key"].get<std::string>());
    if (sj.contains("signature") && sj["signature"].is_string())
        sig.signature = base64_decode(sj["signature"].get<std::string>());
}

// ============================================================================
// Per-analysis lookups + inline analysis object builder
// ============================================================================

struct AnalysisLookups {
    std::unordered_map<uint32_t, const OgxmCheckerEval*> checker;
    std::unordered_map<uint32_t, const OgxmCubeEval*> cube;
    std::unordered_map<uint32_t, const OgxmCubeEval*> missed_double;
    std::unordered_map<uint32_t, const OgxmCubeEval*> checker_cube;
};

static AnalysisLookups build_lookups(const OgxmAnalysis& anal) {
    AnalysisLookups lk;
    for (const auto& ce : anal.checker_evals)
        lk.checker[eval_key(ce.game_index, ce.ply_index)] = &ce;
    for (const auto& ce : anal.cube_evals) {
        if (ce.type == format::CUBE_TYPE_MISSED_DOUBLE)
            lk.missed_double[eval_key(ce.game_index, ce.ply_index)] = &ce;
        else if (ce.type == format::CUBE_TYPE_LIVE_CHECKER)
            lk.checker_cube[eval_key(ce.game_index, ce.ply_index)] = &ce;
        else
            lk.cube[eval_key(ce.game_index, ce.ply_index)] = &ce;
    }
    return lk;
}

// Attach the doubling window a stored cube eval carries, when it carries one.
//
// ONE stored number, two emitted: `cube_window()` computes the take point and
// takes its complement, so the cash point is derived here for the same reason
// it is derived there - two stored edges could describe two different
// thresholds, and there is only ever one threshold. An entry with no window
// emits no fields at all, which is the rule the normalized triple above and the
// `currency` stamp already follow: a number nobody produced must not be
// displayed as though somebody had.
static void add_cube_window(json& j, const OgxmCubeEval& ce) {
    if (!(ce.window_flags & format::CUBE_WINDOW_VALID)) return;
    float take_point = format::decode_probability(ce.take_point);
    j["take_point"] = take_point;
    j["cash_point"] = 1.0f - take_point;
    j["window_static"] = (ce.window_flags & format::CUBE_WINDOW_STATIC) != 0;
}

// The reverse: the analyser's two edges as the one threshold and the flag byte
// that says it is there. The cash point is READ AND DISCARDED - it is the
// complement by construction, so keeping it would store a second answer to a
// question that has one - and a producer that emits neither edge leaves the
// flags at zero.
static void read_cube_window(const json& j, OgxmCubeEval& ce) {
    if (!j.contains("take_point") || !j["take_point"].is_number()) return;
    ce.take_point = format::encode_probability(j["take_point"].get<float>());
    ce.window_flags = format::CUBE_WINDOW_VALID;
    if (json_flag(j, "window_static", false))
        ce.window_flags |= format::CUBE_WINDOW_STATIC;
}

// The live-cube decision object the analysis view stacks above the moves,
// rebuilt from a stored cube eval.
//
// Both the live-cube record and the missed-double record on a checker ply
// describe the same thing - the cube decision the player faced before rolling -
// so both produce one of these. A missed double is not a *different* kind of
// record that replaces it: it is that decision plus the error the player made,
// and the panel that renders the decision keys on `cube_decision` alone.
//
// The take/pass label is re-derived from the equities rather than stored: the
// opponent takes when doubling into a take costs us less than a pass would.
static json cube_decision_json(const OgxmCubeEval& ce, const NormAnchors& anchors) {
    bool should_double = (ce.correct_action == format::CUBE_ACTION_DOUBLE);
    float no_double_eq = format::decode_equity(ce.no_double_eq);
    float take_eq = format::decode_equity(ce.double_take_eq);
    float pass_eq = format::decode_equity(ce.double_pass_eq);
    // cube_opponent_takes() is the engine's rule and the only one allowed here:
    // strict, so an exact tie is a PASS. This site is where that matters -
    // encode_equity quantises to 1e-4, so any pair within 5e-5 arrives as an
    // exact tie, and the old local spelling ("ties -> take") labelled those
    // stored decisions double/take where the engine had said double/pass.
    const char* action = !should_double ? "no_double"
        : (cube_opponent_takes(take_eq, pass_eq) ? "double/take" : "double/pass");
    json cd = {
        {"should_double", should_double},
        {"no_double_equity", no_double_eq},
        {"double_take_equity", take_eq},
        {"double_pass_equity", pass_eq},
        {"action", action}
    };
    add_norm_eq(cd, anchors, no_double_eq, take_eq, pass_eq);
    add_cube_window(cd, ce);
    // An all-zero prob vector means no eval was stored (every missed double
    // written before the writer carried one). Emitting it anyway would draw a
    // table of zeroes; omit it instead and let the panel fall back to the
    // checker eval for the same ply.
    bool has_eval = false;
    for (int i = 0; i < 5; i++) has_eval |= (ce.probs[i] != 0);
    if (has_eval) cd["eval"] = probs_to_eval_json(ce.probs);
    return cd;
}

// Build the inline analysis object for one ply under one analysis. Returns a
// null json if that analysis has no eval at this ply.
static json ply_analysis_json(const OgxmPly& ply, uint32_t key,
                              const AnalysisLookups& lk,
                              const NormAnchors& anchors,
                              const char* ogid_before) {
    if (format::is_dice_action(ply.action_id)) {
        auto it = lk.checker.find(key);
        if (it == lk.checker.end()) return json(nullptr);
        const auto& ev = *it->second;
        json aj;
        float eq_loss = format::decode_equity_loss(ev.equity_loss);
        float best_eq = format::decode_equity(ev.best_equity);
        aj["eval"] = probs_to_eval_json(ev.probs);
        aj["best_equity"] = best_eq;
        aj["played_equity"] = best_eq - eq_loss;
        aj["equity_loss"] = eq_loss;
        aj["classification"] = classify_equity_loss(eq_loss);
        if (ev.ply > 0) aj["ply"] = ev.ply;
        // Says that the per-alternative `rolled_out` bits below mean something.
        // Absent on every analysis written before rollout budgets existed, which
        // is what stops an old `+`/`++` file - where everything WAS rolled out -
        // from reading as a move list of estimates.
        if (ev.shortlisted) aj["shortlisted"] = true;

        json alts_arr = json::array();
        for (const auto& alt : ev.alternatives) {
            json altj;
            altj["move"] = moves_to_json(alt.moves, alt.num_moves);
            altj["notation"] = move_notation(alt.moves, alt.num_moves, ply.color,
                                             ogid_before);
            altj["equity"] = format::decode_equity(alt.equity);
            altj["eval"] = probs_to_eval_json(alt.probs);
            altj["is_played"] = alt.is_played;
            // Emitted only where it means something, so a search-preset
            // analysis keeps the JSON it has always had.
            if (ev.shortlisted) altj["rolled_out"] = alt.rolled_out;
            // Same rule, and here the field says so itself: 0 is "no producer
            // recorded a depth for this alternative", so an analysis written
            // before the deep shortlist existed emits nothing rather than
            // claiming every play was searched at the decision's own ply.
            if (alt.ply > 0) altj["ply"] = alt.ply;
            altj["diff"] = format::decode_equity(alt.equity) - best_eq;
            alts_arr.push_back(altj);
        }
        aj["alternatives"] = alts_arr;

        auto md_it = lk.missed_double.find(key);
        if (md_it != lk.missed_double.end()) {
            const auto& md = *md_it->second;
            float md_loss = format::decode_equity_loss(md.equity_loss);
            float md_nd = format::decode_equity(md.no_double_eq);
            float md_take = format::decode_equity(md.double_take_eq);
            float md_pass = format::decode_equity(md.double_pass_eq);
            json mdj = {
                {"no_double_equity", md_nd},
                {"double_take_equity", md_take},
                {"double_pass_equity", md_pass},
                {"equity_loss", md_loss},
                {"classification", classify_equity_loss(md_loss)},
                {"correct_action", cube_action_string(md.correct_action)}
            };
            add_norm_eq(mdj, anchors, md_nd, md_take, md_pass);
            add_cube_window(mdj, md);
            aj["missed_double"] = mdj;
            // The cube the player let pass is still a cube decision, and the
            // panel above the moves reads `cube_decision`. Without this it stays
            // shut on exactly the plies that carry a cube error. Only one cube
            // eval is stored per checker ply (the writer's missed-double branch
            // wins), so this is where the pair is rebuilt.
            aj["cube_decision"] = cube_decision_json(md, anchors);
        } else {
            // Live cube on a checker ply: the player was right to hold, so there
            // is no error to report, only the decision to render.
            auto lc_it = lk.checker_cube.find(key);
            if (lc_it != lk.checker_cube.end())
                aj["cube_decision"] = cube_decision_json(*lc_it->second, anchors);
        }
        return aj;
    } else if (ply.action_id == format::ACTION_DOUBLE ||
               ply.action_id == format::ACTION_TAKE ||
               ply.action_id == format::ACTION_DROP) {
        auto it = lk.cube.find(key);
        if (it == lk.cube.end()) return json(nullptr);
        const auto& ce = *it->second;
        float ce_loss = format::decode_equity_loss(ce.equity_loss);
        float nd_eq = format::decode_equity(ce.no_double_eq);
        float take_eq = format::decode_equity(ce.double_take_eq);
        float pass_eq = format::decode_equity(ce.double_pass_eq);
        json aj = {
            {"correct_action", cube_action_string(ce.correct_action)},
            {"played_action", cube_action_string(ce.played_action)},
            {"no_double_equity", nd_eq},
            {"double_take_equity", take_eq},
            {"double_pass_equity", pass_eq},
            {"eval", probs_to_eval_json(ce.probs)},
            {"equity_loss", ce_loss},
            {"classification", classify_equity_loss(ce_loss)}
        };
        add_norm_eq(aj, anchors, nd_eq, take_eq, pass_eq);
        add_cube_window(aj, ce);
        if (ce.ply > 0) aj["ply"] = ce.ply;
        return aj;
    } else if (ply.action_id == format::ACTION_RESIGN_GAME ||
               ply.action_id == format::ACTION_RESIGN_MATCH) {
        auto it = lk.cube.find(key);
        if (it == lk.cube.end()) return json(nullptr);
        const auto& ce = *it->second;
        if (ce.type != format::CUBE_TYPE_RESIGN) return json(nullptr);
        float ce_loss = format::decode_equity_loss(ce.equity_loss);
        json aj = {
            {"played_action", "resign"},
            {"equity_loss", ce_loss},
            {"classification", classify_equity_loss(ce_loss)},
            {"resign_error", format::decode_equity(ce.no_double_eq)},
            {"take_resign_error", format::decode_equity(ce.double_take_eq)},
        };
        bool has_eval = false;
        for (int i = 0; i < 5; i++) if (ce.probs[i] != 0) has_eval = true;
        if (has_eval) aj["eval"] = probs_to_eval_json(ce.probs);
        if (ce.ply > 0) aj["ply"] = ce.ply;
        return aj;
    }
    return json(nullptr);
}

// The currency crosses JSON as a name, because that is what analyze_match
// already emits and what a human reads in a dump. The name set is closed: a
// build that meets one it does not know keeps it as ANAL_CURRENCY_UNKNOWN rather
// than silently downgrading it to cubeless, so a binary -> JSON -> binary trip
// through an older reader cannot fabricate a currency claim.
static const char* currency_name(uint8_t code) {
    if (code == format::ANAL_CURRENCY_CUBELESS) return "cubeless";
    if (code == format::ANAL_CURRENCY_CUBEFUL) return "cubeful";
    return "unknown";
}

static uint8_t currency_code(const json& j) {
    const auto it = j.find("currency");
    if (it == j.end() || !it->is_string()) return format::ANAL_CURRENCY_CUBELESS;
    const std::string name = it->get<std::string>();
    if (name == "cubeless") return format::ANAL_CURRENCY_CUBELESS;
    if (name == "cubeful") return format::ANAL_CURRENCY_CUBEFUL;
    // The two v2 names a v1-shaped document from a current producer carries.
    // The v1 binary cannot store them, but this model is also the way into v2
    // (13.8), which can, and v1_to_v2 carries the byte across.
    if (name == "cubeful_match") return static_cast<uint8_t>(schema::Currency_cubeful_match);
    if (name == "cubeless_match") return static_cast<uint8_t>(schema::Currency_cubeless_match);
    return format::ANAL_CURRENCY_UNKNOWN;
}

static json analysis_info_json(const OgxmAnalysis& anal) {
    json j = {
        {"ply", anal.ply},
        {"model_id", anal.model_id},
        {"timestamp", anal.timestamp},
        {"duration_ms", anal.duration_ms}
    };
    // Both keys are omitted at their defaults, so an analysis produced before
    // the stamp existed serializes exactly as it always did.
    if (anal.currency != format::ANAL_CURRENCY_CUBELESS)
        j["currency"] = currency_name(anal.currency);
    if (anal.cube_efficiency != 0.0f) j["cube_efficiency"] = anal.cube_efficiency;
    if (anal.signature.has_value()) j["signature"] = signature_to_json(anal.signature);
    return j;
}

// ============================================================================
// to_json — hierarchical structure
// ============================================================================

std::string to_json(const OgxmMatch* match) {
    // Replay positions
    std::vector<ReplayGame> replay;
    replay_match(*match, &replay);

    // One lookup table per analysis block (analyses[0] is the primary).
    std::vector<AnalysisLookups> lookups;
    lookups.reserve(match->analyses.size());
    for (const auto& anal : match->analyses)
        lookups.push_back(build_lookups(anal));
    const bool multi = match->analyses.size() > 1;

    // Build clock timestamp offsets per game
    std::vector<size_t> game_ply_offsets;
    size_t global_offset = 0;
    for (const auto& game : match->games) {
        game_ply_offsets.push_back(global_offset);
        global_offset += game.plies.size();
    }

    json root;

    // Match header
    root["match_length"] = match->match_length;
    root["player_white"] = match->player_white;
    root["player_black"] = match->player_black;
    /* A match ends at its target, so neither total can sit above the match
     * length - matches written before that cap existed still carry the
     * overshoot (see match_score.hpp). */
    root["white_score"] = clamp_match_score(match->white_score_final, match->match_length);
    root["black_score"] = clamp_match_score(match->black_score_final, match->match_length);
    /* The score the first recorded game started from. Written only when it is
     * one, so every match recorded from the start serializes exactly as before. */
    if (match->white_score_start || match->black_score_start) {
        root["white_score_start"] = clamp_match_score(match->white_score_start, match->match_length);
        root["black_score_start"] = clamp_match_score(match->black_score_start, match->match_length);
    }
    root["result"] = match->result;
    root["source"] = match->source;
    root["timestamp"] = match->timestamp;
    root["crawford"] = (match->flags & 0x01) != 0;
    root["jacoby"] = (match->flags & 0x02) != 0;
    /* The cube limit, only when the match recorded one. Omitted rather than
     * written as 64, so "this match said nothing" and "this match said 64" stay
     * distinguishable all the way to the stamp - the same rule the currency
     * stamp and the cube window follow. */
    if (cube_limit_valid(match->cube_limit)) root["cube_limit"] = match->cube_limit;
    /* Only written when it is set, like the starting score it belongs to: it
     * says something only about a match joined at 1-away. */
    if (match->flags & 0x04) root["crawford_played_before_start"] = true;

    // Replay completeness. replay_match aborts on the first illegal/corrupt ply,
    // so `replay` holds only the games it could reconstruct (the failing game is
    // never pushed). Surface this EXPLICITLY rather than silently dropping the
    // un-replayed games below: an unreplayable match (e.g. a .mat with an illegal
    // move) is then detectable by consumers instead of looking like an empty
    // match. `replay_failed_game` is the 0-based index of the first game that
    // could not be replayed.
    const bool replay_complete = (replay.size() == match->games.size());
    root["replay_complete"] = replay_complete;
    if (!replay_complete) root["replay_failed_game"] = static_cast<int>(replay.size());

    // Analysis info (metadata only, no evals). analysis_info always describes the
    // primary (analyses[0]) for backward compatibility; analyses_info lists every
    // analysis and is emitted only when there is more than one.
    if (!match->analyses.empty()) {
        root["analysis_info"] = analysis_info_json(match->analyses[0]);
        if (multi) {
            json arr = json::array();
            for (const auto& anal : match->analyses)
                arr.push_back(analysis_info_json(anal));
            root["analyses_info"] = arr;
        }
    }

    // Clock info (settings only, no timestamps)
    if (match->clock.has_value()) {
        const auto& clk = *match->clock;
        root["clock_info"] = {
            {"reserve_ms", clk.reserve_ms},
            {"delay_ms", clk.delay_ms},
            {"increment_ms", clk.increment_ms},
            {"start_timestamp", clk.start_timestamp}
        };
    }

    // Video source (settings only; the marks themselves ride inline on the plies
    // they address, exactly like clock timestamps).
    std::unordered_map<uint32_t, const OgxmVideoMark*> video_marks;
    if (match->video.has_value()) {
        const auto& vid = *match->video;
        root["video_info"] = {
            {"url", vid.url},
            {"kind", video_kind_string(vid.kind)},
            {"is_live", vid.is_live},
            {"offset_ms", vid.offset_ms}
        };
        for (const auto& m : vid.marks)
            video_marks[eval_key(m.game_index, m.ply_index)] = &m;
    }

    // Games with inline analysis and timestamps
    json games_arr = json::array();
    for (size_t gi = 0; gi < match->games.size(); gi++) {
        const auto& game = match->games[gi];
        json gj;
        gj["game_index"] = game.game_index;
        gj["winner"] = game.winner;
        gj["points_won"] = game.points_won;
        gj["is_crawford"] = (game.flags & 0x01) != 0;
        gj["is_lastgame"] = (game.flags & 0x02) != 0;
        gj["first_to_move"] = game.first_to_move;
        gj["is_default_board"] = game.is_default_board;
        // Only a custom start position needs the board array; the default
        // opening replays from bg_initial_state(). Without this the
        // binary->JSON->binary store path every consumer of this library uses
        // silently reverts study / resumed-game positions to the default and
        // replays the whole game from the wrong board.
        if (!game.is_default_board) {
            json board_arr = json::array();
            for (int b = 0; b < 26; b++) board_arr.push_back(game.initial_board[b]);
            gj["initial_board"] = board_arr;
        }

        json plies_arr = json::array();
        // Emit the game even when it (or an earlier game) failed to replay, so a
        // broken match is never silently dropped. Reconstructed OGIDs are simply
        // omitted for plies without a replay entry; see `replay_complete` above.
        const ReplayGame* rg = (gi < replay.size()) ? &replay[gi] : nullptr;

        for (size_t pi = 0; pi < game.plies.size(); pi++) {
            const auto& ply = game.plies[pi];
            json pj;
            pj["color"] = ply.color;
            pj["action_id"] = ply.action_id;

            if (format::is_dice_action(ply.action_id)) {
                const auto& dm = format::DICE_TABLE[ply.action_id];
                pj["d1"] = dm.d1;
                pj["d2"] = dm.d2;

                pj["moves"] = moves_to_json(ply.moves, ply.num_moves);
            } else if (ply.action_id == format::ACTION_SET_POSITION) {
                json board_arr = json::array();
                for (int b = 0; b < 26; b++) board_arr.push_back(ply.set_board[b]);
                pj["set_position"] = board_arr;
                // An illegal play recorded as a correction keeps its rolled dice
                // so the move list can flag it as illegal and show the roll.
                if (ply.set_d1 >= 1 && ply.set_d1 <= 6 &&
                    ply.set_d2 >= 1 && ply.set_d2 <= 6) {
                    pj["d1"] = ply.set_d1;
                    pj["d2"] = ply.set_d2;
                }
            }

            // Reconstructed OGID (present only for successfully-replayed plies)
            if (rg && pi < rg->plies.size()) {
                pj["ogid_before"] = rg->plies[pi].ogid_before;
                pj["ogid_after"] = rg->plies[pi].ogid_after;
            }

            // Inline clock timestamp
            if (match->clock.has_value()) {
                size_t ts_idx = game_ply_offsets[gi] + pi;
                if (ts_idx < match->clock->timestamps.size())
                    pj["timestamp_ms"] = match->clock->timestamps[ts_idx];
            }

            // Inline video mark. Deliberately NOT the clock's `timestamp_ms`:
            // consumers derive per-move think time from that field, so a video
            // position there would render as a nonsense think time.
            if (!video_marks.empty()) {
                auto it = video_marks.find(
                    eval_key(game.game_index, static_cast<uint16_t>(pi)));
                if (it != video_marks.end()) {
                    const OgxmVideoMark* m = it->second;
                    pj["video_ms"] = m->video_ms;
                    if (m->wall_ms != 0) pj["wall_ms"] = m->wall_ms;
                    if (m->behind_live_ms >= 0) pj["behind_live_ms"] = m->behind_live_ms;
                    if (m->hand_anchored) pj["video_hand_anchored"] = true;
                }
            }

            // Inline analysis. `analysis` carries the primary (analyses[0]) for
            // backward compatibility; `analyses` (only when more than one) lists
            // every analysis with an eval at this ply, each tagged with its
            // analysis_index into analyses_info.
            uint32_t key = eval_key(game.game_index, static_cast<uint16_t>(pi));

            // Anchors for the normalized-equity view of a match cube decision.
            // At a take or a drop the three equities are the DOUBLER's - that is
            // the seat analyze_match computed them in - so they anchor on the
            // doubler's away scores, not the responder's.
            // Skipped entirely for an unanalysed match: no payload to attach to,
            // and this is an OGID parse per ply on the load path.
            NormAnchors anchors;
            if (!lookups.empty() && rg && pi < rg->plies.size()) {
                bool is_response = (ply.action_id == format::ACTION_TAKE ||
                                    ply.action_id == format::ACTION_DROP);
                uint8_t decider = is_response
                    ? static_cast<uint8_t>(1 - ply.color) : ply.color;
                anchors = norm_anchors(rg->plies[pi].ogid_before, decider);
            }

            // The position each alternative starts from, which is the only place
            // a hit marker can come from (OGXM stores no hit bit). Null on an
            // unreplayed ply; the notation is then unmarked rather than wrong.
            const char* ogid_before = (rg && pi < rg->plies.size())
                ? rg->plies[pi].ogid_before : nullptr;

            if (!lookups.empty()) {
                json primary = ply_analysis_json(ply, key, lookups[0], anchors,
                                                 ogid_before);
                if (!primary.is_null()) pj["analysis"] = primary;
            }
            if (multi) {
                json analyses_arr = json::array();
                for (size_t ai = 0; ai < lookups.size(); ai++) {
                    json a = ply_analysis_json(ply, key, lookups[ai], anchors,
                                               ogid_before);
                    if (a.is_null()) continue;
                    a["analysis_index"] = ai;
                    analyses_arr.push_back(a);
                }
                if (!analyses_arr.empty()) pj["analyses"] = analyses_arr;
            }

            plies_arr.push_back(pj);
        }
        gj["plies"] = plies_arr;
        games_arr.push_back(gj);
    }
    root["games"] = games_arr;

    // Strings read from the binary (player names, model_id, ALTS notation) are
    // arbitrary bytes and may not be valid UTF-8. error_handler_t::replace
    // substitutes U+FFFD instead of throwing, so dump() can never escape the
    // extern "C" boundary.
    return root.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

// ============================================================================
// from_json — hierarchical structure
// ============================================================================

// Parse one inline analysis object for a ply into a target analysis block,
// appending the checker/cube/missed-double evals. Shared by the single- and
// multi-analysis paths. Returns LIMIT_EXCEEDED if a decision has too many alts.
static IOResult parse_ply_analysis_json(const json& aj, const OgxmPly& ply,
                                        uint8_t game_index, uint16_t ply_idx,
                                        OgxmAnalysis& target) {
    if (format::is_dice_action(ply.action_id)) {
        // Checker analysis
        OgxmCheckerEval ev;
        ev.game_index = game_index;
        ev.ply_index = ply_idx;

        if (aj.contains("eval")) eval_json_to_probs(aj["eval"], ev.probs);
        else memset(ev.probs, 0, sizeof(ev.probs));

        ev.best_equity = format::encode_equity(json_num(aj, "best_equity", 0.0f));
        ev.equity_loss = format::encode_equity_loss(json_num(aj, "equity_loss", 0.0f));
        ev.has_missed_double = aj.contains("missed_double");
        ev.shortlisted = json_flag(aj, "shortlisted", false);
        ev.expected_alts = 0;
        ev.ply = json_num(aj, "ply", static_cast<uint8_t>(0));

        if (aj.contains("alternatives") && aj["alternatives"].is_array()) {
            // v2's limit, not v1's 50: this model is only ever written as v2.
            if (aj["alternatives"].size() > schema::MAX_ALTS_PER_DECISION)
                return IOResult::LIMIT_EXCEEDED;
            for (const auto& altj : aj["alternatives"]) {
                OgxmAlt alt;
                alt.equity = format::encode_equity(json_num(altj, "equity", 0.0f));
                if (altj.contains("eval")) eval_json_to_probs(altj["eval"], alt.probs);
                else memset(alt.probs, 0, sizeof(alt.probs));
                alt.is_played = json_flag(altj, "is_played", false);
                alt.rolled_out = json_flag(altj, "rolled_out", false);
                // Read wide and range-checked, then dropped if the 4-bit
                // field cannot hold it: 0 is "not recorded", which is true,
                // where a narrowed value would be a claim about a search that
                // never happened. This narrows rather than refusing the file
                // the way a bad move step does, the depth being an ancillary
                // display hint and the move being match data.
                const int alt_ply = json_num(altj, "ply", 0);
                alt.ply = (alt_ply >= 1 && alt_ply <= format::ALT_PLY_MAX)
                    ? static_cast<uint8_t>(alt_ply) : 0;
                // A producer that marked its alternatives without setting the
                // decision flag still means the flag: the bit only ever appears
                // on a decision that ran a bounded rollout.
                if (altj.contains("rolled_out")) ev.shortlisted = true;
                if (altj.contains("move"))
                    moves_from_json(altj["move"], alt.moves, &alt.num_moves);
                ev.alternatives.push_back(std::move(alt));
            }
        }

        uint8_t ev_ply = ev.ply;
        target.checker_evals.push_back(std::move(ev));

        // Missed double sub-object → type=2 CubeEval
        if (aj.contains("missed_double") && aj["missed_double"].is_object()) {
            const auto& mdj = aj["missed_double"];
            OgxmCubeEval md;
            md.game_index = game_index;
            md.ply_index = ply_idx;
            md.type = format::CUBE_TYPE_MISSED_DOUBLE;
            md.correct_action = cube_action_from_string(json_str(mdj, "correct_action"));
            md.played_action = format::CUBE_ACTION_NO_DOUBLE;
            md.no_double_eq = format::encode_equity(json_num(mdj, "no_double_equity", 0.0f));
            md.double_take_eq = format::encode_equity(json_num(mdj, "double_take_equity", 0.0f));
            md.double_pass_eq = format::encode_equity(json_num(mdj, "double_pass_equity", 0.0f));
            md.equity_loss = format::encode_equity_loss(json_num(mdj, "equity_loss", 0.0f));
            // The eval belongs to the cube decision whichever sub-object carries
            // it: the server hangs it on the sibling `cube_decision` it writes
            // alongside, an importer on the missed double itself. Store it
            // so the panel can show a probability breakdown here too; with
            // neither, the probs stay zeroed and the reader omits the eval.
            const json* md_eval = nullptr;
            if (mdj.contains("eval") && mdj["eval"].is_object()) {
                md_eval = &mdj["eval"];
            } else if (aj.contains("cube_decision") && aj["cube_decision"].is_object()
                       && aj["cube_decision"].contains("eval")
                       && aj["cube_decision"]["eval"].is_object()) {
                md_eval = &aj["cube_decision"]["eval"];
            }
            if (md_eval) eval_json_to_probs(*md_eval, md.probs);
            else memset(md.probs, 0, sizeof(md.probs));
            // Same fallback, same reason: the window belongs to the cube
            // decision whichever sub-object carries it, and the two describe
            // one decision. ONE record is stored for the pair, so the reader
            // rebuilds both objects from it.
            read_cube_window(mdj, md);
            if (!md.window_flags && aj.contains("cube_decision")
                && aj["cube_decision"].is_object())
                read_cube_window(aj["cube_decision"], md);
            md.ply = ev_ply;
            target.cube_evals.push_back(std::move(md));
        } else if (aj.contains("cube_decision") && aj["cube_decision"].is_object()) {
            // Live cube (not a missed double) → type=4 CubeEval so the analysis
            // view can render the decision above the moves. should_double is
            // carried in correct_action; the take/pass label is re-derived from
            // the equities on read.
            const auto& cdj = aj["cube_decision"];
            OgxmCubeEval lc;
            lc.game_index = game_index;
            lc.ply_index = ply_idx;
            lc.type = format::CUBE_TYPE_LIVE_CHECKER;
            lc.correct_action = json_flag(cdj, "should_double", false)
                ? format::CUBE_ACTION_DOUBLE : format::CUBE_ACTION_NO_DOUBLE;
            lc.played_action = format::CUBE_ACTION_NO_DOUBLE;
            lc.no_double_eq = format::encode_equity(json_num(cdj, "no_double_equity", 0.0f));
            lc.double_take_eq = format::encode_equity(json_num(cdj, "double_take_equity", 0.0f));
            lc.double_pass_eq = format::encode_equity(json_num(cdj, "double_pass_equity", 0.0f));
            lc.equity_loss = 0;
            if (cdj.contains("eval")) eval_json_to_probs(cdj["eval"], lc.probs);
            else memset(lc.probs, 0, sizeof(lc.probs));
            read_cube_window(cdj, lc);
            lc.ply = ev_ply;
            target.cube_evals.push_back(std::move(lc));
        }
    } else if (ply.action_id == format::ACTION_RESIGN_GAME ||
               ply.action_id == format::ACTION_RESIGN_MATCH) {
        // Resign analysis (best-effort) → type=3 CubeEval. equity_loss carries
        // the magnitude for classification; the raw signed resign /
        // take-resign errors and final-position eval are preserved alongside.
        // A resign error reaches 6.0 (conceding a backgammon when winning one),
        // which is exactly the encoder's ceiling since 2026-08-12.
        OgxmCubeEval ce;
        ce.game_index = game_index;
        ce.ply_index = ply_idx;
        ce.type = format::CUBE_TYPE_RESIGN;
        ce.correct_action = format::CUBE_ACTION_NO_DOUBLE;
        ce.played_action = format::CUBE_ACTION_NO_DOUBLE;
        ce.no_double_eq = format::encode_equity(json_num(aj, "resign_error", 0.0f));
        ce.double_take_eq = format::encode_equity(json_num(aj, "take_resign_error", 0.0f));
        ce.double_pass_eq = 0;
        ce.equity_loss = format::encode_equity_loss(json_num(aj, "equity_loss", 0.0f));
        ce.ply = json_num(aj, "ply", static_cast<uint8_t>(0));
        if (aj.contains("eval")) eval_json_to_probs(aj["eval"], ce.probs);
        else memset(ce.probs, 0, sizeof(ce.probs));
        target.cube_evals.push_back(std::move(ce));
    } else {
        // Cube analysis (double/take/pass)
        OgxmCubeEval ce;
        ce.game_index = game_index;
        ce.ply_index = ply_idx;

        if (ply.action_id == format::ACTION_DOUBLE)
            ce.type = format::CUBE_TYPE_DOUBLE_DECISION;
        else
            ce.type = format::CUBE_TYPE_TAKE_PASS;

        ce.correct_action = cube_action_from_string(json_str(aj, "correct_action"));
        ce.played_action = cube_action_from_string(json_str(aj, "played_action"));
        ce.no_double_eq = format::encode_equity(json_num(aj, "no_double_equity", 0.0f));
        ce.double_take_eq = format::encode_equity(json_num(aj, "double_take_equity", 0.0f));
        ce.double_pass_eq = format::encode_equity(json_num(aj, "double_pass_equity", 0.0f));
        ce.equity_loss = format::encode_equity_loss(json_num(aj, "equity_loss", 0.0f));
        ce.ply = json_num(aj, "ply", static_cast<uint8_t>(0));

        if (aj.contains("eval")) eval_json_to_probs(aj["eval"], ce.probs);
        else memset(ce.probs, 0, sizeof(ce.probs));
        read_cube_window(aj, ce);

        target.cube_evals.push_back(std::move(ce));
    }
    return IOResult::SUCCESS;
}

IOResult from_json(OgxmMatch* match, const char* json_str, size_t len) {
    // Exception firewall: a crafted .ogxm upload must never throw across the
    // extern "C" boundary (ctypes / WASM) and kill the API worker or browser
    // tab. Any parse error, type mismatch, or out-of-range access below
    // unwinds to a CORRUPT_DATA return instead of std::terminate.
    try {
    json root = json::parse(json_str, json_str + len);

    match->match_length = root.value("match_length", static_cast<uint16_t>(0));
    match->player_white = root.value("player_white", "");
    match->player_black = root.value("player_black", "");
    /* As recorded: an imported 10-1 of a 7-pointer is a fact about the file,
     * and the v2 conversion keeps it (OGXM_V2.md phase 4). */
    match->white_score_final = root.value("white_score", static_cast<uint16_t>(0));
    match->black_score_final = root.value("black_score", static_cast<uint16_t>(0));
    match->white_score_start = root.value("white_score_start", static_cast<uint16_t>(0));
    match->black_score_start = root.value("black_score_start", static_cast<uint16_t>(0));
    match->result = root.value("result", static_cast<uint8_t>(0));
    match->source = root.value("source", static_cast<uint8_t>(0));
    match->timestamp = root.value("timestamp", static_cast<uint32_t>(0));
    /* Validated here rather than trusted: this JSON is what the browser and the
     * API hand the engine, and a limit that is not a power of two in [1, 64] is
     * a malformed rule, which reads as none at all. */
    match->cube_limit = (uint8_t)(cube_limit_valid(root.value("cube_limit", 0))
                                  ? root.value("cube_limit", 0)
                                  : CUBE_LIMIT_UNSET);

    uint8_t flags = 0;
    if (root.value("crawford", false)) flags |= 0x01;
    if (root.value("jacoby", false)) flags |= 0x02;
    if (root.value("crawford_played_before_start", false)) flags |= 0x04;
    match->flags = flags;

    // Analyses metadata. An analyses_info array selects multi mode (one entry per
    // model); otherwise a single analysis_info object (or, lacking that, inline
    // per-ply analysis) yields one analysis. Each entry may carry a signature.
    auto parse_anal_info = [](const json& ai) -> OgxmAnalysis {
        OgxmAnalysis a;
        a.ply = ai.value("ply", static_cast<uint8_t>(0));
        a.model_id = ai.value("model_id", "");
        a.currency = currency_code(ai);
        a.cube_efficiency = json_num(ai, "cube_efficiency", 0.0f);
        a.timestamp = ai.value("timestamp", static_cast<uint32_t>(0));
        a.duration_ms = ai.value("duration_ms", static_cast<uint32_t>(0));
        if (ai.contains("signature")) signature_from_json(ai["signature"], a.signature);
        return a;
    };

    std::vector<OgxmAnalysis> analyses;
    const bool multi_mode = root.contains("analyses_info") && root["analyses_info"].is_array();
    if (multi_mode) {
        if (root["analyses_info"].size() > format::MAX_ANALYSES) return IOResult::LIMIT_EXCEEDED;
        for (const auto& ai : root["analyses_info"])
            analyses.push_back(parse_anal_info(ai));
    } else if (root.contains("analysis_info") && root["analysis_info"].is_object()) {
        analyses.push_back(parse_anal_info(root["analysis_info"]));
    }

    // Clock info (settings)
    bool has_clock = false;
    OgxmClock clock_data;
    clock_data.flags = 0;
    if (root.contains("clock_info") && root["clock_info"].is_object()) {
        const auto& ci = root["clock_info"];
        clock_data.reserve_ms = ci.value("reserve_ms", static_cast<uint32_t>(0));
        clock_data.delay_ms = ci.value("delay_ms", static_cast<uint32_t>(0));
        clock_data.increment_ms = ci.value("increment_ms", static_cast<uint32_t>(0));
        clock_data.start_timestamp = ci.value("start_timestamp", static_cast<uint32_t>(0));
        has_clock = true;
    }

    // Video source (settings). The marks are collected from the plies below, so
    // a match can carry marks with no video_info (and vice versa) without
    // either side being lost.
    OgxmVideo video_data;
    if (root.contains("video_info") && root["video_info"].is_object()) {
        const auto& vi = root["video_info"];
        video_data.url = vi.value("url", std::string());
        video_data.kind = video_kind_from_string(vi.value("kind", std::string()));
        video_data.is_live = vi.value("is_live", false);
        video_data.offset_ms = vi.value("offset_ms", 0);
    }

    // Games with inline analysis and timestamps
    if (root.contains("games") && root["games"].is_array()) {
        if (root["games"].size() > format::MAX_GAMES) return IOResult::LIMIT_EXCEEDED;
        for (const auto& gj : root["games"]) {
            OgxmGame game;
            game.game_index = gj.value("game_index", static_cast<uint8_t>(0));
            game.winner = gj.value("winner", format::WINNER_INCOMPLETE);
            game.points_won = gj.value("points_won", static_cast<uint8_t>(0));

            uint8_t gflags = 0;
            if (gj.value("is_crawford", false)) gflags |= 0x01;
            if (gj.value("is_lastgame", false)) gflags |= 0x02;
            game.flags = gflags;
            game.first_to_move = gj.value("first_to_move", static_cast<uint8_t>(0xFF));

            // Initial board. A present, valid initial_board array always means a
            // custom start position (study / resumed game); an absent board
            // means the default opening even if is_default_board was wrongly
            // omitted. This preserves custom positions across the
            // JSON->binary->JSON store round-trip (was hardcoded to default).
            game.is_default_board = gj.value("is_default_board", true);
            memset(game.initial_board, 0, sizeof(game.initial_board));
            if (gj.contains("initial_board") && gj["initial_board"].is_array()) {
                const auto& ib = gj["initial_board"];
                if (ib.size() != 26) return IOResult::CORRUPT_DATA;
                int white_sum = 0, black_sum = 0;
                for (int b = 0; b < 26; b++) {
                    int v = ib[b].get<int>();
                    if (v < -15 || v > 15) return IOResult::CORRUPT_DATA;
                    game.initial_board[b] = static_cast<int8_t>(v);
                    if (v > 0) white_sum += v; else black_sum += -v;
                }
                if (white_sum > 15 || black_sum > 15) return IOResult::CORRUPT_DATA;
                game.is_default_board = false;
            } else {
                // No board provided: must replay from the default opening.
                game.is_default_board = true;
            }

            if (gj.contains("plies") && gj["plies"].is_array()) {
                if (gj["plies"].size() > format::MAX_PLIES_PER_GAME) return IOResult::LIMIT_EXCEEDED;
                uint16_t ply_idx = 0;
                for (const auto& pj : gj["plies"]) {
                    OgxmPly ply;
                    ply.color = pj.value("color", static_cast<uint8_t>(0));
                    ply.action_id = pj.value("action_id", format::ACTION_NULL);
                    ply.num_moves = 0;
                    memset(ply.moves, 0, sizeof(ply.moves));

                    // Reject an action_id the 5-bit on-wire field cannot hold:
                    // encode_ply masks action_id & 0x1F, so a value > 31 would
                    // silently become a DIFFERENT action (OGXM L6).
                    if (ply.action_id > format::ACTION_SET_POSITION)
                        return IOResult::CORRUPT_DATA;

                    if (pj.contains("moves") && pj["moves"].is_array()) {
                        for (const auto& mj : pj["moves"]) {
                            if (ply.num_moves >= 4) break;
                            uint8_t from = json_num(mj, "from", static_cast<uint8_t>(0));
                            uint8_t pips = json_num(mj, "pips", static_cast<uint8_t>(0));
                            // 'from' is a 5-bit field (0-31), 'pips' a 3-bit
                            // field (0-7); a larger value would be masked into a
                            // different move by encode_ply (OGXM L6).
                            if (from > 0x1F || pips > 0x07) return IOResult::CORRUPT_DATA;
                            ply.moves[ply.num_moves][0] = from;
                            ply.moves[ply.num_moves][1] = pips;
                            ply.num_moves++;
                        }
                    }

                    if (ply.action_id == format::ACTION_SET_POSITION) {
                        if (pj.contains("set_position") && pj["set_position"].is_array()) {
                            const auto& sb = pj["set_position"];
                            if (sb.size() != 26) return IOResult::CORRUPT_DATA;
                            int white_sum = 0, black_sum = 0;
                            for (int b = 0; b < 26; b++) {
                                int v = sb[b].get<int>();
                                if (v < -15 || v > 15) return IOResult::CORRUPT_DATA;
                                ply.set_board[b] = static_cast<int8_t>(v);
                                if (v > 0) white_sum += v; else black_sum += -v;
                            }
                            if (white_sum > 15 || black_sum > 15) return IOResult::CORRUPT_DATA;
                        }
                        // Optional rolled dice: a correction that stands in for an
                        // illegal play keeps them so the move list flags it.
                        int sd1 = pj.value("d1", 0);
                        int sd2 = pj.value("d2", 0);
                        if (sd1 >= 1 && sd1 <= 6 && sd2 >= 1 && sd2 <= 6) {
                            ply.set_d1 = static_cast<uint8_t>(sd1);
                            ply.set_d2 = static_cast<uint8_t>(sd2);
                        }
                    }

                    // Extract inline analysis, routing each eval to its analysis
                    // block. In multi mode the per-ply `analyses` array tags each
                    // entry with analysis_index; otherwise the single `analysis`
                    // object goes to the primary block (created lazily if the file
                    // carried inline analysis but no analysis_info).
                    if (multi_mode) {
                        if (pj.contains("analyses") && pj["analyses"].is_array()) {
                            for (const auto& aj : pj["analyses"]) {
                                if (!aj.is_object()) continue;
                                size_t idx = aj.value("analysis_index", 0u);
                                if (idx >= analyses.size()) continue;  // unknown block: skip
                                IOResult ar = parse_ply_analysis_json(
                                    aj, ply, game.game_index, ply_idx, analyses[idx]);
                                if (ar != IOResult::SUCCESS) return ar;
                            }
                        }
                    } else if (pj.contains("analysis") && pj["analysis"].is_object()) {
                        if (analyses.empty()) analyses.emplace_back();
                        IOResult ar = parse_ply_analysis_json(
                            pj["analysis"], ply, game.game_index, ply_idx, analyses[0]);
                        if (ar != IOResult::SUCCESS) return ar;
                    }

                    // Extract inline timestamp. A missing timestamp_ms carries
                    // forward the previous absolute timestamp (delta 0) rather
                    // than resetting to 0 — a mid-clock 0 would make the next
                    // real timestamp a huge backward jump, underflowing the
                    // unsigned delta in write_clck (CLCK DoS amplification).
                    if (has_clock) {
                        if (pj.contains("timestamp_ms"))
                            clock_data.timestamps.push_back(pj["timestamp_ms"].get<uint32_t>());
                        else
                            clock_data.timestamps.push_back(
                                clock_data.timestamps.empty() ? 0u : clock_data.timestamps.back());
                    }

                    // Extract the inline video mark. Sparse by nature: only
                    // plies entered while a video was attached carry one, and a
                    // ply without `video_ms` simply has no mark (unlike the
                    // clock series above, which must stay dense).
                    if (pj.contains("video_ms") && pj["video_ms"].is_number() &&
                        video_data.marks.size() < format::MAX_TOTAL_PLIES) {
                        OgxmVideoMark m;
                        m.game_index = game.game_index;
                        m.ply_index = ply_idx;
                        m.video_ms = pj["video_ms"].get<uint32_t>();
                        if (pj.contains("wall_ms") && pj["wall_ms"].is_number())
                            m.wall_ms = pj["wall_ms"].get<uint64_t>();
                        if (pj.contains("behind_live_ms") && pj["behind_live_ms"].is_number())
                            m.behind_live_ms = pj["behind_live_ms"].get<int32_t>();
                        m.hand_anchored = pj.value("video_hand_anchored", false);
                        video_data.marks.push_back(m);
                    }

                    game.plies.push_back(ply);
                    ply_idx++;
                }
            }

            // Infer first_to_move from first ply if not explicitly set
            if (game.first_to_move == 0xFF && !game.plies.empty()) {
                game.first_to_move = game.plies[0].color;
            }

            match->games.push_back(std::move(game));
        }
    }

    if (!analyses.empty()) match->analyses = std::move(analyses);
    if (has_clock) match->clock = std::move(clock_data);
    if (video_data.has_value()) match->video = std::move(video_data);

    return IOResult::SUCCESS;
    } catch (...) {
        return IOResult::CORRUPT_DATA;
    }
}

}  // namespace v1
}  // namespace ogxm
