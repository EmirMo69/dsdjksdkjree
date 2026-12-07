#pragma once
// The OGXM v2 `level` tiers (docs/documentation/OGXM_FORMAT_SPEC.md 6.4): the fold from a
// stored override to the effective level, the diff back, and L1/L2. The file
// stores overrides and the JSON projection carries resolved levels (J9), so
// the reader and the writer must fold identically; one pair of functions with
// one test between them (plan 7.3.1) is how they do.
//
// A tier with no level recorded is the empty Level. An effective level never
// carries `no_rollout`. Unknown fields (`ext`) belong to the tier that stored
// them and are not inherited.

#include "ogxm2_types.hpp"

namespace ogxm {
namespace v2 {

// The effective level of a tier from its parent's effective level and the
// override it stores, if any.
Level resolve_level(const Level& parent, const std::optional<Level>& override_);

// L1 and L2: the override carries at least one field, none equal to what it
// inherits, and not both `rollout` and `no_rollout`.
bool level_override_ok(const Level& parent, const Level& override_);

// The minimal override that resolves to `resolved` under `parent`, or false
// when `resolved` lacks a field its parent has, which no override can clear.
bool diff_level(const Level& parent, const Level& resolved, std::optional<Level>* override_);

// Every field compared, `preset`, the whole `rollout` and unknown fields
// included: the equality A1 and A5 use.
bool levels_equal(const Level& a, const Level& b);

}  // namespace v2
}  // namespace ogxm
