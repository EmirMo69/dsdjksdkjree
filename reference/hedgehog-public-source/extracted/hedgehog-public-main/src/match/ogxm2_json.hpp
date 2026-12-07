#pragma once
// The OGXM v2 JSON projection (docs/documentation/OGXM_JSON_SPEC.md; spec Appendix
// A): what to_json emits for a v2 model and what from_json accepts.
//
// The key tables come from the schema, so a record's plain fields go through
// one codec driven by visit(); what the spec settles record by record (J0's
// inherited spellings, the resolved levels of J9, the grouping of DECS by ply,
// the derived keys of section 7) is written out here.
//
// from_json reads a document without `ogxm` as the v1 projection it is (J1),
// through this same parser and then the correction list from_v1 ends in
// (apply_v1_corrections), so a v1 document is read at v2's precision and one
// codec reads every document. In a v2 document it reads a derived
// key only as an EDIT: a v1 consumer that changes a v2 document writes the v1
// key (`timestamp`, a decision's `ply`, `rolled_out`, `missed_double`,
// `is_crawford`), so a derived key whose value differs from what the document's
// own fields derive is applied as the field it stands for (JSON spec 7). A
// derived key that agrees, or that stands for no field, is ignored.
//
// The parser is lenient where v1's was, since v1-era code still writes into
// these documents: a null is an absent key, a value of the wrong type is
// ignored, and a probability or an equity loss out of range is clamped. It is
// strict where a v2 writer could lose data: a decision with no place on its
// ply is refused (PLACEMENT), except in a v1 document, read as v1 always was.

#include "ogxm2_error.hpp"
#include "ogxm2_types.hpp"

#include <cstddef>
#include <string>

namespace ogxm {
namespace v2 {

std::string to_json(const File& f);

Error from_json(const char* json, size_t len, File* out);

}  // namespace v2
}  // namespace ogxm
