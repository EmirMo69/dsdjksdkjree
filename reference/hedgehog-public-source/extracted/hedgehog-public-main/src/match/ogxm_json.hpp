#pragma once
// The OGXM JSON projection every caller uses (docs/plans/OGXM_V2.md phase 1).
//
// The projection is v2's (OGXM_JSON_SPEC.md) whatever the bytes are: a v1
// file is read by the frozen v1 reader and converted (ogxm2_v1.hpp). Bytes are
// written as v2; OGXM_WRITE_V2=0 in the environment selects the frozen v1
// writer, which refuses a document it cannot hold with
// IOResult::UNREPRESENTABLE rather than store it without its v2-only content.

#include "ogxm_types.hpp"
#include "ogxm_io.hpp"
#include "ogxm2_error.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ogxm {

// A v1 model to the v2 projection, positions replayed.
std::string to_json(const OgxmMatch* match);

// Any projection to a v1 model: the v1 writer's and the v1 signing payload's input.
IOResult from_json(OgxmMatch* match, const char* json, size_t len);

// OGXM bytes of either major version to the v2 projection.
IOResult bytes_to_json(const uint8_t* data, size_t size, std::string* out);

// A projection to OGXM bytes: v2, or v1 under OGXM_WRITE_V2=0.
IOResult json_to_bytes(const char* json, size_t len, std::vector<uint8_t>* out);

// The bytes analyses[block]'s SIGN signs under v2 (spec 8.1.1), over the v2
// bytes the document writes. The v1 payload is signing_payload() over a v1
// model; a stored v1 file's is computed from its own bytes, never from a JSON
// trip, which is a projection (ogxm2_v1.hpp).
IOResult analysis_signing_payload_json(const char* json, size_t len, size_t block,
                                       std::vector<uint8_t>* out);

// The bytes the document's match_signatures[msig] signs (v2 spec 8.6.1), over
// the v2 bytes it writes whatever OGXM_WRITE_V2 says: a match signature exists
// only in v2, so it can only be over v2 bytes.
IOResult match_signing_payload_json(const char* json, size_t len, size_t msig,
                                    std::vector<uint8_t>* out);

// The permanent v1 ingest path (OGXM_V2.md phase 4): v1 bytes through the
// frozen v1 reader, the v2 JSON projection and the v2 JSON parser to the v2
// writer. v2 bytes take the same projection and parser, so a converted file
// converts again to its own bytes. `why` names the v2 rule a refused file
// broke (v2::Error::OK when the refusal came from the v1 reader).
IOResult v1_to_v2(const uint8_t* data, size_t size, std::vector<uint8_t>* out, v2::Error* why = nullptr);

// Whether the document is a file the v2 writer would write, whatever
// OGXM_WRITE_V2 says: the v2 JSON parser, the writer's own refusals and the
// full validation of the bytes it wrote. The rule a refused document broke.
v2::Error v2_check_json(const char* json, size_t len);

}  // namespace ogxm
