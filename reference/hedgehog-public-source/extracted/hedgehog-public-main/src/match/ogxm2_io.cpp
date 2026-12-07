// OGXM v2 container and section codec (docs/documentation/OGXM_FORMAT_SPEC.md 2, 4-8).
//
// load() is three passes: the container (header, section walk, order, CRITICAL
// bits, shape, CSUM), the sections into the model, and the model's own rules
// (ogxm2_validate.cpp). save() encodes and then loads its own output, so it can
// never emit a file load() rejects (I6).

#include "ogxm2_io.hpp"
#include "ogxm2_record.hpp"
#include "ogxm2_timing.hpp"
#include "ogxm2_validate.hpp"
#include "ogxm2_wire.hpp"
#include "../lib/checksum.hpp"

#include <algorithm>
#include <cstring>

namespace ogxm {
namespace v2 {

const char* error_name(Error e) {
    switch (e) {
        case Error::OK: return "ok";
        case Error::TRUNCATED: return "truncated";
        case Error::MAGIC: return "magic";
        case Error::VERSION: return "version";
        case Error::FILE_SIZE: return "file size";
        case Error::END_MARKER: return "end marker";
        case Error::SECTION_HEADER: return "section header";
        case Error::SECTION_ORDER: return "section order";
        case Error::SECTION_CRITICAL: return "section critical bit";
        case Error::SHAPE: return "file shape";
        case Error::LIMIT: return "limit";
        case Error::VARINT: return "varint";
        case Error::FRAMING: return "record framing";
        case Error::STRING: return "string";
        case Error::VALUE: return "value out of range";
        case Error::DEFAULT: return "default or empty list written";
        case Error::ACTION: return "action";
        case Error::EXTRAS: return "extras";
        case Error::MARKER_SEAT: return "marker seat";
        case Error::TURN: return "turn order";
        case Error::CUBE: return "cube";
        case Error::RESIGN: return "resignation";
        case Error::GAME: return "game record";
        case Error::SCORE: return "score";
        case Error::RESULT: return "result";
        case Error::CONTEXT: return "match context";
        case Error::DERIVED: return "derivable value stored";
        case Error::LEVEL: return "level";
        case Error::ALTERNATIVES: return "alternatives";
        case Error::PLACEMENT: return "decision placement";
        case Error::PLY_REF: return "ply_ref";
        case Error::VERDICT: return "cube verdict";
        case Error::PRODUCER_REF: return "producer_ref";
        case Error::ANALYSIS_ID: return "analysis_id";
        case Error::MATCH_DIGEST: return "match digest";
        case Error::SIGNATURE: return "signature";
        case Error::ANNOTATION: return "annotation";
        case Error::DRAWING: return "drawing";
        case Error::CHECKSUM: return "checksum";
        case Error::CLOCK: return "clock";
        case Error::VIDEO: return "video";
        case Error::JSON: return "json";
        case Error::MET: return "match equity table";
    }
    return "unknown";
}

namespace {

constexpr size_t FILE_HEADER = 16;
constexpr size_t SECTION_HEADER = 9;
constexpr size_t END_MARKER = 4;
constexpr char MAGIC[4] = {'O', 'G', 'X', 'M'};
constexpr char END[4] = {'E', 'N', 'D', '!'};

enum class Sec { MTCH, GAME, ANAL, DECS, SIGN, CLCK, VIDO, ANNO, MSIG, CSUM, CHKP, UNKNOWN };

Sec section_of(const char* t) {
    static const struct { const char* name; Sec sec; } TABLE[] = {
        {"MTCH", Sec::MTCH}, {"GAME", Sec::GAME}, {"ANAL", Sec::ANAL}, {"DECS", Sec::DECS},
        {"SIGN", Sec::SIGN}, {"CLCK", Sec::CLCK}, {"VIDO", Sec::VIDO}, {"ANNO", Sec::ANNO},
        {"MSIG", Sec::MSIG}, {"CSUM", Sec::CSUM}, {"CHKP", Sec::CHKP},
    };
    for (const auto& e : TABLE)
        if (!memcmp(t, e.name, 4)) return e.sec;
    return Sec::UNKNOWN;
}

struct RawSection {
    std::array<char, 4> type{};
    Sec sec = Sec::UNKNOWN;
    bool critical = false;
    size_t header_offset = 0;
    const uint8_t* payload = nullptr;
    uint32_t size = 0;
};

struct Container {
    uint16_t version_major = 0, version_minor = 0, min_reader_major = 0, min_reader_minor = 0;
    std::vector<RawSection> sections;
    bool analysis_shape = false;
};

Digest sha256(const std::vector<std::pair<const uint8_t*, size_t>>& parts) {
    picosha2::hash256_one_by_one h;
    for (const auto& p : parts) h.process(p.first, p.first + p.second);
    h.finish();
    Digest d{};
    h.get_hash_bytes(d.begin(), d.end());
    return d;
}

uint32_t crc32(const uint8_t* data, size_t size) {
    return ogx::crc32_update(0xFFFFFFFFu, data, size) ^ 0xFFFFFFFFu;
}

// The CSUM digest of a known algorithm over [data, data + size), or empty.
Bytes checksum_of(uint32_t algorithm, const uint8_t* data, size_t size) {
    if (algorithm == schema::ChecksumAlgorithm_crc32) {
        Writer w;
        w.u32(crc32(data, size));
        return w.out;
    }
    if (algorithm == schema::ChecksumAlgorithm_sha256) {
        const Digest d = sha256({{data, size}});
        return Bytes(d.begin(), d.end());
    }
    return {};
}

template <class T> Error one_record(const RawSection& s, T* rec) {
    Reader r(s.payload, s.size);
    read_record(r, *rec);
    if (r.ok() && !r.at_end()) return Error::FRAMING;
    return r.error;
}

// The section-order state machine of 2.4.
Error check_order(const std::vector<RawSection>& sections) {
    enum Phase { START, MATCH, GAMES, BLOCKS, AUX, MSIGS, DONE };
    Phase phase = START;
    bool mtch = false, clck = false, vido = false, anno = false;
    bool want_decs = false, sign_ok = false;
    size_t msigs = 0, games = 0, blocks = 0;
    for (const RawSection& s : sections) {
        if (phase == DONE) return Error::SECTION_ORDER;
        if (want_decs && s.sec != Sec::DECS) return Error::SECTION_ORDER;
        const bool was_sign_ok = sign_ok;
        sign_ok = false;
        switch (s.sec) {
            case Sec::MTCH:
                if (mtch || phase != START) return Error::SECTION_ORDER;
                mtch = true;
                phase = MATCH;
                break;
            case Sec::GAME:
                if (!mtch || phase > GAMES) return Error::SECTION_ORDER;
                if (++games > schema::MAX_GAMES) return Error::LIMIT;
                phase = GAMES;
                break;
            case Sec::ANAL:
                if (phase > BLOCKS) return Error::SECTION_ORDER;
                if (++blocks > schema::MAX_ANALYSES) return Error::LIMIT;
                want_decs = true;
                phase = BLOCKS;
                break;
            case Sec::DECS:
                if (!want_decs) return Error::SECTION_ORDER;
                want_decs = false;
                sign_ok = true;
                break;
            case Sec::SIGN:
                if (!was_sign_ok) return Error::SECTION_ORDER;
                break;
            case Sec::CLCK:
                if (clck || vido || phase > AUX) return Error::SECTION_ORDER;
                clck = true;
                phase = AUX;
                break;
            case Sec::VIDO:
                if (vido || phase > AUX) return Error::SECTION_ORDER;
                vido = true;
                phase = AUX;
                break;
            case Sec::ANNO:
                if (anno || phase > AUX) return Error::SECTION_ORDER;
                anno = true;
                phase = AUX;
                break;
            case Sec::MSIG:
                if (phase > MSIGS) return Error::SECTION_ORDER;
                if (++msigs > schema::MAX_MATCH_SIGNATURES) return Error::LIMIT;
                phase = MSIGS;
                break;
            case Sec::CSUM:
                phase = DONE;
                break;
            case Sec::CHKP:
                return Error::SECTION_ORDER;
            case Sec::UNKNOWN:
                if (s.critical) return Error::SECTION_CRITICAL;
                break;
        }
    }
    if (want_decs) return Error::SECTION_ORDER;
    if (msigs && (!mtch || !games)) return Error::SECTION_ORDER;
    return Error::OK;
}

Error parse_container(const uint8_t* data, size_t size, Container* c) {
    if (size < FILE_HEADER + END_MARKER) return Error::TRUNCATED;
    if (memcmp(data, MAGIC, 4)) return Error::MAGIC;
    Reader h(data + 4, 12);
    c->version_major = h.u16();
    c->version_minor = h.u16();
    c->min_reader_major = h.u16();
    c->min_reader_minor = h.u16();
    const uint32_t file_size = h.u32();
    if (c->version_major < 2) return Error::VERSION;
    if (c->min_reader_major > READER_MAJOR ||
        (c->min_reader_major == READER_MAJOR && c->min_reader_minor > READER_MINOR))
        return Error::VERSION;
    if (file_size != size || file_size > schema::MAX_FILE_SIZE) return Error::FILE_SIZE;
    if (memcmp(data + size - END_MARKER, END, 4)) return Error::END_MARKER;

    size_t off = FILE_HEADER;
    const size_t body_end = size - END_MARKER;
    while (off < body_end) {
        if (body_end - off < SECTION_HEADER) return Error::TRUNCATED;
        if (c->sections.size() >= schema::MAX_SECTIONS) return Error::LIMIT;
        RawSection s;
        memcpy(s.type.data(), data + off, 4);
        Reader sh(data + off + 4, 5);
        s.size = sh.u32();
        const uint8_t flags = sh.u8();
        if (flags & 0xFE) return Error::SECTION_HEADER;
        if (s.size > schema::MAX_SECTION_SIZE) return Error::SECTION_HEADER;
        if (body_end - off - SECTION_HEADER < s.size) return Error::TRUNCATED;
        s.critical = flags & 1u;
        s.sec = section_of(s.type.data());
        s.header_offset = off;
        s.payload = data + off + SECTION_HEADER;
        c->sections.push_back(s);
        off += SECTION_HEADER + s.size;
    }
    if (Error e = check_order(c->sections); e != Error::OK) return e;

    bool has_mtch = false, has_anal = false;
    for (const RawSection& s : c->sections) {
        has_mtch |= s.sec == Sec::MTCH;
        has_anal |= s.sec == Sec::ANAL;
    }
    if (!has_mtch && !has_anal) return Error::SHAPE;
    c->analysis_shape = !has_mtch;
    for (const RawSection& s : c->sections) {
        const bool critical_by_rule = s.sec == Sec::MTCH || s.sec == Sec::GAME || s.sec == Sec::CSUM ||
                                      (c->analysis_shape && (s.sec == Sec::ANAL || s.sec == Sec::DECS));
        if (s.sec != Sec::UNKNOWN && s.critical != critical_by_rule) return Error::SECTION_CRITICAL;
        if (c->analysis_shape && (s.sec == Sec::CLCK || s.sec == Sec::VIDO || s.sec == Sec::MSIG))
            return Error::SHAPE;
    }

    if (!c->sections.empty() && c->sections.back().sec == Sec::CSUM) {
        const RawSection& s = c->sections.back();
        Csum csum;
        if (Error e = one_record(s, &csum); e != Error::OK) return e;
        const Bytes want = checksum_of(csum.algorithm, data, s.header_offset);
        const bool known = csum.algorithm == schema::ChecksumAlgorithm_crc32 ||
                           csum.algorithm == schema::ChecksumAlgorithm_sha256;
        if (known && csum.digest != want) return Error::CHECKSUM;
    }
    return Error::OK;
}

Digest match_digest_of(const Container& c) {
    std::vector<Bytes> lengths;
    std::vector<std::pair<const uint8_t*, size_t>> parts;
    for (const RawSection& s : c.sections) {
        if (s.sec != Sec::MTCH && s.sec != Sec::GAME) continue;
        Writer w;
        w.u32(s.size);
        lengths.push_back(w.out);
    }
    size_t k = 0;
    for (const RawSection& s : c.sections) {
        if (s.sec != Sec::MTCH && s.sec != Sec::GAME) continue;
        parts.push_back({lengths[k].data(), 4});
        parts.push_back({s.payload, s.size});
        ++k;
    }
    return sha256(parts);
}

// ---------------------------------------------------------------------------
// Plies (5.1)
// ---------------------------------------------------------------------------

uint32_t move_bytes(uint32_t action) {
    if (action >= schema::NUM_DICE_ACTIONS) return 0;
    const schema::DiceEntry& d = schema::DICE_TABLE[action];
    return d.d1 == d.d2 ? 4 : 2;
}

bool extras_empty(const Extras& x) {
    return !x.dice && !x.resign_value && !x.cube_value && !x.illegal && !x.settle_value && !x.steps && !x.board &&
           !x.action_ext && !x.cube_owner && x.ext.empty();
}

void read_ply(Reader& r, PlyRecord* ply) {
    const uint8_t b0 = r.u8();
    ply->head.action = b0 & 0x3Fu;
    ply->head.seat = (b0 >> 6) & 1u;
    const uint32_t mb = move_bytes(ply->head.action);
    for (uint32_t i = 0; i < mb && r.ok(); ++i) {
        const uint8_t b = r.u8();
        if (b == 0) break;
        if (!record_detail::step_ok(b)) return r.fail(Error::VALUE);
        ply->head.steps.push_back(record_detail::step_of(b));
    }
    if (!(b0 & 0x80u) || !r.ok()) return;
    Extras x;
    read_record(r, x);
    if (r.ok() && extras_empty(x)) return r.fail(Error::EXTRAS);
    ply->extras = std::move(x);
}

void write_ply(Writer& w, const PlyRecord& ply) {
    const uint32_t mb = move_bytes(ply.head.action);
    if (ply.head.action > 63 || ply.head.seat > 1 || ply.head.steps.size() > mb) w.error = Error::VALUE;
    w.u8(static_cast<uint8_t>((ply.head.action & 0x3Fu) | (ply.head.seat & 1u) << 6 | (ply.extras ? 0x80u : 0)));
    for (const Step& s : ply.head.steps) {
        if (!record_detail::step_valid(s)) w.error = Error::VALUE;
        w.u8(record_detail::step_byte(s));
    }
    if (ply.head.steps.size() < mb) w.u8(0);
    if (ply.extras) {
        if (extras_empty(*ply.extras)) w.error = Error::EXTRAS;
        write_record(w, *ply.extras);
    }
}

// ---------------------------------------------------------------------------
// DECS (7)
// ---------------------------------------------------------------------------

void read_decision(Reader& r, DecisionRecord* d) {
    const uint32_t len = r.v32();
    Reader body = r.take(len);
    if (!r.ok()) return;
    const uint64_t mask = body.v64();
    d->ply_ref = body.v32();
    d->kind = body.v32();
    if (!body.ok()) return r.fail(body.error);
    switch (d->kind) {
        case schema::DecisionKind_checker: read_body(body, mask, d->checker.emplace()); break;
        case schema::DecisionKind_cube: read_body(body, mask, d->cube.emplace()); break;
        case schema::DecisionKind_resign: read_body(body, mask, d->resign.emplace()); break;
        case schema::DecisionKind_roll: read_body(body, mask, d->roll.emplace()); break;
        default:
            d->unknown.mask = mask;
            d->unknown.bytes = body.bytes(body.left());
    }
    if (!body.ok()) r.fail(body.error);
}

template <class T> void write_kind(Writer& fields, uint64_t* mask, const std::optional<T>& rec) {
    if (rec) write_body(fields, *rec, mask);
    else fields.error = Error::PLACEMENT;
}

void write_decision(Writer& w, const DecisionRecord& d) {
    Writer fields;
    uint64_t mask = 0;
    switch (d.kind) {
        case schema::DecisionKind_checker: write_kind(fields, &mask, d.checker); break;
        case schema::DecisionKind_cube: write_kind(fields, &mask, d.cube); break;
        case schema::DecisionKind_resign: write_kind(fields, &mask, d.resign); break;
        case schema::DecisionKind_roll: write_kind(fields, &mask, d.roll); break;
        default:
            mask = d.unknown.mask;
            fields.bytes(d.unknown.bytes);
    }
    if (fields.error != Error::OK) w.error = fields.error;
    Writer head;
    head.varint(mask);
    head.varint(d.ply_ref);
    head.varint(d.kind);
    w.varint(head.out.size() + fields.out.size());
    w.bytes(head.out);
    w.bytes(fields.out);
}

// ---------------------------------------------------------------------------
// Sections into the model
// ---------------------------------------------------------------------------

Error decode(const Container& c, File* f) {
    f->version_major = c.version_major;
    f->version_minor = c.version_minor;
    f->min_reader_major = c.min_reader_major;
    f->min_reader_minor = c.min_reader_minor;
    size_t ply_count = 0;
    std::vector<size_t> plies_per_game;
    const RawSection* clck = nullptr;
    const RawSection* vido = nullptr;
    for (size_t i = 0; i < c.sections.size(); ++i) {
        const RawSection& s = c.sections[i];
        Reader r(s.payload, s.size);
        switch (s.sec) {
            case Sec::MTCH:
                if (Error e = one_record(s, &f->mtch.emplace()); e != Error::OK) return e;
                break;
            case Sec::GAME: {
                GameSection& g = f->games.emplace_back();
                read_record(r, g.record);
                while (r.ok() && !r.at_end()) {
                    if (g.plies.size() >= schema::MAX_PLIES_PER_GAME) return Error::LIMIT;
                    read_ply(r, &g.plies.emplace_back());
                }
                if (!r.ok()) return r.error;
                ply_count += g.plies.size();
                if (ply_count > schema::MAX_TOTAL_PLIES) return Error::LIMIT;
                plies_per_game.push_back(g.plies.size());
                break;
            }
            case Sec::ANAL:
                if (Error e = one_record(s, &f->analyses.emplace_back().anal); e != Error::OK) return e;
                break;
            case Sec::DECS: {
                auto& decisions = f->analyses.back().decisions;
                while (r.ok() && !r.at_end()) {
                    if (decisions.size() >= schema::MAX_DECISIONS) return Error::LIMIT;
                    read_decision(r, &decisions.emplace_back());
                }
                if (!r.ok()) return r.error;
                break;
            }
            case Sec::SIGN:
                if (Error e = one_record(s, &f->analyses.back().sign.emplace()); e != Error::OK) return e;
                break;
            case Sec::CLCK: clck = &s; break;
            case Sec::VIDO: vido = &s; break;
            case Sec::ANNO: {
                if (s.size > schema::MAX_ANNO_TOTAL) return Error::ANNOTATION;
                auto& annos = f->annotations.emplace();
                while (r.ok() && !r.at_end()) {
                    if (annos.size() >= schema::MAX_ANNOTATIONS) return Error::ANNOTATION;
                    read_record(r, annos.emplace_back());
                }
                if (!r.ok()) return r.error;
                break;
            }
            case Sec::MSIG:
                if (Error e = one_record(s, &f->match_signatures.emplace_back()); e != Error::OK) return e;
                break;
            case Sec::CSUM:
                if (Error e = one_record(s, &f->checksum.emplace()); e != Error::OK) return e;
                break;
            case Sec::CHKP:
                return Error::SECTION_ORDER;
            case Sec::UNKNOWN: {
                UnknownSection u;
                u.index = static_cast<uint32_t>(i);
                u.type = s.type;
                u.payload.assign(s.payload, s.payload + s.size);
                f->unknown_sections.push_back(std::move(u));
                break;
            }
        }
    }
    if (clck) f->clock = decode_clock(clck->payload, clck->size, ply_count);
    if (vido) f->video = decode_video(vido->payload, vido->size, plies_per_game);
    return Error::OK;
}

// ---------------------------------------------------------------------------
// The model into sections
// ---------------------------------------------------------------------------

struct OutSection {
    std::array<char, 4> type{};
    bool critical = false;
    Bytes payload;
};

OutSection section(const char* type, bool critical, Bytes payload) {
    OutSection s;
    memcpy(s.type.data(), type, 4);
    s.critical = critical;
    s.payload = std::move(payload);
    return s;
}

template <class T> Bytes record_bytes(const T& rec, Error* err) {
    Writer w;
    write_record(w, rec);
    if (w.error != Error::OK && *err == Error::OK) *err = w.error;
    return w.out;
}

// Where an unknown section goes back: its old position, but never inside an
// analysis block, and never at or after CSUM (JSON spec 8).
void insert_unknown(std::vector<OutSection>& out, const std::vector<UnknownSection>& unknown) {
    std::vector<UnknownSection> sorted = unknown;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const UnknownSection& a, const UnknownSection& b) { return a.index < b.index; });
    for (const UnknownSection& u : sorted) {
        size_t at = std::min<size_t>(u.index, out.size());
        auto is = [&](size_t k, const char* t) { return !memcmp(out[k].type.data(), t, 4); };
        while (at > 0 && at < out.size() && (is(at - 1, "ANAL") || (is(at - 1, "DECS") && is(at, "SIGN")))) ++at;
        OutSection s;
        s.type = u.type;
        s.payload = u.payload;
        out.insert(out.begin() + static_cast<long>(at), std::move(s));
    }
}

Error encode(const File& f, Bytes* out) {
    Error err = Error::OK;
    const bool analysis_shape = !f.mtch;
    std::vector<OutSection> secs;
    size_t ply_count = 0;
    std::vector<size_t> plies_per_game;
    if (f.mtch) secs.push_back(section("MTCH", true, record_bytes(*f.mtch, &err)));
    for (const GameSection& g : f.games) {
        Writer w;
        write_record(w, g.record);
        for (const PlyRecord& p : g.plies) write_ply(w, p);
        if (w.error != Error::OK && err == Error::OK) err = w.error;
        secs.push_back(section("GAME", true, std::move(w.out)));
        ply_count += g.plies.size();
        plies_per_game.push_back(g.plies.size());
    }
    for (const AnalysisBlock& b : f.analyses) {
        secs.push_back(section("ANAL", analysis_shape, record_bytes(b.anal, &err)));
        Writer w;
        for (const DecisionRecord& d : b.decisions) write_decision(w, d);
        if (w.error != Error::OK && err == Error::OK) err = w.error;
        secs.push_back(section("DECS", analysis_shape, std::move(w.out)));
        if (b.sign) secs.push_back(section("SIGN", false, record_bytes(*b.sign, &err)));
    }
    if (f.clock) {
        Bytes body;
        if (Error e = encode_clock(*f.clock, ply_count, &body); e != Error::OK) return e;
        secs.push_back(section("CLCK", false, std::move(body)));
    }
    if (f.video) {
        Bytes body;
        if (Error e = encode_video(*f.video, plies_per_game, &body); e != Error::OK) return e;
        secs.push_back(section("VIDO", false, std::move(body)));
    }
    if (f.annotations) {
        Writer w;
        for (const Anno& a : *f.annotations) write_record(w, a);
        if (w.error != Error::OK && err == Error::OK) err = w.error;
        secs.push_back(section("ANNO", false, std::move(w.out)));
    }
    for (const Msig& m : f.match_signatures) secs.push_back(section("MSIG", false, record_bytes(m, &err)));
    if (err != Error::OK) return err;
    insert_unknown(secs, f.unknown_sections);

    // CSUM's own size is known before its digest is: a known algorithm's
    // digest has a fixed length, and an unknown one's is carried as read.
    Csum csum;
    if (f.checksum) {
        csum = *f.checksum;
        if (csum.algorithm == schema::ChecksumAlgorithm_crc32) csum.digest.assign(4, 0);
        if (csum.algorithm == schema::ChecksumAlgorithm_sha256) csum.digest.assign(32, 0);
    }
    const Bytes csum_placeholder = f.checksum ? record_bytes(csum, &err) : Bytes{};
    size_t total = FILE_HEADER + END_MARKER;
    for (const OutSection& s : secs) total += SECTION_HEADER + s.payload.size();
    if (f.checksum) total += SECTION_HEADER + csum_placeholder.size();
    if (total > schema::MAX_FILE_SIZE) return Error::FILE_SIZE;

    Writer w;
    w.bytes(reinterpret_cast<const uint8_t*>(MAGIC), 4);
    w.u16(f.version_major);
    w.u16(written_minor(f));
    w.u16(f.min_reader_major);
    w.u16(written_min_reader_minor(f));
    w.u32(static_cast<uint32_t>(total));
    for (const OutSection& s : secs) {
        if (s.payload.size() > schema::MAX_SECTION_SIZE) return Error::SECTION_HEADER;
        w.bytes(reinterpret_cast<const uint8_t*>(s.type.data()), 4);
        w.u32(static_cast<uint32_t>(s.payload.size()));
        w.u8(s.critical ? 1 : 0);
        w.bytes(s.payload);
    }
    if (f.checksum) {
        const Bytes digest = checksum_of(csum.algorithm, w.out.data(), w.out.size());
        if (!digest.empty()) csum.digest = digest;
        const Bytes body = record_bytes(csum, &err);
        w.bytes(reinterpret_cast<const uint8_t*>("CSUM"), 4);
        w.u32(static_cast<uint32_t>(body.size()));
        w.u8(1);
        w.bytes(body);
    }
    w.bytes(reinterpret_cast<const uint8_t*>(END), 4);
    *out = std::move(w.out);
    return err;
}

}  // namespace

Error load(const uint8_t* data, size_t size, File* out) {
    Container c;
    if (Error e = parse_container(data, size, &c); e != Error::OK) return e;
    File f;
    if (Error e = decode(c, &f); e != Error::OK) return e;
    if (Error e = validate_file(f); e != Error::OK) return e;
    if (f.mtch) {
        const Digest md = match_digest_of(c);
        for (const AnalysisBlock& b : f.analyses)
            if (b.anal.match_digest && *b.anal.match_digest != md) return Error::MATCH_DIGEST;
    }
    *out = std::move(f);
    return Error::OK;
}

uint16_t written_minor(const File& f) {
    uint16_t minor = std::max<uint16_t>(f.version_minor, placement_minor(f));
    if (uses_additive_2_3(f)) minor = std::max<uint16_t>(minor, 3);
    if (ends_on_pending_double(f)) minor = std::max<uint16_t>(minor, 2);
    if (f.mtch) {
        const uint64_t v21_bits = ((uint64_t{1} << 26) - 1) & ~((uint64_t{1} << 12) - 1);  // MTCH context, 4.1
        Writer body;
        uint64_t mask = 0;
        write_body(body, *f.mtch, &mask);
        if (mask & v21_bits) minor = std::max<uint16_t>(minor, 1);
    }
    return minor;
}

uint16_t written_min_reader_minor(const File& f) {
    uint16_t minor = std::max<uint16_t>(f.min_reader_minor, placement_minor(f));
    if (ends_on_pending_double(f)) minor = std::max<uint16_t>(minor, 2);
    return minor;
}

Error save(const File& file, Bytes* out) {
    if (Error e = validate_for_write(file); e != Error::OK) return e;
    Bytes bytes;
    if (Error e = encode(file, &bytes); e != Error::OK) return e;
    File check;
    if (Error e = load(bytes.data(), bytes.size(), &check); e != Error::OK) return e;
    *out = std::move(bytes);
    return Error::OK;
}

Error match_digest(const uint8_t* data, size_t size, Digest* out) {
    Container c;
    if (Error e = parse_container(data, size, &c); e != Error::OK) return e;
    if (c.analysis_shape) return Error::SHAPE;
    *out = match_digest_of(c);
    return Error::OK;
}

Error analysis_signing_payload(const uint8_t* data, size_t size, size_t block, Bytes* out) {
    Container c;
    if (Error e = parse_container(data, size, &c); e != Error::OK) return e;
    const RawSection* anal = nullptr;
    const RawSection* decs = nullptr;
    size_t seen = 0;
    for (size_t i = 0; i < c.sections.size(); ++i) {
        if (c.sections[i].sec != Sec::ANAL) continue;
        if (seen++ == block) {
            anal = &c.sections[i];
            decs = &c.sections[i + 1];
            break;
        }
    }
    if (!anal) return Error::SIGNATURE;
    Digest md;
    if (c.analysis_shape) {
        Anal a;
        if (Error e = one_record(*anal, &a); e != Error::OK) return e;
        if (!a.match_digest) return Error::MATCH_DIGEST;
        md = *a.match_digest;
    } else {
        md = match_digest_of(c);
    }
    const Digest ad = sha256({{anal->payload, anal->size}, {decs->payload, decs->size}});
    static const char TAG[] = "OGXM-ANAL-SIG-v2";
    out->assign(TAG, TAG + 16);
    out->insert(out->end(), md.begin(), md.end());
    out->insert(out->end(), ad.begin(), ad.end());
    return Error::OK;
}

Error match_signing_payload(const uint8_t* data, size_t size, size_t msig, Bytes* out) {
    Container c;
    if (Error e = parse_container(data, size, &c); e != Error::OK) return e;
    if (c.analysis_shape) return Error::SHAPE;
    const RawSection* sig = nullptr;
    const RawSection* clck = nullptr;
    size_t seen = 0;
    for (const RawSection& s : c.sections) {
        if (s.sec == Sec::CLCK) clck = &s;
        if (s.sec == Sec::MSIG && seen++ == msig) sig = &s;
    }
    if (!sig) return Error::SIGNATURE;
    Msig m;
    if (Error e = one_record(*sig, &m); e != Error::OK) return e;
    const Digest md = match_digest_of(c);
    static const char TAG[] = "OGXM-MTCH-SIG-v2";
    out->assign(TAG, TAG + 16);
    out->insert(out->end(), md.begin(), md.end());
    if (m.covers && (*m.covers & (1u << schema::MatchSignatureCoverage_clck))) {
        if (!clck) return Error::SIGNATURE;
        const Digest cd = sha256({{clck->payload, clck->size}});
        out->insert(out->end(), cd.begin(), cd.end());
    }
    return Error::OK;
}

}  // namespace v2
}  // namespace ogxm
