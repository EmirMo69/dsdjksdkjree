/**
 * C API bindings for OGXM binary ↔ JSON conversion.
 * Built as a shared library (libogxm.so) for use via Python ctypes.
 *
 * The projection is v2's (ogxm_json.hpp) for bytes of either major version;
 * position replay fills ogid_before/ogid_after on every ply that replays.
 */

#include "ogxm_json.hpp"
#include "ogxm2_io.hpp"
#include "ogxm2_stream.hpp"
#include "ogxm_schema.hpp"
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" {

/**
 * Convert JSON string → binary OGXM.
 * Caller must free *out_data with ogxm_bindings_free().
 * Returns 0 on success, non-zero on error.
 */
int ogxm_json_to_binary(
    const char* json, uint32_t json_len,
    uint8_t** out_data, uint32_t* out_len
) {
    if (!json || !out_data || !out_len) return -1;
    *out_data = nullptr;
    *out_len = 0;

    // Firewall: never let a C++ exception unwind across extern "C" into the
    // Python ctypes caller (it would std::terminate the API worker).
    try {
        std::vector<uint8_t> data;
        ogxm::IOResult res = ogxm::json_to_bytes(json, json_len, &data);
        if (res != ogxm::IOResult::SUCCESS) return (int)res;

        *out_data = (uint8_t*)malloc(data.size());
        if (!*out_data) return -2;
        memcpy(*out_data, data.data(), data.size());
        *out_len = (uint32_t)data.size();
        return 0;
    } catch (...) {
        return (int)ogxm::IOResult::CORRUPT_DATA;
    }
}

/**
 * Convert binary OGXM → JSON string (includes position replay).
 * Caller must free *out_json with ogxm_bindings_free().
 * Returns 0 on success, non-zero on error.
 */
int ogxm_binary_to_json(
    const uint8_t* data, uint32_t data_len,
    char** out_json, uint32_t* out_len
) {
    if (!data || !out_json || !out_len) return -1;
    *out_json = nullptr;
    *out_len = 0;

    try {
        /* either major version; positions replayed into ogid_before/ogid_after */
        std::string json;
        ogxm::IOResult res = ogxm::bytes_to_json(data, data_len, &json);
        if (res != ogxm::IOResult::SUCCESS) return (int)res;

        *out_json = (char*)malloc(json.size() + 1);
        if (!*out_json) return -2;
        memcpy(*out_json, json.c_str(), json.size() + 1);
        *out_len = (uint32_t)json.size();
        return 0;
    } catch (...) {
        return (int)ogxm::IOResult::CORRUPT_DATA;
    }
}

/**
 * Canonical bytes an analyser must sign (or a verifier must check) to prove it
 * generated analyses[analysis_index]. Input is OGXM JSON (the same shape
 * produced by ogxm_binary_to_json / accepted by ogxm_json_to_binary).
 * Caller must free *out_data with ogxm_bindings_free().
 * Returns 0 on success, non-zero on error (incl. an out-of-range index).
 *
 * The actual Ed25519 sign/verify lives in the caller (Python holds the private
 * key); this only exposes the message so every producer/verifier agrees on it.
 */
int ogxm_signing_payload(
    const char* json, uint32_t json_len,
    uint32_t analysis_index,
    uint8_t** out_data, uint32_t* out_len
) {
    if (!json || !out_data || !out_len) return -1;
    *out_data = nullptr;
    *out_len = 0;

    try {
        ogxm::OgxmMatch match;
        ogxm::IOResult res = ogxm::from_json(&match, json, json_len);
        if (res != ogxm::IOResult::SUCCESS) return (int)res;

        std::vector<uint8_t> payload = ogxm::signing_payload(&match, analysis_index);
        if (payload.empty()) return (int)ogxm::IOResult::CORRUPT_DATA;

        *out_data = (uint8_t*)malloc(payload.size());
        if (!*out_data) return -2;
        memcpy(*out_data, payload.data(), payload.size());
        *out_len = (uint32_t)payload.size();
        return 0;
    } catch (...) {
        return (int)ogxm::IOResult::CORRUPT_DATA;
    }
}

/**
 * Canonical bytes a match signature signs (v2 spec 8.6.1) for
 * match_signatures[msig_index] of an OGXM JSON document. The document must
 * already carry that entry, since its `covers` decides the payload; its
 * signature bytes are not part of it. Caller frees *out_data with
 * ogxm_bindings_free(). Returns 0 on success, non-zero on error.
 */
int ogxm_match_signing_payload(
    const char* json, uint32_t json_len,
    uint32_t msig_index,
    uint8_t** out_data, uint32_t* out_len
) {
    if (!json || !out_data || !out_len) return -1;
    *out_data = nullptr;
    *out_len = 0;

    try {
        std::vector<uint8_t> payload;
        ogxm::IOResult res = ogxm::match_signing_payload_json(json, json_len, msig_index, &payload);
        if (res != ogxm::IOResult::SUCCESS) return (int)res;

        *out_data = (uint8_t*)malloc(payload.size());
        if (!*out_data) return -2;
        memcpy(*out_data, payload.data(), payload.size());
        *out_len = (uint32_t)payload.size();
        return 0;
    } catch (...) {
        return (int)ogxm::IOResult::CORRUPT_DATA;
    }
}

/* Hands `bytes` to the caller as a malloc'd buffer it frees with ogxm_bindings_free(). */
static int hand_out(const std::vector<uint8_t>& bytes, uint8_t** out_data, uint32_t* out_len) {
    *out_data = (uint8_t*)malloc(bytes.size() ? bytes.size() : 1);
    if (!*out_data) return -2;
    memcpy(*out_data, bytes.data(), bytes.size());
    *out_len = (uint32_t)bytes.size();
    return 0;
}

/**
 * Canonical bytes analyses[analysis_index]'s SIGN signs under v2 (spec 8.1.1),
 * over the v2 bytes the OGXM JSON document writes. Caller frees *out_data with
 * ogxm_bindings_free(). Returns 0 on success, non-zero on error.
 */
int ogxm_analysis_signing_payload(
    const char* json, uint32_t json_len,
    uint32_t analysis_index,
    uint8_t** out_data, uint32_t* out_len
) {
    if (!json || !out_data || !out_len) return -1;
    *out_data = nullptr;
    *out_len = 0;

    try {
        std::vector<uint8_t> payload;
        ogxm::IOResult res = ogxm::analysis_signing_payload_json(json, json_len, analysis_index, &payload);
        if (res != ogxm::IOResult::SUCCESS) return (int)res;
        return hand_out(payload, out_data, out_len);
    } catch (...) {
        return (int)ogxm::IOResult::CORRUPT_DATA;
    }
}

/**
 * The v1 signing payload of analyses[analysis_index], computed from a stored
 * v1 file's own bytes: the only input a v1 signature can be verified against,
 * since the JSON projection is not an identity on v1 (OGXM_V2.md 5.2). Caller
 * frees *out_data with ogxm_bindings_free(). Returns 0 on success, non-zero on
 * error, including a file that is not v1 or an out-of-range index.
 */
int ogxm_v1_signing_payload(
    const uint8_t* data, uint32_t data_len,
    uint32_t analysis_index,
    uint8_t** out_data, uint32_t* out_len
) {
    if (!data || !out_data || !out_len) return -1;
    *out_data = nullptr;
    *out_len = 0;

    try {
        ogxm::OgxmMatch match;
        ogxm::IOResult res = ogxm::load(&match, data, data_len);
        if (res != ogxm::IOResult::SUCCESS) return (int)res;
        std::vector<uint8_t> payload = ogxm::signing_payload(&match, analysis_index);
        if (payload.empty()) return (int)ogxm::IOResult::CORRUPT_DATA;
        return hand_out(payload, out_data, out_len);
    } catch (...) {
        return (int)ogxm::IOResult::CORRUPT_DATA;
    }
}

/**
 * OGXM bytes of either major version to v2 bytes, through the permanent v1
 * ingest path (ogxm::v1_to_v2). Caller frees *out_data with
 * ogxm_bindings_free(). Returns 0 on success, otherwise the IOResult, with the
 * v2 rule that refused the file in *out_rule (0 when the v1 reader refused it).
 */
int ogxm_v1_to_v2(
    const uint8_t* data, uint32_t data_len,
    uint8_t** out_data, uint32_t* out_len,
    int* out_rule
) {
    if (!data || !out_data || !out_len || !out_rule) return -1;
    *out_data = nullptr;
    *out_len = 0;
    *out_rule = 0;

    try {
        std::vector<uint8_t> bytes;
        ogxm::v2::Error why = ogxm::v2::Error::OK;
        ogxm::IOResult res = ogxm::v1_to_v2(data, data_len, &bytes, &why);
        *out_rule = (int)why;
        if (res != ogxm::IOResult::SUCCESS) return (int)res;
        return hand_out(bytes, out_data, out_len);
    } catch (...) {
        return (int)ogxm::IOResult::CORRUPT_DATA;
    }
}

/**
 * Whether an OGXM JSON document is a file the v2 writer would write (the
 * parser, the writer's refusals, the validation of what it wrote), whatever
 * OGXM_WRITE_V2 says. Returns 0 when it is, otherwise the v2 rule it broke,
 * which ogxm_v2_rule_name() names.
 */
int ogxm_v2_check_json(const char* json, uint32_t json_len) {
    if (!json) return -1;
    try {
        return (int)ogxm::v2_check_json(json, json_len);
    } catch (...) {
        return (int)ogxm::v2::Error::JSON;
    }
}

/**
 * The newest OGXM major this library reads: the client floor the API sends
 * with a converted upload (OGXM_V2.md section 6).
 */
int ogxm_reader_major(void) {
    return ogxm::v2::READER_MAJOR;
}

/**
 * The codec's release as `major.minor.patch`, so a host can assert it runs the
 * tag it pinned. Static storage; never freed.
 */
const char* ogxm_version(void) {
    static const std::string version = std::to_string(ogxm::v2::READER_MAJOR) + "." +
        std::to_string(ogxm::v2::READER_MINOR) + "." +
        std::to_string(ogxm::v2::LIBRARY_PATCH);
    return version.c_str();
}

/**
 * 1 when `name` is a v2 field name, which an ANNO key may not be (spec 8.4.2).
 */
int ogxm_v2_is_field_name(const char* name) {
    if (!name) return 0;
    for (const ogxm::schema::FieldRow& row : ogxm::schema::FIELDS)
        if (strcmp(row.name, name) == 0) return 1;
    return 0;
}

/**
 * The name of the v2 rule ogxm_v1_to_v2 reported in *out_rule, e.g. "resign".
 */
const char* ogxm_v2_rule_name(int rule) {
    return ogxm::v2::error_name((ogxm::v2::Error)rule);
}

/**
 * Frames the stream member at the start of `buf` (spec 2.6, S4). Returns 0
 * with *member_len set when the whole member is in the buffer and END!
 * closes it, 1 when more bytes are needed (at the end of input: a truncated
 * stream), -1 when the member is not framed (corruption).
 */
int ogxm_stream_next(const uint8_t* buf, size_t len, size_t* member_len) {
    if (!buf || !member_len) return -1;
    *member_len = 0;
    switch (ogxm::v2::frame(buf, len, member_len)) {
        case ogxm::v2::Frame::OK: return 0;
        case ogxm::v2::Frame::NEED_MORE: return 1;
        default: return -1;
    }
}

/**
 * Looks for the next member a resyncing reader may resume at (S5) in
 * [from, len). Returns 0 with *at on a verified, checksummed member; 1 with
 * *at on a candidate that needs more bytes (at the end of input, retry from
 * *at + 1); -1 when there is none before *at, so bytes before it can go.
 */
int ogxm_stream_resync(const uint8_t* buf, size_t len, size_t from, size_t* at) {
    if (!buf || !at) return -1;
    const ogxm::v2::Resync r = ogxm::v2::resync(buf, len, from);
    *at = r.at;
    return r.status == ogxm::v2::Frame::OK ? 0 : r.status == ogxm::v2::Frame::NEED_MORE ? 1 : -1;
}

/**
 * Full validation of one v2 file (a stream member, S1). Returns 0 when it
 * loads, otherwise the v2 rule it broke, which ogxm_v2_rule_name() names.
 * *checksummed is 1 when a CSUM of a known algorithm verified (S3, S5).
 */
int ogxm_v2_verify(const uint8_t* data, size_t len, int* checksummed) {
    if (!data || !checksummed) return -1;
    *checksummed = 0;
    try {
        bool ck = false;
        const ogxm::v2::Error e = ogxm::v2::verify(data, len, &ck);
        *checksummed = ck ? 1 : 0;
        return (int)e;
    } catch (...) {
        return (int)ogxm::v2::Error::TRUNCATED;
    }
}

/**
 * The 32-byte key a v2 file joins its match by (S2): the match_digest of its
 * MTCH and GAME (spec 6.1), or an Analysis-shape file's bound digest. Returns
 * 0, or the v2 rule the file broke.
 */
int ogxm_match_digest(const uint8_t* data, size_t len, uint8_t* out32) {
    if (!data || !out32) return -1;
    try {
        ogxm::v2::File f;
        if (ogxm::v2::Error e = ogxm::v2::load(data, len, &f); e != ogxm::v2::Error::OK) return (int)e;
        ogxm::v2::Digest d{};
        if (ogxm::v2::Error e = ogxm::v2::join_digest(data, len, f, &d); e != ogxm::v2::Error::OK) return (int)e;
        memcpy(out32, d.data(), d.size());
        return 0;
    } catch (...) {
        return (int)ogxm::v2::Error::TRUNCATED;
    }
}

/**
 * Free a buffer allocated by the above functions.
 */
void ogxm_bindings_free(void* ptr) {
    free(ptr);
}

}  /* extern "C" */
