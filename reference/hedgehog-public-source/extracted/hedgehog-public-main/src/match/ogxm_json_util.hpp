#pragma once
// What the v1 and v2 JSON projections share: base64 for signature bytes, the
// display notation of a move, and the normalized-equity view of a stored match
// cube decision. Both projections derive these the same way, so a consumer
// reads one number whichever projection produced the document.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <json.hpp>

namespace ogxm {
namespace json_util {

// Standard alphabet, RFC 4648, with padding.
std::string base64_encode(const std::vector<uint8_t>& in);

// Lenient: stops at padding and skips any character outside the alphabet.
std::vector<uint8_t> base64_decode(const std::string& in);

// Strict: the padded encoding of some byte string, and nothing else.
bool base64_decode_strict(const std::string& in, std::vector<uint8_t>* out);

// One checker step as the projections carry it: a Point and the die used.
struct MoveStep {
    uint8_t from;
    uint8_t pips;
};

// Display notation of a move for `color` (the engine's, 1 = White), hits
// marked by replaying it over `ogid_before`; unmarked when that is null or
// unparseable. "(no move)" for an empty move.
std::string move_notation(const MoveStep* steps, size_t n, uint8_t color, const char* ogid_before);

// The MWC anchors of a match cube decision: the deciding side's lose-the-cube
// and cash values at the score and cube `ogid_before` shows. Invalid in money
// play, at a decided score, or when the OGID cannot be read.
struct NormAnchors {
    bool valid = false;
    float mwc_lose = 0.0f;
    float mwc_win = 0.0f;
};

// A match equity table an analysis block stores (OGXM spec 6.6), cut at `k`
// away, in 1e-6 units: `pre` is P(i, j) for i < j <= k, j ascending then i,
// and `post` is P(1, j) after the Crawford game for j = 2..k, empty in a match
// without the Crawford rule. Each is the chance of the side fewer away.
struct StoredMet {
    int k = 0;
    std::vector<uint32_t> pre;
    std::vector<uint32_t> post;
};

// The anchors on the table the block stores, or on OGX's own
// (Rockwell-Kazaross) when `met` is null. Invalid where a score the anchors
// need lies outside a stored table.
NormAnchors norm_anchors(const char* ogid_before, uint8_t decider_color, const StoredMet* met = nullptr);

// The same anchors from the stake itself, the deciding side's score first and
// the cube as its log2, for a ply whose board is unknown but whose score and
// cube are.
NormAnchors norm_anchors_at(int match_length, int my_score, int opp_score, int cube_log2,
                            const StoredMet* met = nullptr);

// Attach `no_double_norm_eq`, `double_take_norm_eq` and `double_pass_norm_eq`
// when the anchors are valid and the stored pass sits on their scale.
void add_norm_eq(nlohmann::json& j, const NormAnchors& a, float no_double_mwc, float take_mwc, float pass_mwc);

}  // namespace json_util
}  // namespace ogxm
