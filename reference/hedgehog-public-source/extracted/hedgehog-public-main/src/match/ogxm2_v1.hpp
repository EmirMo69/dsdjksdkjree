#pragma once
// The OGXM v1 model and the v2 model, both ways (docs/plans/OGXM_V2.md phases 1
// and 4).
//
// from_v1 is phase 4's conversion applied to one v1 model: it keeps what v1
// stored in its v2 form, drops what v2 derives, and applies the correction list,
// so a v1 file and the v2 file it converts to project the same JSON except for
// that list. It never fails. A v1 model that v2 would reject (8.1 (k))
// converts as stored, and the v2 writer refuses it.
//
// to_v1 feeds the v1 writer under OGXM_WRITE_V2=0. It REFUSES match
// content v1 cannot store (IOResult::UNREPRESENTABLE) and DROPS analysis content
// v1 cannot store, which is what v1's own parser did with keys it did not know.
// Producers already write several such keys (a cube decision's `is_free_cube`,
// a browser analysis's `model_name`), so refusing them would send those
// analyses to the JSON fallback.
//
// The round trip is a projection, not an identity. to_v1(from_v1(m)) differs
// from m where v2 derives what v1 stored (a Crawford flag, a decision ply equal
// to its block's, a rollout shortlist none of whose alternatives was rolled
// out), and a second trip changes nothing. So a v1 signature over a model that
// the first trip changes stops verifying, and one made after it keeps verifying.

#include "ogxm2_types.hpp"
#include "ogxm_io.hpp"
#include "ogxm_types.hpp"

namespace ogxm {
namespace v2 {

void from_v1(const OgxmMatch& m, File* out);

// The correction list (OGXM_V2.md phase 4): what a v1 source meant by what it
// stored, as v2 says it. Both v1 routes end in it, from_v1 for a v1 model and
// the JSON parser for a v1 document (J1), so one v1 match reads the same
// either way. Running it twice changes nothing.
void apply_v1_corrections(File* f);

IOResult to_v1(const File& f, OgxmMatch* out);

}  // namespace v2
}  // namespace ogxm
