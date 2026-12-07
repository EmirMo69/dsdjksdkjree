#pragma once
// The C++ face of src/match/ogxm_schema.def: every OGXM v2 enum, action, decision
// placement, limit, classification band, opening board and record field,
// expanded from the one declaration. Nothing here is written by hand except the expansion itself and
// the build-time checks at the bottom, which are what keep the rows honest:
//
//   - P1: an action id above 37 declares move_bytes 0 (spec 5.1, 12);
//   - a record's presence bits run 0, 1, 2, ... in row order, after its
//     mandatory fields (spec 3.2, 12);
//   - every ENUM, BITS, RECORD and RECORD_LIST field names a declared Id, and
//     every OGXM_JSON row a declared field;
//   - the dice table is ids 0-20 in order, and each opening board holds the
//     variant's checkers per side (spec 5.2, M1);
//   - every placement row names an action and lays its kind out somewhere the
//     JSON projection has a place for (spec 7, JSON spec 4.2).
//
// Enum constants are `<Enum>_<json name>` (Verdict_double, Seat_white), which
// keeps the spec's own names and cannot collide with a C++ keyword. A BITS
// constant is a bit index, not a mask.

#include <cstddef>
#include <cstdint>

namespace ogxm {
namespace schema {

// ---------------------------------------------------------------------------
// Enum and action constants
// ---------------------------------------------------------------------------

#define OGXM_VALUE(Id, value, json, text) constexpr uint32_t Id##_##json = (value);
#include "ogxm_schema.def"

#define OGXM_ACTION(id, json, text, move_bytes, effect) constexpr uint32_t Action_##json = (id);
#include "ogxm_schema.def"

// ---------------------------------------------------------------------------
// Limits (spec 10)
// ---------------------------------------------------------------------------

#define OGXM_LIMIT(NAME, value, text, applies) constexpr uint32_t NAME = (value);
#include "ogxm_schema.def"

// ---------------------------------------------------------------------------
// Dice actions (spec 9.14)
// ---------------------------------------------------------------------------

struct DiceEntry {
    uint8_t id, d1, d2;
};

inline constexpr DiceEntry DICE_TABLE[] = {
#define OGXM_DICE(id, d1, d2) {id, d1, d2},
#include "ogxm_schema.def"
};
constexpr size_t NUM_DICE_ACTIONS = sizeof(DICE_TABLE) / sizeof(DICE_TABLE[0]);

constexpr bool is_dice_action(uint32_t action) {
    return action < NUM_DICE_ACTIONS;
}

// P2: an id this table does not know has move_bytes 0.
constexpr uint32_t move_bytes(uint32_t action) {
    if (!is_dice_action(action)) return 0;
    return DICE_TABLE[action].d1 == DICE_TABLE[action].d2 ? 4 : 2;
}

// The dice action for a roll, in either order; -1 when a die is outside 1-6.
constexpr int dice_to_action(uint32_t d1, uint32_t d2) {
    if (d1 > d2) { uint32_t t = d1; d1 = d2; d2 = t; }
    for (const DiceEntry& e : DICE_TABLE)
        if (e.d1 == d1 && e.d2 == d2) return e.id;
    return -1;
}

// ---------------------------------------------------------------------------
// Decision placement (spec 7)
// ---------------------------------------------------------------------------

// What sets a ply apart from others of its action for placement: an unplayed
// roll (5.4.5) or a `set position` with `illegal` (5.4.7).
enum class PlyModifier : uint8_t { none, unplayed, illegal };
// Whose decision it is: the ply's seat, or the other one.
enum class Owner : uint8_t { seat, other };
// A cube decision's role (7.4); `none` for every other kind.
enum class Role : uint8_t { none, offer, response };

// A placement row's `action` for every dice action, and for a name that is no
// action (refused at build time below).
constexpr uint32_t ANY_DICE_ACTION = UINT32_MAX;
constexpr uint32_t NO_ACTION = UINT32_MAX - 1;

namespace detail {

constexpr bool streq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

constexpr uint32_t placement_action(const char* name) {
#define OGXM_ACTION(id, json, text, move_bytes, effect) \
    if (streq(name, #json)) return Action_##json;
#include "ogxm_schema.def"
    return streq(name, "roll") ? ANY_DICE_ACTION : NO_ACTION;
}

}  // namespace detail

struct PlacementRow {
    uint32_t action;
    PlyModifier modifier;
    uint32_t kind;
    Owner owner;
    Role role;
    const char* json;   // "" = keys on the ply's analysis object
    uint16_t minor;     // the version_minor that allows it
};

inline constexpr PlacementRow PLACEMENT[] = {
#define OGXM_PLACEMENT(action, modifier, kind, owner, role, json, minor)                                         \
    {detail::placement_action(#action), PlyModifier::modifier, DecisionKind_##kind, Owner::owner, Role::role, json, \
     minor},
#include "ogxm_schema.def"
};

// The row placing `kind` on a ply of `action` with `modifier`, or nullptr when
// that ply cannot hold it.
constexpr const PlacementRow* placement(uint32_t action, PlyModifier modifier, uint32_t kind) {
    for (const PlacementRow& r : PLACEMENT) {
        const bool on = r.action == action || (r.action == ANY_DICE_ACTION && is_dice_action(action));
        if (on && r.modifier == modifier && r.kind == kind) return &r;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Classification (spec 9.17)
// ---------------------------------------------------------------------------

struct ClassBand {
    uint32_t min_loss_micro;
    const char* name;
};

inline constexpr ClassBand CLASSIFICATION[] = {
#define OGXM_CLASS(min_loss_micro, json) {min_loss_micro, #json},
#include "ogxm_schema.def"
};

// The band an equity loss in 1e-6 units falls in, or nullptr below the lowest.
constexpr const char* classify(uint32_t loss_micro) {
    for (const ClassBand& b : CLASSIFICATION)
        if (loss_micro >= b.min_loss_micro) return b.name;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Opening positions (spec 5.2)
// ---------------------------------------------------------------------------

struct OpeningRow {
    uint8_t variant;
    uint8_t point;
    int8_t count;
};

inline constexpr OpeningRow OPENING_ROWS[] = {
#define OGXM_OPENING(variant, point, count) {variant, point, count},
#include "ogxm_schema.def"
};

struct Board {
    int8_t points[26];
};

constexpr Board opening_board(uint32_t variant) {
    Board b{};
    for (const OpeningRow& r : OPENING_ROWS)
        if (r.variant == variant) b.points[r.point] = r.count;
    return b;
}

// ---------------------------------------------------------------------------
// Row tables. The generator tool formats these; phase-2 code walks them.
// ---------------------------------------------------------------------------

enum class Kind : uint8_t {
    FLAG, VARINT, ENUM, BITS, PROB, PROBS, EQUITY, EQUITY_LOSS, DURATION,
    INSTANT, STRING, IDENT, DIGEST, BOARD, BYTES, U64, RECORD, RECORD_LIST,
    SCORE_PAIR, PLY_LIST, IDENT_LIST, STEPS, DICE, ACTION, SEAT_BIT,
    ACTION_EXT, DRAWING_POINT, RATING, MWC_LIST,
};

struct EnumRow {
    const char* id;
    const char* sec;
    const char* title;
    const char* note;
    bool is_bits;
};

struct ValueRow {
    const char* enum_id;
    uint32_t value;
    const char* json;
    const char* text;
};

struct ActionRow {
    uint32_t lo, hi;          // a single id has lo == hi
    const char* json;         // "" for a range
    const char* text;
    const char* move_bytes;   // as the spec's table prints it
    const char* effect;
};

struct LimitRow {
    const char* name;
    uint32_t value;
    const char* text;
    const char* applies;
};

struct RecordRow {
    const char* id;
    const char* sec;
    const char* title;
};

// bit < 0 is a mandatory field, in declaration order.
struct FieldRow {
    const char* record;
    int bit;
    const char* name;
    Kind kind;
    const char* arg;
    const char* json;
    const char* text;
};

inline constexpr EnumRow ENUMS[] = {
#define OGXM_ENUM(Id, sec, title, note) {#Id, sec, title, note, false},
#define OGXM_BITS(Id, sec, title, note) {#Id, sec, title, note, true},
#include "ogxm_schema.def"
};

inline constexpr ValueRow VALUES[] = {
#define OGXM_VALUE(Id, value, json, text) {#Id, value, #json, text},
#include "ogxm_schema.def"
};

inline constexpr ActionRow ACTIONS[] = {
#define OGXM_ACTION(id, json, text, move_bytes, effect) {id, id, #json, text, #move_bytes, effect},
#define OGXM_ACTION_RANGE(lo, hi, text, move_bytes_text, effect) {lo, hi, "", text, move_bytes_text, effect},
#include "ogxm_schema.def"
};

inline constexpr LimitRow LIMITS[] = {
#define OGXM_LIMIT(NAME, value, text, applies) {#NAME, value, text, applies},
#include "ogxm_schema.def"
};

inline constexpr RecordRow RECORDS[] = {
#define OGXM_RECORD(Id, sec, title) {#Id, sec, title},
#include "ogxm_schema.def"
};

inline constexpr FieldRow FIELDS[] = {
#define OGXM_MANDATORY(Id, name, K, arg, json, text) {#Id, -1, #name, Kind::K, #arg, #json, text},
#define OGXM_FIELD(Id, bit, name, K, arg, json, text) {#Id, bit, #name, Kind::K, #arg, #json, text},
#include "ogxm_schema.def"
};

// A field's JSON cells where they are not its Kind's (spec A.1 J0).
struct JsonRow {
    const char* record;
    const char* name;
    const char* key;          // "" keeps the field row's key
    const char* value;
};

inline constexpr JsonRow JSON_CELLS[] = {
#define OGXM_JSON(Id, name, key, value) {#Id, #name, key, value},
#include "ogxm_schema.def"
};

// ---------------------------------------------------------------------------
// Build-time checks
// ---------------------------------------------------------------------------

namespace detail {

template <typename Row, size_t N>
constexpr bool declares(const Row (&rows)[N], const char* id) {
    for (const Row& r : rows)
        if (streq(r.id, id)) return true;
    return false;
}

// Presence bits run 0, 1, 2, ... per record, and no mandatory field follows
// an optional one.
constexpr bool record_bits_ascend() {
    for (const RecordRow& rec : RECORDS) {
        int next = 0;
        for (const FieldRow& f : FIELDS) {
            if (!streq(f.record, rec.id)) continue;
            if (f.bit < 0 && next > 0) return false;
            if (f.bit >= 0 && f.bit != next++) return false;
        }
    }
    return true;
}

constexpr bool field_refs_resolve() {
    for (const FieldRow& f : FIELDS) {
        if (!declares(RECORDS, f.record)) return false;
        const bool enum_ref = f.kind == Kind::ENUM || f.kind == Kind::BITS;
        const bool record_ref = f.kind == Kind::RECORD || f.kind == Kind::RECORD_LIST;
        if (enum_ref && !declares(ENUMS, f.arg)) return false;
        if (record_ref && !declares(RECORDS, f.arg)) return false;
        if (!enum_ref && !record_ref && !streq(f.arg, "_")) return false;
    }
    for (const ValueRow& v : VALUES)
        if (!declares(ENUMS, v.enum_id)) return false;
    return true;
}

// The number of optional fields a record declares.
constexpr int optional_count(const char* record) {
    int n = 0;
    for (const FieldRow& f : FIELDS)
        if (streq(f.record, record) && f.bit >= 0) ++n;
    return n;
}

constexpr bool json_cells_resolve() {
    for (const JsonRow& j : JSON_CELLS) {
        bool found = false;
        for (const FieldRow& f : FIELDS)
            found = found || (streq(f.record, j.record) && streq(f.name, j.name));
        if (!found) return false;
    }
    return true;
}

constexpr bool dice_ids_in_order() {
    for (size_t i = 0; i < NUM_DICE_ACTIONS; ++i) {
        const DiceEntry& e = DICE_TABLE[i];
        if (e.id != i || e.d1 < 1 || e.d1 > e.d2 || e.d2 > 6) return false;
    }
    return NUM_DICE_ACTIONS == 21;
}

// Every row names an action; a kind is laid out only where the projection has
// a place for it (CHECKER and RESIGN on the object, ROLL under `roll`, CUBE on
// the object or under `cube_decision`); only CUBE has a role; a ply holds at
// most one kind on the object, no (action, modifier, kind) twice, and one
// owner for every kind on a ply.
constexpr bool placement_rows_hold() {
    for (const PlacementRow& r : PLACEMENT) {
        if (r.action == NO_ACTION) return false;
        const bool flat = !*r.json;
        switch (r.kind) {
            case DecisionKind_checker:
            case DecisionKind_resign:
                if (!flat) return false;
                break;
            case DecisionKind_roll:
                if (!streq(r.json, "roll")) return false;
                break;
            case DecisionKind_cube:
                if (!flat && !streq(r.json, "cube_decision")) return false;
                break;
            default: return false;
        }
        if ((r.kind == DecisionKind_cube) != (r.role != Role::none)) return false;
        for (const PlacementRow& o : PLACEMENT) {
            if (&o == &r || o.action != r.action || o.modifier != r.modifier) continue;
            if (o.kind == r.kind || (flat && !*o.json) || o.owner != r.owner) return false;
        }
    }
    return true;
}

constexpr bool opening_boards_hold(uint32_t variant, int per_side) {
    const Board b = opening_board(variant);
    int white = 0, black = 0;
    for (int8_t n : b.points) (n > 0 ? white : black) += n > 0 ? n : -n;
    return white == per_side && black == per_side;
}

}  // namespace detail

#define OGXM_ACTION(id, json, text, move_bytes, effect) \
    static_assert((id) <= 37 || (move_bytes) == 0, \
                  "P1: action " #json " is above 37 and declares non-zero move_bytes");
#include "ogxm_schema.def"

static_assert(detail::record_bits_ascend(),
              "ogxm_schema.def: a record's presence bits must run 0, 1, 2, ... after its mandatory fields");
static_assert(detail::field_refs_resolve(),
              "ogxm_schema.def: a field names an undeclared record or enum");
static_assert(detail::json_cells_resolve(), "ogxm_schema.def: an OGXM_JSON row names an undeclared field");
static_assert(detail::dice_ids_in_order(), "ogxm_schema.def: the dice table must be ids 0-20 in order");
static_assert(detail::placement_rows_hold(),
              "ogxm_schema.def: a placement row names no action, lays a kind out where the projection has no "
              "place for it, or repeats a ply's kind or its keys-on-the-object slot");
static_assert(detail::opening_boards_hold(Variant_backgammon, 15) &&
              detail::opening_boards_hold(Variant_nackgammon, 15) &&
              detail::opening_boards_hold(Variant_hypergammon, 3) &&
              detail::opening_boards_hold(Variant_longgammon, 15),
              "ogxm_schema.def: an opening board does not hold its variant's checkers");

// ---------------------------------------------------------------------------
// v1.6 proof structs (deleted with the v1 writer, OGXM_V2.md phase 1). Every
// member is an array so one row shape covers scalars and arrays alike.
// ---------------------------------------------------------------------------

namespace v1 {

#pragma pack(push, 1)
#define OGXM_V1_STRUCT(Name, size) struct Name {
#define OGXM_V1_MEMBER(Name, type, member, count) type member[count];
#define OGXM_V1_END(Name) };
#include "ogxm_schema.def"
#pragma pack(pop)

#define OGXM_V1_STRUCT(Name, size) \
    static_assert(sizeof(Name) == (size), "ogxm_schema.def: v1 " #Name " size");
#include "ogxm_schema.def"

}  // namespace v1

}  // namespace schema
}  // namespace ogxm
