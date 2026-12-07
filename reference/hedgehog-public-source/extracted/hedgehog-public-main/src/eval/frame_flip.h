#ifndef FRAME_FLIP_H
#define FRAME_FLIP_H

/*
 * THE perspective flip, written once.
 *
 * An output vector is always in the frame of ONE side. Converting it to the
 * other side's frame is a fixed rule over the six slots, and it is not a single
 * kind of operation: two slots map to themselves and four merely change places.
 *
 *   dst[0] = 1 - src[0]   win      AFFINE. P(I win) + P(they win) = 1, so the
 *                                  win slot self-maps and carries an offset.
 *   dst[1] = src[3]       gwin  <- their gloss   } a signed permutation with
 *   dst[2] = src[4]       bgwin <- their bgloss  } all four signs positive:
 *   dst[3] = src[1]       gloss <- their gwin    } these slots only SWAP, and
 *   dst[4] = src[2]       bgloss<- their bgwin   } no arithmetic touches them.
 *   dst[5] = -src[5]      cubeful  PURE NEGATION, with NO affine term. A
 *                                  zero-sum per-unit equity satisfies
 *                                  E_mine = -E_theirs exactly, so the cubeful
 *                                  slot self-maps like the win slot but takes a
 *                                  sign where the win slot takes a "1 -".
 *
 * The rule lived in nine hand-written copies. The widen to six slots
 * (ff089ef6) had to add the same one line to five of them and missed one, which
 * is the argument for this file existing: a copy that is only ALMOST the rule
 * is a wrong training signal rather than a crash.
 *
 * NOT every flip in the tree is this rule, and the ones that are not have been
 * deliberately left alone rather than forced through here. Each says so at its
 * own site:
 *   - eval_flip()'s SCALAR_EQUITY branch (src/eval/equity.h) negates `win` and
 *     zeroes the four probability slots: a different mapping entirely.
 *   - flip_eval_perspective() (src/training/rollout.hpp) drops `output_mode`.
 *   - my_flip() (tools/verify_targets.cpp) is a deliberate second derivation,
 *     whose whole value is being written independently of this one.
 *
 * WHY THE BODY IS PLAIN C. This header is reached from .c translation units
 * (src/cube/cube_decision.c and src/cube/cubeful_equity.c, both via equity.h).
 * The Makefile happens to compile those two with $(CXX), so C++ would build
 * today, but the file keeps to the C subset anyway - no namespace, no
 * constexpr, and a macro rather than NN_OUTPUT_SIZE, which expands to a C++
 * constant - so that nothing here is what forces that choice to stay. The
 * width cross-check below is the one C++-only part, and it is guarded.
 *
 * `src` and `dst` must not alias; every caller that flips in place goes through
 * a temporary, which is what the four swapped slots require.
 */

#define OGX_FRAME_FLIP_SLOTS 6

static inline void ogx_frame_flip(const float* src, float* dst) {
    dst[0] = 1.0f - src[0];
    dst[1] = src[3];
    dst[2] = src[4];
    dst[3] = src[1];
    dst[4] = src[2];
    dst[5] = -src[5];
}

#ifdef __cplusplus
#include "../nn/nn_config.hpp"
/* The flip writes one slot per network output. If the output vector widens
 * again, this fires at the instant of the widen and points at the one function
 * that has to learn the new slot - rather than leaving eight callers each
 * silently dropping it. */
static_assert(OGX_FRAME_FLIP_SLOTS == ogx::nn::OUTPUT_SIZE,
              "ogx_frame_flip writes one slot per network output: teach it the "
              "new slot (does it negate, self-map, or swap?), then update "
              "OGX_FRAME_FLIP_SLOTS.");
#endif

#endif
