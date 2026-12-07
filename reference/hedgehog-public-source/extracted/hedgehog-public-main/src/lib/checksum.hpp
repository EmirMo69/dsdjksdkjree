#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include "picosha2.h"

namespace ogx {

enum class ChecksumAlgo : uint32_t {
    CRC32 = 0,
    SHA256 = 3
};

inline size_t checksum_size(ChecksumAlgo algo) {
    switch (algo) {
        case ChecksumAlgo::CRC32:  return 4;
        case ChecksumAlgo::SHA256: return 32;
        default: return 0;
    }
}

// CRC32 lookup table (ISO 3309 polynomial 0x04C11DB7, reflected)
namespace detail {

inline const uint32_t* crc32_table() {
    // Function-local static initialized exactly once. C++11+ guarantees
    // thread-safe initialization of function-local statics ("magic statics"),
    // so no explicit bool guard is needed - concurrent first callers block
    // until the constructor completes. Computed values are unchanged.
    static const struct Crc32Table {
        uint32_t entries[256];
        Crc32Table() {
            const uint32_t polynomial = 0xEDB88320;
            for (uint32_t i = 0; i < 256; i++) {
                uint32_t crc = i;
                for (int j = 0; j < 8; j++) {
                    if (crc & 1) crc = (crc >> 1) ^ polynomial;
                    else crc >>= 1;
                }
                entries[i] = crc;
            }
        }
    } table;
    return table.entries;
}

}  // namespace detail

inline uint32_t crc32_update(uint32_t crc, const void* data, size_t length) {
    const uint32_t* table = detail::crc32_table();
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < length; i++) {
        uint8_t index = (crc ^ bytes[i]) & 0xFF;
        crc = (crc >> 8) ^ table[index];
    }
    return crc;
}

struct ChecksumContext {
    ChecksumAlgo algo;
    uint32_t crc;
    picosha2::hash256_one_by_one sha_hasher;
};

inline void checksum_init(ChecksumContext* ctx, ChecksumAlgo algo) {
    ctx->algo = algo;
    if (algo == ChecksumAlgo::CRC32) {
        ctx->crc = 0xFFFFFFFF;
    }
}

inline void checksum_update(ChecksumContext* ctx, const void* data, size_t length) {
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    if (ctx->algo == ChecksumAlgo::CRC32) {
        ctx->crc = crc32_update(ctx->crc, data, length);
    } else if (ctx->algo == ChecksumAlgo::SHA256) {
        ctx->sha_hasher.process(bytes, bytes + length);
    }
}

inline void checksum_final(ChecksumContext* ctx, uint8_t* out, size_t* out_len) {
    if (ctx->algo == ChecksumAlgo::CRC32) {
        uint32_t final_crc = ctx->crc ^ 0xFFFFFFFF;
        memcpy(out, &final_crc, 4);
        *out_len = 4;
    } else if (ctx->algo == ChecksumAlgo::SHA256) {
        ctx->sha_hasher.finish();
        std::vector<unsigned char> hash(picosha2::k_digest_size);
        ctx->sha_hasher.get_hash_bytes(hash.begin(), hash.end());
        memcpy(out, hash.data(), 32);
        *out_len = 32;
    } else {
        *out_len = 0;
    }
}

}  // namespace ogx
