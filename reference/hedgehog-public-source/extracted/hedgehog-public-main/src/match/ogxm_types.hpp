#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <optional>

namespace ogxm {

struct OgxmPly {
    uint8_t color;         // BG_WHITE or BG_BLACK
    uint8_t action_id;     // 0-31 (see Action ID Table in ogxm_format.hpp)
    uint8_t moves[4][2];   // [i][0]=start_point, [i][1]=pips_moved (up to 4 steps)
    uint8_t num_moves;     // actual number of checker steps (0 for cube/game actions)
    int8_t  set_board[26] = {};  // only used when action_id == ACTION_SET_POSITION (+white/-black)
    // When a SET_POSITION records an illegal play (a correction made in response
    // to a roll), the rolled dice are kept so the move list can flag it as
    // illegal and show the roll. 0 = a plain position edit with no roll.
    uint8_t set_d1 = 0;
    uint8_t set_d2 = 0;
};

struct OgxmGame {
    uint8_t game_index;
    uint8_t winner;        // 0=white, 1=black, 0xFF=incomplete
    uint8_t points_won;
    uint8_t flags;         // bit 0 = is_crawford, bit 1 = is_lastgame
    uint8_t first_to_move; // 0=white (BG_WHITE), 1=black (BG_BLACK) — who won the opening roll
    int8_t  initial_board[26];  // signed: +white, -black
    bool    is_default_board;
    std::vector<OgxmPly> plies;
};

struct OgxmAlt {
    int16_t  equity;       // authoritative (cubeless today, cubeful-capable)
    uint16_t probs[5];     // win, g_win, bg_win, g_loss, bg_loss
    bool     is_played;
    // Whether `equity` came from a rollout. Only meaningful when the decision
    // says so (OgxmCheckerEval::shortlisted): on a decision that rolled nothing
    // out, or one written before rollout budgets existed, it is simply false
    // and carries no claim either way.
    bool     rolled_out = false;
    // The ply this alternative was SEARCHED at, or 0 where the producer did not
    // record one. Non-zero only under a `--top-deep` shortlist, where the front
    // of the ranking was searched at the requested depth and the tail was left
    // at the ranking depth: the list is then ordered deep-block first and only
    // then by equity, so without this a reader renders the shallow tail as a set
    // of plays that beat the best move. Unlike `rolled_out` it needs no
    // decision-level companion - 0 already says "not recorded".
    uint8_t  ply = 0;
    // The alternative's checker move, stored structurally like OgxmPly::moves
    // ([i][0]=start_point, [i][1]=pips_moved). Notation is a derived view
    // (rendered from these + color), never stored.
    uint8_t  moves[4][2] = {};
    uint8_t  num_moves = 0;
};

struct OgxmCheckerEval {
    uint8_t  game_index;
    uint16_t ply_index;
    uint16_t probs[5];     // win, g_win, bg_win, g_loss, bg_loss
    int16_t  best_equity;
    uint16_t equity_loss;  // played_equity = best_equity - equity_loss
    bool     has_missed_double;
    // A `+`/`++` decision whose rollouts were bounded by a time budget, so the
    // per-alternative `rolled_out` bit means something and the move list holds
    // two kinds of number. False on every decision written before budgets
    // existed, which is what keeps an old file from claiming its whole move
    // list was estimated.
    bool     shortlisted = false;
    uint8_t  expected_alts;    // from binary: exact alt count (not used after load)
    uint8_t  ply = 0;          // analysis ply for this decision (0 = use header ply)
    std::vector<OgxmAlt> alternatives;
};

struct OgxmCubeEval {
    uint8_t  game_index;
    uint16_t ply_index;
    uint8_t  type;              // 0=double_decision, 1=take_pass, 2=missed_double
    uint8_t  correct_action;    // 0=no_double, 1=double, 2=take, 3=pass
    uint8_t  played_action;
    int16_t  no_double_eq;
    int16_t  double_take_eq;
    int16_t  double_pass_eq;
    uint16_t probs[5];          // win, g_win, bg_win, g_loss, bg_loss
    uint16_t equity_loss;
    uint8_t  ply = 0;           // analysis ply for this decision (0 = use header ply)
    // The doubling window the engine computed for this decision, encoded as it
    // is stored: `take_point` is the TAKER's threshold in the taker's winning
    // chances at 1e-4, and the cash point is its complement rather than a
    // second field, because `cube_window()` computes one and complements it.
    // `window_flags` is CUBE_WINDOW_VALID | CUBE_WINDOW_STATIC; zero on every
    // entry written before the field existed, which reads as no window rather
    // than as a take point of zero.
    uint16_t take_point = 0;
    uint8_t  window_flags = 0;
};

// Optional cryptographic signature over an analysis, letting the analyser prove
// they generated it. The format carries the signature; the actual signing and
// verification (asymmetric crypto, private keys) live with the caller that holds
// the keys (the API / a verifier). The exact bytes that get signed are defined
// by ogxm::signing_payload() so every producer/verifier agrees on the message.
struct OgxmSignature {
    uint8_t algorithm = 0;              // format::SIG_ALGO_* (0 = none / unsigned)
    std::string key_id;                 // signer identity or key fingerprint (optional, UTF-8)
    std::vector<uint8_t> public_key;    // raw public key bytes (32 for Ed25519; empty if resolved out-of-band)
    std::vector<uint8_t> signature;     // raw signature bytes (64 for Ed25519)

    bool has_value() const {
        return algorithm != 0 && !signature.empty();
    }
};

struct OgxmAnalysis {
    uint8_t  ply;
    // What the stored checker equities are quoted in (format::ANAL_CURRENCY_*)
    // and the Janowski x they were produced with (0 = not a single constant).
    // Provenance, not a number anything renders: a currency change is otherwise
    // undetectable after the fact, and x is the one input the derived cubeful
    // column cannot recover from the stored 5-tuple.
    uint8_t  currency = 0;          // 0 = cubeless, the pre-1.6 default
    float    cube_efficiency = 0.0f;
    uint32_t timestamp;
    uint32_t duration_ms;
    std::string model_id;
    std::vector<OgxmCheckerEval> checker_evals;
    std::vector<OgxmCubeEval> cube_evals;
    OgxmSignature signature;            // optional; default algorithm 0 = unsigned
};

struct OgxmClock {
    uint32_t reserve_ms;
    uint32_t delay_ms;
    uint32_t increment_ms;
    uint32_t start_timestamp;
    uint8_t  flags;             // bit 0 = white_berserk, bit 1 = black_berserk
    std::vector<uint32_t> timestamps;  // decoded absolute timestamps per ply
};

// One ply's anchor into the recording it was transcribed from. Sparse: a match
// carries marks only for the plies entered while a video was attached.
struct OgxmVideoMark {
    uint8_t  game_index;
    uint16_t ply_index;
    uint32_t video_ms;            // player clock, as recorded (OgxmVideo::offset_ms not applied)
    uint64_t wall_ms = 0;         // unix ms when the ply was entered (0 = unknown)
    int32_t  behind_live_ms = -1; // lag behind the live edge (<0 = absent, e.g. a VOD)
    bool     hand_anchored = false;
};

// The recording a transcription was taken from. `offset_ms` is the constant
// shift between the timeline the marks were taken on (usually a live stream) and
// the one being played back (usually its archive, which the broadcaster may have
// trimmed); it is user-correctable and applies to every mark.
struct OgxmVideo {
    std::string url;              // or a bare filename for VIDEO_KIND_FILE
    uint8_t  kind = 0;            // format::VIDEO_KIND_*
    bool     is_live = false;     // source was live when transcribed
    int32_t  offset_ms = 0;
    std::vector<OgxmVideoMark> marks;

    bool has_value() const { return !url.empty() || !marks.empty(); }
};

struct OgxmMatch {
    uint16_t match_length;      // 0 = money game
    uint8_t  flags;             // bit 0 = crawford, bit 1 = jacoby
    uint8_t  result;            // 0=incomplete, 1=white_won, 2=black_won
    uint8_t  source;            // 0=play, 1=mat_import, 2=xg_import, 3=transcribed
    uint16_t white_score_final;
    uint16_t black_score_final;
    // The score the first recorded game started from (0/0 = recorded from the
    // start of the match). A transcription begun mid-match carries the score it
    // was joined at here, and every walk over the games starts from it rather
    // than from 0/0 - otherwise every decision in the file is priced at a score
    // the players were never at.
    uint16_t white_score_start{0};
    uint16_t black_score_start{0};
    // The highest value the cube may reach in this match, or CUBE_LIMIT_UNSET
    // (0) when the file recorded no such rule. A power of two in [1, 64]; 1 is
    // a cubeless match. Resolved against the analysing surface's own dial by
    // cube_limit_resolve().
    uint8_t  cube_limit{0};
    uint32_t timestamp;         // unix seconds
    std::string player_white;
    std::string player_black;
    std::vector<OgxmGame> games;
    // Zero or more analyses, one per model/engine. Order is the on-wire order
    // (analyses[0] is the primary). A single analysis serializes byte-identically
    // to the pre-v1.3 single-analysis layout.
    std::vector<OgxmAnalysis> analyses;
    std::optional<OgxmClock> clock;
    std::optional<OgxmVideo> video;
};

}  // namespace ogxm
