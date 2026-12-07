#include "ogxm2_stream.hpp"
#include "ogxm2_io.hpp"

#include <algorithm>
#include <cstring>

namespace ogxm {
namespace v2 {

namespace {

constexpr uint8_t MAGIC[4] = {'O', 'G', 'X', 'M'};
constexpr uint8_t END_MAGIC[4] = {'E', 'N', 'D', '!'};
constexpr size_t REFILL = size_t{1} << 16;

uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

// The framing of S4, and the rule a member that is not framed breaks.
Frame frame_why(const uint8_t* buf, size_t len, size_t* member_len, Error* why) {
    *why = Error::OK;
    if (len < STREAM_HEADER) return Frame::NEED_MORE;
    if (std::memcmp(buf, MAGIC, 4) != 0) {
        *why = Error::MAGIC;
        return Frame::INVALID;
    }
    // Every major from 2 keeps this header (spec 12); v1 ends differently.
    if (le16(buf + 4) < 2) {
        *why = Error::VERSION;
        return Frame::INVALID;
    }
    const uint32_t size = le32(buf + 12);
    if (size < STREAM_MIN_MEMBER || size > schema::MAX_FILE_SIZE) {
        *why = Error::FILE_SIZE;
        return Frame::INVALID;
    }
    if (len < size) return Frame::NEED_MORE;
    if (std::memcmp(buf + size - 4, END_MAGIC, 4) != 0) {
        *why = Error::END_MARKER;
        return Frame::INVALID;
    }
    *member_len = size;
    return Frame::OK;
}

Error verify_into(const uint8_t* data, size_t size, bool* checksummed, File* out) {
    *checksummed = false;
    if (Error e = load(data, size, out); e != Error::OK) return e;
    // load() rejects a mismatched digest of a known algorithm and skips an unknown one.
    const auto& c = out->checksum;
    *checksummed = c && (c->algorithm == schema::ChecksumAlgorithm_crc32 ||
                         c->algorithm == schema::ChecksumAlgorithm_sha256);
    return Error::OK;
}

}  // namespace

Frame frame(const uint8_t* buf, size_t len, size_t* member_len) {
    Error why;
    return frame_why(buf, len, member_len, &why);
}

Error verify(const uint8_t* data, size_t size, bool* checksummed) {
    File f;
    return verify_into(data, size, checksummed, &f);
}

Resync resync(const uint8_t* buf, size_t len, size_t from) {
    for (size_t i = from; i + 4 <= len; ++i) {
        if (std::memcmp(buf + i, MAGIC, 4) != 0) continue;
        size_t member = 0;
        const Frame f = frame(buf + i, len - i, &member);
        if (f == Frame::NEED_MORE) return {Frame::NEED_MORE, i};
        if (f != Frame::OK) continue;
        // Without a verified CSUM the magic may sit inside a string (S5).
        bool checksummed = false;
        if (verify(buf + i, member, &checksummed) == Error::OK && checksummed) return {Frame::OK, i};
    }
    return {Frame::INVALID, std::max(from, len >= 3 ? len - 3 : size_t{0})};
}

const char* shape_name(const File& f) {
    if (!f.mtch) return "analysis";
    return f.analyses.empty() ? "match" : "combined";
}

Error join_digest(const uint8_t* data, size_t size, const File& f, Digest* out) {
    if (f.mtch) return match_digest(data, size, out);
    // Analysis shape requires match_digest in every block (2.5, 6).
    if (f.analyses.empty() || !f.analyses.front().anal.match_digest) return Error::SHAPE;
    *out = *f.analyses.front().anal.match_digest;
    return Error::OK;
}

StreamReader::StreamReader(ReadFn read, bool resync) : read_(std::move(read)), resync_(resync) {}

bool StreamReader::fill(size_t want) {
    while (avail() < want && !eof_) {
        if (pos_ > 0 && pos_ >= buf_.size() / 2) {
            buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(pos_));
            base_ += pos_;
            pos_ = 0;
        }
        const size_t have = buf_.size();
        const size_t chunk = std::max(want - avail(), REFILL);
        buf_.resize(have + chunk);
        const size_t n = read_(buf_.data() + have, chunk);
        buf_.resize(have + n);
        if (n == 0) eof_ = true;
    }
    return avail() >= want;
}

void StreamReader::consume(size_t n) { pos_ += n; }

StreamReader::Event StreamReader::next() {
    if (done_) return {};
    if (skipping_) return skip_to_candidate();
    fill(STREAM_HEADER);
    if (avail() == 0) {
        done_ = true;
        return {};
    }
    return member_or_failure();
}

StreamReader::Event StreamReader::member_or_failure() {
    Event ev;
    ev.offset = base_ + pos_;
    for (;;) {
        size_t len = 0;
        Error why = Error::OK;
        const Frame f = frame_why(buf_.data() + pos_, avail(), &len, &why);
        if (f == Frame::NEED_MORE) {
            const size_t want = avail() < STREAM_HEADER ? STREAM_HEADER : le32(buf_.data() + pos_ + 12);
            if (fill(want)) continue;
            // A verified member further on means this file_size is corrupt, not cut short.
            if (resync_ && resync(buf_.data() + pos_, avail(), 1).status == Frame::OK) {
                ev.kind = Kind::INVALID;
                ev.error = Error::FILE_SIZE;
                skipping_ = true;
                return ev;
            }
            ev.kind = Kind::TRUNCATED;
            ev.length = avail();
            done_ = true;
            return ev;
        }
        if (f == Frame::OK) {
            bool checksummed = false;
            why = verify_into(buf_.data() + pos_, len, &checksummed, &ev.file);
            if (why == Error::OK) {
                ev.kind = Kind::MEMBER;
                ev.length = len;
                ev.bytes.assign(buf_.begin() + static_cast<std::ptrdiff_t>(pos_),
                                buf_.begin() + static_cast<std::ptrdiff_t>(pos_ + len));
                consume(len);
                return ev;
            }
            ev.length = len;
        }
        ev.kind = Kind::INVALID;
        ev.error = why;
        ev.file = File{};
        if (resync_) skipping_ = true;
        else done_ = true;
        return ev;
    }
}

StreamReader::Event StreamReader::skip_to_candidate() {
    skipping_ = false;
    Event ev;
    ev.kind = Kind::SKIPPED;
    ev.offset = base_ + pos_;
    uint64_t dropped = 0;  // skipped bytes already released from the buffer
    size_t from = 1;       // the failed member's own magic is not a candidate
    for (;;) {
        const Resync r = resync(buf_.data() + pos_, avail(), from);
        if (r.status == Frame::OK) {
            consume(r.at);
            ev.length = dropped + r.at;
            return ev;
        }
        if (r.status == Frame::NEED_MORE) {
            const size_t have = avail() - r.at;
            const size_t want = r.at + (have < STREAM_HEADER ? STREAM_HEADER : le32(buf_.data() + pos_ + r.at + 12));
            if (!fill(want)) from = r.at + 1;
            continue;
        }
        // No candidate before r.at: release those bytes so a long run of garbage costs no memory.
        consume(r.at);
        dropped += r.at;
        from = 0;
        if (eof_) {
            dropped += avail();
            consume(avail());
            ev.length = dropped;
            return ev;
        }
        fill(avail() + REFILL);
    }
}

}  // namespace v2
}  // namespace ogxm
