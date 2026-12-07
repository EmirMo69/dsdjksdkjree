#pragma once
// The OGXM v2 in-memory model: one C++ struct per record of
// src/match/ogxm_schema.def, generated from its rows, plus the hand-written
// section containers that hold them (docs/documentation/OGXM_FORMAT_SPEC.md).
//
// The model is the file as stored, not as displayed. A `level` is the override
// its tier carries (resolve it with ogxm2_level.hpp), an escaped action is
// action 63 with `extras.action_ext`, and a derived value is absent. Every
// record carries `ext`, the unknown presence bits and their tail (spec 3.2), so
// a file re-serialises byte for byte (I7).
//
// A mandatory field is a plain member; an optional one is std::optional, except
// a flag, whose presence bit is its value and so is a bool.
//
// visit(record, f) calls f(member, Kind tag, bit, name) for each field in
// schema order, mandatory fields first with bit -1: the generic codec of
// ogxm2_record.hpp is one functor over it.

#include "ogxm_schema.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace ogxm {
namespace v2 {

using schema::Kind;

using Bytes = std::vector<uint8_t>;
using Ident = std::array<uint8_t, 16>;
using Digest = std::array<uint8_t, 32>;
using Board26 = std::array<int8_t, 26>;
using Probs = std::array<uint16_t, 5>;
using ScorePair = std::array<uint32_t, 2>;
using Dice = std::array<uint8_t, 2>;

// One checker step (spec 5.1): a Point and the die value used.
struct Step {
    uint8_t from = 0;
    uint8_t pips = 0;
    bool operator==(const Step& o) const { return from == o.from && pips == o.pips; }
};
using Steps = std::vector<Step>;

// The unknown run at a record's end: the mask holds only the unknown bits.
struct Ext {
    uint64_t mask = 0;
    Bytes bytes;
    bool empty() const { return mask == 0 && bytes.empty(); }
};

#define OGXM2_T_FLAG(a) bool
#define OGXM2_T_VARINT(a) uint32_t
#define OGXM2_T_ENUM(a) uint32_t
#define OGXM2_T_BITS(a) uint32_t
#define OGXM2_T_PROB(a) uint16_t
#define OGXM2_T_PROBS(a) Probs
#define OGXM2_T_EQUITY(a) int32_t
#define OGXM2_T_EQUITY_LOSS(a) uint32_t
#define OGXM2_T_DURATION(a) uint32_t
#define OGXM2_T_INSTANT(a) uint64_t
#define OGXM2_T_STRING(a) std::string
#define OGXM2_T_IDENT(a) Ident
#define OGXM2_T_DIGEST(a) Digest
#define OGXM2_T_BOARD(a) Board26
#define OGXM2_T_BYTES(a) Bytes
#define OGXM2_T_U64(a) uint64_t
#define OGXM2_T_RECORD(a) a
#define OGXM2_T_RECORD_LIST(a) std::vector<a>
#define OGXM2_T_SCORE_PAIR(a) ScorePair
#define OGXM2_T_PLY_LIST(a) std::vector<uint32_t>
#define OGXM2_T_IDENT_LIST(a) std::vector<Ident>
#define OGXM2_T_STEPS(a) Steps
#define OGXM2_T_DICE(a) Dice
#define OGXM2_T_ACTION(a) uint32_t
#define OGXM2_T_SEAT_BIT(a) uint8_t
#define OGXM2_T_ACTION_EXT(a) uint32_t
#define OGXM2_T_DRAWING_POINT(a) uint8_t
#define OGXM2_T_RATING(a) uint32_t
#define OGXM2_T_MWC_LIST(a) std::vector<uint32_t>

template <Kind K, class T> struct Optional { using type = std::optional<T>; };
template <class T> struct Optional<Kind::FLAG, T> { using type = bool; };

template <Kind K> using KindTag = std::integral_constant<Kind, K>;

// The records, in schema row order (a nested record precedes its holder).
struct RecordsBegin_ {
#define OGXM_RECORD(Id, sec, title) }; struct Id { Ext ext;
#define OGXM_MANDATORY(Id, name, K, arg, json, text) OGXM2_T_##K(arg) name{};
#define OGXM_FIELD(Id, bit, name, K, arg, json, text) Optional<Kind::K, OGXM2_T_##K(arg)>::type name{};
#include "ogxm_schema.def"
};

// The number of optional fields a record knows; a higher mask bit is unknown.
#define OGXM_RECORD(Id, sec, title) \
    constexpr int known_bits(const Id*) { return schema::detail::optional_count(#Id); }
#include "ogxm_schema.def"

inline void visit_begin_() {
#define OGXM_RECORD(Id, sec, title) } template <class F> void visit(Id& r, F&& f) {
#define OGXM_MANDATORY(Id, name, K, arg, json, text) f(r.name, KindTag<Kind::K>{}, -1, #name);
#define OGXM_FIELD(Id, bit, name, K, arg, json, text) f(r.name, KindTag<Kind::K>{}, bit, #name);
#include "ogxm_schema.def"
}

// ---------------------------------------------------------------------------
// Section containers
// ---------------------------------------------------------------------------

// A ply (5.1): its first byte and steps, and the extras block when b0 says so.
struct PlyRecord {
    Ply head;
    std::optional<Extras> extras;
};

struct GameSection {
    Game record;
    std::vector<PlyRecord> plies;
};

// One DECS record: its kind's fields, or for an unknown kind everything after
// `kind`, preserved whole (spec 3.2).
struct DecisionRecord {
    uint32_t ply_ref = 0;
    uint32_t kind = 0;
    std::optional<Checker> checker;
    std::optional<Cube> cube;
    std::optional<Resign> resign;
    std::optional<Roll> roll;
    Ext unknown;
};

struct AnalysisBlock {
    Anal anal;
    std::vector<DecisionRecord> decisions;
    std::optional<Sign> sign;
};

// CLCK decoded (8.2): `timestamps` is t[0] = 0 through t[length].
struct Clock {
    uint32_t reserve_ms = 0;
    uint32_t delay_ms = 0;
    uint32_t increment_ms = 0;
    uint32_t start_timestamp = 0;
    uint8_t flags = 0;
    uint8_t rule = 0;                   // 9.29
    std::array<uint8_t, 2> grants{};    // extra-time grants, White then Black
    std::vector<uint64_t> timestamps;
};

struct VideoMark {
    uint8_t game_index = 0;
    uint16_t ply_index = 0;
    bool hand_anchored = false;
    uint32_t video_ms = 0;
    std::optional<uint64_t> wall_ms;
    std::optional<uint32_t> behind_live_ms;
};

// VIDO decoded (8.3).
struct Video {
    uint8_t kind = 0;
    bool is_live = false;
    int32_t offset_ms = 0;
    std::string url;
    std::vector<VideoMark> marks;
};

// An ancillary section this version does not know, kept where it was (I7).
struct UnknownSection {
    uint32_t index = 0;              // 0-based position among the file's sections
    std::array<char, 4> type{};
    Bytes payload;
};

struct File {
    uint16_t version_major = 2;
    uint16_t version_minor = 0;
    uint16_t min_reader_major = 2;
    uint16_t min_reader_minor = 0;
    std::optional<Mtch> mtch;
    std::vector<GameSection> games;
    std::vector<AnalysisBlock> analyses;
    std::optional<Clock> clock;
    std::optional<Video> video;
    std::optional<std::vector<Anno>> annotations;
    std::vector<Msig> match_signatures;
    std::optional<Csum> checksum;       // the writer recomputes a known algorithm's digest
    std::vector<UnknownSection> unknown_sections;
};

}  // namespace v2
}  // namespace ogxm
