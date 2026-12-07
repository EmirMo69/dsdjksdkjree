#include "ogxm2_timing.hpp"
#include "ogxm2_wire.hpp"

#include <algorithm>

namespace ogxm {
namespace v2 {

namespace {

constexpr size_t CLOCK_HEADER = 20;
constexpr size_t SERIES_HEADER = 9;
constexpr uint32_t CANONICAL_PRECISION = 10;
constexpr uint64_t MAX_TIMESTAMP = 0xFFFFFFFFull;

constexpr size_t VIDEO_HEADER = 22;
constexpr size_t VIDEO_MARK = 14;
constexpr uint32_t WALL_UNKNOWN = 0xFFFFFFFFu;
constexpr uint16_t LAG_ABSENT = 0xFFFF;
constexpr uint16_t LAG_SATURATED = 0xFFFE;

// The body size small_bits = b would take (8.2 writing step 4).
uint64_t clock_body_size(const std::vector<uint64_t>& q, int b) {
    const uint64_t per_word = 64 / b;
    uint64_t unary_bits = 0;
    for (uint64_t x : q) unary_bits += (x >> b) + 1;
    return 8 * ((q.size() + per_word - 1) / per_word) + (unary_bits + 7) / 8;
}

bool url_storable(const std::string& url, uint8_t kind) {
    if (!valid_utf8(url)) return false;
    for (unsigned char c : url)
        if (c < 0x20 || c == 0x7F) return false;
    if (kind == schema::VideoKind_file) return true;
    return url.empty() || url.rfind("https://", 0) == 0;
}

}  // namespace

std::optional<Clock> decode_clock(const uint8_t* data, size_t size, size_t ply_count) {
    if (size < CLOCK_HEADER + SERIES_HEADER) return std::nullopt;
    Reader r(data, size);
    Clock c;
    c.reserve_ms = r.u32();
    c.delay_ms = r.u32();
    c.increment_ms = r.u32();
    c.start_timestamp = r.u32();
    c.flags = r.u8();
    c.rule = r.u8();
    c.grants = {r.u8(), r.u8()};
    const uint32_t length = r.u32();
    const uint8_t small_bits = r.u8();
    const uint32_t precision = r.u32();
    c.timestamps.push_back(0);
    if (length == 0) {
        if (size != CLOCK_HEADER + SERIES_HEADER) return std::nullopt;
        return c;
    }
    if (small_bits < 1 || small_bits > 31 || precision == 0) return std::nullopt;
    if (static_cast<uint64_t>(length) + 1 > ply_count) return std::nullopt;
    const uint32_t per_word = 64 / small_bits;
    const uint64_t words = (static_cast<uint64_t>(length) + per_word - 1) / per_word;
    if (r.left() < words * 8) return std::nullopt;

    std::vector<uint64_t> low(length);
    const uint64_t field_mask = (uint64_t{1} << small_bits) - 1;
    for (uint64_t w = 0; w < words; ++w) {
        const uint64_t word = r.u64();
        const uint64_t used = std::min<uint64_t>(per_word, length - w * per_word);
        const uint64_t used_bits = used * small_bits;
        if (used_bits < 64 && (word >> used_bits) != 0) return std::nullopt;
        for (uint64_t k = 0; k < used; ++k) low[w * per_word + k] = (word >> (k * small_bits)) & field_mask;
    }

    // The MSB stream: unary high parts, LSB first, then only zero padding.
    const uint8_t* msb = r.p;
    const size_t msb_bytes = r.left();
    size_t bit = 0;
    uint64_t t = 0;
    for (uint32_t i = 0; i < length; ++i) {
        uint64_t m = 0;
        for (;;) {
            if (bit >= msb_bytes * 8) return std::nullopt;
            const bool one = (msb[bit / 8] >> (bit % 8)) & 1u;
            ++bit;
            if (!one) break;
            if (++m > MAX_TIMESTAMP) return std::nullopt;
        }
        const uint64_t q = (m << small_bits) | low[i];
        if (q > MAX_TIMESTAMP / precision + 1) return std::nullopt;
        t += q * precision;
        if (t > MAX_TIMESTAMP) return std::nullopt;
        c.timestamps.push_back(t);
    }
    const size_t used_bytes = (bit + 7) / 8;
    if (used_bytes != msb_bytes) return std::nullopt;
    if (bit % 8 && (msb[bit / 8] >> (bit % 8)) != 0) return std::nullopt;
    return c;
}

Error encode_clock(const Clock& c, size_t ply_count, Bytes* out) {
    const std::vector<uint64_t>& t = c.timestamps;
    if (!t.empty() && t[0] != 0) return Error::CLOCK;
    if (t.size() > ply_count) return Error::CLOCK;
    std::vector<uint64_t> rounded(t.size());
    for (size_t i = 0; i < t.size(); ++i) {
        if (i > 0 && t[i] < t[i - 1]) return Error::CLOCK;
        rounded[i] = (t[i] + CANONICAL_PRECISION / 2) / CANONICAL_PRECISION;
        if (rounded[i] * CANONICAL_PRECISION > MAX_TIMESTAMP) return Error::CLOCK;
    }
    const size_t length = t.empty() ? 0 : t.size() - 1;
    std::vector<uint64_t> q(length);
    for (size_t i = 0; i < length; ++i) q[i] = rounded[i + 1] - rounded[i];

    int best = 1;
    if (length > 0) {
        uint64_t best_size = clock_body_size(q, 1);
        for (int b = 2; b <= 31; ++b) {
            const uint64_t s = clock_body_size(q, b);
            if (s < best_size) { best_size = s; best = b; }
        }
    }

    Writer w;
    w.u32(c.reserve_ms);
    w.u32(c.delay_ms);
    w.u32(c.increment_ms);
    w.u32(c.start_timestamp);
    w.u8(c.flags);
    w.u8(c.rule);
    w.u8(c.grants[0]);
    w.u8(c.grants[1]);
    w.u32(static_cast<uint32_t>(length));
    w.u8(static_cast<uint8_t>(best));
    w.u32(CANONICAL_PRECISION);
    const uint32_t per_word = 64 / best;
    const uint64_t field_mask = (uint64_t{1} << best) - 1;
    for (size_t i = 0; i < length; i += per_word) {
        uint64_t word = 0;
        for (size_t k = 0; k < per_word && i + k < length; ++k) word |= (q[i + k] & field_mask) << (k * best);
        w.u64(word);
    }
    uint8_t acc = 0;
    int nbits = 0;
    auto put = [&](bool one) {
        if (one) acc |= static_cast<uint8_t>(1u << nbits);
        if (++nbits == 8) { w.u8(acc); acc = 0; nbits = 0; }
    };
    for (uint64_t x : q) {
        for (uint64_t m = x >> best; m > 0; --m) put(true);
        put(false);
    }
    if (nbits) w.u8(acc);
    *out = std::move(w.out);
    return Error::OK;
}

std::optional<Video> decode_video(const uint8_t* data, size_t size, const std::vector<size_t>& plies_per_game) {
    if (size < VIDEO_HEADER) return std::nullopt;
    Reader r(data, size);
    if (r.u8() != 1) return std::nullopt;
    Video v;
    v.kind = r.u8();
    v.is_live = r.u16() & 1u;
    v.offset_ms = static_cast<int32_t>(r.u32());
    const uint64_t base_wall = r.u64();
    const uint16_t url_len = r.u16();
    const uint32_t mark_count = r.u32();
    if (url_len > schema::MAX_VIDEO_URL || mark_count > schema::MAX_TOTAL_PLIES) return std::nullopt;
    if (size != VIDEO_HEADER + url_len + static_cast<uint64_t>(VIDEO_MARK) * mark_count) return std::nullopt;
    const Bytes url = r.bytes(url_len);
    v.url.assign(url.begin(), url.end());
    if (!url_storable(v.url, v.kind)) v.url.clear();

    int prev_game = -1, prev_ply = -1;
    for (uint32_t i = 0; i < mark_count; ++i) {
        VideoMark m;
        m.game_index = r.u8();
        m.ply_index = r.u16();
        m.hand_anchored = r.u8() & 1u;
        m.video_ms = r.u32();
        const uint32_t wall_delta = r.u32();
        const uint16_t lag = r.u16();
        if (m.game_index < prev_game || (m.game_index == prev_game && m.ply_index <= prev_ply)) return std::nullopt;
        prev_game = m.game_index;
        prev_ply = m.ply_index;
        if (base_wall != 0 && wall_delta != WALL_UNKNOWN) m.wall_ms = base_wall + wall_delta;
        if (lag != LAG_ABSENT) m.behind_live_ms = static_cast<uint32_t>(lag) * 1000u;
        if (m.game_index >= plies_per_game.size() || m.ply_index >= plies_per_game[m.game_index]) continue;
        v.marks.push_back(m);
    }
    return v;
}

Error encode_video(const Video& v, const std::vector<size_t>& plies_per_game, Bytes* out) {
    std::vector<VideoMark> marks = v.marks;
    std::stable_sort(marks.begin(), marks.end(), [](const VideoMark& a, const VideoMark& b) {
        return a.game_index != b.game_index ? a.game_index < b.game_index : a.ply_index < b.ply_index;
    });
    std::vector<VideoMark> unique;
    for (const VideoMark& m : marks) {
        if (m.game_index >= plies_per_game.size() || m.ply_index >= plies_per_game[m.game_index])
            return Error::VIDEO;
        if (!unique.empty() && unique.back().game_index == m.game_index && unique.back().ply_index == m.ply_index)
            unique.back() = m;
        else
            unique.push_back(m);
    }
    uint64_t base_wall = 0;
    for (const VideoMark& m : unique)
        if (m.wall_ms && *m.wall_ms != 0 && (base_wall == 0 || *m.wall_ms < base_wall)) base_wall = *m.wall_ms;
    const std::string url = url_storable(v.url, v.kind) ? v.url : std::string();
    if (url.size() > schema::MAX_VIDEO_URL) return Error::VIDEO;

    Writer w;
    w.u8(1);
    w.u8(v.kind);
    w.u16(v.is_live ? 1 : 0);
    w.u32(static_cast<uint32_t>(v.offset_ms));
    w.u64(base_wall);
    w.u16(static_cast<uint16_t>(url.size()));
    w.u32(static_cast<uint32_t>(unique.size()));
    w.bytes(reinterpret_cast<const uint8_t*>(url.data()), url.size());
    for (const VideoMark& m : unique) {
        w.u8(m.game_index);
        w.u16(m.ply_index);
        w.u8(m.hand_anchored ? 1 : 0);
        w.u32(m.video_ms);
        uint32_t delta = WALL_UNKNOWN;
        if (base_wall != 0 && m.wall_ms && *m.wall_ms != 0 && *m.wall_ms - base_wall < WALL_UNKNOWN)
            delta = static_cast<uint32_t>(*m.wall_ms - base_wall);
        w.u32(delta);
        uint16_t lag = LAG_ABSENT;
        if (m.behind_live_ms) lag = static_cast<uint16_t>(std::min<uint32_t>(*m.behind_live_ms / 1000u, LAG_SATURATED));
        w.u16(lag);
    }
    *out = std::move(w.out);
    return Error::OK;
}

}  // namespace v2
}  // namespace ogxm
