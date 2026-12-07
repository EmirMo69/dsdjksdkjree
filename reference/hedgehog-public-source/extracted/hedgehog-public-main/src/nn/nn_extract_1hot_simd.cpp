// SIMD 1-hot pip-feature extraction.
//
// The 1-hot pip scan emits one feature per occupied point. The scalar version
// is a 24-iteration loop; this vectorizes the per-point index arithmetic 8 lanes
// at a time and uses CompressStore to emit only the occupied lanes, in point
// order — byte-identical output to the scalar loop, no per-point branch.
//
// Isolated TU: carries its own foreach_target dispatch so the Highway machinery
// does not have to be threaded through the rest of nn_features.cpp.

#undef HWY_TARGET_INCLUDE
#define HWY_TARGET_INCLUDE "nn/nn_extract_1hot_simd.cpp"
#include "hwy/foreach_target.h"
#include "hwy/highway.h"

#include <cstdint>

HWY_BEFORE_NAMESPACE();
namespace ogx_simd {
namespace HWY_NAMESPACE {
namespace hn = hwy::HWY_NAMESPACE;

// Emit 1-hot pip features for points 1..24 into idx (uint16). Returns count.
// feature = is_us*(24*CPP) + pip_idx*CPP + (level-1), where
//   is_us   = (colors[p] == perspective)
//   pip_idx = (perspective==WHITE) ? p-1 : 24-p   = pbase + psign*p
//   level   = min(count, CPP)        (count>0 for emitted points)
// All values fit int16 (max 23*8+7 + 192 = 383).
HWY_ATTR int extract_1hot_pips(const uint8_t* HWY_RESTRICT pips,
                               const uint8_t* HWY_RESTRICT colors,
                               int perspective, int CPP, uint16_t* HWY_RESTRICT idx) {
    const hn::CappedTag<int16_t, 8> d;
    const hn::Rebind<uint8_t, decltype(d)> d8;

    const int pbase = (perspective == 1 /*BG_WHITE*/) ? -1 : 24;
    const int psign = (perspective == 1) ? 1 : -1;

    const auto vCPP   = hn::Set(d, (int16_t)CPP);
    const auto vOurOff= hn::Set(d, (int16_t)(24 * CPP));
    const auto vPersp = hn::Set(d, (int16_t)perspective);
    const auto vPbase = hn::Set(d, (int16_t)pbase);
    const auto vPsign = hn::Set(d, (int16_t)psign);
    const auto vOne   = hn::Set(d, (int16_t)1);
    const auto vZero  = hn::Zero(d);

    int16_t* out = reinterpret_cast<int16_t*>(idx);   // feat >= 0 → same bits
    int na = 0;
    for (int pstart = 1; pstart <= 17; pstart += 8) {   // points 1-8, 9-16, 17-24
        const auto cnt = hn::PromoteTo(d, hn::LoadU(d8, pips + pstart));
        const auto col = hn::PromoteTo(d, hn::LoadU(d8, colors + pstart));
        const auto pvec = hn::Iota(d, (int16_t)pstart);
        // is_us in {0,1}: VecFromMask gives all-ones(-1)/0, AND with 1 → 1/0.
        const auto is_us = hn::And(hn::VecFromMask(d, hn::Eq(col, vPersp)), vOne);
        const auto pip_idx = hn::Add(vPbase, hn::Mul(vPsign, pvec));
        const auto level = hn::Min(cnt, vCPP);
        const auto feat = hn::Add(hn::Add(hn::Mul(is_us, vOurOff),
                                          hn::Mul(pip_idx, vCPP)),
                                  hn::Sub(level, vOne));
        const auto occ = hn::Ne(cnt, vZero);
        na += (int)hn::CompressStore(feat, occ, d, out + na);
    }
    return na;
}

}  // namespace HWY_NAMESPACE
}  // namespace ogx_simd
HWY_AFTER_NAMESPACE();

#if HWY_ONCE
namespace ogx_simd {
HWY_EXPORT(extract_1hot_pips);

extern "C" int nn_extract_1hot_pips_simd(const uint8_t* pips, const uint8_t* colors,
                                         int perspective, int CPP, uint16_t* idx) {
    return HWY_DYNAMIC_DISPATCH(extract_1hot_pips)(pips, colors, perspective, CPP, idx);
}
}  // namespace ogx_simd
#endif
