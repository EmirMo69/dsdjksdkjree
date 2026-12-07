#include "ogxm2_json.hpp"
#include "ogxm2_io.hpp"
#include "ogxm2_level.hpp"
#include "ogxm2_replay.hpp"
#include "ogxm2_score.hpp"
#include "ogxm2_v1.hpp"
#include "ogxm2_validate.hpp"
#include "ogxm2_view.hpp"
#include "ogxm2_record.hpp"
#include "ogxm_json_util.hpp"
#include "ogxm_v1_json.hpp"
#include "../lib/checksum.hpp"
#include "../cube/cube_types.h"  /* cube_opponent_takes: one take/pass rule */

#include <json.hpp>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string_view>
#include <cstring>
#include <map>
#include <unordered_map>

namespace ogxm {
namespace v2 {

using json = nlohmann::json;
using namespace schema;
using record_detail::Inner;

namespace {

// ============================================================================
// Scalars (J4, J6)
// ============================================================================

constexpr double EQUITY_SCALE = 1e6;
constexpr double PROB_SCALE = 1e4;
constexpr double RATING_SCALE = 1e2;
constexpr uint32_t PROB_MAX = 10000;

json fixed(int64_t v, double scale) { return static_cast<double>(v) / scale; }

// The key's value, or null when it is absent or JSON null (both mean absent).
const json* member(const json& obj, const char* key) {
    if (!obj.is_object()) return nullptr;
    const auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return nullptr;
    return &*it;
}

// J4: the integer `value * 10^scale` rounds to, for a finite number.
std::optional<int64_t> fixed_of(const json& j, double scale) {
    if (!j.is_number()) return std::nullopt;
    const double v = j.get<double>() * scale;
    if (!std::isfinite(v) || std::fabs(v) > 9.0e15) return std::nullopt;
    return static_cast<int64_t>(std::llround(v));
}

// A non-negative integer; an integral float is one too, since v1-era producers
// hand some counts through JavaScript arithmetic.
std::optional<uint64_t> uint_of(const json& j) {
    if (j.is_number_unsigned()) return j.get<uint64_t>();
    if (j.is_number_integer()) {
        const int64_t v = j.get<int64_t>();
        return v >= 0 ? std::optional<uint64_t>(static_cast<uint64_t>(v)) : std::nullopt;
    }
    if (j.is_number_float()) {
        const double v = j.get<double>();
        if (v >= 0 && v < 1.8e19 && std::floor(v) == v) return static_cast<uint64_t>(v);
    }
    return std::nullopt;
}

std::optional<uint32_t> u32_of(const json& j) {
    const auto v = uint_of(j);
    if (!v || *v > 0xFFFFFFFFu) return std::nullopt;
    return static_cast<uint32_t>(*v);
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string hex(const uint8_t* p, size_t n) {
    static const char D[] = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) {
        s.push_back(D[p[i] >> 4]);
        s.push_back(D[p[i] & 15]);
    }
    return s;
}

bool hex_bytes(const std::string& s, uint8_t* out, size_t n) {
    if (s.size() != 2 * n) return false;
    for (size_t i = 0; i < n; ++i) {
        const int hi = hex_digit(s[2 * i]), lo = hex_digit(s[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>(hi << 4 | lo);
    }
    return true;
}

std::string uuid(const Ident& id) {
    const std::string h = hex(id.data(), id.size());
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}

std::optional<Ident> uuid_of(const json& j) {
    if (!j.is_string()) return std::nullopt;
    std::string s = j.get<std::string>();
    if (s.size() != 36 || s[8] != '-' || s[13] != '-' || s[18] != '-' || s[23] != '-') return std::nullopt;
    s.erase(std::remove(s.begin(), s.end(), '-'), s.end());
    Ident id{};
    if (!hex_bytes(s, id.data(), id.size())) return std::nullopt;
    return id;
}

// ============================================================================
// Names (J3)
// ============================================================================

const char* enum_name(const char* id, uint32_t v) {
    for (const ValueRow& r : VALUES)
        if (!strcmp(r.enum_id, id) && r.value == v) return r.json;
    return nullptr;
}

json enum_json(const char* id, uint32_t v) {
    const char* name = enum_name(id, v);
    return name ? json(name) : json(v);
}

// A name, or the integer of a value with no name. v1's two spellings of a
// double verdict are accepted, since v1-era producers still write them into v2
// documents; they read as `double`, as they always did.
std::optional<uint32_t> enum_of(const json& j, const char* id) {
    if (j.is_string()) {
        const std::string s = j.get<std::string>();
        for (const ValueRow& r : VALUES)
            if (!strcmp(r.enum_id, id) && s == r.json) return r.value;
        if (!strcmp(id, "Verdict") && (s == "double_take" || s == "double_pass")) return Verdict_double;
        return std::nullopt;
    }
    return u32_of(j);
}

json bits_json(const char* id, uint32_t v) {
    json a = json::array();
    for (uint32_t bit = 0; bit < 32; ++bit) {
        if (!(v >> bit & 1u)) continue;
        const char* name = enum_name(id, bit);
        a.push_back(name ? json(name) : json(bit));
    }
    return a;
}

std::optional<uint32_t> bits_of(const json& j, const char* id) {
    if (!j.is_array()) return std::nullopt;
    uint32_t v = 0;
    for (const json& b : j) {
        const auto bit = enum_of(b, id);
        if (!bit || *bit > 31) return std::nullopt;
        v |= 1u << *bit;
    }
    return v;
}

// ============================================================================
// The schema's field rows and record ids
// ============================================================================

#define OGXM_RECORD(Id, sec, title) \
    [[maybe_unused]] constexpr const char* record_id(const Id*) { return #Id; }
#include "ogxm_schema.def"

const FieldRow& field_row(const char* record, const char* name) {
    static const auto* rows = [] {
        auto* m = new std::unordered_map<std::string, const FieldRow*>;
        for (const FieldRow& f : FIELDS) (*m)[std::string(f.record) + "." + f.name] = &f;
        return m;
    }();
    return *rows->at(std::string(record) + "." + name);
}

using Skip = std::initializer_list<const char*>;

bool skipped(const std::vector<const char*>& skip, const char* name) {
    for (const char* s : skip)
        if (!strcmp(s, name)) return true;
    return false;
}

// ============================================================================
// Unknown fields (A.2)
// ============================================================================

json ext_json(const Ext& e) {
    char mask[17];
    snprintf(mask, sizeof(mask), "%016llx", static_cast<unsigned long long>(e.mask));
    return {{"mask", mask}, {"bytes", json_util::base64_encode(e.bytes)}};
}

bool ext_of(const json& j, Ext* e) {
    const json* m = member(j, "mask");
    const json* b = member(j, "bytes");
    if (!m || !b || !m->is_string() || !b->is_string()) return false;
    const std::string ms = m->get<std::string>();
    uint8_t raw[8];
    if (!hex_bytes(ms, raw, 8)) return false;
    e->mask = 0;
    for (int i = 0; i < 8; ++i) e->mask = e->mask << 8 | raw[i];
    return json_util::base64_decode_strict(b->get<std::string>(), &e->bytes);
}

// ============================================================================
// Steps, boards, probabilities
// ============================================================================

json steps_json(const Steps& steps) {
    json a = json::array();
    for (const Step& s : steps) a.push_back({{"from", s.from}, {"pips", s.pips}});
    return a;
}

// A step outside the 5.1 packing (a Point in 5 bits, pips in 3) is refused
// here, as v1's parser refused it; one inside it that is still no step (from
// 26, pips 0 or 7) is the writer's to refuse.
// `absent` is what a missing or null `from` / `pips` reads as: nothing in a v2
// document, and 0 in a v1 one, as v1's parser read it.
bool steps_of(const json& j, Steps* out, std::optional<uint32_t> absent = std::nullopt) {
    if (!j.is_array()) return false;
    out->clear();
    for (const json& s : j) {
        const json* f = member(s, "from");
        const json* p = member(s, "pips");
        const auto from = f ? u32_of(*f) : absent;
        const auto pips = p ? u32_of(*p) : absent;
        if (!from || !pips || *from > 0x1F || *pips > 0x07) return false;
        out->push_back(Step{static_cast<uint8_t>(*from), static_cast<uint8_t>(*pips)});
    }
    return true;
}

json board_json(const Board26& b) {
    json a = json::array();
    for (int8_t v : b) a.push_back(v);
    return a;
}

bool board_of(const json& j, Board26* out) {
    if (!j.is_array() || j.size() != 26) return false;
    for (size_t i = 0; i < 26; ++i) {
        if (!j[i].is_number_integer()) return false;
        const int64_t v = j[i].get<int64_t>();
        if (v < -128 || v > 127) return false;
        (*out)[i] = static_cast<int8_t>(v);
    }
    return true;
}

const char* const PROB_KEYS[5] = {"win", "gammon_win", "bg_win", "gammon_loss", "bg_loss"};

// The five probabilities and their cubeless money equity, derived (7).
json eval_json(const Probs& p) {
    json e = json::object();
    for (int i = 0; i < 5; ++i) e[PROB_KEYS[i]] = fixed(p[i], PROB_SCALE);
    const int64_t eq = 2 * int64_t{p[0]} - PROB_MAX + p[1] + p[2] - p[3] - p[4];
    e["equity"] = fixed(eq, PROB_SCALE);
    return e;
}

std::optional<Probs> probs_of(const json& j) {
    if (!j.is_object()) return std::nullopt;
    Probs p{};
    for (int i = 0; i < 5; ++i) {
        const json* v = member(j, PROB_KEYS[i]);
        const auto x = v ? fixed_of(*v, PROB_SCALE) : std::nullopt;
        p[i] = static_cast<uint16_t>(std::clamp<int64_t>(x.value_or(0), 0, PROB_MAX));
    }
    return p;
}

// ============================================================================
// The record codec: one encoder and one decoder over visit()
// ============================================================================

template <class T> json record_json(const T& rec, Skip skip = {});

struct Encode {
    json& obj;
    const char* record;
    std::vector<const char*> skip;

    template <Kind K, class V> static json value(const V& v, const FieldRow& row) {
        if constexpr (K == Kind::VARINT || K == Kind::DURATION || K == Kind::INSTANT || K == Kind::ACTION_EXT ||
                      K == Kind::DRAWING_POINT) {
            return v;
        } else if constexpr (K == Kind::ENUM) {
            return enum_json(row.arg, v);
        } else if constexpr (K == Kind::BITS) {
            return bits_json(row.arg, v);
        } else if constexpr (K == Kind::PROB) {
            return fixed(v, PROB_SCALE);
        } else if constexpr (K == Kind::RATING) {
            return fixed(v, RATING_SCALE);
        } else if constexpr (K == Kind::PROBS) {
            return eval_json(v);
        } else if constexpr (K == Kind::EQUITY || K == Kind::EQUITY_LOSS) {
            return fixed(v, EQUITY_SCALE);
        } else if constexpr (K == Kind::STRING) {
            return v;
        } else if constexpr (K == Kind::IDENT) {
            return uuid(v);
        } else if constexpr (K == Kind::DIGEST) {
            return hex(v.data(), v.size());
        } else if constexpr (K == Kind::BOARD) {
            return board_json(v);
        } else if constexpr (K == Kind::BYTES) {
            return json_util::base64_encode(v);
        } else if constexpr (K == Kind::U64) {
            return std::to_string(v);
        } else if constexpr (K == Kind::RECORD) {
            return record_json(v);
        } else if constexpr (K == Kind::RECORD_LIST) {
            json a = json::array();
            for (const auto& x : v) a.push_back(record_json(x));
            return a;
        } else if constexpr (K == Kind::PLY_LIST) {
            return v;
        } else if constexpr (K == Kind::MWC_LIST) {
            json a = json::array();
            for (uint32_t x : v) a.push_back(fixed(x, EQUITY_SCALE));
            return a;
        } else if constexpr (K == Kind::IDENT_LIST) {
            json a = json::array();
            for (const Ident& x : v) a.push_back(uuid(x));
            return a;
        } else if constexpr (K == Kind::STEPS) {
            return steps_json(v);
        } else {
            return json();  // SCORE_PAIR, DICE, ACTION, SEAT_BIT: their records' own code
        }
    }

    template <class M, Kind K> void operator()(const M& m, KindTag<K>, int, const char* name) {
        if (skipped(skip, name)) return;
        const FieldRow& row = field_row(record, name);
        if (!*row.json) return;
        if constexpr (K == Kind::FLAG) {
            if (m) obj[row.json] = true;
        } else if constexpr (!std::is_same_v<typename Inner<M>::type, M>) {
            if (m) obj[row.json] = value<K>(*m, row);
        } else {
            obj[row.json] = value<K>(m, row);
        }
    }
};

template <class T> json record_json(const T& rec, Skip skip) {
    json o = json::object();
    visit(const_cast<T&>(rec), Encode{o, record_id(&rec), skip});
    if (!rec.ext.empty()) o["_ext"] = ext_json(rec.ext);
    return o;
}

template <class T> Error record_of(const json& obj, T* rec, Skip skip = {});

struct Decode {
    const json& obj;
    const char* record;
    std::vector<const char*> skip;
    Error error = Error::OK;

    template <Kind K, class V> bool value(const json& j, const FieldRow& row, V* out) {
        if constexpr (K == Kind::VARINT || K == Kind::DURATION || K == Kind::ACTION_EXT) {
            const auto v = u32_of(j);
            if (v) *out = *v;
            return v.has_value();
        } else if constexpr (K == Kind::INSTANT) {
            const auto v = uint_of(j);
            if (v) *out = *v;
            return v.has_value();
        } else if constexpr (K == Kind::DRAWING_POINT) {
            const auto v = u32_of(j);
            if (!v || *v > 0xFF) return false;
            *out = static_cast<uint8_t>(*v);
            return true;
        } else if constexpr (K == Kind::ENUM) {
            const auto v = enum_of(j, row.arg);
            if (v) *out = *v;
            return v.has_value();
        } else if constexpr (K == Kind::BITS) {
            const auto v = bits_of(j, row.arg);
            if (v) *out = *v;
            return v.has_value();
        } else if constexpr (K == Kind::PROB) {
            const auto v = fixed_of(j, PROB_SCALE);
            if (v) *out = static_cast<uint16_t>(std::clamp<int64_t>(*v, 0, PROB_MAX));
            return v.has_value();
        } else if constexpr (K == Kind::RATING) {
            const auto v = fixed_of(j, RATING_SCALE);
            if (!v || *v < 0 || *v > 0xFFFFFFFFll) return false;
            *out = static_cast<uint32_t>(*v);
            return true;
        } else if constexpr (K == Kind::PROBS) {
            const auto v = probs_of(j);
            if (v) *out = *v;
            return v.has_value();
        } else if constexpr (K == Kind::EQUITY) {
            const auto v = fixed_of(j, EQUITY_SCALE);
            if (!v || *v < INT32_MIN || *v > INT32_MAX) return false;
            *out = static_cast<int32_t>(*v);
            return true;
        } else if constexpr (K == Kind::EQUITY_LOSS) {
            const auto v = fixed_of(j, EQUITY_SCALE);
            if (v) *out = static_cast<uint32_t>(std::clamp<int64_t>(*v, 0, 0xFFFFFFFFll));
            return v.has_value();
        } else if constexpr (K == Kind::STRING) {
            if (!j.is_string()) return false;
            *out = j.get<std::string>();
            return true;
        } else if constexpr (K == Kind::IDENT) {
            const auto v = uuid_of(j);
            if (v) *out = *v;
            return v.has_value();
        } else if constexpr (K == Kind::DIGEST) {
            return j.is_string() && hex_bytes(j.get<std::string>(), out->data(), out->size());
        } else if constexpr (K == Kind::BOARD) {
            if (!board_of(j, out)) error = Error::VALUE;
            return error == Error::OK;
        } else if constexpr (K == Kind::BYTES) {
            if (!j.is_string()) return false;
            *out = json_util::base64_decode(j.get<std::string>());
            return true;
        } else if constexpr (K == Kind::U64) {
            if (j.is_string()) {
                const std::string s = j.get<std::string>();
                if (s.empty() || s.size() > 20 || s.find_first_not_of("0123456789") != std::string::npos) return false;
                errno = 0;
                const unsigned long long v = strtoull(s.c_str(), nullptr, 10);
                if (errno) return false;
                *out = v;
                return true;
            }
            const auto v = uint_of(j);
            if (v) *out = *v;
            return v.has_value();
        } else if constexpr (K == Kind::RECORD) {
            if (!j.is_object()) return false;
            if (Error e = record_of(j, out); e != Error::OK) error = e;
            return error == Error::OK;
        } else if constexpr (K == Kind::RECORD_LIST) {
            if (!j.is_array() || j.empty()) return false;
            for (const json& x : j) {
                typename V::value_type r{};
                if (Error e = record_of(x, &r); e != Error::OK) {
                    error = e;
                    return false;
                }
                out->push_back(std::move(r));
            }
            return true;
        } else if constexpr (K == Kind::PLY_LIST) {
            if (!j.is_array()) return false;
            for (const json& x : j) {
                const auto v = u32_of(x);
                if (!v) return false;
                out->push_back(*v);
            }
            return true;
        } else if constexpr (K == Kind::MWC_LIST) {
            if (!j.is_array() || j.empty()) return false;
            for (const json& x : j) {
                const auto v = fixed_of(x, EQUITY_SCALE);
                if (!v || *v < 0 || *v > EQUITY_SCALE) return false;
                out->push_back(static_cast<uint32_t>(*v));
            }
            return true;
        } else if constexpr (K == Kind::IDENT_LIST) {
            if (!j.is_array() || j.empty()) return false;
            for (const json& x : j) {
                const auto v = uuid_of(x);
                if (!v) return false;
                out->push_back(*v);
            }
            return true;
        } else if constexpr (K == Kind::STEPS) {
            if (!steps_of(j, out)) error = Error::VALUE;
            return error == Error::OK;
        } else {
            return false;
        }
    }

    template <class M, Kind K> void operator()(M& m, KindTag<K>, int, const char* name) {
        if (error != Error::OK || skipped(skip, name)) return;
        const FieldRow& row = field_row(record, name);
        if (!*row.json) return;
        const json* j = member(obj, row.json);
        if (!j) return;
        if constexpr (K == Kind::FLAG) {
            m = j->is_boolean() && j->get<bool>();
        } else {
            typename Inner<M>::type v{};
            if (value<K>(*j, row, &v)) m = std::move(v);
        }
    }
};

template <class T> Error record_of(const json& obj, T* rec, Skip skip) {
    if (!obj.is_object()) return Error::JSON;
    Decode d{obj, record_id(rec), skip};
    visit(*rec, d);
    if (d.error != Error::OK) return d.error;
    if (const json* e = member(obj, "_ext")) {
        const uint64_t known = known_bits(rec) >= 64 ? ~uint64_t{0} : (uint64_t{1} << known_bits(rec)) - 1;
        if (!ext_of(*e, &rec->ext) || (rec->ext.mask & known)) return Error::JSON;
    }
    return Error::OK;
}

// Whether an object carries any of a record's keys, which is how a decision
// placed by the ply's action (4.2) is told to be present.
template <class T> bool has_record_keys(const json& obj, Skip also = {}) {
    for (const FieldRow& f : FIELDS)
        if (!strcmp(f.record, record_id(static_cast<const T*>(nullptr))) && *f.json && member(obj, f.json)) return true;
    for (const char* k : also)
        if (member(obj, k)) return true;
    return member(obj, "_ext") != nullptr;
}

// The decision kinds whose record has `key` among its JSON keys, one bit per
// kind; `_ext` belongs to every kind (A.2).
uint32_t kinds_with_key(const std::string& key) {
    constexpr std::pair<const char*, uint32_t> DECISION_RECORDS[] = {
        {"Checker", DecisionKind_checker}, {"Cube", DecisionKind_cube},
        {"Resign", DecisionKind_resign}, {"Roll", DecisionKind_roll}};
    if (key == "_ext") return (1u << (DecisionKind_roll + 1)) - 1;
    uint32_t mask = 0;
    for (const FieldRow& f : FIELDS)
        if (*f.json && key == f.json)
            for (const auto& [record, kind] : DECISION_RECORDS)
                if (!strcmp(f.record, record)) mask |= 1u << kind;
    return mask;
}

// A decision key the ply has no place for is a PLACEMENT error, as the binary
// validator's (spec 7): a nested decision object its placement rows do not
// name, a key of any decision where nothing sits on the object, and where one
// kind does, a key only another kind has. A key two kinds share (`eval`,
// `level`) goes to the kind on the object.
Error check_placement_keys(const json& obj, uint32_t action, PlyModifier mod) {
    const PlacementRow* flat = nullptr;
    for (uint32_t kind = 0; kind <= DecisionKind_roll; ++kind)
        if (const PlacementRow* r = placement(action, mod, kind); r && !*r->json) flat = r;
    const PlacementRow* cube = placement(action, mod, DecisionKind_cube);
    const PlacementRow* roll = placement(action, mod, DecisionKind_roll);
    const bool cube_nested = cube && !strcmp(cube->json, "cube_decision");
    if ((member(obj, "cube_decision") || member(obj, "missed_double")) && !cube_nested) return Error::PLACEMENT;
    if (member(obj, "roll") && !(roll && !strcmp(roll->json, "roll"))) return Error::PLACEMENT;
    for (const auto& [key, value] : obj.items()) {
        if (value.is_null()) continue;
        const uint32_t kinds = kinds_with_key(key);
        if (!kinds) continue;
        const bool only_one = (kinds & (kinds - 1)) == 0;
        if (!flat || (only_one && kinds != 1u << flat->kind)) return Error::PLACEMENT;
    }
    return Error::OK;
}

// ============================================================================
// Levels (J9)
// ============================================================================

bool level_empty(const Level& l) {
    return !l.preset && !l.checker_ply && !l.cube_ply && !l.rollout && l.ext.empty();
}

void put_level(json& obj, const Level& resolved) {
    if (!level_empty(resolved)) obj["level"] = record_json(resolved);
}

// The resolved level an object states, or `inherited` when it states none.
Error resolved_level_of(const json& obj, const Level& inherited, Level* out) {
    const json* l = member(obj, "level");
    if (!l) {
        *out = inherited;
        return Error::OK;
    }
    *out = Level{};
    return record_of(*l, out);
}

// A v1 `ply` key edits one field of the resolved level (7): 0 is v1's "not
// recorded" and edits nothing.
void edit_ply(const json& obj, std::optional<uint32_t>* field) {
    const json* p = member(obj, "ply");
    const auto v = p ? u32_of(*p) : std::nullopt;
    if (v && *v > 0) *field = *v;
}

Error override_of(const Level& parent, const Level& resolved, std::optional<Level>* out) {
    return diff_level(parent, resolved, out) ? Error::OK : Error::LEVEL;
}

// ============================================================================
// to_json: the decisions of one ply
// ============================================================================

json classification_json(std::optional<int64_t> loss_micro) {
    const char* band = loss_micro && *loss_micro >= 0 ? classify(static_cast<uint32_t>(std::min<int64_t>(*loss_micro, 0xFFFFFFFFll)))
                                                      : nullptr;
    return band ? json(band) : json(nullptr);
}

// A currency that quotes match winning chance (9.10).
bool is_mwc_currency(std::optional<uint32_t> c) {
    return c && (*c == Currency_cubeful_match || *c == Currency_cubeless_match);
}

// What the decisions at one ply share: the block's level and currency, the
// position the ply starts from and the seat that plays it.
struct PlyContext {
    const Level* block = nullptr;
    bool mwc = false;                         // the block quotes MWC (9.10)
    const char* ogid_before = nullptr;
    bool on_ply = false;                      // Combined shape: the ply is known
    uint8_t color = 0;                        // engine colour of the ply's seat
    json_util::NormAnchors anchors;
};

// The bands of 9.17 are EMG, so an MWC loss is converted over the decision's
// span first. Without a span (an Analysis-shape file has no match to read a
// stake from) it has no band.
json classification_json(std::optional<int64_t> loss_micro, bool mwc, const json_util::NormAnchors& a) {
    if (!loss_micro || !mwc) return classification_json(loss_micro);
    if (!a.valid) return json(nullptr);
    return classification_json(std::llround(static_cast<double>(*loss_micro) * 2.0 / (a.mwc_win - a.mwc_lose)));
}

// The derived `emg_anchors` of a match-play decision quoted in MWC (J10). Only
// there: a reader takes the pair as saying the decision's numbers are MWC.
void put_emg_anchors(json& obj, bool mwc, const json_util::NormAnchors& a) {
    if (!mwc || !a.valid) return;
    obj["emg_anchors"] = json::array({fixed(std::llround(a.mwc_lose * 1e6), 1000000),
                                      fixed(std::llround(a.mwc_win * 1e6), 1000000)});
}

void put_checker(json& obj, const Checker& c, const PlyContext& ctx) {
    obj.update(record_json(c, {"alternatives", "best_equity", "equity_loss", "level"}));
    const Level decision = resolve_level(*ctx.block, c.level);
    put_level(obj, decision);
    if (decision.checker_ply && decision.checker_ply != ctx.block->checker_ply) obj["ply"] = *decision.checker_ply;

    const std::vector<Alternative> none;
    const std::vector<Alternative>& alts = c.alternatives ? *c.alternatives : none;
    std::vector<Level> levels;
    for (const Alternative& a : alts) levels.push_back(resolve_level(decision, a.level));
    std::optional<int64_t> best = c.best_equity ? std::optional<int64_t>(*c.best_equity)
                                                : (alts.empty() ? std::nullopt : std::optional<int64_t>(alts[0].equity));
    const Alternative* played = nullptr;
    for (const Alternative& a : alts)
        if (a.is_played) {
            played = &a;
            break;
        }
    std::optional<int64_t> loss = c.equity_loss ? std::optional<int64_t>(*c.equity_loss) : std::nullopt;
    if (!loss && played && best) loss = std::max<int64_t>(0, *best - played->equity);

    size_t rolled = 0;
    bool deep_split = false;
    for (const Level& l : levels) {
        rolled += l.rollout.has_value();
        deep_split |= l.checker_ply != levels.front().checker_ply;
    }
    const bool shortlisted = rolled > 0 && rolled < levels.size();
    const uint64_t candidates = c.alternatives_total ? *c.alternatives_total : alts.size();

    if (c.alternatives) {
        json arr = json::array();
        for (size_t i = 0; i < alts.size(); ++i) {
            const Alternative& a = alts[i];
            json aj = record_json(a, {"level", "is_played"});
            aj["is_played"] = a.is_played;
            put_level(aj, levels[i]);
            std::vector<json_util::MoveStep> steps;
            for (const Step& s : a.steps) steps.push_back({s.from, s.pips});
            if (ctx.on_ply) aj["notation"] = json_util::move_notation(steps.data(), steps.size(), ctx.color, ctx.ogid_before);
            if (best) aj["diff"] = fixed(a.equity - *best, EQUITY_SCALE);
            if (shortlisted) aj["rolled_out"] = levels[i].rollout.has_value();
            if (deep_split && levels[i].checker_ply) aj["ply"] = *levels[i].checker_ply;
            arr.push_back(std::move(aj));
        }
        obj["alternatives"] = std::move(arr);
        if (alts[0].probs) obj["eval"] = eval_json(*alts[0].probs);
    }
    if (best) obj["best_equity"] = fixed(*best, EQUITY_SCALE);
    if (loss) obj["equity_loss"] = fixed(*loss, EQUITY_SCALE);
    if (best && loss) obj["played_equity"] = fixed(*best - *loss, EQUITY_SCALE);
    obj["classification"] = classification_json(loss, ctx.mwc, ctx.anchors);
    put_emg_anchors(obj, ctx.mwc, ctx.anchors);
    if (shortlisted) {
        obj["shortlisted"] = true;
        obj["rollout_candidates"] = candidates;
    }
    if (deep_split) {
        obj["deep_shortlisted"] = true;
        obj["deep_candidates"] = candidates;
    }
}

// The cube keys every placement of a CUBE record carries.
void put_cube(json& obj, const Cube& c, const PlyContext& ctx) {
    obj.update(record_json(c, {"level"}));
    const Level decision = resolve_level(*ctx.block, c.level);
    put_level(obj, decision);
    if (decision.cube_ply && decision.cube_ply != ctx.block->cube_ply) obj["ply"] = *decision.cube_ply;
    if (c.take_point) obj["cash_point"] = fixed(PROB_MAX - int64_t{*c.take_point}, PROB_SCALE);
    const bool mwc = c.currency ? is_mwc_currency(c.currency) : ctx.mwc;
    if (c.equity_loss) obj["classification"] = classification_json(*c.equity_loss, mwc, ctx.anchors);
    put_emg_anchors(obj, mwc, ctx.anchors);
    if (c.no_double_equity && c.double_take_equity && c.double_pass_equity)
        json_util::add_norm_eq(obj, ctx.anchors, *c.no_double_equity / EQUITY_SCALE,
                               *c.double_take_equity / EQUITY_SCALE, *c.double_pass_equity / EQUITY_SCALE);
}

// A dice ply's cube decision under `key` (`cube_decision`), and
// `missed_double` beside it when the player erred (7).
void put_checker_ply_cube(json& obj, const char* key, const Cube& c, const PlyContext& ctx) {
    json cd;
    put_cube(cd, c, ctx);
    const bool should_double = c.verdict == Verdict_double;
    cd["should_double"] = should_double;
    const float take = c.double_take_equity.value_or(0) / static_cast<float>(EQUITY_SCALE);
    const float pass = c.double_pass_equity.value_or(0) / static_cast<float>(EQUITY_SCALE);
    cd["action"] = !should_double ? "no_double" : (cube_opponent_takes(take, pass) ? "double/take" : "double/pass");
    if (c.equity_loss) {
        json md = json::object();
        for (const char* k : {"no_double_equity", "double_take_equity", "double_pass_equity", "equity_loss",
                              "classification", "correct_action", "no_double_norm_eq", "double_take_norm_eq",
                              "double_pass_norm_eq", "emg_anchors", "take_point", "cash_point", "window_static"})
            if (cd.contains(k)) md[k] = cd[k];
        obj["missed_double"] = std::move(md);
    }
    obj[key] = std::move(cd);
}

const char* played_cube_action(uint32_t a) {
    switch (a) {
        case Action_double: return "double";
        case Action_take: return "take";
        case Action_drop: return "pass";
        case Action_beaver: return "beaver";
        case Action_raccoon: return "raccoon";
    }
    return nullptr;
}

void put_resign(json& obj, const Resign& r, const PlyContext& ctx) {
    obj.update(record_json(r, {"level"}));
    const Level decision = resolve_level(*ctx.block, r.level);
    put_level(obj, decision);
    if (decision.cube_ply && decision.cube_ply != ctx.block->cube_ply) obj["ply"] = *decision.cube_ply;
    obj["played_action"] = "resign";
    if (r.equity_loss) obj["classification"] = classification_json(*r.equity_loss, ctx.mwc, ctx.anchors);
    put_emg_anchors(obj, ctx.mwc, ctx.anchors);
}

json roll_json(const Roll& r, const PlyContext& ctx) {
    json o = record_json(r, {"level"});
    put_level(o, resolve_level(*ctx.block, r.level));
    return o;
}

json unknown_json(const DecisionRecord& d) {
    return {{"ply_ref", d.ply_ref}, {"kind", d.kind}, {"_ext", ext_json(d.unknown)}};
}

// The decisions one block holds at one ply_ref.
struct DecisionSet {
    const Checker* checker = nullptr;
    const Cube* cube = nullptr;
    const Resign* resign = nullptr;
    const Roll* roll = nullptr;
    std::vector<const DecisionRecord*> unknown;
    bool empty() const { return !checker && !cube && !resign && !roll && unknown.empty(); }
};

std::map<uint32_t, DecisionSet> decisions_by_ply(const AnalysisBlock& b) {
    std::map<uint32_t, DecisionSet> out;
    for (const DecisionRecord& d : b.decisions) {
        DecisionSet& s = out[d.ply_ref];
        if (d.checker) s.checker = &*d.checker;
        else if (d.cube) s.cube = &*d.cube;
        else if (d.resign) s.resign = &*d.resign;
        else if (d.roll) s.roll = &*d.roll;
        else s.unknown.push_back(&d);
    }
    return out;
}

// Combined shape: one ply's analysis object, each decision where its
// placement row lays it (4.2). A validated file has a row for every decision.
json ply_analysis_json(const DecisionSet& s, uint32_t action, PlyModifier mod, const PlyContext& ctx) {
    json o = json::object();
    if (s.checker && placement(action, mod, DecisionKind_checker)) put_checker(o, *s.checker, ctx);
    if (const PlacementRow* r = placement(action, mod, DecisionKind_cube); s.cube && r) {
        if (*r->json) {
            put_checker_ply_cube(o, r->json, *s.cube, ctx);
        } else {
            put_cube(o, *s.cube, ctx);
            o["played_action"] = played_cube_action(action);
        }
    }
    if (s.resign && placement(action, mod, DecisionKind_resign)) put_resign(o, *s.resign, ctx);
    if (const PlacementRow* r = placement(action, mod, DecisionKind_roll); s.roll && r)
        o[r->json] = roll_json(*s.roll, ctx);
    if (!s.unknown.empty()) {
        json u = json::array();
        for (const DecisionRecord* d : s.unknown) u.push_back(unknown_json(*d));
        o["unknown"] = std::move(u);
    }
    return o;
}

// Analysis shape: every decision by kind, with no ply to lay it out by.
json decision_entry_json(uint32_t ply_ref, const DecisionSet& s, const PlyContext& ctx) {
    json o = {{"ply_ref", ply_ref}};
    if (s.checker) put_checker(o["checker"], *s.checker, ctx);
    if (s.cube) put_cube(o["cube"], *s.cube, ctx);
    if (s.resign) put_resign(o["resign"], *s.resign, ctx);
    if (s.roll) o["roll"] = roll_json(*s.roll, ctx);
    if (!s.unknown.empty()) {
        json u = json::array();
        for (const DecisionRecord* d : s.unknown) u.push_back(unknown_json(*d));
        o["unknown"] = std::move(u);
    }
    return o;
}

// ============================================================================
// to_json: the document
// ============================================================================

void put_mtch(json& root, const Mtch& m, const ScoreWalk& w) {
    root.update(record_json(m, {"rules", "score_start", "score_final", "result", "source"}));
    if (m.rules) {
        const uint32_t r = *m.rules;
        root["crawford"] = (r >> Rules_crawford & 1u) != 0;
        root["jacoby"] = (r >> Rules_jacoby & 1u) != 0;
        if (r >> Rules_beavers & 1u) root["beavers"] = true;
        if (r >> Rules_raccoons & 1u) root["raccoons"] = true;
        if (r >> Rules_auto_doubles & 1u) root["auto_doubles"] = true;
        json unknown = json::array();
        for (uint32_t bit = Rules_auto_doubles + 1; bit < 32; ++bit)
            if (r >> bit & 1u) unknown.push_back(bit);
        if (!unknown.empty()) root["rules_unknown"] = std::move(unknown);
    }
    if (m.score_start) {
        root["white_score_start"] = (*m.score_start)[0];
        root["black_score_start"] = (*m.score_start)[1];
    }
    if (m.score_final) {
        root["white_score"] = (*m.score_final)[0];
        root["black_score"] = (*m.score_final)[1];
    }
    root["result"] = m.result ? *m.result : decided_result(m, w);
    if (m.source) root["source"] = *m.source;
    if (m.started_at) root["timestamp"] = *m.started_at / 1000;
}

// A match block's stored table, sized by the match it belongs to (6.6).
json_util::StoredMet stored_met(const Mtch& m, const Met& met) {
    json_util::StoredMet out;
    out.k = static_cast<int>(met_away(m));
    out.pre = met.pre_crawford;
    if (met.post_crawford) out.post = *met.post_crawford;
    return out;
}

json info_json(const AnalysisBlock& b) {
    json o = record_json(b.anal, {"level"});
    const Level block = resolve_level(Level{}, b.anal.level);
    put_level(o, block);
    if (block.checker_ply) o["ply"] = *block.checker_ply;
    if (b.anal.started_at) o["timestamp"] = *b.anal.started_at / 1000;
    if (b.sign) o["signature"] = record_json(*b.sign);
    return o;
}

struct Document {
    const File& f;
    std::vector<GameView> views;
    std::vector<std::map<uint32_t, DecisionSet>> decisions;   // per block
    std::vector<Level> block_levels;
    std::vector<std::optional<json_util::StoredMet>> block_mets;  // a match block's own table (6.6)
    std::map<std::pair<size_t, size_t>, const VideoMark*> marks;

    explicit Document(const File& file) : f(file) {
        if (f.mtch) views = view_games(f);
        for (const AnalysisBlock& b : f.analyses) {
            decisions.push_back(decisions_by_ply(b));
            block_levels.push_back(resolve_level(Level{}, b.anal.level));
            block_mets.push_back(f.mtch && b.anal.met ? std::optional(stored_met(*f.mtch, *b.anal.met)) : std::nullopt);
        }
        if (f.video)
            for (const VideoMark& m : f.video->marks) marks[{m.game_index, m.ply_index}] = &m;
    }

    json ply_json(size_t gi, size_t pi, uint32_t ref) const {
        const PlyRecord& p = f.games[gi].plies[pi];
        const uint32_t a = real_action(p);
        json o = json::object();
        o["action_id"] = a;
        if (!is_marker(a)) o["color"] = p.head.seat == Seat_white ? 1 : 0;
        if (is_dice_action(a)) {
            o["moves"] = steps_json(p.head.steps);
            o["d1"] = DICE_TABLE[a].d1;
            o["d2"] = DICE_TABLE[a].d2;
        }
        if (p.extras) {
            const Extras& x = *p.extras;
            o.update(record_json(x, {"dice", "steps", "action_ext"}));
            if (x.steps) o["moves"] = steps_json(*x.steps);
            if (x.dice) {
                o["d1"] = (*x.dice)[0];
                o["d2"] = (*x.dice)[1];
            }
        }
        const GameView& view = views[gi];
        const PlyView* pv = pi < view.plies.size() ? &view.plies[pi] : nullptr;
        if (pv) {
            o["ogid_before"] = pv->ogid_before;
            o["ogid_after"] = pv->ogid_after;
            if (pv->unplayed_roll) o["unplayed_roll"] = true;
        }
        if (f.clock && ref < f.clock->timestamps.size()) o["timestamp_ms"] = f.clock->timestamps[ref];
        if (const auto it = marks.find({gi, pi}); it != marks.end()) {
            const VideoMark& m = *it->second;
            o["video_ms"] = m.video_ms;
            if (m.wall_ms) o["wall_ms"] = *m.wall_ms;
            if (m.behind_live_ms) o["behind_live_ms"] = *m.behind_live_ms;
            if (m.hand_anchored) o["video_hand_anchored"] = true;
        }
        const PlyRecord* next = pi + 1 < f.games[gi].plies.size() ? &f.games[gi].plies[pi + 1] : nullptr;
        put_analyses(o, ref, a, ply_modifier(p, next), p, view, pi);
        return o;
    }

    void put_analyses(json& o, uint32_t ref, uint32_t action, PlyModifier mod, const PlyRecord& p,
                      const GameView& view, size_t pi) const {
        const PlyView* pv = pi < view.plies.size() ? &view.plies[pi] : nullptr;
        PlyContext ctx;
        ctx.on_ply = true;
        const uint8_t seat = decision_seat(p, mod);
        ctx.color = engine_color(seat);
        ctx.ogid_before = pv ? pv->ogid_before.c_str() : nullptr;
        // At an answer to a double the three equities are the doubler's.
        const PlacementRow* cube = placement(action, mod, DecisionKind_cube);
        const bool response = cube && cube->role == Role::response;
        const uint8_t anchor_side = response ? static_cast<uint8_t>(1 - ctx.color) : ctx.color;
        const bool staked = pi < view.cube_log2.size();
        const int mine = view.score[anchor_side == BG_WHITE ? 0 : 1];
        const int theirs = view.score[anchor_side == BG_WHITE ? 1 : 0];
        bool anchored = false;
        json all = json::array();
        for (size_t bi = 0; bi < decisions.size(); ++bi) {
            const auto it = decisions[bi].find(ref);
            if (it == decisions[bi].end() || it->second.empty()) continue;
            const json_util::StoredMet* met = block_mets[bi] ? &*block_mets[bi] : nullptr;
            ctx.anchors = staked ? json_util::norm_anchors_at(static_cast<int>(f.mtch->match_length), mine, theirs,
                                                              view.cube_log2[pi], met)
                                 : json_util::NormAnchors{};
            anchored = true;
            ctx.block = &block_levels[bi];
            ctx.mwc = is_mwc_currency(f.analyses[bi].anal.currency);
            json a = ply_analysis_json(it->second, action, mod, ctx);
            if (bi == 0) o["analysis"] = a;
            if (decisions.size() > 1) {
                a["analysis_index"] = bi;
                all.push_back(std::move(a));
            }
        }
        if (!all.empty()) o["analyses"] = std::move(all);
        if (anchored && seat != p.head.seat) o["decision_color"] = seat == Seat_white ? 1 : 0;
    }

    json games_json() const {
        json games = json::array();
        uint32_t ref = 0;
        for (size_t gi = 0; gi < f.games.size(); ++gi) {
            const GameSection& g = f.games[gi];
            json o = record_json(g.record, {"winner", "is_last_game"});
            o["winner"] = g.record.winner ? *g.record.winner : 255u;
            o["is_lastgame"] = g.record.is_last_game;
            o["game_index"] = gi;
            o["is_crawford"] = views[gi].crawford;
            o["is_default_board"] = !g.record.initial_board;
            for (const PlyRecord& p : g.plies)
                if (!is_marker(real_action(p))) {
                    o["first_to_move"] = p.head.seat == Seat_white ? 1 : 0;
                    break;
                }
            if (views[gi].failed_at) o["replay_failed_at"] = *views[gi].failed_at;
            json plies = json::array();
            for (size_t pi = 0; pi < g.plies.size(); ++pi) plies.push_back(ply_json(gi, pi, ref++));
            o["plies"] = std::move(plies);
            games.push_back(std::move(o));
        }
        return games;
    }

    // Analysis shape: each block's decisions on its info object.
    json decisions_json(size_t bi) const {
        PlyContext ctx;
        ctx.block = &block_levels[bi];
        ctx.mwc = is_mwc_currency(f.analyses[bi].anal.currency);
        json arr = json::array();
        for (const auto& [ref, set] : decisions[bi]) arr.push_back(decision_entry_json(ref, set, ctx));
        return arr;
    }

    std::string dump() const {
        json root = json::object();
        root["ogxm"] = {{"major", f.version_major}, {"minor", written_minor(f)}};
        if (f.mtch) {
            const ScoreWalk w = walk_scores(f);
            put_mtch(root, *f.mtch, w);
            root["games"] = games_json();
            std::optional<size_t> failed;
            for (size_t gi = 0; gi < views.size() && !failed; ++gi)
                if (views[gi].failed_at) failed = gi;
            root["replay_complete"] = !failed.has_value();
            if (failed) root["replay_failed_game"] = *failed;
        }
        if (!f.analyses.empty()) {
            json infos = json::array();
            for (size_t bi = 0; bi < f.analyses.size(); ++bi) {
                json info = info_json(f.analyses[bi]);
                if (!f.mtch) info["decisions"] = decisions_json(bi);
                infos.push_back(std::move(info));
            }
            root["analysis_info"] = infos[0];
            if (infos.size() > 1) root["analyses_info"] = std::move(infos);
        }
        if (f.clock) {
            json c = {{"reserve_ms", f.clock->reserve_ms},
                      {"delay_ms", f.clock->delay_ms},
                      {"increment_ms", f.clock->increment_ms},
                      {"start_timestamp", f.clock->start_timestamp}};
            if (f.clock->flags) c["flags"] = f.clock->flags;
            if (f.clock->rule) c["rule"] = enum_json("ClockRule", f.clock->rule);
            if (f.clock->grants[0] || f.clock->grants[1]) c["grants"] = f.clock->grants;
            root["clock_info"] = std::move(c);
        }
        if (f.video)
            root["video_info"] = {{"url", f.video->url},
                                  {"kind", enum_json("VideoKind", f.video->kind)},
                                  {"is_live", f.video->is_live},
                                  {"offset_ms", f.video->offset_ms}};
        if (f.annotations) {
            json a = json::array();
            for (const Anno& x : *f.annotations) a.push_back(record_json(x));
            root["annotations"] = std::move(a);
        }
        if (!f.match_signatures.empty()) {
            json a = json::array();
            for (const Msig& m : f.match_signatures) a.push_back(record_json(m));
            root["match_signatures"] = std::move(a);
        }
        if (f.checksum) root["checksum"] = enum_json("ChecksumAlgorithm", f.checksum->algorithm);
        if (!f.unknown_sections.empty()) {
            json a = json::array();
            for (const UnknownSection& s : f.unknown_sections)
                a.push_back({{"index", s.index},
                             {"type", std::string(s.type.data(), 4)},
                             {"bytes", json_util::base64_encode(s.payload)}});
            root["_sections"] = std::move(a);
        }
        // A string read from a file may not be valid UTF-8; replace it rather
        // than throw across the extern "C" boundary.
        return root.dump(-1, ' ', false, json::error_handler_t::replace);
    }
};

// ============================================================================
// from_json
// ============================================================================

// What a derived block identifier is computed over: the document, canonically
// dumped, without its signatures. A producer signs and then attaches the
// signature, and the identifier is inside the signed ANAL payload, so it must
// be the same before and after; the canonical dump makes it independent of
// whitespace and key order too.
std::string id_basis(const json& root) {
    json doc = root;
    doc.erase("match_signatures");
    if (json* info = doc.contains("analysis_info") ? &doc["analysis_info"] : nullptr; info && info->is_object())
        info->erase("signature");
    if (doc.contains("analyses_info") && doc["analyses_info"].is_array())
        for (json& info : doc["analyses_info"])
            if (info.is_object()) info.erase("signature");
    return doc.dump();
}

// The identifier of a block a document gave none: a SHA-256 over id_basis and
// the block's index. It must depend on the content, not only the position,
// because two stored files are merged into one (the compare view) and a file
// may not hold two blocks with one identifier (6). Once written it is explicit.
Ident derived_block_id(std::string_view doc, size_t index) {
    ogx::ChecksumContext ctx;
    ogx::checksum_init(&ctx, ogx::ChecksumAlgo::SHA256);
    const char tag[] = "OGXM-json-block";
    ogx::checksum_update(&ctx, tag, sizeof(tag) - 1);
    uint8_t idx[4];
    for (int i = 0; i < 4; ++i) idx[i] = static_cast<uint8_t>(index >> (8 * i));
    ogx::checksum_update(&ctx, idx, sizeof(idx));
    ogx::checksum_update(&ctx, doc.data(), doc.size());
    uint8_t digest[32];
    size_t n = 0;
    ogx::checksum_final(&ctx, digest, &n);
    Ident id{};
    memcpy(id.data(), digest, id.size());
    id[6] = static_cast<uint8_t>((id[6] & 0x0F) | 0x80);
    id[8] = static_cast<uint8_t>((id[8] & 0x3F) | 0x80);
    return id;
}

// `timestamp` (Unix seconds) edits an instant in milliseconds (7).
void edit_timestamp(const json& obj, std::optional<uint64_t>* instant) {
    const json* t = member(obj, "timestamp");
    const auto s = t ? uint_of(*t) : std::nullopt;
    if (!s || (instant->has_value() && **instant / 1000 == *s)) return;
    if (*s == 0) instant->reset();
    else *instant = *s * 1000;
}

struct PlyAt {
    uint32_t action;
    uint8_t seat;
};

class Parser {
public:
    Parser(const json& root, File* out) : root_(root), doc_(id_basis(root)), f_(*out), v1_(!member(root, "ogxm")) {}

    Error run() {
        if (!v1_) {
            const json* v = member(root_, "ogxm");
            const json* major = member(*v, "major");
            const json* minor = member(*v, "minor");
            const auto mj = major ? u32_of(*major) : std::nullopt;
            if (!mj) return Error::JSON;
            if (*mj > 2) return Error::VERSION;
            f_.version_minor = static_cast<uint16_t>(minor ? u32_of(*minor).value_or(0) : 0);
        }
        // A v1 document is a match whenever it has games: v1 read a missing
        // `match_length` as money.
        if (member(root_, "match_length") || (v1_ && member(root_, "games"))) {
            if (Error e = parse_mtch(); e != Error::OK) return e;
            if (Error e = parse_games(); e != Error::OK) return e;
        } else if (member(root_, "games")) {
            return Error::SHAPE;
        }
        if (Error e = parse_blocks(); e != Error::OK) return e;
        parse_clock_and_video();
        if (Error e = parse_ancillary(); e != Error::OK) return e;
        if (f_.mtch) apply_game_edits();
        if (v1_) apply_v1_corrections(&f_);
        for (AnalysisBlock& b : f_.analyses)
            std::stable_sort(b.decisions.begin(), b.decisions.end(), [](const DecisionRecord& a, const DecisionRecord& c) {
                return std::tie(a.ply_ref, a.kind) < std::tie(c.ply_ref, c.kind);
            });
        return Error::OK;
    }

private:
    const json& root_;
    std::string doc_;                          // id_basis(root_), for derived_block_id
    File& f_;
    std::vector<PlyAt> plies_;                 // by ply_ref
    std::vector<const json*> ply_objs_;        // by ply_ref
    std::vector<std::pair<size_t, size_t>> ply_pos_;
    std::vector<PlyModifier> modifiers_;       // by ply_ref, once every game is read
    std::vector<std::optional<bool>> is_crawford_;
    const bool v1_;                            // a document without `ogxm` (J1)

    Error parse_mtch() {
        Mtch& m = f_.mtch.emplace();
        if (Error e = record_of(root_, &m, {"rules", "score_start", "score_final", "result", "source"}); e != Error::OK)
            return e;
        uint32_t rules = 0;
        bool any = false;
        const std::pair<const char*, uint32_t> bits[] = {{"crawford", Rules_crawford},
                                                         {"jacoby", Rules_jacoby},
                                                         {"beavers", Rules_beavers},
                                                         {"raccoons", Rules_raccoons},
                                                         {"auto_doubles", Rules_auto_doubles}};
        for (const auto& [key, bit] : bits)
            if (const json* j = member(root_, key); j && j->is_boolean()) {
                any = true;
                if (j->get<bool>()) rules |= 1u << bit;
            }
        if (const json* u = member(root_, "rules_unknown"); u && u->is_array())
            for (const json& b : *u)
                if (const auto bit = u32_of(b); bit && *bit < 32) {
                    any = true;
                    rules |= 1u << *bit;
                }
        if (any) m.rules = rules;
        m.score_start = score_pair("white_score_start", "black_score_start");
        if (m.score_start && (*m.score_start)[0] == 0 && (*m.score_start)[1] == 0) m.score_start.reset();
        m.score_final = score_pair("white_score", "black_score");
        if (const json* r = member(root_, "result")) {
            const auto v = u32_of(*r);
            if (v && *v) m.result = *v;
        }
        if (const json* s = member(root_, "source")) m.source = u32_of(*s);
        edit_timestamp(root_, &m.started_at);
        return Error::OK;
    }

    std::optional<ScorePair> score_pair(const char* white, const char* black) const {
        const json* w = member(root_, white);
        const json* b = member(root_, black);
        if (!w && !b) return std::nullopt;
        return ScorePair{w ? u32_of(*w).value_or(0) : 0, b ? u32_of(*b).value_or(0) : 0};
    }

    Error parse_games() {
        const json* games = member(root_, "games");
        if (!games) return Error::OK;
        if (!games->is_array()) return Error::JSON;
        if (games->size() > MAX_GAMES) return Error::LIMIT;
        for (const json& gj : *games) {
            if (!gj.is_object()) return Error::JSON;
            GameSection& g = f_.games.emplace_back();
            if (Error e = record_of(gj, &g.record, {"winner", "is_last_game"}); e != Error::OK) return e;
            if (const json* w = member(gj, "winner")) {
                const auto v = u32_of(*w);
                if (v && *v != 255) g.record.winner = *v;
            }
            if (const json* l = member(gj, "is_lastgame")) g.record.is_last_game = l->is_boolean() && l->get<bool>();
            const json* c = member(gj, "is_crawford");
            is_crawford_.push_back(c && c->is_boolean() ? std::optional<bool>(c->get<bool>()) : std::nullopt);
            const json* plies = member(gj, "plies");
            if (!plies) continue;
            if (!plies->is_array()) return Error::JSON;
            if (plies->size() > MAX_PLIES_PER_GAME) return Error::LIMIT;
            for (const json& pj : *plies) {
                if (!pj.is_object()) return Error::JSON;
                PlyRecord& p = g.plies.emplace_back();
                if (Error e = parse_ply(pj, &p); e != Error::OK) return e;
                plies_.push_back({real_action(p), p.head.seat});
                ply_objs_.push_back(&pj);
                ply_pos_.emplace_back(f_.games.size() - 1, g.plies.size() - 1);
            }
        }
        if (plies_.size() > MAX_TOTAL_PLIES) return Error::LIMIT;
        return Error::OK;
    }

    Error parse_ply(const json& pj, PlyRecord* p) {
        const json* aj = member(pj, "action_id");
        const auto action = aj ? u32_of(*aj) : std::optional<uint32_t>(Action_null);
        if (!action) return Error::VALUE;
        if (v1_ && *action > Action_set_position) return Error::VALUE;  // past v1's last action
        Extras x;
        if (Error e = record_of(pj, &x, {"dice", "steps", "action_ext"}); e != Error::OK) return e;
        if (*action >= Action_escape) {
            p->head.action = Action_escape;
            x.action_ext = *action;
        } else {
            p->head.action = *action;
        }
        const json* color = member(pj, "color");
        p->head.seat = is_marker(*action) ? 0 : (color && u32_of(*color) == 1u ? Seat_white : Seat_black);
        if (const json* moves = member(pj, "moves")) {
            Steps steps;
            if (!steps_of(*moves, &steps, v1_ ? std::optional<uint32_t>(0) : std::nullopt)) return Error::VALUE;
            if (is_dice_action(*action)) p->head.steps = std::move(steps);
            else if (!steps.empty()) x.steps = std::move(steps);
        }
        if (!is_dice_action(*action)) {
            auto die = [&](const char* key) {
                const json* d = member(pj, key);
                const uint32_t v = d ? u32_of(*d).value_or(0) : 0;
                return v >= 1 && v <= 6 ? static_cast<uint8_t>(v) : uint8_t{0};
            };
            const uint8_t a = die("d1"), b = die("d2");
            if (a && b) x.dice = Dice{a, b};
            // v1 records a corrected play's dice only where it was illegal; set
            // here, before any analysis is placed on the ply (7).
            if (v1_ && *action == Action_set_position && x.dice) x.illegal = true;
        }
        const bool any = x.dice || x.resign_value || x.cube_value || x.illegal || x.settle_value || x.steps ||
                         x.board || x.action_ext || x.cube_owner || !x.ext.empty();
        if (any) p->extras = std::move(x);
        return Error::OK;
    }

    // ------------------------------------------------------------------ blocks

    Error parse_blocks() {
        const json* multi = member(root_, "analyses_info");
        const json* single = member(root_, "analysis_info");
        std::vector<const json*> infos;
        if (multi && multi->is_array()) {
            for (const json& i : *multi) infos.push_back(&i);
        } else if (single && single->is_object()) {
            infos.push_back(single);
        }
        if (infos.size() > MAX_ANALYSES) return Error::LIMIT;
        for (size_t i = 0; i < infos.size(); ++i)
            if (Error e = parse_info(*infos[i], i); e != Error::OK) return e;
        const bool multi_mode = multi && multi->is_array();
        if (f_.mtch) return parse_ply_analyses(multi_mode);
        for (size_t i = 0; i < infos.size(); ++i)
            if (Error e = parse_decision_entries(*infos[i], i); e != Error::OK) return e;
        return Error::OK;
    }

    Error parse_info(const json& info, size_t index) {
        if (!info.is_object()) return Error::JSON;
        AnalysisBlock& b = f_.analyses.emplace_back();
        Anal& an = b.anal;
        if (Error e = record_of(info, &an, {"analysis_id", "level"}); e != Error::OK) return e;
        const json* id = member(info, "analysis_id");
        const auto parsed = id && !v1_ ? uuid_of(*id) : std::nullopt;
        an.analysis_id = parsed ? *parsed : derived_block_id(doc_, index);
        Level level;
        if (Error e = resolved_level_of(info, Level{}, &level); e != Error::OK) return e;
        edit_ply(info, &level.checker_ply);
        if (!level_empty(level)) an.level = level;
        edit_timestamp(info, &an.started_at);
        if (const json* s = member(info, "signature"); s && s->is_object()) {
            Sign& sign = b.sign.emplace();
            if (Error e = record_of(*s, &sign); e != Error::OK) return e;
        }
        return Error::OK;
    }

    Error parse_ply_analyses(bool multi_mode) {
        for (const auto& [gi, pi] : ply_pos_) {
            const std::vector<PlyRecord>& plies = f_.games[gi].plies;
            modifiers_.push_back(ply_modifier(plies[pi], pi + 1 < plies.size() ? &plies[pi + 1] : nullptr));
        }
        for (uint32_t ref = 0; ref < ply_objs_.size(); ++ref) {
            const json& pj = *ply_objs_[ref];
            if (multi_mode) {
                const json* all = member(pj, "analyses");
                if (!all || !all->is_array()) continue;
                for (const json& aj : *all) {
                    if (!aj.is_object()) return Error::JSON;
                    const json* idx = member(aj, "analysis_index");
                    const auto bi = idx ? u32_of(*idx) : std::optional<uint32_t>(0);
                    if (!bi || *bi >= f_.analyses.size()) return Error::JSON;
                    if (Error e = parse_ply_analysis(aj, *bi, ref); e != Error::OK) return e;
                }
            } else if (const json* aj = member(pj, "analysis"); aj && aj->is_object()) {
                if (f_.analyses.empty()) f_.analyses.emplace_back().anal.analysis_id = derived_block_id(doc_, 0);
                if (Error e = parse_ply_analysis(*aj, 0, ref); e != Error::OK) return e;
            }
        }
        return Error::OK;
    }

    Level block_level(size_t bi) const { return resolve_level(Level{}, f_.analyses[bi].anal.level); }

    DecisionRecord& add(size_t bi, uint32_t ref, uint32_t kind) {
        DecisionRecord& d = f_.analyses[bi].decisions.emplace_back();
        d.ply_ref = ref;
        d.kind = kind;
        return d;
    }

    Error parse_ply_analysis(const json& obj, size_t bi, uint32_t ref) {
        const uint32_t action = plies_[ref].action;
        const PlyModifier mod = modifiers_[ref];
        if (!v1_)  // J1: a v1 document's stray keys are ignored, as v1's reader did
            if (Error e = check_placement_keys(obj, action, mod); e != Error::OK) return e;
        const Level block = block_level(bi);
        if (placement(action, mod, DecisionKind_checker) && has_record_keys<Checker>(obj)) {
            Checker c;
            if (Error e = parse_checker(obj, block, &c); e != Error::OK) return e;
            add(bi, ref, DecisionKind_checker).checker = std::move(c);
        }
        if (const PlacementRow* r = placement(action, mod, DecisionKind_cube)) {
            const json* cd = *r->json ? member(obj, r->json) : nullptr;
            const json* md = *r->json ? member(obj, "missed_double") : nullptr;
            Cube c;
            if ((cd && cd->is_object()) || (md && md->is_object())) {
                if (Error e = parse_checker_ply_cube(obj, cd, md, block, &c); e != Error::OK) return e;
                add(bi, ref, DecisionKind_cube).cube = std::move(c);
            } else if (!*r->json && has_record_keys<Cube>(obj, {"should_double"})) {
                if (Error e = parse_cube(obj, block, &c); e != Error::OK) return e;
                add(bi, ref, DecisionKind_cube).cube = std::move(c);
            }
        }
        if (placement(action, mod, DecisionKind_resign) && has_record_keys<Resign>(obj)) {
            Resign r;
            if (Error e = parse_resign(obj, block, &r); e != Error::OK) return e;
            add(bi, ref, DecisionKind_resign).resign = std::move(r);
        }
        if (const PlacementRow* r = placement(action, mod, DecisionKind_roll)) {
            if (const json* rj = member(obj, r->json); rj && rj->is_object()) {
                Roll roll;
                if (Error e = parse_roll(*rj, block, &roll); e != Error::OK) return e;
                add(bi, ref, DecisionKind_roll).roll = std::move(roll);
            }
        }
        return parse_unknown(obj, bi, ref);
    }

    Error parse_decision_entries(const json& info, size_t bi) {
        const json* entries = member(info, "decisions");
        if (!entries) return Error::OK;
        if (!entries->is_array()) return Error::JSON;
        const Level block = block_level(bi);
        for (const json& e : *entries) {
            const json* r = member(e, "ply_ref");
            const auto ref = r ? u32_of(*r) : std::nullopt;
            if (!ref) return Error::JSON;
            if (const json* c = member(e, "checker"); c && c->is_object()) {
                Checker k;
                if (Error err = parse_checker(*c, block, &k); err != Error::OK) return err;
                add(bi, *ref, DecisionKind_checker).checker = std::move(k);
            }
            if (const json* c = member(e, "cube"); c && c->is_object()) {
                Cube k;
                if (Error err = parse_cube(*c, block, &k); err != Error::OK) return err;
                add(bi, *ref, DecisionKind_cube).cube = std::move(k);
            }
            if (const json* c = member(e, "resign"); c && c->is_object()) {
                Resign k;
                if (Error err = parse_resign(*c, block, &k); err != Error::OK) return err;
                add(bi, *ref, DecisionKind_resign).resign = std::move(k);
            }
            if (const json* c = member(e, "roll"); c && c->is_object()) {
                Roll k;
                if (Error err = parse_roll(*c, block, &k); err != Error::OK) return err;
                add(bi, *ref, DecisionKind_roll).roll = std::move(k);
            }
            if (Error err = parse_unknown(e, bi, *ref); err != Error::OK) return err;
        }
        return Error::OK;
    }

    Error parse_unknown(const json& obj, size_t bi, uint32_t ref) {
        const json* u = member(obj, "unknown");
        if (!u) return Error::OK;
        if (!u->is_array()) return Error::JSON;
        for (const json& x : *u) {
            const json* k = member(x, "kind");
            const json* e = member(x, "_ext");
            const auto kind = k ? u32_of(*k) : std::nullopt;
            if (!kind || *kind <= DecisionKind_roll || !e) return Error::JSON;
            DecisionRecord& d = add(bi, ref, *kind);
            if (!ext_of(*e, &d.unknown)) return Error::JSON;
        }
        return Error::OK;
    }

    // A decision tier's level: the one it states, or its parent's; then a v1
    // `ply` edit to `field`; then the override that resolves to it.
    template <class T>
    Error tier_level(const json& obj, const Level& parent, std::optional<uint32_t> Level::*field, T* rec) {
        Level resolved;
        if (Error e = resolved_level_of(obj, parent, &resolved); e != Error::OK) return e;
        edit_ply(obj, &(resolved.*field));
        return override_of(parent, resolved, &rec->level);
    }

    Error parse_checker(const json& obj, const Level& block, Checker* c) {
        if (Error e = record_of(obj, c, {"alternatives", "best_equity", "equity_loss", "level", "rollouts_done",
                                         "deep_searched"});
            e != Error::OK)
            return e;
        if (Error e = tier_level(obj, block, &Level::checker_ply, c); e != Error::OK) return e;
        const Level decision = resolve_level(block, c->level);
        if (const json* alts = member(obj, "alternatives"); alts && alts->is_array() && !alts->empty()) {
            if (alts->size() > MAX_ALTS_PER_DECISION) return Error::LIMIT;
            std::vector<Alternative>& out = c->alternatives.emplace();
            for (const json& aj : *alts) {
                Alternative a;
                if (Error e = parse_alternative(aj, decision, &a); e != Error::OK) return e;
                out.push_back(std::move(a));
            }
        }
        // R1: stored only where the list does not give it back. A value the list
        // does give back is never stored, even one that disagrees with it: a
        // producer rounding the difference and the two equities separately is
        // one unit out, and storing that would be a record R1 refuses.
        std::optional<int64_t> best;
        if (const json* b = member(obj, "best_equity")) best = fixed_of(*b, EQUITY_SCALE);
        const std::optional<int64_t> best_derived =
            c->alternatives ? std::optional<int64_t>(c->alternatives->front().equity) : std::nullopt;
        if (best && !best_derived && *best >= INT32_MIN && *best <= INT32_MAX)
            c->best_equity = static_cast<int32_t>(*best);
        const std::optional<int64_t> best_eff = c->best_equity ? std::optional<int64_t>(*c->best_equity) : best_derived;
        std::optional<int64_t> loss_derived;
        if (c->alternatives && best_eff)
            for (const Alternative& a : *c->alternatives)
                if (a.is_played) {
                    loss_derived = std::max<int64_t>(0, *best_eff - a.equity);
                    break;
                }
        if (const json* l = member(obj, "equity_loss")) {
            const auto loss = fixed_of(*l, EQUITY_SCALE);
            if (loss) {
                const int64_t v = std::clamp<int64_t>(*loss, 0, 0xFFFFFFFFll);
                if (!loss_derived) c->equity_loss = static_cast<uint32_t>(v);
            }
        }
        if (c->alternatives_total) {
            if (const json* r = member(obj, "rollouts_done")) c->rollouts_done = u32_of(*r);
            if (const json* d = member(obj, "deep_searched")) c->deep_searched = u32_of(*d);
        }
        return Error::OK;
    }

    Error parse_alternative(const json& aj, const Level& decision, Alternative* a) {
        if (Error e = record_of(aj, a, {"level", "is_played"}); e != Error::OK) return e;
        const json* p = member(aj, "is_played");
        a->is_played = p && p->is_boolean() && p->get<bool>();
        Level resolved;
        if (Error e = resolved_level_of(aj, decision, &resolved); e != Error::OK) return e;
        edit_ply(aj, &resolved.checker_ply);
        // Rolled out under the decision's own rollout where it has one.
        if (const json* r = member(aj, "rolled_out"); r && r->is_boolean() && r->get<bool>() != resolved.rollout.has_value()) {
            if (r->get<bool>()) resolved.rollout = decision.rollout ? *decision.rollout : Rollout{};
            else resolved.rollout.reset();
        }
        return override_of(decision, resolved, &a->level);
    }

    Error parse_cube(const json& obj, const Level& block, Cube* c) {
        if (Error e = record_of(obj, c, {"verdict", "level"}); e != Error::OK) return e;
        // An unrecognised spelling reads as no double, as it did in v1: a cube
        // nobody can name must not become one the player is told they missed.
        // `should_double` is v1's spelling of the same verdict, read where a
        // v1-era producer wrote it instead.
        const json* s = member(obj, "should_double");
        if (const json* v = member(obj, "correct_action"))
            c->verdict = enum_of(*v, "Verdict").value_or(Verdict_no_double);
        else if (s && s->is_boolean())
            c->verdict = s->get<bool>() ? Verdict_double : Verdict_no_double;
        else
            c->verdict = Verdict_no_double;
        return tier_level(obj, block, &Level::cube_ply, c);
    }

    // A dice ply's cube decision is `cube_decision`. `missed_double` derives
    // from it, so where the two disagree `missed_double` was edited, and each
    // key it carries wins; in a document nobody edited they agree.
    Error parse_checker_ply_cube(const json& obj, const json* cd, const json* md, const Level& block, Cube* c) {
        json merged = cd && cd->is_object() ? *cd : json::object();
        if (md && md->is_object())
            for (const auto& item : md->items())
                if (!item.value().is_null()) merged[item.key()] = item.value();
        // v1 stamps a dice ply's cube with the depth its checker analysis states.
        if (const json* p = member(obj, "ply"); v1_ && p) merged["ply"] = *p;
        return parse_cube(merged, block, c);
    }

    Error parse_resign(const json& obj, const Level& block, Resign* r) {
        if (Error e = record_of(obj, r, {"level"}); e != Error::OK) return e;
        return tier_level(obj, block, &Level::cube_ply, r);
    }

    Error parse_roll(const json& obj, const Level& block, Roll* r) {
        if (Error e = record_of(obj, r, {"level"}); e != Error::OK) return e;
        Level resolved;
        if (Error e = resolved_level_of(obj, block, &resolved); e != Error::OK) return e;
        return override_of(block, resolved, &r->level);
    }

    // ------------------------------------------------------------ the rest

    void parse_clock_and_video() {
        if (const json* ci = member(root_, "clock_info"); ci && ci->is_object()) {
            Clock& c = f_.clock.emplace();
            auto get = [&](const char* k) {
                const json* v = member(*ci, k);
                return v ? u32_of(*v).value_or(0) : 0u;
            };
            c.reserve_ms = get("reserve_ms");
            c.delay_ms = get("delay_ms");
            c.increment_ms = get("increment_ms");
            c.start_timestamp = get("start_timestamp");
            c.flags = static_cast<uint8_t>(get("flags"));
            const json* rule = member(*ci, "rule");
            const auto rule_id = rule ? enum_of(*rule, "ClockRule") : std::nullopt;
            if (rule_id && *rule_id <= 0xFF) c.rule = static_cast<uint8_t>(*rule_id);
            if (const json* g = member(*ci, "grants"); g && g->is_array() && g->size() == 2)
                for (size_t s = 0; s < 2; ++s) c.grants[s] = static_cast<uint8_t>(u32_of((*g)[s]).value_or(0));
            // A.3: dense up to the last reading, a gap taking its predecessor's.
            size_t length = 0;
            for (size_t r = 0; r < ply_objs_.size(); ++r)
                if (member(*ply_objs_[r], "timestamp_ms")) length = r + 1;
            uint64_t prev = 0;
            for (size_t r = 0; r < length; ++r) {
                const json* t = member(*ply_objs_[r], "timestamp_ms");
                const auto v = t ? uint_of(*t) : std::nullopt;
                if (v) prev = *v;
                c.timestamps.push_back(prev);
            }
        }
        const json* vi = member(root_, "video_info");
        std::vector<VideoMark> marks;
        for (size_t r = 0; r < ply_objs_.size(); ++r) {
            const json& pj = *ply_objs_[r];
            const json* ms = member(pj, "video_ms");
            const auto video_ms = ms ? u32_of(*ms) : std::nullopt;
            if (!video_ms) continue;
            VideoMark m;
            m.game_index = static_cast<uint8_t>(std::min<size_t>(ply_pos_[r].first, 0xFF));
            m.ply_index = static_cast<uint16_t>(ply_pos_[r].second);
            m.video_ms = *video_ms;
            if (const json* w = member(pj, "wall_ms")) m.wall_ms = uint_of(*w);
            if (const json* b = member(pj, "behind_live_ms")) m.behind_live_ms = u32_of(*b);
            if (const json* h = member(pj, "video_hand_anchored")) m.hand_anchored = h->is_boolean() && h->get<bool>();
            if (ply_pos_[r].first <= 0xFF) marks.push_back(m);
        }
        if ((vi && vi->is_object()) || !marks.empty()) {
            Video& v = f_.video.emplace();
            if (vi && vi->is_object()) {
                if (const json* u = member(*vi, "url"); u && u->is_string()) v.url = u->get<std::string>();
                if (const json* k = member(*vi, "kind")) v.kind = static_cast<uint8_t>(enum_of(*k, "VideoKind").value_or(0));
                if (const json* l = member(*vi, "is_live")) v.is_live = l->is_boolean() && l->get<bool>();
                if (const json* o = member(*vi, "offset_ms"); o && o->is_number_integer()) {
                    const int64_t off = o->get<int64_t>();
                    if (off >= INT32_MIN && off <= INT32_MAX) v.offset_ms = static_cast<int32_t>(off);
                }
            }
            v.marks = std::move(marks);
        }
    }

    Error parse_ancillary() {
        if (const json* a = member(root_, "annotations")) {
            if (!a->is_array()) return Error::JSON;
            std::vector<Anno>& out = f_.annotations.emplace();
            for (const json& x : *a) {
                Anno anno;
                if (Error e = record_of(x, &anno); e != Error::OK) return e;
                out.push_back(std::move(anno));
            }
        }
        if (const json* a = member(root_, "match_signatures")) {
            if (!a->is_array()) return Error::JSON;
            for (const json& x : *a) {
                Msig m;
                if (Error e = record_of(x, &m); e != Error::OK) return e;
                f_.match_signatures.push_back(std::move(m));
            }
        }
        if (const json* c = member(root_, "checksum")) {
            const auto algorithm = enum_of(*c, "ChecksumAlgorithm");
            if (!algorithm) return Error::JSON;
            f_.checksum.emplace().algorithm = *algorithm;
        }
        if (const json* s = member(root_, "_sections")) {
            if (!s->is_array()) return Error::JSON;
            for (const json& x : *s) {
                const json* i = member(x, "index");
                const json* t = member(x, "type");
                const json* b = member(x, "bytes");
                const auto index = i ? u32_of(*i) : std::nullopt;
                if (!index || !t || !t->is_string() || t->get<std::string>().size() != 4 || !b || !b->is_string())
                    return Error::JSON;
                UnknownSection u;
                u.index = *index;
                const std::string type = t->get<std::string>();
                std::copy(type.begin(), type.end(), u.type.begin());
                if (!json_util::base64_decode_strict(b->get<std::string>(), &u.payload)) return Error::JSON;
                f_.unknown_sections.push_back(std::move(u));
            }
        }
        return Error::OK;
    }

    // `is_crawford` on a game the score makes the Crawford game says the match
    // follows the Crawford rule (7); a derived `result` is not stored (4).
    void apply_game_edits() {
        Mtch& m = *f_.mtch;
        const bool rule = m.rules.value_or(0) >> Rules_crawford & 1u;
        if (!rule && m.match_length > 0) {
            Mtch trial = m;
            trial.rules = m.rules.value_or(0) | 1u << Rules_crawford;
            File probe;
            probe.mtch = trial;
            probe.games = f_.games;
            const ScoreWalk w = walk_scores(probe);
            for (size_t gi = 0; gi < is_crawford_.size(); ++gi)
                if (is_crawford_[gi].value_or(false) && w.crawford[gi]) {
                    m.rules = *trial.rules;
                    break;
                }
        }
        if (m.result && decided_result(m, walk_scores(f_))) m.result.reset();
    }
};

}  // namespace

std::string to_json(const File& f) { return Document(f).dump(); }

Error from_json(const char* data, size_t len, File* out) {
    *out = File{};
    try {
        const json root = json::parse(data, data + len);
        if (!root.is_object()) return Error::JSON;
        return Parser(root, out).run();
    } catch (...) {
        return Error::JSON;
    }
}

}  // namespace v2
}  // namespace ogxm
