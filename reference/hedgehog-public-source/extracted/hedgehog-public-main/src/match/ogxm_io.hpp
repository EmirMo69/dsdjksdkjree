#pragma once

#include "ogxm_types.hpp"
#include <cstdint>
#include <cstddef>
#include <vector>
#include <string>

namespace ogxm {

enum class IOResult {
    SUCCESS = 0,
    FILE_NOT_FOUND = -1,
    READ_ERROR = -2,
    INVALID_MAGIC = -3,
    VERSION_MISMATCH = -4,
    CHECKSUM_MISMATCH = -6,
    CORRUPT_DATA = -7,
    WRITE_ERROR = -9,
    FILE_TOO_LARGE = -10,
    INVALID_CHUNK = -11,
    MISSING_CHUNK = -12,
    SIZE_MISMATCH = -14,
    LIMIT_EXCEEDED = -15,
    // A v2 document holding match content the v1 writer cannot store
    // (ogxm2_v1.hpp): refused rather than dropped.
    UNREPRESENTABLE = -16
};

const char* ogxm_error_string(IOResult result);

// Binary I/O — in-memory buffers
IOResult load(OgxmMatch* match, const uint8_t* data, size_t size);
IOResult save(const OgxmMatch* match, std::vector<uint8_t>* out);

// Binary I/O — files
IOResult load_file(OgxmMatch* match, const char* path);
IOResult save_file(const OgxmMatch* match, const char* path);

// Canonical message an analyser signs to prove authorship of analyses[idx].
// Returns the exact bytes to pass to Ed25519 sign/verify; empty if idx is out of
// range. This is the single source of truth shared by every producer/verifier
// (the signing itself, with private keys, lives in the API/JS layer). The
// message binds the match's moves and the analysis content, excluding the
// signature itself. See ogxm_io.cpp for the canonicalisation.
std::vector<uint8_t> signing_payload(const OgxmMatch* match, size_t analysis_idx);

}  // namespace ogxm
