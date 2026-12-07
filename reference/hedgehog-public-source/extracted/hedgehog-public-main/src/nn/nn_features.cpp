#include "nn_features.hpp"
#include "nn_eval.hpp"
#include "dense_chain.hpp"
#include "nn_config.hpp"
#include "nn_format.hpp"
#include "../cube/cube_types.h"
#include <cstdio>
#include <cstring>

// SIMD 1-hot pip extractor (nn_extract_1hot_simd.cpp, Highway dynamic dispatch).
extern "C" int nn_extract_1hot_pips_simd(const uint8_t* pips, const uint8_t* colors,
                                         int perspective, int CPP, uint16_t* idx);

// Convert point number (1-24) to feature pip index based on perspective.
// This flips the board for black's perspective so features are symmetric:
// From each player's view, their home board maps to pip_idx 18-23,
// and opponent's home board maps to pip_idx 0-5.
static inline uint8_t get_pip_index(int point, uint8_t perspective) {
    return (perspective == BG_WHITE) ? (point - 1) : (24 - point);
}

// Extract sparse feature vector from board state.
//
// Encoding is selected at compile time via NN_FEATURE_ENCODING:
//   0 = N-hot: N checkers activates features for levels 1..N
//   1 = 1-hot: N checkers activates only the level-N feature
//
// See nn_config.hpp for complete feature layout documentation.
extern "C" void nn_extract_features(BoardState state, uint8_t perspective, NNFeatureVector* fv) {
    fv->num_active = 0;

    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);

    // Feature layout: 24 points × 2 sides × CHECKERS_PER_POINT levels
    // Opponent checkers: indices [0, 24*CPP), Our checkers: [24*CPP, 48*CPP)
    const int CPP = NN_CHECKERS_PER_POINT;

    for (int p = 1; p <= 24; p++) {
        uint8_t count = pips[p];
        if (count == 0) continue;

        uint8_t is_us = (colors[p] == perspective);
        uint8_t pip_idx = get_pip_index(p, perspective);

        uint8_t level = (count > CPP) ? CPP : count;

        if constexpr (ogx::nn::ENCODING_IS_NHOT) {
            // N-hot: activate features for levels 1 through 'level'
            for (uint8_t c = 1; c <= level; c++) {
                if (fv->num_active >= NN_FEATURES) break;
                fv->feature_indices[fv->num_active] = is_us * (24 * CPP) + pip_idx * CPP + (c - 1);
                fv->feature_counts[fv->num_active] = 1;
                fv->num_active++;
            }
        } else {
            // 1-hot: activate only the single feature for 'level'
            if (fv->num_active < NN_FEATURES) {
                fv->feature_indices[fv->num_active] = is_us * (24 * CPP) + pip_idx * CPP + (level - 1);
                fv->feature_counts[fv->num_active] = 1;
                fv->num_active++;
            }
        }
    }

    uint8_t our_bar_pos = (perspective == BG_WHITE) ? 0 : 25;
    uint8_t opp_bar_pos = (perspective == BG_WHITE) ? 25 : 0;

    // Bar features start after pip features: 24 * 2 * CPP
    const int bar_base = 24 * 2 * CPP;

    // Our bar
    uint8_t bar_count = pips[our_bar_pos];
    if (bar_count > 0) {
        uint8_t level = (bar_count > CPP) ? CPP : bar_count;

        if constexpr (ogx::nn::ENCODING_IS_NHOT) {
            for (uint8_t c = 1; c <= level; c++) {
                if (fv->num_active >= NN_FEATURES) break;
                fv->feature_indices[fv->num_active] = bar_base + c - 1;
                fv->feature_counts[fv->num_active] = 1;
                fv->num_active++;
            }
        } else {
            if (fv->num_active < NN_FEATURES) {
                fv->feature_indices[fv->num_active] = bar_base + (level - 1);
                fv->feature_counts[fv->num_active] = 1;
                fv->num_active++;
            }
        }
    }

    // Opponent bar
    uint8_t opp_bar_count = pips[opp_bar_pos];
    if (opp_bar_count > 0) {
        uint8_t level = (opp_bar_count > CPP) ? CPP : opp_bar_count;

        if constexpr (ogx::nn::ENCODING_IS_NHOT) {
            for (uint8_t c = 1; c <= level; c++) {
                if (fv->num_active >= NN_FEATURES) break;
                fv->feature_indices[fv->num_active] = bar_base + CPP + c - 1;
                fv->feature_counts[fv->num_active] = 1;
                fv->num_active++;
            }
        } else {
            if (fv->num_active < NN_FEATURES) {
                fv->feature_indices[fv->num_active] = bar_base + CPP + (level - 1);
                fv->feature_counts[fv->num_active] = 1;
                fv->num_active++;
            }
        }
    }

    // Borne-off features
    //
    // N-hot: If N checkers are borne off, features for levels 0 through N are active.
    //        Level range: 0-15. Zero borne off = level-0 feature active.
    //        The explicit level-0 signal is critical for gammon detection.
    //
    // 1-hot: Exactly one feature active per player, indicating the borne-off count.
    //        Level range: 0-15. Zero borne off = level-0 feature active.
    //        This explicit level-0 signal helps with gammon detection.
    //
    // Uses bg_checker_count() which counts checkers on board + bar
    uint8_t opponent = 1 - perspective;
    int our_borne_off = 15 - bg_checker_count(state, perspective);
    int opp_borne_off = 15 - bg_checker_count(state, opponent);
    if (our_borne_off < 0) our_borne_off = 0;
    if (opp_borne_off < 0) opp_borne_off = 0;

    if constexpr (ogx::nn::ENCODING_IS_NHOT) {
        // N-hot: activate levels 0 through borne_off count (level-0 always active)
        for (int level = 0; level <= our_borne_off; level++) {
            if (fv->num_active >= NN_FEATURES) break;
            fv->feature_indices[fv->num_active] = ogx::nn::OUR_BORNE_OFF_BASE + level;
            fv->feature_counts[fv->num_active] = 1;
            fv->num_active++;
        }
        for (int level = 0; level <= opp_borne_off; level++) {
            if (fv->num_active >= NN_FEATURES) break;
            fv->feature_indices[fv->num_active] = ogx::nn::OPP_BORNE_OFF_BASE + level;
            fv->feature_counts[fv->num_active] = 1;
            fv->num_active++;
        }
    } else {
        // 1-hot: single feature per player (level 0-15)
        if (fv->num_active < NN_FEATURES) {
            fv->feature_indices[fv->num_active] = ogx::nn::OUR_BORNE_OFF_BASE + our_borne_off;
            fv->feature_counts[fv->num_active] = 1;
            fv->num_active++;
        }
        if (fv->num_active < NN_FEATURES) {
            fv->feature_indices[fv->num_active] = ogx::nn::OPP_BORNE_OFF_BASE + opp_borne_off;
            fv->feature_counts[fv->num_active] = 1;
            fv->num_active++;
        }
    }
}

extern "C" void nn_feature_print(const NNFeatureVector* fv) {
    printf("Active features: %d\n", fv->num_active);
    for (int i = 0; i < fv->num_active; i++) {
        printf("  idx=%d count=%d\n", fv->feature_indices[i], fv->feature_counts[i]);
    }
}

// Cube block layout, four columns (docs/plans/CUBEFUL_EVALUATOR.md section
// 11.8): the three-way mover-relative ownership one-hot at +0..+2, then the
// is_cube_action bit at +3.
static constexpr int AUX_CUBE_ACTION_SLOT = 3;

// The ownership one-hot is a DIRECT INDEX off CubeOwnership, which is only
// legitimate while that enum's declaration order is the block's column order.
static_assert(EQUITY_CENTERED_CUBE == 0 && EQUITY_WE_OWN_CUBE == 1 &&
              EQUITY_OPPONENT_OWNS == 2,
              "cube block layout is [centered, mine, theirs] off CubeOwnership");
static_assert(AUX_CUBE_ACTION_SLOT + 1 == ogx::nn::format::AUX_BLOCK_CUBE_FEATURES,
              "cube block is three ownership columns plus the action bit");

// First index of the aux tail: the borne-off base plus the borne-off block's
// width, so the tail starts exactly where the last base block ends.
//
// This equals nn_encoding_feature_count(enc) minus the aux term whenever
// pip_zero_explicit and bar_zero_explicit are 0, which is every shipped
// encoding and the only case this extractor handles at all: it has no level-0
// pip or bar feature to emit, so those two flags widen the counters' answer
// without widening anything written here. Deriving the base from the blocks
// this function actually writes keeps the tail flush against them either way.
//
// Exported, because the trainer's partial freeze (FREEZE_INPUT_BOARD) divides
// the input matrix on exactly this index, and a second derivation of it would
// be a boundary free to drift from the one the extractor writes at.
extern "C" int nn_aux_block_base(const FeatureEncoding* enc) {
    const int bar_base = 24 * 2 * enc->pip_levels;
    const int borne_off_base = bar_base + 2 * enc->bar_levels;
    const int boff_width = enc->borne_off_levels + (enc->borne_off_zero_explicit ? 1 : 0);
    return borne_off_base + 2 * boff_width;
}

// Emit the FEAT aux tail into `out`, returning how many indices were written.
// Every one is a one-hot, so the caller's trailing memset gives each a count of
// 1, which is what the quantized-exactness argument at nn_eval.cpp requires.
//
// The cube block emits its ownership column ALWAYS and the action column only
// when the flag is set. The MATCH block emits NOTHING: it is reserved until M6,
// so it contributes width and never an index, which is exactly what leaves its
// fourteen weight columns without gradient.
static int emit_aux_features(const FeatureEncoding* enc, const NNAuxContext* aux,
                             uint16_t* out) {
    int n = 0;
    int base = nn_aux_block_base(enc);

    if (enc->aux_blocks & ogx::nn::format::AUX_BLOCK_CUBE) {
        // Clamp rather than trust the caller: an out-of-range ownership would
        // index past the cube block and into the reserved match block, which is
        // the one thing this tail must never do.
        int own = (int)aux->ownership;
        if (own < 0 || own > (int)EQUITY_OPPONENT_OWNS) own = (int)EQUITY_CENTERED_CUBE;
        out[n++] = (uint16_t)(base + own);
        if (aux->is_cube_action) out[n++] = (uint16_t)(base + AUX_CUBE_ACTION_SLOT);
        base += ogx::nn::format::AUX_BLOCK_CUBE_FEATURES;
    }

    // AUX_BLOCK_MATCH: reserved and inert until M6. aux->our_away and
    // aux->their_away are accepted and ignored here by design.
    (void)base;
    return n;
}

// Runtime encoding-aware feature extraction
extern "C" void nn_extract_features_with_encoding_aux(BoardState state, uint8_t perspective,
                                                       const FeatureEncoding* enc,
                                                       const NNAuxContext* aux,
                                                       NNFeatureVector* fv) {
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);

    const bool is_nhot = (enc->encoding_style == 0);
    const int CPP = enc->pip_levels;

    // Pip feature layout: 24 points × 2 sides × pip_levels
    // Opponent checkers: indices [0, 24*CPP), Our checkers: [24*CPP, 48*CPP)
    // (the base below is `is_us * 24*CPP`, so is_us == 0 is the first block;
    // this comment had the two sides the wrong way round)
    //
    // The old inner loop paid, per emitted feature, a
    // `num_active >= max_features` bound branch and a `feature_counts = 1`
    // store, plus a serial `num_active++` dependency. All three are removed
    // here:
    //   - No bound check. What licenses that is a STRUCTURAL bound on the
    //     index space, not a count any position reaches: at most one side
    //     occupies a point, so pip ≤ 24*pip_levels, bars ≤ 2*bar_levels and
    //     borne-off ≤ 2*boff_levels, which at the shipped config is
    //     192 + 16 + 32 = 240, far under the NN_FEATURES (=432) array. The
    //     count a real position actually produces is bounded by the 30
    //     checkers and is much smaller: n-hot emits, per side,
    //     (15 - borne_off - bar) + min(bar, pip_levels) + (borne_off + 1) = 16,
    //     so ~32 in total on essentially every position, while 1-hot emits one
    //     feature per occupied point, so 10 at the opening and ≤ 28 spread.
    //   - Counts are all 1 (n-hot and 1-hot alike) → one memset at the end.
    //   - Each thermometer run writes exactly `level` consecutive indices via a
    //     countable loop the compiler can vectorize (linear base+c store), with
    //     `na` advanced once per run instead of per element.
    // Output (indices, order, counts) is byte-identical to the scalar version.
    uint16_t* idx = fv->feature_indices;
    int na = 0;

    if (is_nhot) {
        for (int p = 1; p <= 24; p++) {
            uint8_t count = pips[p];
            if (count == 0) continue;
            uint8_t is_us = (colors[p] == perspective);
            uint8_t pip_idx = get_pip_index(p, perspective);
            int level = (count > CPP) ? CPP : count;
            int base = is_us * (24 * CPP) + pip_idx * CPP;
            for (int c = 0; c < level; c++) idx[na + c] = (uint16_t)(base + c);
            na += level;
        }
    } else {
        // 1-hot: SIMD scan over points 1..24 (vectorized index math +
        // CompressStore of occupied lanes; see nn_extract_1hot_simd.cpp). Output
        // (occupied points in point order) is byte-identical to the scalar loop.
        na = nn_extract_1hot_pips_simd(pips, colors, perspective, CPP, idx);
    }

    uint8_t our_bar_pos = (perspective == BG_WHITE) ? 0 : 25;
    uint8_t opp_bar_pos = (perspective == BG_WHITE) ? 25 : 0;

    // Bar features start after pip features: 24 * 2 * CPP
    const int bar_base = 24 * 2 * CPP;
    const int bar_levels = enc->bar_levels;

    // Our bar
    uint8_t bar_count = pips[our_bar_pos];
    if (bar_count > 0) {
        int level = (bar_count > bar_levels) ? bar_levels : bar_count;
        if (is_nhot) {
            for (int c = 0; c < level; c++) idx[na + c] = (uint16_t)(bar_base + c);
            na += level;
        } else {
            idx[na++] = (uint16_t)(bar_base + (level - 1));
        }
    }

    // Opponent bar
    uint8_t opp_bar_count = pips[opp_bar_pos];
    if (opp_bar_count > 0) {
        int level = (opp_bar_count > bar_levels) ? bar_levels : opp_bar_count;
        if (is_nhot) {
            for (int c = 0; c < level; c++) idx[na + c] = (uint16_t)(bar_base + bar_levels + c);
            na += level;
        } else {
            idx[na++] = (uint16_t)(bar_base + bar_levels + (level - 1));
        }
    }

    // Borne-off features
    const int borne_off_base = bar_base + 2 * bar_levels;
    const int boff_levels = enc->borne_off_levels;
    const int boff_zero_mode = enc->borne_off_zero_explicit;  // 0=implicit,1=cumulative,2=exclusive
    const bool boff_zero_explicit = (boff_zero_mode != 0);

    uint8_t opponent = 1 - perspective;
    int our_borne_off = 15 - bg_checker_count(state, perspective);
    int opp_borne_off = 15 - bg_checker_count(state, opponent);
    if (our_borne_off < 0) our_borne_off = 0;
    if (opp_borne_off < 0) opp_borne_off = 0;

    // Cap to max levels
    if (our_borne_off > boff_levels) our_borne_off = boff_levels;
    if (opp_borne_off > boff_levels) opp_borne_off = boff_levels;

    int our_boff_base = borne_off_base;
    int opp_boff_base = borne_off_base + boff_levels + (boff_zero_explicit ? 1 : 0);

    if (is_nhot) {
        if (boff_zero_mode == BORNE_OFF_ZERO_EXCLUSIVE) {
            // Exclusive-zero: level-0 active IFF exactly 0 off (its own gammon
            // feature), else cumulative levels 1..N.
            if (our_borne_off == 0) idx[na++] = (uint16_t)(our_boff_base);
            else for (int level = 1; level <= our_borne_off; level++)
                idx[na++] = (uint16_t)(our_boff_base + level);
            if (opp_borne_off == 0) idx[na++] = (uint16_t)(opp_boff_base);
            else for (int level = 1; level <= opp_borne_off; level++)
                idx[na++] = (uint16_t)(opp_boff_base + level);
        } else {
            // N-hot cumulative: activate levels start..count (level-0 always
            // active when boff_zero_explicit -> "0 off" is the absence of level-1).
            int start_level = boff_zero_explicit ? 0 : 1;
            for (int level = start_level; level <= our_borne_off; level++)
                idx[na++] = (uint16_t)(our_boff_base + level);
            for (int level = start_level; level <= opp_borne_off; level++)
                idx[na++] = (uint16_t)(opp_boff_base + level);
        }
    } else {
        // 1-hot: single feature per player (level 0-boff_levels)
        idx[na++] = (uint16_t)(our_boff_base + our_borne_off);
        idx[na++] = (uint16_t)(opp_boff_base + opp_borne_off);
    }

    // Aux tail, AFTER opponent borne-off. Appending here and not earlier is what
    // leaves every existing feature base unchanged, so no delta variant needs
    // editing; and appending BEFORE the memset below is what gives each new
    // one-hot its count of 1 for free.
    if (enc->aux_blocks) na += emit_aux_features(enc, aux, &idx[na]);

    fv->num_active = (uint16_t)na;
    memset(fv->feature_counts, 1, (size_t)na);
}

extern "C" void nn_extract_features_with_encoding(BoardState state, uint8_t perspective,
                                                   const FeatureEncoding* enc, NNFeatureVector* fv) {
    // No cube state here. For an encoding carrying AUX_BLOCK_CUBE we default to
    // CENTERED and no cube action, exactly as the bare dense extractor defaults
    // to CUBE_CENTERED; callers with real cube state must use the _aux sibling.
    NNAuxContext aux;
    nn_aux_context_init(&aux);
    nn_extract_features_with_encoding_aux(state, perspective, enc, &aux, fv);
}

// Network-aware feature extraction
extern "C" void nn_extract_features_for_aux(const NNEvalNetwork* nn, BoardState state,
                                            uint8_t perspective, const NNAuxContext* aux,
                                            NNFeatureVector* fv) {
    nn_extract_features_with_encoding_aux(state, perspective, &nn->feature_encoding, aux, fv);
}

extern "C" void nn_extract_features_for(const NNEvalNetwork* nn, BoardState state,
                                        uint8_t perspective, NNFeatureVector* fv) {
    nn_extract_features_with_encoding(state, perspective, &nn->feature_encoding, fv);
}

// The cube-capability predicates. One bit, asked here rather than at the call
// sites so the bitmask constant stays inside the layer that owns the layout.
extern "C" int nn_encoding_reads_cube(const FeatureEncoding* enc) {
    return (enc && (enc->aux_blocks & ogx::nn::format::AUX_BLOCK_CUBE)) ? 1 : 0;
}

extern "C" int nn_reads_cube(const NNEvalNetwork* nn) {
    return nn ? nn_encoding_reads_cube(&nn->feature_encoding) : 0;
}

extern "C" int nn_compute_feature_delta(
    BoardState old_state,
    BoardState new_state,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    *num_added = 0;
    *num_removed = 0;

    const int CPP = NN_CHECKERS_PER_POINT;
    const int bar_base = 24 * 2 * CPP;

    uint8_t old_pips[26], old_colors[26];
    uint8_t new_pips[26], new_colors[26];
    bg_get_pips(old_state, old_pips, old_colors);
    bg_get_pips(new_state, new_pips, new_colors);

    // Process regular pips (1-24)
    for (int p = 1; p <= 24; p++) {
        uint8_t old_count = old_pips[p];
        uint8_t new_count = new_pips[p];
        uint8_t old_color = old_colors[p];
        uint8_t new_color = new_colors[p];

        // Skip if pip unchanged
        if (old_count == new_count && (old_count == 0 || old_color == new_color)) {
            continue;
        }

        uint8_t pip_idx = get_pip_index(p, perspective);

        if constexpr (ogx::nn::ENCODING_IS_NHOT) {
            // N-hot encoding: incremental level updates
            if (old_count == 0 || new_count == 0 || old_color != new_color) {
                // Color changed or pip went to/from empty: remove all old, add all new
                if (old_count > 0) {
                    uint8_t is_us_old = (old_color == perspective);
                    uint8_t max_feat_old = (old_count > CPP) ? CPP : old_count;
                    for (uint8_t c = 1; c <= max_feat_old; c++) {
                        if (*num_removed >= NN_MAX_DELTA_FEATURES) break;
                        removed_indices[*num_removed] = is_us_old * (24 * CPP) + pip_idx * CPP + (c - 1);
                        removed_counts[*num_removed] = 1;
                        (*num_removed)++;
                    }
                }
                if (new_count > 0) {
                    uint8_t is_us_new = (new_color == perspective);
                    uint8_t max_feat_new = (new_count > CPP) ? CPP : new_count;
                    for (uint8_t c = 1; c <= max_feat_new; c++) {
                        if (*num_added >= NN_MAX_DELTA_FEATURES) break;
                        added_indices[*num_added] = is_us_new * (24 * CPP) + pip_idx * CPP + (c - 1);
                        added_counts[*num_added] = 1;
                        (*num_added)++;
                    }
                }
            } else {
                // Same color, just count changed: only update delta levels
                uint8_t is_us = (old_color == perspective);
                uint8_t old_max = (old_count > CPP) ? CPP : old_count;
                uint8_t new_max = (new_count > CPP) ? CPP : new_count;

                if (old_max < new_max) {
                    for (uint8_t c = old_max + 1; c <= new_max; c++) {
                        if (*num_added >= NN_MAX_DELTA_FEATURES) break;
                        added_indices[*num_added] = is_us * (24 * CPP) + pip_idx * CPP + (c - 1);
                        added_counts[*num_added] = 1;
                        (*num_added)++;
                    }
                } else if (old_max > new_max) {
                    for (uint8_t c = new_max + 1; c <= old_max; c++) {
                        if (*num_removed >= NN_MAX_DELTA_FEATURES) break;
                        removed_indices[*num_removed] = is_us * (24 * CPP) + pip_idx * CPP + (c - 1);
                        removed_counts[*num_removed] = 1;
                        (*num_removed)++;
                    }
                }
            }
        } else {
            // 1-hot encoding: always remove old level, add new level
            if (old_count > 0) {
                uint8_t is_us_old = (old_color == perspective);
                uint8_t old_level = (old_count > CPP) ? CPP : old_count;
                if (*num_removed < NN_MAX_DELTA_FEATURES) {
                    removed_indices[*num_removed] = is_us_old * (24 * CPP) + pip_idx * CPP + (old_level - 1);
                    removed_counts[*num_removed] = 1;
                    (*num_removed)++;
                }
            }
            if (new_count > 0) {
                uint8_t is_us_new = (new_color == perspective);
                uint8_t new_level = (new_count > CPP) ? CPP : new_count;
                if (*num_added < NN_MAX_DELTA_FEATURES) {
                    added_indices[*num_added] = is_us_new * (24 * CPP) + pip_idx * CPP + (new_level - 1);
                    added_counts[*num_added] = 1;
                    (*num_added)++;
                }
            }
        }
    }

    // Process bar positions
    uint8_t our_bar_pos = (perspective == BG_WHITE) ? 0 : 25;
    uint8_t opp_bar_pos = (perspective == BG_WHITE) ? 25 : 0;

    // Our bar
    uint8_t old_bar = old_pips[our_bar_pos];
    uint8_t new_bar = new_pips[our_bar_pos];
    if (old_bar != new_bar) {
        uint8_t old_level = (old_bar > CPP) ? CPP : old_bar;
        uint8_t new_level = (new_bar > CPP) ? CPP : new_bar;

        if constexpr (ogx::nn::ENCODING_IS_NHOT) {
            // N-hot: incremental level updates
            if (old_level < new_level) {
                for (uint8_t c = old_level + 1; c <= new_level; c++) {
                    if (*num_added >= NN_MAX_DELTA_FEATURES) break;
                    added_indices[*num_added] = bar_base + c - 1;
                    added_counts[*num_added] = 1;
                    (*num_added)++;
                }
            } else if (old_level > new_level) {
                for (uint8_t c = new_level + 1; c <= old_level; c++) {
                    if (*num_removed >= NN_MAX_DELTA_FEATURES) break;
                    removed_indices[*num_removed] = bar_base + c - 1;
                    removed_counts[*num_removed] = 1;
                    (*num_removed)++;
                }
            }
        } else {
            // 1-hot: remove old level, add new level
            if (old_bar > 0 && *num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = bar_base + (old_level - 1);
                removed_counts[*num_removed] = 1;
                (*num_removed)++;
            }
            if (new_bar > 0 && *num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = bar_base + (new_level - 1);
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
    }

    // Opponent bar
    uint8_t old_opp_bar = old_pips[opp_bar_pos];
    uint8_t new_opp_bar = new_pips[opp_bar_pos];
    if (old_opp_bar != new_opp_bar) {
        uint8_t old_level = (old_opp_bar > CPP) ? CPP : old_opp_bar;
        uint8_t new_level = (new_opp_bar > CPP) ? CPP : new_opp_bar;

        if constexpr (ogx::nn::ENCODING_IS_NHOT) {
            // N-hot: incremental level updates
            if (old_level < new_level) {
                for (uint8_t c = old_level + 1; c <= new_level; c++) {
                    if (*num_added >= NN_MAX_DELTA_FEATURES) break;
                    added_indices[*num_added] = bar_base + CPP + c - 1;
                    added_counts[*num_added] = 1;
                    (*num_added)++;
                }
            } else if (old_level > new_level) {
                for (uint8_t c = new_level + 1; c <= old_level; c++) {
                    if (*num_removed >= NN_MAX_DELTA_FEATURES) break;
                    removed_indices[*num_removed] = bar_base + CPP + c - 1;
                    removed_counts[*num_removed] = 1;
                    (*num_removed)++;
                }
            }
        } else {
            // 1-hot: remove old level, add new level
            if (old_opp_bar > 0 && *num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = bar_base + CPP + (old_level - 1);
                removed_counts[*num_removed] = 1;
                (*num_removed)++;
            }
            if (new_opp_bar > 0 && *num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = bar_base + CPP + (new_level - 1);
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
    }

    // Borne-off feature delta computation
    uint8_t opponent = 1 - perspective;
    int old_our_borne_off = 15 - bg_checker_count(old_state, perspective);
    int new_our_borne_off = 15 - bg_checker_count(new_state, perspective);
    int old_opp_borne_off = 15 - bg_checker_count(old_state, opponent);
    int new_opp_borne_off = 15 - bg_checker_count(new_state, opponent);
    if (old_our_borne_off < 0) old_our_borne_off = 0;
    if (new_our_borne_off < 0) new_our_borne_off = 0;
    if (old_opp_borne_off < 0) old_opp_borne_off = 0;
    if (new_opp_borne_off < 0) new_opp_borne_off = 0;

    if constexpr (ogx::nn::ENCODING_IS_NHOT) {
        // N-hot: borne-off only increases, so we only add new levels (never remove)
        // Levels are 0-15, with level-0 always active; only add levels beyond old count
        for (int level = old_our_borne_off + 1; level <= new_our_borne_off; level++) {
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = ogx::nn::OUR_BORNE_OFF_BASE + level;
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
        for (int level = old_opp_borne_off + 1; level <= new_opp_borne_off; level++) {
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = ogx::nn::OPP_BORNE_OFF_BASE + level;
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
    } else {
        // 1-hot: remove old level, add new level (levels are 0-15)
        if (old_our_borne_off != new_our_borne_off) {
            if (*num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = ogx::nn::OUR_BORNE_OFF_BASE + old_our_borne_off;
                removed_counts[*num_removed] = 1;
                (*num_removed)++;
            }
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = ogx::nn::OUR_BORNE_OFF_BASE + new_our_borne_off;
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
        if (old_opp_borne_off != new_opp_borne_off) {
            if (*num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = ogx::nn::OPP_BORNE_OFF_BASE + old_opp_borne_off;
                removed_counts[*num_removed] = 1;
                (*num_removed)++;
            }
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = ogx::nn::OPP_BORNE_OFF_BASE + new_opp_borne_off;
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
    }

    return *num_added + *num_removed;
}

// Emit the n-hot/1-hot feature delta for one regular board point (1..24).
// Shared by the full-scan (`_decoded`) and touched-point (`_touched`) deltas so
// the per-point logic lives in exactly one place. No-ops when the point is
// unchanged, so it is safe to call on a superset of the changed points.
static inline void emit_regular_pip_delta(
    const FeatureEncoding* enc, int p, uint8_t perspective,
    uint8_t old_count, uint8_t old_color, uint8_t new_count, uint8_t new_color,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    // Skip if pip unchanged
    if (old_count == new_count && (old_count == 0 || old_color == new_color)) {
        return;
    }

    const bool is_nhot = (enc->encoding_style == 0);
    const int CPP = enc->pip_levels;
    uint8_t pip_idx = get_pip_index(p, perspective);

    if (is_nhot) {
        // N-hot encoding: incremental level updates
        if (old_count == 0 || new_count == 0 || old_color != new_color) {
            // Color changed or pip went to/from empty: remove all old, add all new
            if (old_count > 0) {
                uint8_t is_us_old = (old_color == perspective);
                uint8_t max_feat_old = (old_count > CPP) ? CPP : old_count;
                for (uint8_t c = 1; c <= max_feat_old; c++) {
                    if (*num_removed >= NN_MAX_DELTA_FEATURES) break;
                    removed_indices[*num_removed] = is_us_old * (24 * CPP) + pip_idx * CPP + (c - 1);
                    removed_counts[*num_removed] = 1;
                    (*num_removed)++;
                }
            }
            if (new_count > 0) {
                uint8_t is_us_new = (new_color == perspective);
                uint8_t max_feat_new = (new_count > CPP) ? CPP : new_count;
                for (uint8_t c = 1; c <= max_feat_new; c++) {
                    if (*num_added >= NN_MAX_DELTA_FEATURES) break;
                    added_indices[*num_added] = is_us_new * (24 * CPP) + pip_idx * CPP + (c - 1);
                    added_counts[*num_added] = 1;
                    (*num_added)++;
                }
            }
        } else {
            // Same color, just count changed: only update delta levels
            uint8_t is_us = (old_color == perspective);
            uint8_t old_max = (old_count > CPP) ? CPP : old_count;
            uint8_t new_max = (new_count > CPP) ? CPP : new_count;

            if (old_max < new_max) {
                for (uint8_t c = old_max + 1; c <= new_max; c++) {
                    if (*num_added >= NN_MAX_DELTA_FEATURES) break;
                    added_indices[*num_added] = is_us * (24 * CPP) + pip_idx * CPP + (c - 1);
                    added_counts[*num_added] = 1;
                    (*num_added)++;
                }
            } else if (old_max > new_max) {
                for (uint8_t c = new_max + 1; c <= old_max; c++) {
                    if (*num_removed >= NN_MAX_DELTA_FEATURES) break;
                    removed_indices[*num_removed] = is_us * (24 * CPP) + pip_idx * CPP + (c - 1);
                    removed_counts[*num_removed] = 1;
                    (*num_removed)++;
                }
            }
        }
    } else {
        // 1-hot encoding: always remove old level, add new level
        if (old_count > 0) {
            uint8_t is_us_old = (old_color == perspective);
            uint8_t old_level = (old_count > CPP) ? CPP : old_count;
            if (*num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = is_us_old * (24 * CPP) + pip_idx * CPP + (old_level - 1);
                removed_counts[*num_removed] = 1;
                (*num_removed)++;
            }
        }
        if (new_count > 0) {
            uint8_t is_us_new = (new_color == perspective);
            uint8_t new_level = (new_count > CPP) ? CPP : new_count;
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = is_us_new * (24 * CPP) + pip_idx * CPP + (new_level - 1);
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
    }
}

// Exclusive-zero borne-off delta for one player: active(0)={L0}, active(n>=1)=
// {L1..Ln}. Emits the exact set-difference between active(old) and active(new)
// (removed = old\new, added = new\old) so full-refresh == refresh(old)+delta for
// ANY transition, both directions (the 0<->1 boundary swaps L0 <-> L1). Base is
// the player's borne-off block base; counts are already clamped to [0,boff_levels].
static inline void emit_boff_exclusive_delta(
    int base, int old_count, int new_count,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    if (old_count == new_count) return;
    if (old_count == 0) {
        // {L0} -> {L1..new}: remove L0, add L1..new (new>=1)
        if (*num_removed < NN_MAX_DELTA_FEATURES) {
            removed_indices[*num_removed] = (uint16_t)base;
            removed_counts[*num_removed] = 1; (*num_removed)++;
        }
        for (int l = 1; l <= new_count; l++)
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = (uint16_t)(base + l);
                added_counts[*num_added] = 1; (*num_added)++;
            }
    } else if (new_count == 0) {
        // {L1..old} -> {L0}: remove L1..old, add L0 (reverse/unmake direction)
        for (int l = 1; l <= old_count; l++)
            if (*num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = (uint16_t)(base + l);
                removed_counts[*num_removed] = 1; (*num_removed)++;
            }
        if (*num_added < NN_MAX_DELTA_FEATURES) {
            added_indices[*num_added] = (uint16_t)base;
            added_counts[*num_added] = 1; (*num_added)++;
        }
    } else if (new_count > old_count) {
        for (int l = old_count + 1; l <= new_count; l++)
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = (uint16_t)(base + l);
                added_counts[*num_added] = 1; (*num_added)++;
            }
    } else {  // new_count < old_count, both >= 1
        for (int l = new_count + 1; l <= old_count; l++)
            if (*num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = (uint16_t)(base + l);
                removed_counts[*num_removed] = 1; (*num_removed)++;
            }
    }
}

// Emit the bar + borne-off feature delta. O(1) (a handful of int compares), so
// it runs unconditionally in both delta variants. Shared for DRY.
static inline void emit_bar_borne_off_delta(
    const FeatureEncoding* enc, const BoardDecode* old_d, const BoardDecode* new_d,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    const bool is_nhot = (enc->encoding_style == 0);
    const int CPP = enc->pip_levels;
    const int bar_levels = enc->bar_levels;
    const int bar_base = 24 * 2 * CPP;

    const uint8_t* old_pips = old_d->pips;
    const uint8_t* new_pips = new_d->pips;

    // Process bar positions
    uint8_t our_bar_pos = (perspective == BG_WHITE) ? 0 : 25;
    uint8_t opp_bar_pos = (perspective == BG_WHITE) ? 25 : 0;

    // Our bar
    uint8_t old_bar = old_pips[our_bar_pos];
    uint8_t new_bar = new_pips[our_bar_pos];
    if (old_bar != new_bar) {
        uint8_t old_level = (old_bar > bar_levels) ? bar_levels : old_bar;
        uint8_t new_level = (new_bar > bar_levels) ? bar_levels : new_bar;

        if (is_nhot) {
            // N-hot: incremental level updates
            if (old_level < new_level) {
                for (uint8_t c = old_level + 1; c <= new_level; c++) {
                    if (*num_added >= NN_MAX_DELTA_FEATURES) break;
                    added_indices[*num_added] = bar_base + c - 1;
                    added_counts[*num_added] = 1;
                    (*num_added)++;
                }
            } else if (old_level > new_level) {
                for (uint8_t c = new_level + 1; c <= old_level; c++) {
                    if (*num_removed >= NN_MAX_DELTA_FEATURES) break;
                    removed_indices[*num_removed] = bar_base + c - 1;
                    removed_counts[*num_removed] = 1;
                    (*num_removed)++;
                }
            }
        } else {
            // 1-hot: remove old level, add new level
            if (old_bar > 0 && *num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = bar_base + (old_level - 1);
                removed_counts[*num_removed] = 1;
                (*num_removed)++;
            }
            if (new_bar > 0 && *num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = bar_base + (new_level - 1);
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
    }

    // Opponent bar
    uint8_t old_opp_bar = old_pips[opp_bar_pos];
    uint8_t new_opp_bar = new_pips[opp_bar_pos];
    if (old_opp_bar != new_opp_bar) {
        uint8_t old_level = (old_opp_bar > bar_levels) ? bar_levels : old_opp_bar;
        uint8_t new_level = (new_opp_bar > bar_levels) ? bar_levels : new_opp_bar;

        if (is_nhot) {
            // N-hot: incremental level updates
            if (old_level < new_level) {
                for (uint8_t c = old_level + 1; c <= new_level; c++) {
                    if (*num_added >= NN_MAX_DELTA_FEATURES) break;
                    added_indices[*num_added] = bar_base + bar_levels + c - 1;
                    added_counts[*num_added] = 1;
                    (*num_added)++;
                }
            } else if (old_level > new_level) {
                for (uint8_t c = new_level + 1; c <= old_level; c++) {
                    if (*num_removed >= NN_MAX_DELTA_FEATURES) break;
                    removed_indices[*num_removed] = bar_base + bar_levels + c - 1;
                    removed_counts[*num_removed] = 1;
                    (*num_removed)++;
                }
            }
        } else {
            // 1-hot: remove old level, add new level
            if (old_opp_bar > 0 && *num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = bar_base + bar_levels + (old_level - 1);
                removed_counts[*num_removed] = 1;
                (*num_removed)++;
            }
            if (new_opp_bar > 0 && *num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = bar_base + bar_levels + (new_level - 1);
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
    }

    // Borne-off feature delta computation
    const int borne_off_base = bar_base + 2 * bar_levels;
    const int boff_levels = enc->borne_off_levels;
    const int boff_zero_mode = enc->borne_off_zero_explicit;  // 0=implicit,1=cumulative,2=exclusive
    const bool boff_zero_explicit = (boff_zero_mode != 0);

    int our_boff_base = borne_off_base;
    int opp_boff_base = borne_off_base + boff_levels + (boff_zero_explicit ? 1 : 0);

    // Borne-off counts are precomputed (clamped >= 0) in the decode; pick
    // ours/opp by perspective.
    int old_our_borne_off = (perspective == BG_WHITE) ? old_d->white_off : old_d->black_off;
    int new_our_borne_off = (perspective == BG_WHITE) ? new_d->white_off : new_d->black_off;
    int old_opp_borne_off = (perspective == BG_WHITE) ? old_d->black_off : old_d->white_off;
    int new_opp_borne_off = (perspective == BG_WHITE) ? new_d->black_off : new_d->white_off;

    // Cap to max levels
    if (old_our_borne_off > boff_levels) old_our_borne_off = boff_levels;
    if (new_our_borne_off > boff_levels) new_our_borne_off = boff_levels;
    if (old_opp_borne_off > boff_levels) old_opp_borne_off = boff_levels;
    if (new_opp_borne_off > boff_levels) new_opp_borne_off = boff_levels;

    if (is_nhot && boff_zero_mode == BORNE_OFF_ZERO_EXCLUSIVE) {
        // Exclusive-zero: level-0 is the "exactly 0 off" feature, so a 0<->1
        // transition both removes and adds. Use the exact set-difference helper.
        emit_boff_exclusive_delta(our_boff_base, old_our_borne_off, new_our_borne_off,
            added_indices, added_counts, num_added,
            removed_indices, removed_counts, num_removed);
        emit_boff_exclusive_delta(opp_boff_base, old_opp_borne_off, new_opp_borne_off,
            added_indices, added_counts, num_added,
            removed_indices, removed_counts, num_removed);
    } else if (is_nhot) {
        // N-hot cumulative: borne-off only increases, so we only add new levels
        // (never remove). Level-0 (when present) is always active.
        for (int level = old_our_borne_off + 1; level <= new_our_borne_off; level++) {
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = our_boff_base + level;
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
        for (int level = old_opp_borne_off + 1; level <= new_opp_borne_off; level++) {
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = opp_boff_base + level;
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
    } else {
        // 1-hot: remove old level, add new level (levels are 0-boff_levels)
        if (old_our_borne_off != new_our_borne_off) {
            if (*num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = our_boff_base + old_our_borne_off;
                removed_counts[*num_removed] = 1;
                (*num_removed)++;
            }
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = our_boff_base + new_our_borne_off;
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
        if (old_opp_borne_off != new_opp_borne_off) {
            if (*num_removed < NN_MAX_DELTA_FEATURES) {
                removed_indices[*num_removed] = opp_boff_base + old_opp_borne_off;
                removed_counts[*num_removed] = 1;
                (*num_removed)++;
            }
            if (*num_added < NN_MAX_DELTA_FEATURES) {
                added_indices[*num_added] = opp_boff_base + new_opp_borne_off;
                added_counts[*num_added] = 1;
                (*num_added)++;
            }
        }
    }
}

// Runtime encoding-aware delta computation, decoded core. Operates on two
// pre-decoded boards (one bg_decode each, done by the caller), so the
// per-search-node hot path can share a single child decode across both
// perspectives. Scans all 24 board points.
extern "C" int nn_compute_feature_delta_decoded(
    const FeatureEncoding* enc,
    const BoardDecode* old_d,
    const BoardDecode* new_d,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    *num_added = 0;
    *num_removed = 0;

    for (int p = 1; p <= 24; p++) {
        emit_regular_pip_delta(enc, p, perspective,
            old_d->pips[p], old_d->colors[p], new_d->pips[p], new_d->colors[p],
            added_indices, added_counts, num_added,
            removed_indices, removed_counts, num_removed);
    }
    emit_bar_borne_off_delta(enc, old_d, new_d, perspective,
        added_indices, added_counts, num_added,
        removed_indices, removed_counts, num_removed);

    return *num_added + *num_removed;
}

// Move-driven (touched-points) delta: identical output to `_decoded` but the
// regular-pip scan visits only the board points in `touched` (the points that
// actually changed, as produced by bg_decode_delta), instead of all 24. `old_d`
// is the parent decode, `new_d` the bg_decode_delta-patched child decode.
// `touched` must be ascending so the emitted feature order matches `_decoded`.
// The O(1) bar/borne-off block runs unconditionally (cheap; reads old_d/new_d).
extern "C" int nn_compute_feature_delta_touched(
    const FeatureEncoding* enc,
    const BoardDecode* old_d,
    const BoardDecode* new_d,
    const uint8_t* touched, int n_touched,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    *num_added = 0;
    *num_removed = 0;

    for (int i = 0; i < n_touched; i++) {
        int p = touched[i];
        emit_regular_pip_delta(enc, p, perspective,
            old_d->pips[p], old_d->colors[p], new_d->pips[p], new_d->colors[p],
            added_indices, added_counts, num_added,
            removed_indices, removed_counts, num_removed);
    }
    emit_bar_borne_off_delta(enc, old_d, new_d, perspective,
        added_indices, added_counts, num_added,
        removed_indices, removed_counts, num_removed);

    return *num_added + *num_removed;
}

// Cached-parent delta: caller already decoded the (parent) old board; we decode
// only the new board. Used by the search hot path where the parent decode is
// threaded down from the level above.
extern "C" int nn_compute_feature_delta_cached_with_encoding(
    const BoardDecode* old_d,
    BoardState new_state,
    uint8_t perspective,
    const FeatureEncoding* enc,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    BoardDecode new_d;
    bg_decode(new_state, &new_d);
    return nn_compute_feature_delta_decoded(
        enc, old_d, &new_d, perspective,
        added_indices, added_counts, num_added,
        removed_indices, removed_counts, num_removed
    );
}

// Runtime encoding-aware delta from two raw board states (decodes both).
// Thin wrapper over the decoded core for the ~20 cold call sites.
extern "C" int nn_compute_feature_delta_with_encoding(
    BoardState old_state,
    BoardState new_state,
    uint8_t perspective,
    const FeatureEncoding* enc,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    BoardDecode old_d, new_d;
    bg_decode(old_state, &old_d);
    bg_decode(new_state, &new_d);
    return nn_compute_feature_delta_decoded(
        enc, &old_d, &new_d, perspective,
        added_indices, added_counts, num_added,
        removed_indices, removed_counts, num_removed
    );
}

// Network-aware delta computation
extern "C" int nn_compute_feature_delta_for(
    const NNEvalNetwork* nn,
    BoardState old_state,
    BoardState new_state,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    return nn_compute_feature_delta_with_encoding(
        old_state, new_state, perspective, &nn->feature_encoding,
        added_indices, added_counts, num_added,
        removed_indices, removed_counts, num_removed
    );
}

// Network-aware cached-parent delta (reads encoding from network).
extern "C" int nn_compute_feature_delta_cached_for(
    const NNEvalNetwork* nn,
    const BoardDecode* old_d,
    BoardState new_state,
    uint8_t perspective,
    uint16_t* added_indices, uint8_t* added_counts, int* num_added,
    uint16_t* removed_indices, uint8_t* removed_counts, int* num_removed
) {
    return nn_compute_feature_delta_cached_with_encoding(
        old_d, new_state, perspective, &nn->feature_encoding,
        added_indices, added_counts, num_added,
        removed_indices, removed_counts, num_removed
    );
}

// ============================================================================
// Dense float input networks
//
// This build ships the sparse-NNUE feature encoders only. A model whose FEAT
// chunk declares EncodingType::DENSE_FLOAT carries an input layout this engine
// has no extractor for, so nn_load_ensemble_ogxf refuses it outright rather
// than letting it run on a zero vector. These entry points stay defined for
// ABI compatibility and produce a zero vector if reached.
// ============================================================================

extern "C" int nn_dense_layout_supported(uint8_t layout_code) {
    // CUSTOM means "the caller supplies the vector itself", which is still a
    // coherent thing to load. Every other layout needs an extractor this build
    // does not link, so the loader refuses those models by name.
    return layout_code == (uint8_t)ogx::nn::format::DenseFeatureLayout::CUSTOM ? 1 : 0;
}

extern "C" void nn_extract_dense_layout(uint8_t /*layout_code*/, uint32_t input_size,
                                        BoardState /*state*/, uint8_t /*perspective*/,
                                        CubeOwner /*cube_owner*/, float* out) {
    for (uint32_t i = 0; i < input_size; i++) out[i] = 0.0f;
}

extern "C" void nn_extract_dense_for_with_cube(const NNEvalNetwork* nn,
                                                BoardState state,
                                                uint8_t perspective,
                                                CubeOwner cube_owner,
                                                float* out) {
    if (!nn->dense_chain) return;
    nn_extract_dense_layout(nn->dense_chain->layout, nn->dense_chain->input_size,
                            state, perspective, cube_owner, out);
}

extern "C" void nn_extract_dense_for(const NNEvalNetwork* nn, BoardState state,
                                      uint8_t perspective, float* out) {
    nn_extract_dense_for_with_cube(nn, state, perspective, CUBE_CENTERED, out);
}
