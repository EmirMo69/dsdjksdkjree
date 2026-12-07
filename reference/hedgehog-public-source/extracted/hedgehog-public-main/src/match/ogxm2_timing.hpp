#pragma once
// The two fixed-layout OGXM v2 bodies (docs/documentation/OGXM_FORMAT_SPEC.md X1): CLCK,
// the clock (8.2), and VIDO, the source video (8.3). Neither is a record, and an
// invalid body is dropped rather than failing the load, so decoding returns
// nothing instead of an error. Encoding is canonical: a decoded canonical body
// encodes to the same bytes (13.4), and a non-canonical one converges in one
// pass.

#include "ogxm2_error.hpp"
#include "ogxm2_types.hpp"

#include <optional>
#include <vector>

namespace ogxm {
namespace v2 {

// `ply_count` is the file's; `plies_per_game` the ply count of each GAME.
std::optional<Clock> decode_clock(const uint8_t* data, size_t size, size_t ply_count);
Error encode_clock(const Clock& clock, size_t ply_count, Bytes* out);

std::optional<Video> decode_video(const uint8_t* data, size_t size, const std::vector<size_t>& plies_per_game);
Error encode_video(const Video& video, const std::vector<size_t>& plies_per_game, Bytes* out);

}  // namespace v2
}  // namespace ogxm
