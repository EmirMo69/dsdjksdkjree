#pragma once
// The generic OGXM v2 record codec (docs/documentation/OGXM_FORMAT_SPEC.md 3.2, 3.3): one
// reader and one writer for every length-prefixed record, driven by the
// schema's field rows through visit(). A record-specific rule (a default that
// must not be written, a field allowed on one action only) is not here; it is
// ogxm2_validate.cpp's, which sees the whole file.
//
// What is here is everything a field's Kind alone decides: its encoding, its
// range, that a count-prefixed list is never written empty (3.2), and the
// unknown run at the record's end, kept in `ext` (I7).

#include "ogxm2_types.hpp"
#include "ogxm2_wire.hpp"

#include <cstring>

namespace ogxm {
namespace v2 {

namespace record_detail {

inline uint32_t list_limit(const char* name) {
    if (!strcmp(name, "alternatives")) return schema::MAX_ALTS_PER_DECISION;
    if (!strcmp(name, "drawings")) return schema::MAX_DRAWINGS;
    if (!strcmp(name, "coverage")) return schema::MAX_COVERAGE;
    return 0xFFFFFFFFu;
}

constexpr uint32_t MWC_ONE = 1000000;  // a match winning chance of 1, in 1e-6 units

inline bool step_ok(uint8_t b) {
    const uint8_t from = b & 0x1F, pips = b >> 5;
    return from <= 25 && pips >= 1 && pips <= 6;
}

inline uint8_t step_byte(const Step& s) { return static_cast<uint8_t>(s.pips << 5 | s.from); }

inline bool step_valid(const Step& s) { return s.from <= 25 && s.pips >= 1 && s.pips <= 6; }

inline Step step_of(uint8_t b) { return Step{static_cast<uint8_t>(b & 0x1F), static_cast<uint8_t>(b >> 5)}; }

// The value type of a field member, optional or not.
template <class M> struct Inner { using type = M; };
template <class T> struct Inner<std::optional<T>> { using type = T; };

}  // namespace record_detail

template <class T> void read_body(Reader& r, uint64_t mask, T& rec);
template <class T> void write_body(Writer& w, const T& rec, uint64_t* mask);

// A record framed by 3.2: length, presence mask, fields.
template <class T> void read_record(Reader& r, T& rec) {
    const uint32_t len = r.v32();
    Reader body = r.take(len);
    if (!r.ok()) return;
    const uint64_t mask = body.v64();
    read_body(body, mask, rec);
    if (!body.ok()) r.fail(body.error);
}

template <class T> void write_record(Writer& w, const T& rec) {
    Writer body;
    uint64_t mask = 0;
    write_body(body, rec, &mask);
    if (body.error != Error::OK) w.error = body.error;
    Writer head;
    head.varint(mask);
    w.varint(head.out.size() + body.out.size());
    w.bytes(head.out);
    w.bytes(body.out);
}

namespace record_detail {

struct FieldReader {
    Reader& r;

    template <class V> void read_list(std::vector<V>& out, const char* name, bool allow_empty) {
        const uint32_t n = r.v32();
        if (!r.ok()) return;
        if (n == 0 && !allow_empty) return r.fail(Error::DEFAULT);
        if (n > list_limit(name) || n > r.left()) return r.fail(Error::LIMIT);
        out.resize(n);
        for (auto& v : out) {
            read_value(v, name);
            if (!r.ok()) return;
        }
    }

    void read_value(Ident& v, const char*) {
        if (r.need(16)) { memcpy(v.data(), r.p, 16); r.p += 16; }
    }
    template <class V> void read_value(V& v, const char*) { read_record(r, v); }

    template <Kind K, class M> void read(M& m, bool mandatory, const char* name) {
        if constexpr (K == Kind::FLAG) {
            m = true;
        } else if constexpr (K == Kind::VARINT || K == Kind::ENUM || K == Kind::BITS ||
                             K == Kind::DURATION || K == Kind::ACTION_EXT || K == Kind::RATING) {
            m = r.v32();
        } else if constexpr (K == Kind::INSTANT) {
            m = r.v64();
        } else if constexpr (K == Kind::U64) {
            m = r.u64();
        } else if constexpr (K == Kind::PROB) {
            const uint16_t v = r.u16();
            if (v > 10000) r.fail(Error::VALUE);
            m = v;
        } else if constexpr (K == Kind::PROBS) {
            Probs v{};
            for (auto& x : v) {
                x = r.u16();
                if (x > 10000) r.fail(Error::VALUE);
            }
            m = v;
        } else if constexpr (K == Kind::EQUITY) {
            m = static_cast<int32_t>(r.u32());
        } else if constexpr (K == Kind::EQUITY_LOSS) {
            m = r.u32();
        } else if constexpr (K == Kind::STRING) {
            const uint32_t n = r.v32();
            if (!r.ok()) return;
            if (n > schema::MAX_STRING) return r.fail(Error::STRING);
            const Bytes b = r.bytes(n);
            if (!r.ok()) return;
            if (!valid_utf8(b.data(), b.size())) return r.fail(Error::STRING);
            m = std::string(b.begin(), b.end());
        } else if constexpr (K == Kind::IDENT) {
            Ident v{};
            read_value(v, name);
            m = v;
        } else if constexpr (K == Kind::DIGEST) {
            Digest v{};
            if (r.need(32)) { memcpy(v.data(), r.p, 32); r.p += 32; }
            m = v;
        } else if constexpr (K == Kind::BOARD) {
            Board26 v{};
            if (r.need(26)) { memcpy(v.data(), r.p, 26); r.p += 26; }
            m = v;
        } else if constexpr (K == Kind::BYTES) {
            const uint32_t n = r.v32();
            if (!r.ok()) return;
            if (n > r.left()) return r.fail(Error::TRUNCATED);
            m = r.bytes(n);
        } else if constexpr (K == Kind::RECORD) {
            typename Inner<M>::type v{};
            read_record(r, v);
            m = std::move(v);
        } else if constexpr (K == Kind::RECORD_LIST || K == Kind::IDENT_LIST) {
            typename Inner<M>::type v;
            read_list(v, name, false);
            m = std::move(v);
        } else if constexpr (K == Kind::SCORE_PAIR) {
            ScorePair v{};
            v[0] = r.v32();
            v[1] = r.v32();
            m = v;
        } else if constexpr (K == Kind::PLY_LIST) {
            const uint32_t n = r.v32();
            if (!r.ok()) return;
            if (n > list_limit(name) || n > r.left()) return r.fail(Error::LIMIT);
            std::vector<uint32_t> v(n);
            uint64_t prev = 0;
            for (uint32_t i = 0; i < n; ++i) {
                const uint64_t d = r.v32();
                const uint64_t cur = i == 0 ? d : prev + d + 1;
                if (cur > 0xFFFFFFFFull) return r.fail(Error::VALUE);
                v[i] = static_cast<uint32_t>(cur);
                prev = cur;
            }
            m = std::move(v);
        } else if constexpr (K == Kind::MWC_LIST) {
            const uint32_t n = r.v32();
            if (!r.ok()) return;
            if (n == 0) return r.fail(Error::DEFAULT);
            if (n > r.left()) return r.fail(Error::LIMIT);
            std::vector<uint32_t> v(n);
            for (uint32_t& x : v) {
                x = r.v32();
                if (x > MWC_ONE) return r.fail(Error::VALUE);
            }
            m = std::move(v);
        } else if constexpr (K == Kind::STEPS) {
            const uint32_t n = r.v32();
            if (!r.ok()) return;
            if (n == 0 && !mandatory) return r.fail(Error::DEFAULT);
            if (n > r.left()) return r.fail(Error::TRUNCATED);
            Steps v(n);
            for (auto& s : v) {
                const uint8_t b = r.u8();
                if (!step_ok(b)) return r.fail(Error::VALUE);
                s = step_of(b);
            }
            m = std::move(v);
        } else if constexpr (K == Kind::DICE) {
            Dice v{};
            for (auto& d : v) {
                d = r.u8();
                if (d < 1 || d > 6) r.fail(Error::VALUE);
            }
            m = v;
        } else if constexpr (K == Kind::DRAWING_POINT) {
            const uint8_t v = r.u8();
            if (v > 27) r.fail(Error::DRAWING);
            m = v;
        } else {
            static_assert(K == Kind::ACTION || K == Kind::SEAT_BIT, "unhandled kind");
            r.fail(Error::FRAMING);  // ply fields live only in the table-framed ply
        }
    }

    template <class M, Kind K> void operator()(M& m, KindTag<K>, int bit, const char* name) {
        if (!r.ok()) return;
        if (bit < 0) return read<K>(m, true, name);
        if (!(mask >> bit & 1u)) return;
        read<K>(m, false, name);
    }

    uint64_t mask;
};

struct FieldWriter {
    Writer& w;
    uint64_t mask = 0;

    template <class V> void write_value(const V& v) { write_record(w, v); }
    void write_value(const Ident& v) { w.bytes(v.data(), v.size()); }

    template <Kind K, class V> void write(const V& v) {
        if constexpr (K == Kind::VARINT || K == Kind::ENUM || K == Kind::BITS || K == Kind::DURATION ||
                      K == Kind::ACTION_EXT || K == Kind::INSTANT || K == Kind::RATING) {
            w.varint(v);
        } else if constexpr (K == Kind::U64) {
            w.u64(v);
        } else if constexpr (K == Kind::PROB) {
            w.u16(v);
        } else if constexpr (K == Kind::PROBS) {
            for (uint16_t x : v) w.u16(x);
        } else if constexpr (K == Kind::EQUITY) {
            w.u32(static_cast<uint32_t>(v));
        } else if constexpr (K == Kind::EQUITY_LOSS) {
            w.u32(v);
        } else if constexpr (K == Kind::STRING) {
            w.varint(v.size());
            w.bytes(reinterpret_cast<const uint8_t*>(v.data()), v.size());
        } else if constexpr (K == Kind::IDENT || K == Kind::DIGEST) {
            w.bytes(v.data(), v.size());
        } else if constexpr (K == Kind::BOARD) {
            w.bytes(reinterpret_cast<const uint8_t*>(v.data()), v.size());
        } else if constexpr (K == Kind::BYTES) {
            w.varint(v.size());
            w.bytes(v);
        } else if constexpr (K == Kind::RECORD) {
            write_record(w, v);
        } else if constexpr (K == Kind::RECORD_LIST || K == Kind::IDENT_LIST) {
            w.varint(v.size());
            for (const auto& x : v) write_value(x);
        } else if constexpr (K == Kind::SCORE_PAIR) {
            w.varint(v[0]);
            w.varint(v[1]);
        } else if constexpr (K == Kind::PLY_LIST) {
            w.varint(v.size());
            for (size_t i = 0; i < v.size(); ++i) w.varint(i == 0 ? v[0] : v[i] - v[i - 1] - 1);
        } else if constexpr (K == Kind::MWC_LIST) {
            w.varint(v.size());
            for (uint32_t x : v) w.varint(x);
        } else if constexpr (K == Kind::STEPS) {
            w.varint(v.size());
            for (const Step& s : v) w.u8(step_byte(s));
        } else if constexpr (K == Kind::DICE) {
            w.u8(v[0]);
            w.u8(v[1]);
        } else if constexpr (K == Kind::DRAWING_POINT) {
            w.u8(v);
        }
    }

    template <class M, Kind K> void operator()(const M& m, KindTag<K>, int bit, const char*) {
        if constexpr (K == Kind::ACTION || K == Kind::SEAT_BIT) {
            return;  // the ply's own first byte, written by the ply codec
        } else if constexpr (K == Kind::FLAG) {
            if (m) mask |= uint64_t{1} << bit;
        } else if constexpr (!std::is_same_v<typename Inner<M>::type, M>) {
            if (!m) return;
            mask |= uint64_t{1} << bit;
            write<K>(*m);
        } else {
            write<K>(m);
        }
    }
};

}  // namespace record_detail

// The fields of a record after its length and mask: mandatory ones in order,
// then each present optional one, then the unknown run (3.2).
template <class T> void read_body(Reader& r, uint64_t mask, T& rec) {
    const int known = known_bits(&rec);
    record_detail::FieldReader fr{r, mask};
    visit(rec, fr);
    if (!r.ok()) return;
    const uint64_t unknown = known >= 64 ? 0 : mask >> known << known;
    if (unknown) {
        rec.ext.mask = unknown;
        rec.ext.bytes = r.bytes(r.left());
    } else if (!r.at_end()) {
        r.fail(Error::FRAMING);
    }
}

template <class T> void write_body(Writer& w, const T& rec, uint64_t* mask) {
    const int known = known_bits(&rec);
    const uint64_t known_mask = known >= 64 ? ~uint64_t{0} : (uint64_t{1} << known) - 1;
    if ((rec.ext.mask & known_mask) || (rec.ext.mask == 0 && !rec.ext.bytes.empty())) w.error = Error::FRAMING;
    record_detail::FieldWriter fw{w};
    visit(const_cast<T&>(rec), fw);  // FieldWriter only reads
    *mask = fw.mask | rec.ext.mask;
    w.bytes(rec.ext.bytes);
}

}  // namespace v2
}  // namespace ogxm
