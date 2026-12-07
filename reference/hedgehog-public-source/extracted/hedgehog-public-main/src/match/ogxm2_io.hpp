#pragma once
// OGXM v2 binary I/O (docs/documentation/OGXM_FORMAT_SPEC.md).
//
// load() enforces every rule the spec makes a hard error and drops what it
// says to drop (an invalid CLCK or VIDO body, a VIDO mark addressing no ply).
// save() refuses what load() would reject, by loading its own output before
// returning it (I6), and adds the writer-only refusals: CLCK and VIDO input the
// canonical writer cannot represent, and an ANNO key naming a field (8.4.2).
//
// Replay-dependent rules (M1, M3, M4, M9, A4) are not checked here; the loaded
// file reports nothing about positions.

#include "ogxm2_error.hpp"
#include "ogxm2_types.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ogxm {
namespace v2 {

// The newest format this reader loads. READER_MAJOR is also the client floor:
// wasm/Makefile.wasm writes it into ogx.version.json as `min_client`, and the
// API sends it with a converted upload (OGXM_V2.md section 6).
constexpr uint16_t READER_MAJOR = 2;
constexpr uint16_t READER_MINOR = 3;
// The codec's release within READER_MAJOR.READER_MINOR, reset to 0 when the
// minor moves. `ogxm_version()` answers the three, and the mirror tags the
// release `ogxm-v<major>.<minor>.<patch>` from the same numbers.
constexpr uint16_t LIBRARY_PATCH = 2;

Error load(const uint8_t* data, size_t size, File* out);

// The minor version save() writes: the file's own, raised to the lowest minor
// that defines every field, rule and enum value it uses (2.1).
uint16_t written_minor(const File& f);
// The min_reader_minor save() writes: the file's own, raised to the lowest
// minor whose reader does not refuse a rule the file uses (2.1).
uint16_t written_min_reader_minor(const File& f);
Error save(const File& file, Bytes* out);

// 6.1, over a file's MTCH and GAME payloads as stored.
Error match_digest(const uint8_t* data, size_t size, Digest* out);

// The bytes a SIGN (8.1.1) or an MSIG (8.6.1) signs, computed from a file as
// stored: never from a re-serialisation, which could differ in an unknown
// field. `block` and `msig` are 0-based among the file's ANAL and MSIG
// sections.
Error analysis_signing_payload(const uint8_t* data, size_t size, size_t block, Bytes* out);
Error match_signing_payload(const uint8_t* data, size_t size, size_t msig, Bytes* out);

}  // namespace v2
}  // namespace ogxm
