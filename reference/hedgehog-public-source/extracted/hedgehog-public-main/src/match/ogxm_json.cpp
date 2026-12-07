#include "ogxm_json.hpp"
#include "ogxm2_io.hpp"
#include "ogxm2_json.hpp"
#include "ogxm2_v1.hpp"

#include <cstdlib>
#include <cstring>

namespace ogxm {

namespace {

IOResult io_result(v2::Error e) {
    switch (e) {
        case v2::Error::OK: return IOResult::SUCCESS;
        case v2::Error::LIMIT: return IOResult::LIMIT_EXCEEDED;
        case v2::Error::VERSION: return IOResult::VERSION_MISMATCH;
        case v2::Error::MAGIC: return IOResult::INVALID_MAGIC;
        case v2::Error::CHECKSUM: return IOResult::CHECKSUM_MISMATCH;
        case v2::Error::FILE_SIZE: return IOResult::FILE_TOO_LARGE;
        default: return IOResult::CORRUPT_DATA;
    }
}

// v2 unless OGXM_WRITE_V2=0 asks for the frozen v1 writer.
bool write_v2() {
    const char* v = getenv("OGXM_WRITE_V2");
    return !(v && strcmp(v, "0") == 0);
}

// The file header's major version, or 0 where there is no OGXM header.
uint16_t major_version(const uint8_t* data, size_t size) {
    if (size < 6 || memcmp(data, "OGXM", 4) != 0) return 0;
    return static_cast<uint16_t>(data[4] | data[5] << 8);
}

}  // namespace

std::string to_json(const OgxmMatch* match) {
    v2::File f;
    v2::from_v1(*match, &f);
    return v2::to_json(f);
}

IOResult from_json(OgxmMatch* match, const char* json, size_t len) {
    v2::File f;
    if (v2::Error e = v2::from_json(json, len, &f); e != v2::Error::OK) return io_result(e);
    return v2::to_v1(f, match);
}

IOResult bytes_to_json(const uint8_t* data, size_t size, std::string* out) {
    if (major_version(data, size) >= 2) {
        v2::File f;
        if (v2::Error e = v2::load(data, size, &f); e != v2::Error::OK) return io_result(e);
        *out = v2::to_json(f);
        return IOResult::SUCCESS;
    }
    OgxmMatch match;
    if (IOResult r = load(&match, data, size); r != IOResult::SUCCESS) return r;
    *out = to_json(&match);
    return IOResult::SUCCESS;
}

IOResult json_to_bytes(const char* json, size_t len, std::vector<uint8_t>* out) {
    v2::File f;
    if (v2::Error e = v2::from_json(json, len, &f); e != v2::Error::OK) return io_result(e);
    if (write_v2()) return io_result(v2::save(f, out));
    OgxmMatch match;
    if (IOResult r = v2::to_v1(f, &match); r != IOResult::SUCCESS) return r;
    return save(&match, out);
}

IOResult v1_to_v2(const uint8_t* data, size_t size, std::vector<uint8_t>* out, v2::Error* why) {
    if (why) *why = v2::Error::OK;
    v2::File f;
    v2::Error e = v2::Error::OK;
    if (major_version(data, size) >= 2) {
        e = v2::load(data, size, &f);
    } else {
        OgxmMatch match;
        if (IOResult r = load(&match, data, size); r != IOResult::SUCCESS) return r;
        v2::from_v1(match, &f);
    }
    if (e == v2::Error::OK) {
        const std::string json = v2::to_json(f);
        e = v2::from_json(json.c_str(), json.size(), &f);
    }
    if (e == v2::Error::OK) e = v2::save(f, out);
    if (why) *why = e;
    return io_result(e);
}

namespace {

IOResult v2_bytes_of(const char* json, size_t len, std::vector<uint8_t>* out) {
    v2::File f;
    if (v2::Error e = v2::from_json(json, len, &f); e != v2::Error::OK) return io_result(e);
    return io_result(v2::save(f, out));
}

}  // namespace

v2::Error v2_check_json(const char* json, size_t len) {
    v2::File f;
    if (v2::Error e = v2::from_json(json, len, &f); e != v2::Error::OK) return e;
    std::vector<uint8_t> bytes;
    return v2::save(f, &bytes);
}

IOResult analysis_signing_payload_json(const char* json, size_t len, size_t block,
                                       std::vector<uint8_t>* out) {
    std::vector<uint8_t> bytes;
    if (IOResult r = v2_bytes_of(json, len, &bytes); r != IOResult::SUCCESS) return r;
    return io_result(v2::analysis_signing_payload(bytes.data(), bytes.size(), block, out));
}

IOResult match_signing_payload_json(const char* json, size_t len, size_t msig,
                                    std::vector<uint8_t>* out) {
    std::vector<uint8_t> bytes;
    if (IOResult r = v2_bytes_of(json, len, &bytes); r != IOResult::SUCCESS) return r;
    return io_result(v2::match_signing_payload(bytes.data(), bytes.size(), msig, out));
}

}  // namespace ogxm
