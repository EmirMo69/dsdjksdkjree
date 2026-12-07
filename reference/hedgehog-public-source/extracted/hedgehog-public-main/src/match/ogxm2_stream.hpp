#pragma once
// OGXM streams (docs/documentation/OGXM_FORMAT_SPEC.md 2.6): zero or more
// complete v2 files back to back, with no stream header, index or padding.
//
// Three layers, each usable on its own:
//   - frame() and resync() work on a buffer the caller holds, which is what the
//     C API exposes (ogxm_bindings.cpp) and what a caller with its own I/O,
//     Python's iter_stream among them, drives.
//   - verify() is the standalone file's full validation (S1), plus whether a
//     checksum of a known algorithm verified, which resync (S5) requires.
//   - StreamReader reads a stream of any length through a read callback,
//     holding at most one member plus one refill in memory.
//
// Truncation (S4) is never corruption: a framed trailing member cut short, or
// fewer than 16 bytes left, reports TRUNCATED after every complete member.
// A member that fails framing or validation is INVALID; a strict reader stops
// there, a resyncing one reports the skipped range and carries on.

#include "ogxm2_error.hpp"
#include "ogxm2_types.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace ogxm {
namespace v2 {

constexpr size_t STREAM_HEADER = 16;
constexpr size_t STREAM_MIN_MEMBER = 20;  // the header and END!

enum class Frame { OK, NEED_MORE, INVALID };

// Frames the member starting at `buf` (S4). OK sets *member_len to its
// file_size once the whole member is in the buffer and END! closes it.
Frame frame(const uint8_t* buf, size_t len, size_t* member_len);

// A member as a standalone file (S1). *checksummed says a CSUM of a known
// algorithm verified, which is what makes a resync candidate trustworthy (S5).
Error verify(const uint8_t* data, size_t size, bool* checksummed);

// S5 over [from, len). OK: a verified, checksummed member starts at `at`.
// NEED_MORE: the candidate at `at` needs more bytes before it can be judged;
// at the end of input the caller resumes from `at + 1`. INVALID: no candidate
// starts before `at`, so bytes before it can be dropped.
struct Resync {
    Frame status;
    size_t at;
};
Resync resync(const uint8_t* buf, size_t len, size_t from);

// "match", "combined" or "analysis" (2.5), for a file verify() accepted.
const char* shape_name(const File& f);

// The key a member joins its match by (S2): the match_digest of its own MTCH
// and GAME, or in Analysis shape the digest its block is bound to. `f` is
// `data` as loaded.
Error join_digest(const uint8_t* data, size_t size, const File& f, Digest* out);

class StreamReader {
public:
    // Fills up to `cap` bytes at `dst`; returns the count, 0 at end of input.
    using ReadFn = std::function<size_t(uint8_t* dst, size_t cap)>;

    enum class Kind { MEMBER, SKIPPED, TRUNCATED, INVALID, END };

    struct Event {
        Kind kind = Kind::END;
        uint64_t offset = 0;   // stream offset of the member or of the range
        uint64_t length = 0;   // member bytes, or the skipped or trailing range
        Error error = Error::OK;  // why an INVALID member failed
        Bytes bytes;           // MEMBER only
        File file;             // MEMBER only, as verify() loaded it
    };

    StreamReader(ReadFn read, bool resync);

    // The next event. After END, TRUNCATED or a strict INVALID, END forever.
    Event next();

private:
    bool fill(size_t want);  // at least `want` bytes past pos_, unless input ends
    size_t avail() const { return buf_.size() - pos_; }
    Event member_or_failure();
    Event skip_to_candidate();
    void consume(size_t n);

    ReadFn read_;
    bool resync_;
    bool eof_ = false;
    bool done_ = false;
    bool skipping_ = false;  // the member at pos_ failed; the next event is a skip
    Bytes buf_;
    size_t pos_ = 0;
    uint64_t base_ = 0;  // stream offset of buf_[0]
};

}  // namespace v2
}  // namespace ogxm
