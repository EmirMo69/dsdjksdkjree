#include "ogxm2_level.hpp"

namespace ogxm {
namespace v2 {

namespace {

bool ext_equal(const Ext& a, const Ext& b) { return a.mask == b.mask && a.bytes == b.bytes; }

bool rollouts_equal(const Rollout& a, const Rollout& b) {
    return a.trials == b.trials && a.truncation_depth == b.truncation_depth &&
           a.move_ply == b.move_ply && a.variance_reduction == b.variance_reduction &&
           a.seed == b.seed && a.budget_ms == b.budget_ms && a.match_policy == b.match_policy &&
           ext_equal(a.ext, b.ext);
}

template <class T> void inherit(std::optional<T>& out, const std::optional<T>& over, const std::optional<T>& parent) {
    out = over ? over : parent;
}

Rollout resolve_rollout(const std::optional<Rollout>& parent, const Rollout& over) {
    if (!parent) return over;
    Rollout r;
    inherit(r.trials, over.trials, parent->trials);
    inherit(r.truncation_depth, over.truncation_depth, parent->truncation_depth);
    inherit(r.move_ply, over.move_ply, parent->move_ply);
    inherit(r.variance_reduction, over.variance_reduction, parent->variance_reduction);
    inherit(r.seed, over.seed, parent->seed);
    inherit(r.budget_ms, over.budget_ms, parent->budget_ms);
    inherit(r.match_policy, over.match_policy, parent->match_policy);
    r.ext = over.ext;
    return r;
}

// An override field is redundant when it equals the value inherited.
template <class T> bool redundant(const std::optional<T>& over, const std::optional<T>& parent) {
    return over && parent && *over == *parent;
}

bool rollout_override_ok(const Rollout& parent, const Rollout& over) {
    if (redundant(over.trials, parent.trials) || redundant(over.truncation_depth, parent.truncation_depth) ||
        redundant(over.move_ply, parent.move_ply) ||
        redundant(over.variance_reduction, parent.variance_reduction) || redundant(over.seed, parent.seed) ||
        redundant(over.budget_ms, parent.budget_ms) || redundant(over.match_policy, parent.match_policy))
        return false;
    const bool any = over.trials || over.truncation_depth || over.move_ply || over.variance_reduction ||
                     over.seed || over.budget_ms || over.match_policy || !over.ext.empty();
    return any;
}

// The override half of one field: set where the resolved value differs from
// the parent's; false where the resolved value dropped one the parent has.
template <class T> bool diff_field(std::optional<T>& out, const std::optional<T>& resolved, const std::optional<T>& parent) {
    if (parent && !resolved) return false;
    if (resolved && !(parent && *parent == *resolved)) out = resolved;
    return true;
}

}  // namespace

Level resolve_level(const Level& parent, const std::optional<Level>& over) {
    if (!over) {
        Level r = parent;
        r.ext = Ext{};
        if (r.rollout) r.rollout->ext = Ext{};
        return r;
    }
    Level r;
    inherit(r.preset, over->preset, parent.preset);
    inherit(r.checker_ply, over->checker_ply, parent.checker_ply);
    inherit(r.cube_ply, over->cube_ply, parent.cube_ply);
    if (over->rollout) {
        r.rollout = resolve_rollout(parent.rollout, *over->rollout);
    } else if (!over->no_rollout && parent.rollout) {
        r.rollout = parent.rollout;
        r.rollout->ext = Ext{};
    }
    r.ext = over->ext;
    return r;
}

bool level_override_ok(const Level& parent, const Level& over) {
    if (over.rollout && over.no_rollout) return false;
    if (over.no_rollout && !parent.rollout) return false;
    if (redundant(over.preset, parent.preset) || redundant(over.checker_ply, parent.checker_ply) ||
        redundant(over.cube_ply, parent.cube_ply))
        return false;
    if (over.rollout && parent.rollout && !rollout_override_ok(*parent.rollout, *over.rollout)) return false;
    return over.preset || over.checker_ply || over.cube_ply || over.rollout || over.no_rollout || !over.ext.empty();
}

bool diff_level(const Level& parent, const Level& resolved, std::optional<Level>* out) {
    Level over;
    if (!diff_field(over.preset, resolved.preset, parent.preset) ||
        !diff_field(over.checker_ply, resolved.checker_ply, parent.checker_ply) ||
        !diff_field(over.cube_ply, resolved.cube_ply, parent.cube_ply))
        return false;
    if (resolved.no_rollout) return false;
    if (!resolved.rollout) {
        over.no_rollout = parent.rollout.has_value();
    } else if (!parent.rollout) {
        over.rollout = resolved.rollout;
    } else {
        const Rollout& p = *parent.rollout;
        const Rollout& q = *resolved.rollout;
        Rollout d;
        if (!diff_field(d.trials, q.trials, p.trials) ||
            !diff_field(d.truncation_depth, q.truncation_depth, p.truncation_depth) ||
            !diff_field(d.move_ply, q.move_ply, p.move_ply) ||
            !diff_field(d.variance_reduction, q.variance_reduction, p.variance_reduction) ||
            !diff_field(d.seed, q.seed, p.seed) || !diff_field(d.budget_ms, q.budget_ms, p.budget_ms) ||
            !diff_field(d.match_policy, q.match_policy, p.match_policy))
            return false;
        d.ext = q.ext;
        if (d.trials || d.truncation_depth || d.move_ply || d.variance_reduction || d.seed || d.budget_ms ||
            d.match_policy || !d.ext.empty())
            over.rollout = d;
    }
    over.ext = resolved.ext;
    const bool any = over.preset || over.checker_ply || over.cube_ply || over.rollout || over.no_rollout ||
                     !over.ext.empty();
    *out = any ? std::optional<Level>(over) : std::nullopt;
    return true;
}

bool levels_equal(const Level& a, const Level& b) {
    if (a.preset != b.preset || a.checker_ply != b.checker_ply || a.cube_ply != b.cube_ply ||
        a.no_rollout != b.no_rollout || a.rollout.has_value() != b.rollout.has_value() || !ext_equal(a.ext, b.ext))
        return false;
    return !a.rollout || rollouts_equal(*a.rollout, *b.rollout);
}

}  // namespace v2
}  // namespace ogxm
