#include "ogxm_json.hpp"
#include "ogxm2_io.hpp"
#include <cstdlib>
#include <cstring>

namespace {
// Why the last ogxm_parse returned null, as an ogxm::IOResult; 0 after a success.
int g_parse_error = 0;

// `bytes` as a malloc'd buffer the caller frees with ogxm_free; null when empty.
uint8_t* hand_out(const std::vector<uint8_t>& bytes, uint32_t* out_size) {
    if (bytes.empty()) return nullptr;
    uint8_t* out = static_cast<uint8_t*>(malloc(bytes.size()));
    if (!out) return nullptr;
    memcpy(out, bytes.data(), bytes.size());
    *out_size = static_cast<uint32_t>(bytes.size());
    return out;
}
}

extern "C" {

// A C++ exception must never unwind across this extern "C" boundary: in WASM
// it traps the module, in the ctypes build it std::terminate()s the worker.
// Catch everything and surface it as a null / error return.
const char* ogxm_parse(const uint8_t* data, uint32_t size) {
    g_parse_error = static_cast<int>(ogxm::IOResult::CORRUPT_DATA);
    if (!data || size == 0) return nullptr;
    try {
        std::string json;
        ogxm::IOResult r = ogxm::bytes_to_json(data, size, &json);
        g_parse_error = static_cast<int>(r);
        if (r != ogxm::IOResult::SUCCESS) return nullptr;

        char* out = static_cast<char*>(malloc(json.size() + 1));
        if (!out) return nullptr;
        memcpy(out, json.c_str(), json.size() + 1);
        return out;
    } catch (...) {
        g_parse_error = static_cast<int>(ogxm::IOResult::CORRUPT_DATA);
        return nullptr;
    }
}

// The ogxm::IOResult behind the last null from ogxm_parse. VERSION_MISMATCH
// means the file is newer than this reader, which the client reports as a
// stale engine rather than a broken file.
int ogxm_parse_error(void) {
    return g_parse_error;
}

// The newest OGXM major this build reads: what the client floor compares.
int ogxm_reader_major(void) {
    return ogxm::v2::READER_MAJOR;
}

uint8_t* ogxm_serialize(const char* json, uint32_t len, uint32_t* out_size) {
    if (out_size) *out_size = 0;
    if (!json || len == 0 || !out_size) return nullptr;
    try {
        std::vector<uint8_t> data;
        if (ogxm::json_to_bytes(json, len, &data) != ogxm::IOResult::SUCCESS) return nullptr;

        uint8_t* out = static_cast<uint8_t*>(malloc(data.size()));
        if (!out) return nullptr;
        memcpy(out, data.data(), data.size());
        *out_size = static_cast<uint32_t>(data.size());
        return out;
    } catch (...) {
        return nullptr;
    }
}

// The bytes analyses[analysis_index]'s v2 SIGN signs (spec 8.1.1), over the v2
// bytes the OGXM JSON document writes. The Ed25519 sign/verify itself lives in
// the caller, with its keys. Returns a buffer the caller frees with ogxm_free,
// or null on a parse failure or an out-of-range index.
uint8_t* ogxm_analysis_signing_payload(const char* json, uint32_t len,
                                       uint32_t analysis_index, uint32_t* out_size) {
    if (out_size) *out_size = 0;
    if (!json || len == 0 || !out_size) return nullptr;
    try {
        std::vector<uint8_t> payload;
        if (ogxm::analysis_signing_payload_json(json, len, analysis_index, &payload) != ogxm::IOResult::SUCCESS)
            return nullptr;
        return hand_out(payload, out_size);
    } catch (...) {
        return nullptr;
    }
}

// The bytes match_signatures[msig_index] signs (spec 8.6.1). The document must
// already carry that entry, since its `covers` decides the payload.
uint8_t* ogxm_match_signing_payload(const char* json, uint32_t len,
                                    uint32_t msig_index, uint32_t* out_size) {
    if (out_size) *out_size = 0;
    if (!json || len == 0 || !out_size) return nullptr;
    try {
        std::vector<uint8_t> payload;
        if (ogxm::match_signing_payload_json(json, len, msig_index, &payload) != ogxm::IOResult::SUCCESS)
            return nullptr;
        return hand_out(payload, out_size);
    } catch (...) {
        return nullptr;
    }
}

// The v1 payload of analyses[analysis_index]: what a SIGN in a v1 file signed.
// Verifying a stored v1 file against it is only sound from the file's own
// bytes, since the JSON projection is not an identity on v1.
uint8_t* ogxm_signing_payload(const char* json, uint32_t len,
                              uint32_t analysis_index, uint32_t* out_size) {
    if (out_size) *out_size = 0;
    if (!json || len == 0 || !out_size) return nullptr;
    try {
        ogxm::OgxmMatch match;
        if (ogxm::from_json(&match, json, len) != ogxm::IOResult::SUCCESS) return nullptr;
        return hand_out(ogxm::signing_payload(&match, analysis_index), out_size);
    } catch (...) {
        return nullptr;
    }
}

void ogxm_free(void* ptr) {
    free(ptr);
}

}  // extern "C"
