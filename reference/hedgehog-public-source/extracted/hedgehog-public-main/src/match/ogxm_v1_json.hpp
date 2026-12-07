#pragma once
// The frozen OGXM v1 JSON projection (see ogxm_v1_json.cpp). Nothing outside
// the v2 JSON layer, the v1 golden corpus and its generator calls it; every
// other caller wants ogxm_json.hpp.

#include "ogxm_io.hpp"
#include "ogxm_types.hpp"

#include <cstddef>
#include <string>

namespace ogxm {
namespace v1 {

std::string to_json(const OgxmMatch* match);
IOResult from_json(OgxmMatch* match, const char* json, size_t len);

}  // namespace v1
}  // namespace ogxm
