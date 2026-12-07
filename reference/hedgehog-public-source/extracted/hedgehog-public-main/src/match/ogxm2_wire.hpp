#pragma once
// OGXM v2 wire primitives (docs/documentation/OGXM_FORMAT_SPEC.md 3.1, 3.3, 3.4): the
// little-endian fixed-width integers, the LEB128 varints and the string check
// every section codec is built from.
//
// A Reader never throws and never reads past its end: the first failure sets
// `error` and every later read returns zero, so a codec reads a whole record
// and tests once. The error is the first one, which is the one a test names.

#include "ogxm2_error.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ogxm {
namespace v2 {

struct Reader {
    const uint8_t* p = nullptr;
    const uint8_t* end = nullptr;
    Error error = Error::OK;

    Reader() = default;
    Reader(const uint8_t* data, size_t size) : p(data), end(data + size) {}

    bool ok() const { return error == Error::OK; }
    size_t left() const { return static_cast<size_t>(end - p); }
    bool at_end() const { return p == end; }

    void fail(Error e) {
        if (error == Error::OK) error = e;
        p = end;
    }

    bool need(size_t n) {
        if (!ok()) return false;
        if (left() < n) {
            fail(Error::TRUNCATED);
            return false;
        }
        return true;
    }

    uint8_t u8() {
        if (!need(1)) return 0;
        return *p++;
    }

    uint64_t fixed(size_t n) {
        if (!need(n)) return 0;
        uint64_t v = 0;
        for (size_t i = 0; i < n; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
        p += n;
        return v;
    }
    uint16_t u16() { return static_cast<uint16_t>(fixed(2)); }
    uint32_t u32() { return static_cast<uint32_t>(fixed(4)); }
    uint64_t u64() { return fixed(8); }

    // Unsigned LEB128 of at most `bits` bits (V1): overlong or overflowing
    // encodings are hard errors.
    uint64_t varint(int bits) {
        uint64_t v = 0;
        for (int shift = 0;; shift += 7) {
            if (shift >= bits) break;
            if (!need(1)) return 0;
            const uint8_t b = *p++;
            const uint64_t chunk = b & 0x7Fu;
            if (bits - shift < 7 && (chunk >> (bits - shift)) != 0) break;
            v |= chunk << shift;
            if (!(b & 0x80)) {
                if (shift > 0 && b == 0) break;
                return v;
            }
        }
        fail(Error::VARINT);
        return 0;
    }
    uint32_t v32() { return static_cast<uint32_t>(varint(32)); }
    uint64_t v64() { return varint(64); }

    std::vector<uint8_t> bytes(size_t n) {
        if (!need(n)) return {};
        std::vector<uint8_t> out(p, p + n);
        p += n;
        return out;
    }

    // A sub-reader over the next n bytes, which this reader then skips.
    Reader take(size_t n) {
        Reader sub;
        if (!need(n)) {
            sub.error = error;
            return sub;
        }
        sub.p = p;
        sub.end = p + n;
        p += n;
        return sub;
    }
};

// Encoding cannot fail, but a model can hold what no file may: the first such
// finding is kept in `error` and the writer refuses the file.
struct Writer {
    std::vector<uint8_t> out;
    Error error = Error::OK;

    void u8(uint8_t v) { out.push_back(v); }
    void fixed(uint64_t v, size_t n) {
        for (size_t i = 0; i < n; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    }
    void u16(uint16_t v) { fixed(v, 2); }
    void u32(uint32_t v) { fixed(v, 4); }
    void u64(uint64_t v) { fixed(v, 8); }
    void varint(uint64_t v) {
        do {
            uint8_t b = v & 0x7Fu;
            v >>= 7;
            if (v) b |= 0x80u;
            out.push_back(b);
        } while (v);
    }
    void bytes(const uint8_t* data, size_t n) { out.insert(out.end(), data, data + n); }
    void bytes(const std::vector<uint8_t>& b) { out.insert(out.end(), b.begin(), b.end()); }
};

// Strict UTF-8: no overlong forms, no surrogates, nothing above U+10FFFF.
inline bool valid_utf8(const uint8_t* s, size_t n) {
    size_t i = 0;
    while (i < n) {
        const uint8_t c = s[i];
        int len;
        uint32_t cp;
        if (c < 0x80) { ++i; continue; }
        if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; }
        else return false;
        if (i + len > n) return false;
        for (int k = 1; k < len; ++k) {
            if ((s[i + k] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (s[i + k] & 0x3F);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000)) return false;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += len;
    }
    return true;
}

inline bool valid_utf8(const std::string& s) {
    return valid_utf8(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

}  // namespace v2
}  // namespace ogxm
