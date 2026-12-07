/*
 * Highway SIMD abstraction for backgammon board state operations.
 *
 * This header provides portable SIMD operations using the Highway library,
 * replacing the Intel intrinsics (via sse2neon) previously used.
 *
 * The board state is stored as a 16-byte aligned struct. All SIMD operations
 * are implemented using Highway's vector types for maximum performance.
 */

#ifndef BG_SIMD_HPP
#define BG_SIMD_HPP

#include "hwy/highway.h"
#include <cstdint>
#include <cstring>

namespace ogx {

// Board state is 128 bits stored as 16 bytes
// This replaces __m128i from the old Intel intrinsics code
struct alignas(16) BoardState {
    uint8_t data[16];

    // Default constructor - uninitialized
    BoardState() = default;

    // Comparison operators for sorting
    bool operator==(const BoardState& other) const {
        return std::memcmp(data, other.data, 16) == 0;
    }

    bool operator!=(const BoardState& other) const {
        return !(*this == other);
    }
};

namespace hn = hwy::HWY_NAMESPACE;

// Tag for 128-bit vectors of various element types
using D8 = hn::CappedTag<int8_t, 16>;
using DU8 = hn::CappedTag<uint8_t, 16>;
using D64 = hn::CappedTag<int64_t, 2>;
using DU64 = hn::CappedTag<uint64_t, 2>;

// Invalid state marker
inline BoardState BG_INVALID_STATE() {
    BoardState result;
    const DU8 d;
    hn::StoreU(hn::Set(d, 0xFF), d, result.data);
    return result;
}

// Zero-initialize a board state
inline BoardState bg_setzero() {
    BoardState result;
    const DU8 d;
    hn::StoreU(hn::Zero(d), d, result.data);
    return result;
}

// Set all bytes to a value
inline BoardState bg_set1_epi8(int8_t val) {
    BoardState result;
    const D8 d;
    hn::StoreU(hn::Set(d, val), d, reinterpret_cast<int8_t*>(result.data));
    return result;
}

// Set from two 64-bit values: (high, low)
inline BoardState bg_set_epi64x(int64_t hi, int64_t lo) {
    BoardState result;
    int64_t* ptr = reinterpret_cast<int64_t*>(result.data);
    ptr[0] = lo;
    ptr[1] = hi;
    return result;
}

// Compare 8-bit elements for equality, return bitmask of matches
// Uses Highway's mask operations and extracts to scalar
inline uint32_t bg_cmpeq_epi8_mask(const BoardState& a, const BoardState& b) {
    const D8 d;
    auto va = hn::LoadU(d, reinterpret_cast<const int8_t*>(a.data));
    auto vb = hn::LoadU(d, reinterpret_cast<const int8_t*>(b.data));
    auto eq_mask = hn::Eq(va, vb);

    // Convert mask to bits
    // Highway provides different ways depending on target
    uint64_t bits = hn::BitsFromMask(d, eq_mask);
    return static_cast<uint32_t>(bits);
}

// Compare 8-bit elements for greater-than (signed), return bitmask
inline uint32_t bg_cmpgt_epi8_mask(const BoardState& a, const BoardState& b) {
    const D8 d;
    auto va = hn::LoadU(d, reinterpret_cast<const int8_t*>(a.data));
    auto vb = hn::LoadU(d, reinterpret_cast<const int8_t*>(b.data));
    auto gt_mask = hn::Gt(va, vb);
    uint64_t bits = hn::BitsFromMask(d, gt_mask);
    return static_cast<uint32_t>(bits);
}

// Compare 8-bit elements for less-than (signed), return bitmask
inline uint32_t bg_cmplt_epi8_mask(const BoardState& a, const BoardState& b) {
    const D8 d;
    auto va = hn::LoadU(d, reinterpret_cast<const int8_t*>(a.data));
    auto vb = hn::LoadU(d, reinterpret_cast<const int8_t*>(b.data));
    auto lt_mask = hn::Lt(va, vb);
    uint64_t bits = hn::BitsFromMask(d, lt_mask);
    return static_cast<uint32_t>(bits);
}

// Bitwise AND
inline BoardState bg_and(const BoardState& a, const BoardState& b) {
    BoardState result;
    const DU8 d;
    auto va = hn::LoadU(d, a.data);
    auto vb = hn::LoadU(d, b.data);
    hn::StoreU(hn::And(va, vb), d, result.data);
    return result;
}

// Bitwise OR
inline BoardState bg_or(const BoardState& a, const BoardState& b) {
    BoardState result;
    const DU8 d;
    auto va = hn::LoadU(d, a.data);
    auto vb = hn::LoadU(d, b.data);
    hn::StoreU(hn::Or(va, vb), d, result.data);
    return result;
}

// Bitwise XOR
inline BoardState bg_xor(const BoardState& a, const BoardState& b) {
    BoardState result;
    const DU8 d;
    auto va = hn::LoadU(d, a.data);
    auto vb = hn::LoadU(d, b.data);
    hn::StoreU(hn::Xor(va, vb), d, result.data);
    return result;
}

// Add 64-bit elements
inline BoardState bg_add_epi64(const BoardState& a, const BoardState& b) {
    BoardState result;
    const D64 d;
    auto va = hn::LoadU(d, reinterpret_cast<const int64_t*>(a.data));
    auto vb = hn::LoadU(d, reinterpret_cast<const int64_t*>(b.data));
    hn::StoreU(hn::Add(va, vb), d, reinterpret_cast<int64_t*>(result.data));
    return result;
}

// Subtract 64-bit elements
inline BoardState bg_sub_epi64(const BoardState& a, const BoardState& b) {
    BoardState result;
    const D64 d;
    auto va = hn::LoadU(d, reinterpret_cast<const int64_t*>(a.data));
    auto vb = hn::LoadU(d, reinterpret_cast<const int64_t*>(b.data));
    hn::StoreU(hn::Sub(va, vb), d, reinterpret_cast<int64_t*>(result.data));
    return result;
}

// Extract 32-bit element at index (0-3)
inline int32_t bg_extract_epi32(const BoardState& a, int idx) {
    const int32_t* ptr = reinterpret_cast<const int32_t*>(a.data);
    return ptr[idx];
}

// Test if all bits are zero when ANDed with mask
inline bool bg_test_all_zeros(const BoardState& a, const BoardState& mask) {
    const DU8 d;
    auto va = hn::LoadU(d, a.data);
    auto vm = hn::LoadU(d, mask.data);
    auto result = hn::And(va, vm);
    // Check if all lanes are zero
    return hn::AllTrue(d, hn::Eq(result, hn::Zero(d)));
}

// Check if two states are equal (all bytes match)
inline bool bg_states_equal(const BoardState& a, const BoardState& b) {
    const DU8 d;
    auto va = hn::LoadU(d, a.data);
    auto vb = hn::LoadU(d, b.data);
    return hn::AllTrue(d, hn::Eq(va, vb));
}

// Store state to memory (unaligned)
inline void bg_storeu(BoardState* dst, const BoardState& src) {
    std::memcpy(dst, &src, 16);
}

// Load state from memory (unaligned)
inline BoardState bg_loadu(const BoardState* src) {
    BoardState result;
    std::memcpy(&result, src, 16);
    return result;
}

}  // namespace ogx

#endif  // BG_SIMD_HPP
