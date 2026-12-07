#pragma once

#include <cstdint>
#include <cstddef>
#include <cmath>
#include <string>

namespace ogxm {
namespace format {

// File magic
constexpr uint32_t OGXM_MAGIC = 0x4D58474F;  // "OGXM" little-endian
constexpr uint16_t VERSION_MAJOR = 1;
// 1: adds ACTION_SET_POSITION (31); 2: optional dice on a set-position illegal
// play; 3: multiple analysis blocks (one per model) + per-analysis SIGN chunk;
// 4: VIDO chunk (the video a transcription was taken from, plus its per-ply
// marks). VIDO is ancillary, so 4 raises the writer's version only: a file
// carrying one keeps whatever min_reader its plies and analyses demand, and an
// older reader skips the chunk and loads the match. 5: the starting score in
// MHDR (white_score_start / black_score_start), taken from the front of the old
// reserved block. Every writer zeroed those bytes, so a pre-1.5 file reads back
// as the 0-0 it always meant and an old reader that skips the field sees the
// score walk it has always seen - a writer's-version bump, no min_reader.
// 6: the currency and Janowski-x stamp in ANAL (currency / cube_efficiency),
// taken from the front of the old reserved bytes. Every writer zeroed those, so
// a pre-1.6 analysis reads back as the cubeless, x-unrecorded analysis it always
// was, and an older reader that never looks at them loads the file unchanged -
// a writer's-version bump, no min_reader, exactly as 1.5 was.
constexpr uint16_t VERSION_MINOR = 6;
// A file carrying more than one analysis block needs a v1.3 reader: a v1.0-1.2
// reader rejects the second ANAL as corrupt (its single-ANAL guard), so such a
// file sets min_reader_minor = 3 to fail cleanly as a version mismatch instead.
// A single analysis (signed or not) stays min_reader <= 2: the SIGN chunk is
// ancillary, so old readers skip it and still load the match + its one analysis.
constexpr uint16_t MIN_READER_MINOR_MULTI_ANALYSIS = 3;

// Chunk type codes (4-char codes as uint32, little-endian)
constexpr uint32_t CHUNK_MHDR = 0x5244484D;  // "MHDR" - critical
constexpr uint32_t CHUNK_GAME = 0x454D4147;  // "GAME" - critical
constexpr uint32_t CHUNK_ANAL = 0x4C414E41;  // "ANAL" - ancillary
constexpr uint32_t CHUNK_EVAL = 0x4C415645;  // "EVAL" - ancillary
constexpr uint32_t CHUNK_ALTS = 0x53544C41;  // "ALTS" - ancillary
constexpr uint32_t CHUNK_CUBE = 0x45425543;  // "CUBE" - ancillary
constexpr uint32_t CHUNK_CLCK = 0x4B434C43;  // "CLCK" - ancillary
constexpr uint32_t CHUNK_VIDO = 0x4F444956;  // "VIDO" - ancillary (video source + per-ply marks)
constexpr uint32_t CHUNK_SIGN = 0x4E474953;  // "SIGN" - ancillary (per-analysis signature)
constexpr uint32_t CHUNK_CSUM = 0x4D555343;  // "CSUM" - critical (shared with OGXF)
constexpr uint32_t END_MAGIC  = 0x21444E45;  // "END!"

// Chunk flags
constexpr uint16_t CHUNK_FLAG_CRITICAL = 0x0001;

// Header flags
constexpr uint32_t HEADER_FLAG_HAS_ANALYSIS = 0x0001;

// Security limits
constexpr size_t MAX_FILE_SIZE       = 10 * 1024 * 1024;  // 10 MB
constexpr size_t MAX_CHUNK_SIZE      = 5 * 1024 * 1024;   // 5 MB
constexpr size_t MAX_CHUNKS          = 200;
constexpr size_t MAX_GAMES           = 100;
constexpr size_t MAX_PLIES_PER_GAME  = 1500;
// Plies a whole match can hold, and with it the length of any per-ply series
// (clock timestamps, video marks).
constexpr uint32_t MAX_TOTAL_PLIES   = MAX_PLIES_PER_GAME * MAX_GAMES;
constexpr size_t MAX_ALTS_PER_DECISION = 50;
constexpr size_t MAX_PLAYER_NAME     = 255;
constexpr size_t MAX_ANALYSES        = 16;   // distinct analysis blocks per match (one per model)

// ----------------------------------------------------------------------------
// VIDO chunk (video source + per-ply marks)
// ----------------------------------------------------------------------------
constexpr uint8_t VIDO_VERSION = 1;   // chunk-internal layout version

// Where the recording lives. A file source stores its BASENAME only: a full path
// leaks a home directory into a shareable file and the browser cannot reopen a
// video by path anyway.
constexpr uint8_t VIDEO_KIND_UNKNOWN = 0;
constexpr uint8_t VIDEO_KIND_YOUTUBE = 1;
constexpr uint8_t VIDEO_KIND_TWITCH  = 2;
constexpr uint8_t VIDEO_KIND_FILE    = 3;

constexpr uint16_t VIDEO_FLAG_WAS_LIVE = 0x0001;  // source was a live stream when transcribed
// The mark was placed by hand (the re-anchor key), not sampled from the player
// as the ply was recorded, so it carries no live-edge lag.
constexpr uint8_t VIDEO_MARK_FLAG_HAND_ANCHORED = 0x01;

constexpr size_t MAX_VIDEO_URL = 512;
// Sentinels for the two optional per-mark fields. behind-live is stored in
// whole seconds (a drift diagnostic, not a seek target), so it saturates rather
// than wrapping on a very long DVR rewind.
constexpr uint32_t VIDEO_WALL_DELTA_UNKNOWN = 0xFFFFFFFFu;
constexpr uint16_t VIDEO_BEHIND_LIVE_ABSENT = 0xFFFF;
constexpr uint16_t VIDEO_BEHIND_LIVE_MAX    = 0xFFFE;

// Signature algorithms (SIGN chunk / OgxmSignature::algorithm)
constexpr uint8_t SIG_ALGO_NONE    = 0;  // unsigned (no SIGN chunk written)
constexpr uint8_t SIG_ALGO_ED25519 = 1;  // Ed25519 over the canonical signing payload

// Match result codes
constexpr uint8_t RESULT_INCOMPLETE = 0;
constexpr uint8_t RESULT_WHITE_WON  = 1;
constexpr uint8_t RESULT_BLACK_WON  = 2;

// Match source codes
constexpr uint8_t SOURCE_PLAY       = 0;
constexpr uint8_t SOURCE_MAT_IMPORT = 1;
constexpr uint8_t SOURCE_XG_IMPORT  = 2;
constexpr uint8_t SOURCE_TRANSCRIBED = 3;  // hand-entered OTB match
constexpr uint8_t SOURCE_BGF_IMPORT = 4;   // BGBlitz .bgf import
constexpr uint8_t SOURCE_SGF_IMPORT = 5;   // .sgf import

// Game winner codes
constexpr uint8_t WINNER_WHITE      = 0;
constexpr uint8_t WINNER_BLACK      = 1;
constexpr uint8_t WINNER_INCOMPLETE = 0xFF;

// Cube eval types
constexpr uint8_t CUBE_TYPE_DOUBLE_DECISION = 0;
constexpr uint8_t CUBE_TYPE_TAKE_PASS       = 1;
constexpr uint8_t CUBE_TYPE_MISSED_DOUBLE   = 2;
// Resign decision (attached to a resign-game/match ply, action 27/28). Reuses
// the CubeEval record: equity_loss = |resign error| (for classification),
// no_double_eq = raw resign error, double_take_eq = raw take-resign error,
// probs = final-position eval. Older readers ignore it (they emit no analysis
// for resign plies), so no min-reader bump is required.
constexpr uint8_t CUBE_TYPE_RESIGN          = 3;
// Live-cube decision attached to a CHECKER (dice-action) ply: the double/take/
// pass equities for the position the player was on, so the analysis view can
// stack the cube decision above the moves even when doubling was NOT the play
// (a missed double is CUBE_TYPE_MISSED_DOUBLE instead). Reuses the CubeEval
// record: correct_action = double/no_double (encodes should_double), the three
// equities + probs carry the decision, equity_loss = 0. Older readers ignore it.
constexpr uint8_t CUBE_TYPE_LIVE_CHECKER    = 4;

// The doubling window's flag byte, in the three bytes CubeEntry had reserved.
//
// A window is a PAIR of thresholds and only ONE is stored: `cube_window()`
// computes the take point and takes the complement, so `cash_point ==
// 1 - take_point` by construction, and storing both would let a reader
// reconstruct two edges describing different thresholds. What cannot be
// derived is whether a window is there at all - a take point of 0.0 is a
// perfectly good threshold - so presence is a bit rather than a sentinel, and
// an entry written before 2026-09-08 has all three bytes zero and reads as the
// unrecorded thing it is.
constexpr uint8_t CUBE_WINDOW_VALID  = 1 << 0;
// The verdict SEARCHED (cube-ply >= 1), so these edges are a static-formula
// reading of a decision the cube tree took and are advisory rather than the
// tree's own break-even point. Carried because a reader cannot recover the
// cube depth from a stored analysis.
constexpr uint8_t CUBE_WINDOW_STATIC = 1 << 1;

// Cube correct/played action codes
constexpr uint8_t CUBE_ACTION_NO_DOUBLE = 0;
constexpr uint8_t CUBE_ACTION_DOUBLE    = 1;
constexpr uint8_t CUBE_ACTION_TAKE      = 2;
constexpr uint8_t CUBE_ACTION_PASS      = 3;

// Default board sentinel
constexpr uint8_t DEFAULT_BOARD_SENTINEL = 0xFF;

// ============================================================================
// Action ID table (5 bits, values 0-31)
// ============================================================================

constexpr uint8_t ACTION_DICE_11 = 0;
constexpr uint8_t ACTION_DICE_12 = 1;
constexpr uint8_t ACTION_DICE_13 = 2;
constexpr uint8_t ACTION_DICE_14 = 3;
constexpr uint8_t ACTION_DICE_15 = 4;
constexpr uint8_t ACTION_DICE_16 = 5;
constexpr uint8_t ACTION_DICE_22 = 6;
constexpr uint8_t ACTION_DICE_23 = 7;
constexpr uint8_t ACTION_DICE_24 = 8;
constexpr uint8_t ACTION_DICE_25 = 9;
constexpr uint8_t ACTION_DICE_26 = 10;
constexpr uint8_t ACTION_DICE_33 = 11;
constexpr uint8_t ACTION_DICE_34 = 12;
constexpr uint8_t ACTION_DICE_35 = 13;
constexpr uint8_t ACTION_DICE_36 = 14;
constexpr uint8_t ACTION_DICE_44 = 15;
constexpr uint8_t ACTION_DICE_45 = 16;
constexpr uint8_t ACTION_DICE_46 = 17;
constexpr uint8_t ACTION_DICE_55 = 18;
constexpr uint8_t ACTION_DICE_56 = 19;
constexpr uint8_t ACTION_DICE_66 = 20;
constexpr uint8_t ACTION_DOUBLE  = 21;
constexpr uint8_t ACTION_TAKE    = 22;
constexpr uint8_t ACTION_DROP    = 23;
constexpr uint8_t ACTION_GAME_OVER    = 24;
constexpr uint8_t ACTION_MATCH_OVER   = 25;
constexpr uint8_t ACTION_FINAL        = 26;
constexpr uint8_t ACTION_RESIGN_GAME  = 27;
constexpr uint8_t ACTION_RESIGN_MATCH = 28;
constexpr uint8_t ACTION_FORCE_FORFEIT = 29;
constexpr uint8_t ACTION_NULL          = 30;
constexpr uint8_t ACTION_SET_POSITION  = 31;  // payload: 26-byte board override (mid-game position correction)

// Set-position first-byte flag (bit 6, v1.2): the correction recorded an illegal
// play made in response to a roll, so a packed dice byte (d1 in the low nibble,
// d2 in the high nibble) follows the first byte, before the 26-byte board. Bit 5
// is color and bits 0-4 the action_id, leaving bits 6-7 free for a set-position
// ply. Old (v1.1) set-position plies leave this clear and carry no dice byte.
constexpr uint8_t SET_POSITION_DICE_FLAG = 0x40;

// Dice roll lookup: action_id -> (d1, d2), 0xFF = not a dice action
struct DiceMapping {
    uint8_t d1, d2;
    uint8_t num_moves;  // 2 for non-doubles, 4 for doubles
};

inline constexpr DiceMapping DICE_TABLE[21] = {
    {1, 1, 4}, {1, 2, 2}, {1, 3, 2}, {1, 4, 2}, {1, 5, 2}, {1, 6, 2},
    {2, 2, 4}, {2, 3, 2}, {2, 4, 2}, {2, 5, 2}, {2, 6, 2},
    {3, 3, 4}, {3, 4, 2}, {3, 5, 2}, {3, 6, 2},
    {4, 4, 4}, {4, 5, 2}, {4, 6, 2},
    {5, 5, 4}, {5, 6, 2},
    {6, 6, 4},
};

// Convert (d1, d2) to action_id. Returns ACTION_NULL if invalid.
inline uint8_t dice_to_action_id(uint8_t d1, uint8_t d2) {
    if (d1 > d2) { uint8_t t = d1; d1 = d2; d2 = t; }
    if (d1 < 1 || d1 > 6 || d2 < 1 || d2 > 6) return ACTION_NULL;
    // Index into triangular number space
    // Row for d1: offset = (d1-1)*(13-d1)/2
    // Col within row: d2-d1
    static constexpr uint8_t offsets[6] = {0, 6, 11, 15, 18, 20};
    return offsets[d1 - 1] + (d2 - d1);
}

// Is this action_id a checker move (has move bytes)?
inline bool is_dice_action(uint8_t action_id) {
    return action_id <= ACTION_DICE_66;
}

// Is this action_id a resignation (of the game or of the match)?
inline bool is_resign_action(uint8_t action_id) {
    return action_id == ACTION_RESIGN_GAME || action_id == ACTION_RESIGN_MATCH;
}

// Is this action_id doubles?
inline bool is_doubles_action(uint8_t action_id) {
    return is_dice_action(action_id) && DICE_TABLE[action_id].d1 == DICE_TABLE[action_id].d2;
}

// Number of move bytes for a dice action
inline uint8_t move_bytes_for_action(uint8_t action_id) {
    if (!is_dice_action(action_id)) return 0;
    return is_doubles_action(action_id) ? 4 : 2;
}

// ----------------------------------------------------------------------------
// Checker move-step packing (shared by played plies AND alternative moves)
// ----------------------------------------------------------------------------
// One checker step packs into a single byte: start point in the low 5 bits
// (0-25, points + bars), pips moved in the high 3 bits (1-6). A byte of 0 means
// pips==0, i.e. an unused/absent step (bar entry has start 0 but pips>=1, so it
// is never zero). This is the exact encoding OgxmPly move bytes have always
// used; factoring it here lets AltEntry reuse it instead of a separate scheme.
inline uint8_t pack_move_step(uint8_t start, uint8_t pips) {
    return static_cast<uint8_t>((start & 0x1F) | ((pips & 0x07) << 5));
}

inline void unpack_move_step(uint8_t byte, uint8_t* start, uint8_t* pips) {
    *start = byte & 0x1F;
    *pips = (byte >> 5) & 0x07;
}

// ============================================================================
// Fixed-point encoding helpers
// ============================================================================

inline uint16_t encode_probability(float p) {
    if (p < 0.0f) p = 0.0f;
    if (p > 1.0f) p = 1.0f;
    return static_cast<uint16_t>(roundf(p * 10000.0f));
}

inline float decode_probability(uint16_t v) {
    return static_cast<float>(v) / 10000.0f;
}

inline int16_t encode_equity(float eq) {
    if (eq < -3.0f) eq = -3.0f;
    if (eq > 3.0f) eq = 3.0f;
    return static_cast<int16_t>(roundf(eq * 10000.0f));
}

inline float decode_equity(int16_t v) {
    return static_cast<float>(v) / 10000.0f;
}

// The ceiling is the widest loss two encodable equities can differ by, not a
// round number: equities clamp to [-3, +3], so best - played tops out at 6.0,
// which is also the worst a resignation error can be. It was 1.0 until
// 2026-08-12, which was neither the type's range (uint16 at 1e-4 reaches
// 6.5535) nor the quantity's, and quietly reported a 2.4-equity disaster as
// 1.0000. Nothing noticed because the field's other consumer is the
// classification bucket, whose top band is >= 0.200.
inline uint16_t encode_equity_loss(float loss) {
    if (loss < 0.0f) loss = 0.0f;
    if (loss > 6.0f) loss = 6.0f;
    return static_cast<uint16_t>(roundf(loss * 10000.0f));
}

inline float decode_equity_loss(uint16_t v) {
    return static_cast<float>(v) / 10000.0f;
}

// ============================================================================
// Packed I/O structs
// ============================================================================

#pragma pack(push, 1)

struct FileHeader {
    uint32_t magic;            // OGXM_MAGIC
    uint16_t version_major;
    uint16_t version_minor;
    uint16_t min_reader_major;
    uint16_t min_reader_minor;
    uint32_t file_size;
    uint32_t flags;            // HEADER_FLAG_HAS_ANALYSIS
};
static_assert(sizeof(FileHeader) == 20, "FileHeader must be 20 bytes");

struct ChunkHeader {
    uint32_t type;
    uint32_t length;           // data length (excludes this 12-byte header)
    uint16_t flags;            // CHUNK_FLAG_CRITICAL
    uint16_t reserved;         // must be 0
};
static_assert(sizeof(ChunkHeader) == 12, "ChunkHeader must be 12 bytes");

struct MhdrFixed {
    uint16_t match_length;     // 0 = money game
    uint8_t  num_games;
    // bit 0 = crawford rule, bit 1 = jacoby rule, bit 2 = the Crawford game was
    // played BEFORE the first recorded game (only meaningful with a starting
    // score putting one side 1-away, where "1-away" is otherwise read as "the
    // next game is the Crawford game" and the cube would be wrongly killed).
    uint8_t  flags;
    uint16_t white_score_final;
    uint16_t black_score_final;
    uint8_t  result;           // RESULT_INCOMPLETE/WHITE_WON/BLACK_WON
    uint8_t  source;           // SOURCE_PLAY/MAT_IMPORT/XG_IMPORT
    uint32_t timestamp;        // unix seconds
    uint16_t total_plies;
    // The score the FIRST recorded game started from, for a match joined part
    // way through (a transcription begun mid-match). Everything downstream
    // derives the running score by walking the games, so this is the seed of
    // that walk and 0/0 means "recorded from the start". Taken from the front
    // of the old reserved block: a pre-1.5 writer zeroed those bytes, so an old
    // file reads as the 0/0 it always meant.
    uint16_t white_score_start;
    uint16_t black_score_start;
    // The match's cube limit - the JellyFish/.mat [Cubelimit "N"] rule, the
    // highest value the cube may reach - as log2(N) + 1, so 0 is "not
    // recorded" and resolves to the standard 64. Presence is the zero rather
    // than a sentinel value because 1 is a real limit (a cubeless match) and
    // must not read as absent, which is the rule CubeEntry's window flag bit
    // already follows. Taken from the front of the old reserved block: a
    // writer that predates the field zeroed those bytes, so an old file reads
    // as the "nothing recorded" it always meant, and no version moved.
    uint8_t  cube_limit;
    uint8_t  reserved[3];
};
static_assert(sizeof(MhdrFixed) == 24, "MhdrFixed must be 24 bytes");

struct GameHeader {
    uint8_t  game_index;
    uint16_t num_plies;
    uint8_t  winner;           // WINNER_WHITE/BLACK/INCOMPLETE
    uint8_t  points_won;
    uint8_t  flags;            // bit 0 = is_crawford, bit 1 = is_lastgame
    uint8_t  first_to_move;    // 0=white, 1=black — who won the opening roll
    uint8_t  reserved;
};
static_assert(sizeof(GameHeader) == 8, "GameHeader must be 8 bytes");

// The currency the stored checker equities are quoted in. Zero is cubeless, so
// an analysis written before this field existed reads back as the cubeless one
// it was, with nothing to migrate. A reader that does not recognise a value must
// treat it as "some other currency", never as cubeless.
constexpr uint8_t ANAL_CURRENCY_CUBELESS = 0;
constexpr uint8_t ANAL_CURRENCY_CUBEFUL  = 1;
// What a build that does not recognise a stored currency records instead, so a
// binary -> JSON -> binary trip through an older reader cannot turn a currency
// it has never heard of into a claim of "cubeless".
constexpr uint8_t ANAL_CURRENCY_UNKNOWN  = 0xFF;

struct AnalFixed {
    uint8_t  ply;
    // ANAL_CURRENCY_*. Took the old reserved1 byte, which every writer zeroed.
    uint8_t  currency;
    uint16_t num_checker_evals;
    uint16_t num_cube_evals;
    uint32_t timestamp;
    uint32_t duration_ms;
    uint16_t reserved2;
    // The Janowski cube efficiency x this analysis was produced with, or 0 when
    // it is not a single constant (an analysis written before this field
    // existed, or one whose model carried a per-class CUBE chunk). It is here
    // because the cubeful checker column is derived on read from the stored
    // 5-tuple, and x is the one input to that derivation which is not otherwise
    // recoverable: with no shipped model carrying a CUBE chunk the global
    // DEFAULT_CUBE_EFFICIENCY is universal today and drifts silently the day one
    // ships. Took the first four bytes of the old reserved3, which every writer
    // zeroed, and lands on a 4-byte boundary within the struct.
    float    cube_efficiency;
    uint8_t  reserved3[4];
};
static_assert(sizeof(AnalFixed) == 24, "AnalFixed must be 24 bytes");

struct EvalEntry {
    uint8_t  game_index;
    uint16_t ply_index;
    uint16_t win;
    uint16_t gammon_win;
    uint16_t bg_win;
    uint16_t gammon_loss;
    uint16_t bg_loss;
    int16_t  best_equity;
    uint16_t equity_loss;      // played_equity = best_equity - equity_loss
    uint8_t  num_alts;
    uint8_t  ply;              // analysis ply for this decision
    uint8_t  flags;            // bit 0 = has_missed_double
};
static_assert(sizeof(EvalEntry) == 20, "EvalEntry must be 20 bytes");

// One alternative move for a checker decision. Fixed size, so the ALTS chunk is
// a self-delimiting array (each eval owns EvalEntry.num_alts consecutive
// entries). The move is stored structurally (same per-step packing as a played
// ply), NOT as a text notation string: notation is a derived view, and a
// variable-length string made ALTS non-self-delimiting. `equity` is kept
// (authoritative; cubeless today, cubeful-capable) since cubeful/match equity is
// not recoverable from `probs` alone.
struct AltEntry {
    uint8_t  move[4];      // packed checker steps (pack_move_step), 0-padded
    int16_t  equity;       // fixed-point (eq * 10000)
    uint16_t probs[5];     // win, g_win, bg_win, g_loss, bg_loss
    // bit 0 = is_played, bit 1 = rolled_out, bits 2-5 = search ply
    // (ALT_PLY_*, 0 = not recorded). Bits 6-7 spare.
    uint8_t  flags;
};
static_assert(sizeof(AltEntry) == 17, "AltEntry must be 17 bytes");

// Flag bits of AltEntry::flags.
constexpr uint8_t ALT_FLAG_IS_PLAYED  = 0x01;
constexpr uint8_t ALT_FLAG_ROLLED_OUT = 0x02;

// The ply this alternative was SEARCHED at, in bits 2-5.
//
// A `--top-deep` decision ranks every legal play cheaply, searches the front of
// that ranking at the requested depth and leaves the tail at the ranking depth,
// which makes the move list mixed in DEPTH: it is sorted deep-block first and
// then by equity, so a shallow estimate below the boundary can read numerically
// higher than a deep equity above it. Without this field a reader has no way to
// see that, and renders the tail as a set of plays that beat the best move.
//
// A ply rather than the bool the sort uses, for the reason analyze_match gives
// where it writes the JSON: a reader has to be able to say HOW much shallower
// the tail is, not only that it is. It is also what makes zero unambiguous -
// unlike `rolled_out`, whose false is indistinguishable from "not recorded" and
// so needs the decision's own `shortlisted` bit to mean anything, 0 here is
// simply "this producer did not record it". So a pre-existing file, every byte
// of whose flags above bit 1 is zero, reads back as the unrecorded thing it is,
// an older reader masks the bits it knows and is unaffected, and no version
// moved - exactly as `rolled_out` and `shortlisted` did.
//
// 4 bits holds every ply any preset searches (the deepest is 3). A ply outside
// 1..ALT_PLY_MAX is written as 0: clamping it would record a depth the search
// did not run at, and this field exists to stop exactly that kind of claim.
constexpr uint8_t ALT_PLY_SHIFT = 2;
constexpr uint8_t ALT_PLY_MASK  = 0x3C;   // bits 2-5
constexpr uint8_t ALT_PLY_MAX   = 15;

inline uint8_t alt_flags_encode_ply(uint8_t ply) {
    return (ply >= 1 && ply <= ALT_PLY_MAX)
        ? static_cast<uint8_t>(ply << ALT_PLY_SHIFT) : 0;
}

inline uint8_t alt_flags_ply(uint8_t flags) {
    return static_cast<uint8_t>((flags & ALT_PLY_MASK) >> ALT_PLY_SHIFT);
}

struct CubeEntry {
    uint8_t  game_index;
    uint16_t ply_index;
    uint8_t  type;
    int16_t  no_double_equity;
    int16_t  double_take_equity;
    int16_t  double_pass_equity;
    uint16_t win;
    uint16_t gammon_win;
    uint16_t bg_win;
    uint16_t gammon_loss;
    uint16_t bg_loss;
    uint16_t equity_loss;
    uint8_t  correct_action;
    uint8_t  played_action;
    uint8_t  ply;              // analysis ply for this decision
    uint16_t take_point;       // the TAKER's threshold, in the taker's winning
                               // chances [0-10000]; cash_point = 1 - this
    uint8_t  window_flags;     // CUBE_WINDOW_* (0 = no window recorded)
};
static_assert(sizeof(CubeEntry) == 28, "CubeEntry must be 28 bytes");

struct SignFixed {
    uint8_t algorithm;       // SIG_ALGO_* (0 = none)
    uint8_t key_id_len;      // signer identity / fingerprint length (bytes)
    uint8_t public_key_len;  // raw public key length (32 for Ed25519, 0 if resolved out-of-band)
    uint8_t signature_len;   // raw signature length (64 for Ed25519)
    // followed by: key_id[key_id_len], public_key[public_key_len], signature[signature_len]
};
static_assert(sizeof(SignFixed) == 4, "SignFixed must be 4 bytes");

struct ClockHeader {
    uint32_t reserve_ms;
    uint32_t delay_ms;
    uint32_t increment_ms;
    uint32_t start_timestamp;
    uint8_t  flags;            // bit 0 = white_berserk, bit 1 = black_berserk
    uint8_t  reserved[3];
};
static_assert(sizeof(ClockHeader) == 20, "ClockHeader must be 20 bytes");

struct TimestampSeriesHeader {
    uint32_t length;           // number of deltas (total_plies - 1)
    uint8_t  small_bits;       // LSB width (typically 6)
    uint32_t precision;        // quantization divisor (typically 10 for 10ms)
};
static_assert(sizeof(TimestampSeriesHeader) == 9, "TimestampSeriesHeader must be 9 bytes");

// VIDO header, followed by url[url_len] and then mark_count VideoMarkEntry
// records in (game, ply) order. Marks are SPARSE: only plies recorded while a
// video was attached carry one, which is why each entry names its own ply
// instead of the chunk being a dense per-ply series like CLCK's.
struct VidoHeader {
    uint8_t  version;          // VIDO_VERSION
    uint8_t  kind;             // VIDEO_KIND_*
    uint16_t flags;            // VIDEO_FLAG_WAS_LIVE
    int32_t  offset_ms;        // sync correction applied to every mark on read
    uint64_t base_wall_ms;     // unix ms the mark wall-clock deltas count from (0 = none)
    uint16_t url_len;          // <= MAX_VIDEO_URL
    uint32_t mark_count;
};
static_assert(sizeof(VidoHeader) == 22, "VidoHeader must be 22 bytes");

struct VideoMarkEntry {
    uint8_t  game_index;
    uint16_t ply_index;
    uint8_t  flags;            // VIDEO_MARK_FLAG_*
    // Player-clock position, on the AS-RECORDED timeline: VidoHeader::offset_ms
    // is what maps it onto whatever is being played now, and is deliberately not
    // folded in here (a re-sync must not have to rewrite every mark).
    uint32_t video_ms;
    uint32_t wall_delta_ms;    // ms since base_wall_ms (VIDEO_WALL_DELTA_UNKNOWN = none)
    uint16_t behind_live_s;    // seconds behind the live edge (VIDEO_BEHIND_LIVE_ABSENT = none)
};
static_assert(sizeof(VideoMarkEntry) == 14, "VideoMarkEntry must be 14 bytes");

struct CsumChunkHeader {
    uint32_t algorithm;        // 0=CRC32, 3=SHA256
};
static_assert(sizeof(CsumChunkHeader) == 4, "CsumChunkHeader must be 4 bytes");

struct EndMarker {
    uint32_t magic;            // END_MAGIC
    uint32_t file_size;
};
static_assert(sizeof(EndMarker) == 8, "EndMarker must be 8 bytes");

#pragma pack(pop)

// Helper to get chunk type as a 4-char string (for debugging)
inline void chunk_type_to_string(uint32_t type, char out[5]) {
    out[0] = static_cast<char>(type & 0xFF);
    out[1] = static_cast<char>((type >> 8) & 0xFF);
    out[2] = static_cast<char>((type >> 16) & 0xFF);
    out[3] = static_cast<char>((type >> 24) & 0xFF);
    out[4] = '\0';
}

// A URL out of this chunk is rendered by clients and is attacker-supplied on any
// shared or imported match, so both ends of the format hold it to two rules:
// plain printable text (no control byte, newline or NUL to smuggle through),
// and, for a network source, an https scheme. The scheme check is what makes
// `javascript:` and `data:` unrepresentable no matter which client wrote the
// file - worth having here, because the API accepts OGXM JSON from anyone and
// stores it for everyone.
//
// WHICH HOSTS we are willing to load is deliberately NOT decided here. That list
// changes when a new source adapter ships, and baking it into the binary format
// would mean every deployed reader had to be updated before a new source could
// be stored. It lives with the client that renders
// (`app/frontend/static/js/video-url.js`).
inline bool video_url_is_storable(const std::string& url, uint8_t kind) {
    if (url.size() > MAX_VIDEO_URL) return false;
    for (unsigned char c : url) {
        if (c < 0x20 || c == 0x7F) return false;
    }
    // A file source stores a bare basename, which has no scheme to check.
    if (kind == VIDEO_KIND_FILE || url.empty()) return true;
    return url.compare(0, 8, "https://") == 0;
}

}  // namespace format
}  // namespace ogxm
