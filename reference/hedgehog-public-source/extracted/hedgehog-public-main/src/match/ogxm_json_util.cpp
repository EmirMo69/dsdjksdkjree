#include "ogxm_json_util.hpp"
#include "../backgammon.h"
#include "../ogid.h"
#include "../cube/cube_types.h"     /* CUBE_MAX_VALUE */
#include "../cube/cube_decision.h"  /* cube_score_met_post_crawford */
#include "../cube/met.h"            /* emg_anchors, mwc_to_equity */

#include <cmath>
#include <vector>

namespace ogxm {
namespace json_util {

// ============================================================================
// Base64
// ============================================================================

static const char B64_ALPHABET[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64_encode(const std::vector<uint8_t>& in) {
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    size_t i = 0;
    for (; i + 3 <= in.size(); i += 3) {
        uint32_t n = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
        out.push_back(B64_ALPHABET[(n >> 18) & 63]);
        out.push_back(B64_ALPHABET[(n >> 12) & 63]);
        out.push_back(B64_ALPHABET[(n >> 6) & 63]);
        out.push_back(B64_ALPHABET[n & 63]);
    }
    size_t rem = in.size() - i;
    if (rem == 1) {
        uint32_t n = in[i] << 16;
        out.push_back(B64_ALPHABET[(n >> 18) & 63]);
        out.push_back(B64_ALPHABET[(n >> 12) & 63]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        uint32_t n = (in[i] << 16) | (in[i + 1] << 8);
        out.push_back(B64_ALPHABET[(n >> 18) & 63]);
        out.push_back(B64_ALPHABET[(n >> 12) & 63]);
        out.push_back(B64_ALPHABET[(n >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

static int b64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

std::vector<uint8_t> base64_decode(const std::string& in) {
    std::vector<uint8_t> out;
    uint32_t buf = 0;
    int bits = 0;
    for (char c : in) {
        if (c == '=') break;
        int v = b64_value(c);
        if (v < 0) continue;
        buf = (buf << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((buf >> bits) & 0xFF));
        }
    }
    return out;
}

bool base64_decode_strict(const std::string& in, std::vector<uint8_t>* out) {
    if (in.size() % 4 != 0) return false;
    *out = base64_decode(in);
    return base64_encode(*out) == in;
}

// ============================================================================
// Move notation
// ============================================================================

// 26-slot signed board (0 = White's bar, 25 = Black's, white positive). False
// when there is no position to read.
static bool board_from_ogid(const char* ogid, int board[26]) {
    for (int i = 0; i < 26; i++) board[i] = 0;
    if (ogid == nullptr || *ogid == '\0') return false;
    BoardState state;
    int color = 0;
    if (ogid_parse(ogid, &state, &color) != OGID_OK) return false;
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);
    for (int i = 0; i < 26; i++)
        board[i] = colors[i] ? static_cast<int>(pips[i]) : -static_cast<int>(pips[i]);
    return true;
}

// A hit is NOT recoverable from the move alone: OGXM stores `{from, pips}` and
// nothing else, so the marker has to be replayed out of the position the move
// starts from. Without that position (an unreplayed ply) the notation comes
// back unmarked rather than wrong. Steps are walked in play order so a checker
// that hits and moves on ("8/5* 5/2") marks the hop that hit, and a second
// checker crossing the point it cleared does not. Compaction ("13/7(2)") is
// left to the consumer.
//
// The STORED order is not the play order: the engine writes an alternative's
// steps sorted, so "enter on 22, continue to 16" arrives as {22,6},{25,3}.
// Replayed as stored, the first hop lifts a checker that is not on 22 yet, the
// board goes to +1 there for the opponent, and the entry is marked as a hit on
// an empty point. So each hop is taken from the first remaining step that can be
// played now: from the bar while the mover has a checker there, otherwise from a
// point holding one of the mover's checkers. A hop nobody can play (a corrupt
// move) falls back to stored order.
std::string move_notation(const MoveStep* steps, size_t n, uint8_t color, const char* ogid_before) {
    const bool white = (color == BG_WHITE);
    if (n == 0) return "(no move)";
    int board[26];
    const bool have_board = board_from_ogid(ogid_before, board);
    const int sign = white ? 1 : -1;
    const int opp_bar = white ? 25 : 0;
    const int own_bar = white ? 0 : 25;
    std::vector<bool> done(n, false);
    std::string out;
    for (size_t k = 0; k < n; k++) {
        size_t i = n;
        if (have_board) {
            const bool on_bar = sign * board[own_bar] > 0;
            for (size_t j = 0; j < n && i == n; j++) {
                if (done[j]) continue;
                const int f = steps[j].from;
                if (f < 0 || f > 25 || sign * board[f] <= 0) continue;
                if (on_bar && f != own_bar) continue;
                i = j;
            }
        }
        if (i == n)
            for (size_t j = 0; j < n && i == n; j++)
                if (!done[j]) i = j;
        done[i] = true;
        int from = steps[i].from;
        int pips = steps[i].pips;
        if (k) out += ' ';
        bool from_bar = white ? (from == 0) : (from == 25);
        out += from_bar ? "bar" : std::to_string(white ? 25 - from : from);
        int dest = white ? from + pips : from - pips;
        bool off = white ? (dest > 24) : (dest < 1);
        out += '/';
        out += off ? "off" : std::to_string(white ? 25 - dest : dest);

        if (!have_board) continue;
        bool hit = !off && dest >= 1 && dest <= 24 && board[dest] == -sign;
        if (hit) out += '*';
        if (from >= 0 && from <= 25) board[from] -= sign;
        if (!off && dest >= 1 && dest <= 24) {
            if (hit) { board[dest] = 0; board[opp_bar] -= sign; }
            board[dest] += sign;
        }
    }
    return out;
}

// ============================================================================
// Normalized equity for a stored MATCH cube decision
// ============================================================================
// A match-play cube equity is stored as a raw MWC, because that is the unit the
// analyser decides in. Every panel that shows one also offers it as normalized
// equity (lose the cube = -1, cash = +1). It needs no field: the map is affine
// and both its anchors are the pre-decision stake at this score, which the
// replayed OGID already carries, so deriving it on read costs an OGID parse and
// two MET lookups per analysed ply - and covers analyses already stored.
//
// The anchors must be the DECIDING side's, on the PRE-double cube - the pair
// analyze_match anchors with, or the two scales disagree and the pass stops
// landing on +1. Both come off the replay's stake, the score and the cube before
// the ply: the replay turns the cube on the take, so the stake at a double, or at
// the answer to one, is still the one being played for. The stake needs no
// board, so a ply past a replay failure (M9) has anchors too.

// met_get_ex() over a stored table: NaN outside it. The post-Crawford column
// is read only where the table has one; without the rule the match never
// leaves the ordinary table.
static float stored_met_get(const StoredMet& m, int my, int opp, int post_crawford) {
    if (my < 1 || opp < 1 || my > m.k || opp > m.k) return NAN;
    if (my == opp) return 0.5f;
    const int lo = my < opp ? my : opp, hi = my < opp ? opp : my;
    const bool post = post_crawford && lo == 1 && !m.post.empty();
    const size_t at = post ? static_cast<size_t>(hi - 2) : static_cast<size_t>((hi - 1) * (hi - 2) / 2 + (lo - 1));
    const std::vector<uint32_t>& column = post ? m.post : m.pre;
    if (at >= column.size()) return NAN;
    const float leader = column[at] * 1e-6f;
    return my < opp ? leader : 1.0f - leader;
}

// met_after_points_ex() over a stored table.
static float stored_after_points(const StoredMet& m, int my_away, int opp_away, int points, int post_crawford) {
    if (points > 0 && my_away - points <= 0) return 1.0f;
    if (points < 0 && opp_away + points <= 0) return 0.0f;
    if (points > 0) my_away -= points;
    if (points < 0) opp_away += points;
    return stored_met_get(m, my_away, opp_away, post_crawford);
}

NormAnchors norm_anchors_at(int match_length, int my_score, int opp_score, int cube_log2, const StoredMet* met) {
    NormAnchors a;
    /* Money play: the stored values are already equity, and there is no MWC. */
    if (match_length < 1) return a;
    /* A corrupt cube must be rejected BEFORE it reaches the shift below:
     * 1 << 32 is undefined, not a big number. */
    constexpr int max_cube_log2 = 6;
    static_assert(CUBE_MAX_VALUE == (1 << max_cube_log2), "cube log2 bound");
    if (cube_log2 < 0 || cube_log2 > max_cube_log2) return a;

    int my_away = match_length - my_score;
    int opp_away = match_length - opp_score;
    if (my_away <= 0 || opp_away <= 0) return a;  /* match already decided */

    int cube_value = 1 << cube_log2;
    int post_crawford = cube_score_met_post_crawford(match_length, my_score, opp_score);
    if (met) {
        a.mwc_lose = stored_after_points(*met, my_away, opp_away, -cube_value, post_crawford);
        a.mwc_win = stored_after_points(*met, my_away, opp_away, cube_value, post_crawford);
        if (std::isnan(a.mwc_lose) || std::isnan(a.mwc_win)) return a;
    } else {
        emg_anchors(my_away, opp_away, cube_value, post_crawford,
                    &a.mwc_lose, &a.mwc_win);
    }
    a.valid = (a.mwc_win - a.mwc_lose) > 1e-4f;
    return a;
}

NormAnchors norm_anchors(const char* ogid_before, uint8_t decider, const StoredMet* met) {
    if (ogid_before == nullptr || *ogid_before == '\0') return NormAnchors{};
    BoardState state;
    OGIDInfo info;
    if (ogid_parse_full(ogid_before, &state, &info) != OGID_OK) return NormAnchors{};
    int my_score, opp_score;
    ogid_scores_for(&info, decider, &my_score, &opp_score);
    return norm_anchors_at(info.match_length, my_score, opp_score, info.cube.value, met);
}

// All three values go through the SAME increasing affine map, including the
// pass. Pinning the pass to exactly +1 - which is where it sits by construction -
// would be the shorter spelling, but the stored values are quantised, so a pass
// pinned to +1 could out-rank a take that the raw MWC says is correct. One map
// for all three keeps the take/pass verdict identical in either unit.
//
// A stored pass that is not the win anchor is not on this map's scale, and a
// triple that is not on the scale prices nothing. The pass MWC a correct
// producer stores IS `mwc_win`: `cube_decision.c` sets `double_pass_equity =
// double_pass_mwc`, the same MET entry `emg_anchors()` returns above. A row
// where it does not is on some other scale (an import that stored another
// program's normalized equities in these fields), and the map would return an
// EMG of an EMG, a value outside its entire image at that score. Rows our own
// engines produce sit within the quantisation half-step of the anchor and
// foreign rows far beyond it, so the threshold below is a floor with orders of
// magnitude of margin rather than a tuned number.
//
// Withholding is the rule the doubling window and the currency stamp already
// follow: a number nobody produced must not be displayed as though somebody
// had. The consumer falls back to the raw column, which for a foreign import is
// that program's own equity and is the right number to show.
static constexpr float NORM_PASS_ANCHOR_TOLERANCE = 2e-4f;

void add_norm_eq(nlohmann::json& j, const NormAnchors& a, float no_double_mwc, float take_mwc, float pass_mwc) {
    if (!a.valid) return;
    if (std::fabs(pass_mwc - a.mwc_win) > NORM_PASS_ANCHOR_TOLERANCE) return;
    j["no_double_norm_eq"]   = mwc_to_equity(no_double_mwc, a.mwc_lose, a.mwc_win);
    j["double_take_norm_eq"] = mwc_to_equity(take_mwc, a.mwc_lose, a.mwc_win);
    j["double_pass_norm_eq"] = mwc_to_equity(pass_mwc, a.mwc_lose, a.mwc_win);
}

}  // namespace json_util
}  // namespace ogxm
