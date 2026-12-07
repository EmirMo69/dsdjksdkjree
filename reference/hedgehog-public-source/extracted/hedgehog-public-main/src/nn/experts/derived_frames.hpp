#ifndef OGX_NN_EXPERTS_DERIVED_FRAMES_HPP
#define OGX_NN_EXPERTS_DERIVED_FRAMES_HPP

// OGX derived-feature frames — the single, engine-neutral home for the
// higher-level expert quantities that build on the board primitives. The expert
// registry (via src/nn/dense_helpers.hpp) and the dense-import extractors both
// call these, so a registered expert value and its matching dense-layout
// component are identical BY CONSTRUCTION (one implementation, not two).
//
// These features were figured out from backgammon principles.
//
// Header-only (inline): these are pure, stateless functions with no global
// state, so every translation unit that needs them (registry facade or a
// per-engine dense extractor) gets one shared inline definition — no separate
// object to link, and no per-target source-list bookkeeping.

#include "../../backgammon.hpp"
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace ogx::nn::experts {

// ---- Race derived scalars -------------------------------------------------
// One side's race scan into an anBoard[25] (indices 0..23 = the side's
// 1..24-point, index 24 = bar) plus the borne-off count.
struct RaceSide {
    unsigned int board[25];
    int menOff;
};

inline RaceSide race_scan_side(const uint8_t pips[26], const uint8_t colors[26], uint8_t side) {
    RaceSide r{};
    int on_board_total = 0;
    int my_bar = (side == BG_WHITE) ? 0 : 25;
    if (pips[my_bar] > 0) {
        r.board[24] = pips[my_bar];
        on_board_total += pips[my_bar];
    }
    for (int p = 1; p <= 24; p++) {
        if (pips[p] == 0 || colors[p] != side) continue;
        int side_pt = (side == BG_WHITE) ? (25 - p) : p;  // 1..24
        r.board[side_pt - 1] = pips[p];
        on_board_total += pips[p];
    }
    int men_off = 15 - on_board_total;
    r.menOff = men_off < 0 ? 0 : men_off;
    return r;
}

// Quadrant-weighted crossover count over one side's anBoard: nCross =
// Σ_{q∈{1,2,3}} q · Σ_{i∈[6q,6q+6)} board[i] (the home quadrant q=0 adds 0).
inline unsigned int race_ncross(const unsigned int board[25]) {
    unsigned int nCross = 0;
    for (unsigned int q = 1; q < 4; q++) {
        for (unsigned int i = 6 * q; i < 6 * q + 6; i++) {
            unsigned int nc = board[i];
            if (nc) nCross += nc * q;
        }
    }
    return nCross;
}

// nCross/10 crossover scalar for one side (the race-scalar expert value).
inline float race_ncross_side(BoardState state, uint8_t side) {
    uint8_t pips[26], colors[26];
    bg_get_pips(state, pips, colors);
    RaceSide s = race_scan_side(pips, colors, side);
    return race_ncross(s.board) / 10.0f;
}

// Full 109-slot race side vector: [0..91] 23 points × 4 one-hot/thermometer
// features, [92..105] 14-bit bear-off thermometer, [106] tier-weighted count,
// [107] pip-weighted sum, [108] (pip+count) scalar.
inline void race_side_vector(const int side[25], float out109[109]) {
    // Tier/pip/rearmost precompute over the side's half board (index 24 = bar).
    int count = 0, pip = 0, rearmost = -1;
    for (int i = 0; i < 24; i++) {
        int c = side[i];
        if (c) {
            rearmost = i;
            count += c;
            pip += (c < 2) ? i : (c * i);
        }
    }
    if (side[24]) {
        rearmost = 24;
        count += side[24];
        pip += (side[24] < 2) ? 24 : (side[24] * 24);
    }

    for (int i = 0; i < 109; i++) out109[i] = 0.0f;

    for (int i = 0; i < 23; i++) {       // one-sided base, 23 points
        int c = side[i];
        int b = i * 4;
        out109[b + 0] = (c == 1) ? 1.0f : 0.0f;
        out109[b + 1] = (c >= 2) ? 1.0f : 0.0f;
        out109[b + 2] = (c >= 3) ? 1.0f : 0.0f;
        out109[b + 3] = (c >= 4) ? (c - 3) * 0.5f : 0.0f;
    }
    int n_off = 15 - count;              // bear-off thermometer
    if (n_off < 0) n_off = 0;
    if (n_off > 14) n_off = 14;
    for (int k = 0; k < n_off; k++) out109[92 + k] = 1.0f;

    int a = 0;                           // tier-weighted / pip-weighted tails
    int bsum = 0;
    for (int i = 6; i <= rearmost; i++) {
        if (i >= 0 && i < 25 && side[i] != 0) {
            int tier = (i < 12) ? 1 : ((i < 18) ? 2 : 3);
            a += side[i] * tier;
            bsum += side[i] * (i + 1);
        }
    }
    out109[106] = 0.1f * a;
    out109[107] = 0.02f * bsum;
    out109[108] = 0.01f * (pip + count);
}

// ---- Contact structural frame --------------------------------------------
// The 25 contact-family structural features for one perspective, built on the
// two own-frame 25-int half boards (me/opp; index 0=ace .. 23=24pt, 24=bar).
// One coherent family figured out from backgammon principles — bear-off
// progress, shot geometry, home-board structure, builder / back-checker load.
// Several slots are output-compatible with the contact / crashed / special
// dense layouts.
//
// Shot-count lookup tables and the shot analyzer are global backgammon lookups
// (see experts/shot_tables.cpp); the inline frame reaches them through these
// extern accessors rather than owning a second copy.
extern "C" const int* shot_count_table_1();
extern "C" const int* shot_count_table_2();
extern "C" void shot_analyze(const int me[25], const int opp[25], int me_rear,
                             int opp_low, int opp_high, int out3[3]);

// Scale constants for the contact-family features.
inline constexpr float S_BACK     = 0.2f;
inline constexpr float S_PIP      = 1.0f / 167.0f;
inline constexpr float S_POS      = 0.01f;
inline constexpr float S_PT       = 1.0f / 24.0f;
inline constexpr float S_HOME     = 1.0f / 6.0f;
inline constexpr float S_SHOT     = 1.0f / 36.0f;
inline constexpr float S_SHOTDIST = 1.0f / 432.0f;
inline constexpr float S_WEXP     = 1.0f / 3600.0f;
inline constexpr float S_SPREAD   = 1.0f / 400.0f;
inline constexpr float S_HSTRUCT  = 1.0f / 294.0f;
inline constexpr float S_BACK2    = 0.25f;
inline constexpr float S_BACK1    = 0.125f;

// One side's precomputed structural scalars: checker count, pip sum, rearmost
// occupied index, made-point bitmask, and the lowest/highest blot index.
struct SideScalars {
    int count;
    int pip;
    int rearmost;
    int made_mask;
    int lowest_blot;
    int highest_blot;
};

inline SideScalars precompute_side(const int* side) {
    SideScalars s;
    s.count = 0;
    s.pip = 0;
    s.rearmost = -1;
    s.made_mask = 0;
    s.lowest_blot = -1;
    s.highest_blot = -1;
    for (int i = 0; i < 24; i++) {
        int c = side[i];
        if (c) {
            s.rearmost = i;
            s.count += c;
            if (c < 2) {
                s.pip += i;
                s.highest_blot = i;
                if (s.lowest_blot == -1) s.lowest_blot = i;
            } else {
                s.pip += c * i;
                s.made_mask |= (1 << i);
            }
        }
    }
    int c = side[24];
    if (c) {
        s.rearmost = 24;
        s.count += c;
        if (c < 2) {
            s.pip += 24;
        } else {
            s.pip += c * 24;
            s.made_mask |= (1 << 24);
        }
    }
    return s;
}

// Builder count (feature #17): excess checkers ("builders") above the made-point
// requirement, distance-weighted toward the outfield, with home-board demand
// netted out. c==2 contributes 0 (a made point, no builder); c==1 blots in the
// hi region still count.
inline float builder_count(const int* me, int span_bound, int me_rear) {
    long esi = 0;
    long edi = 0;
    int bar = me[24];
    esi += (long)bar * 24;
    edi += bar;
    int p3 = (me_rear == 24) ? 23 : me_rear;
    int p2 = (span_bound > 12) ? (span_bound + 1) : 12;
    int pp = p3;
    while (pp >= p2) {                  // hi region: skip c==0 and c==2
        int c = me[pp];
        if (c != 0) {
            int d = std::abs(c - 2);
            edi += d;
            esi += (long)pp * d;
        }
        pp -= 1;
    }
    while (pp >= 6) {                   // mid region
        int c = me[pp];
        if (c != 0) {
            edi += c;
            esi += (long)c * pp;
        }
        pp -= 1;
    }
    for (int i = 5; i >= 0; i--) {      // home 5..0: demand netting
        int c = me[i];
        if (c > 2) {
            int b = c - 2;
            esi += (long)b * i;
            edi += b;
        } else if (c < 2) {
            int b = 2 - c;
            if (b <= edi) {
                esi -= (long)i * b;
                edi -= b;
            }
        }
    }
    if (esi < 0) esi = 0;
    return (float)((double)esi * 0.01);
}

// Made-point connectivity ratio (feature #18): 1 minus the gap-penalty fraction
// across the span from the rearmost to the frontmost made point.
inline float made_structure(int made_mask) {
    int ebx = made_mask & 0xFFFFFE;
    if (ebx == 0) return 0.0f;
    int H = 0;
    { int v = ebx; while (v >>= 1) H++; }
    ebx ^= (1 << H);
    if (ebx == 0) return 0.0f;
    int esi = 0;
    int edi = 0;
    while (true) {
        int b = 0;
        { int v = ebx; while (v >>= 1) b++; }
        int gap = H - b;
        if (gap <= 6) edi += 11;
        else if (gap <= 11) edi += 13 - gap;
        ebx ^= (1 << b);
        esi += 11;
        if (ebx == 0) break;
    }
    return (float)((double)(esi - edi) / (double)esi);
}

// The 25 contact-family feature values for one perspective. me/opp are 25-int
// own-frame arrays. `race` drops the shot-analyzer slots; `crashed` zeroes the
// crashed-layout-excluded slots.
inline void compute_features(const int* me, const int* opp, bool race,
                             bool crashed, float f[25]) {
    const int* SHOT1 = shot_count_table_1();
    const int* SHOT2 = shot_count_table_2();
    for (int i = 0; i < 25; i++) f[i] = 0.0f;

    SideScalars pre = precompute_side(me);
    SideScalars pre_opp = precompute_side(opp);
    int me_count = pre.count;
    int me_pip = pre.pip;
    int me_rear = pre.rearmost;
    int me_mask = pre.made_mask;
    int opp_rear = pre_opp.rearmost;
    int opp_mask = pre_opp.made_mask;

    int local_18 = 23 - opp_rear;

    // #0a-c bear-off thermometer (×1/5) on borne_off = 15 - count
    int borne_off = 15 - me_count;
    if (borne_off < 11) {
        if (borne_off < 6) {
            f[0] = S_BACK * borne_off;
        } else {
            f[0] = 1.0f;
            f[1] = S_BACK * (borne_off - 5);
        }
    } else {
        f[0] = 1.0f;
        f[1] = 1.0f;
        f[2] = S_BACK * (borne_off - 10);
    }

    // #1 (k=3) span pip sum ×1/167
    {
        int acc = 0;
        int rank = 2;
        for (int i = 24 - opp_rear; i <= me_rear; i++) {
            if (i >= 0 && i < 25 && me[i] != 0)
                acc += (me[i] == 1) ? rank : (me[i] * rank);
            rank += 1;
        }
        f[3] = S_PIP * acc;
    }

    // #21 (k=23) positional sum ×1/100
    {
        int acc = 0;
        if (local_18 > 0) {
            for (int i = 0; i < local_18; i++) {
                if (me[i] != 0) acc += (i + 1) * me[i];
            }
        }
        f[23] = S_POS * acc;
    }

    // #17 (k=19) builder count
    f[19] = builder_count(me, local_18, me_rear);

    // #2 (k=4) rearmost point ×1/24
    f[4] = S_PT * me_rear;

    // #3 (k=5) rearmost MADE point ×1/24
    int rear_made;
    {
        int iv = (me_rear == 24) ? 23 : me_rear;
        while (iv > -1 && me[iv] < 2) iv -= 1;
        rear_made = iv;
        f[5] = S_PT * rear_made;
    }

    // #4 (k=6) home/outer made-point measure ×1/6 (sentinel 2.0)
    {
        int iVar8 = 0;
        if (rear_made > 17) {
            for (int p = 18; p <= rear_made; p++) {
                if (me[p] >= 2) { iVar8 = 24 - p; break; }
            }
        }
        if (iVar8 == 0) {
            for (int p = 17; p > 11; p--) {
                if (me[p] >= 2) { iVar8 = 24 - p; break; }
            }
        }
        f[6] = (iVar8 == 0) ? 2.0f : S_HOME * iVar8;
    }

    // #5/#6/#7 (k=7,8,9) shot analyzer
    if (!race) {
        int out3[3];
        shot_analyze(me, opp, me_rear, pre_opp.lowest_blot,
                        pre_opp.highest_blot, out3);
        f[7] = S_SHOTDIST * out3[0];
        f[8] = S_SHOT * out3[1];
        f[9] = S_SHOT * out3[2];
    }

    // #8 (k=10) direct shot count + #22 (k=24) combination
    {
        int shift = (local_18 + 1) & 0x1F;
        int idx = (me_mask >> shift) & 0xFFF;
        f[10] = S_SHOT * SHOT1[idx];
        f[24] = S_SHOT * SHOT2[idx];
    }

    // #9 (k=11) 36 - min SHOT1 over [15..opp.rear]; #10 (k=12) sq
    {
        int m = 36;
        for (int i = 15; i < 24 - local_18; i++) {
            int v = SHOT1[(me_mask >> ((24 - i) & 0x1F)) & 0xFFF];
            if (v < m) m = v;
        }
        f[11] = S_SHOT * (36 - m);
        f[12] = f[11] * f[11];

        // #11 (k=13) extend min over [15..23]; #12 (k=14) sq
        if (local_18 < 0) m = 36;
        for (int i = 15; i < 24; i++) {
            int v = SHOT1[(me_mask >> ((24 - i) & 0x1F)) & 0xFFF];
            if (v < m) m = v;
        }
        f[13] = S_SHOT * (36 - m);
        f[14] = f[13] * f[13];
    }

    // #13 (k=15) distance-weighted blot exposure ×1/3600
    {
        int acc = 0;
        for (int i = 6; i <= me_rear; i++) {
            if (i >= 0 && i < 25 && me[i] != 0)
                acc += SHOT1[(opp_mask >> ((24 - i) & 0x1F)) & 0xFFF] *
                       (i - 5) * me[i];
        }
        f[15] = S_WEXP * acc;
    }

    // #14 (k=16) per-checker spread ×1/400
    {
        int centroid = me_pip;
        if (me_count != 0) centroid = (me_count - 1 + me_pip) / me_count;
        int tot = 0;
        int spread = 0;
        for (int i = centroid + 1; i <= me_rear; i++) {
            if (i >= 0 && i < 25) {
                int c = me[i];
                if (c != 0) {
                    tot += c;
                    spread += (i - centroid) * c * (i - centroid);
                }
            }
        }
        if (tot != 0) spread = (spread + tot - 1) / tot;
        f[16] = S_SPREAD * spread;
    }

    // #15 (k=17) home-board combinatorial term ×1/294, gated on me bar
    if (me[24] >= 1) {
        int iVar2 = 0;
        bool two_plus = me[24] > 1;
        for (int i = 0; i < 6; i++) {
            if (opp[i] < 2) {
                if (two_plus) {
                    for (int j = i + 1; j < 6; j++) {
                        if (opp[j] >= 2) iVar2 += j * 2 + 2;
                    }
                }
            } else {
                iVar2 += i * 4 + 4;
                for (int j = i + 1; j < 6; j++) {
                    if (opp[j] < 2) {
                        if (two_plus) iVar2 += i * 2 + 2;
                    } else {
                        iVar2 += (j + i) * 2 + 4;
                    }
                }
            }
        }
        f[17] = S_HSTRUCT * iVar2;
    }

    // #16 (k=18) home-board points made ×1/36
    {
        int n_home = 0;
        for (int i = 0; i < 6; i++) if (opp[i] >= 2) n_home++;
        f[18] = S_SHOT * (36 - (n_home - 6) * (n_home - 6));
    }

    // #18 (k=20) made-point connectivity ratio
    f[20] = made_structure(me_mask);

    // #19 (k=21) / #20 (k=22) back-checker counts (×1/4, ×1/8)
    {
        int nback_pts = 0;
        for (int i = 18; i < 24; i++) if (me[i] >= 2) nback_pts++;
        int back_sum = 0;
        for (int i = 18; i < 25; i++) back_sum += me[i];
        if (nback_pts >= 2) f[21] = (back_sum - 3) * S_BACK2;
        else if (nback_pts == 1) f[22] = back_sum * S_BACK1;
    }

    if (crashed) {
        const int zero_idx[] = {3, 7, 8, 9, 15, 16, 19, 20};
        for (int k : zero_idx) f[k] = 0.0f;
    }
}

// ---- HyperGammon back-exposure -------------------------------------------
// Deep back-field distance-weighted made-point exposure over me[17..me.rear],
// counting only the excess on 3+-stacks, weighted by the opponent's shot-table
// mask and scaled 1/3600. Same shape as contact feature #13 but restricted to
// the deep back points; output-compatible with the special-252 layout's +2
inline float special_back_exposure(const int* me, const int* opp) {
    const int* SHOT1 = shot_count_table_1();
    int me_rear = precompute_side(me).rearmost;
    int opp_mask = precompute_side(opp).made_mask;
    int acc = 0;
    for (int i = 17; i <= me_rear; i++) {
        if (i >= 0 && i < 25 && me[i] > 2)
            acc += SHOT1[(opp_mask >> ((24 - i) & 0x1F)) & 0xFFF] *
                   (i - 5) * (me[i] - 2);
    }
    return S_WEXP * acc;
}

// ---- Extended-contact frame ----------------------------------------------
// A second, richer 22-feature structural family (plus the borne-off OFF ramps)
// over one side's own-frame 25-slot board (index 0..23 = the side's 1..24-point
// in its own orientation, index 24 = bar; `opp` is the other side in the same
// frame). Figured out from backgammon principles — contact breakage, blot-hit
// combinatorics, containment, timing, and back-game structure. Several slots are
// output-compatible with the extended-contact / crashed dense layouts.

// OFF1..3 — piecewise-linear borne-off ramps. Two variants:
//   menOffAll        (crashed layout): breakpoints 5/10, denominator 5.
//   menOffNonCrashed (contact layout): breakpoints 2/5, denominator 3.
// dst[0..2] receives the three ramp values.
inline void compute_off_pl_all(int menOff, float* dst) {
    if (menOff > 10) {
        dst[0] = 1.0f;
        dst[1] = 1.0f;
        dst[2] = (menOff - 10) / 5.0f;
    } else if (menOff > 5) {
        dst[0] = 1.0f;
        dst[1] = (menOff - 5) / 5.0f;
        dst[2] = 0.0f;
    } else {
        dst[0] = menOff > 0 ? menOff / 5.0f : 0.0f;
        dst[1] = 0.0f;
        dst[2] = 0.0f;
    }
}

inline void compute_off_pl_noncrashed(int menOff, float* dst) {
    if (menOff > 5) {
        dst[0] = 1.0f;
        dst[1] = 1.0f;
        dst[2] = (menOff - 6) / 3.0f;
    } else if (menOff > 2) {
        dst[0] = 1.0f;
        dst[1] = (menOff - 3) / 3.0f;
        dst[2] = 0.0f;
    } else {
        dst[0] = menOff > 0 ? menOff / 3.0f : 0.0f;
        dst[1] = 0.0f;
        dst[2] = 0.0f;
    }
}

// "nOppBack expressed in our coordinates": opp's back-most occupied slot mapped
// into our frame. Result in [-1, 24] (-1 only when opp has nothing anywhere).
inline int compute_nOppBack(const unsigned int anBoardOpp[25]) {
    int i;
    for (i = 24; i >= 0; --i) {
        if (anBoardOpp[i]) break;
    }
    return 23 - i;
}

// Our back-most occupied slot (0..24). Returns -1 only when the side has no
// checkers anywhere.
inline int compute_nBack(const unsigned int anBoard[25]) {
    int i;
    for (i = 24; i >= 0; --i) {
        if (anBoard[i]) break;
    }
    return i;
}

// 1 iff the count makes a held point (>= 2 checkers).
inline int anPoint(unsigned int n) { return n >= 2 ? 1 : 0; }

// Build the 12-bit `af` mask used by Escapes / Escapes1. Bit i (i=0..min(n,12)-1)
// is set iff anBoard[24 + i - n] is a held point.
inline int build_escape_mask(const unsigned int anBoard[25], int n) {
    int m = n < 12 ? n : 12;
    int af = 0;
    for (int i = 0; i < m; i++) {
        int idx = 24 + i - n;
        if (idx >= 0 && idx <= 24 && anPoint(anBoard[idx])) af |= (1 << i);
    }
    return af;
}

// Count the (n0, n1) die-pairs (0 ≤ n1 ≤ n0 ≤ 5) that let a back checker escape
// forward past the next ≤12 held positions encoded in `af`. A pair counts iff
// the 2-hop landing (bit n0+n1+1) is NOT held AND not both single-die landings
// (bits n0, n1) are held. Doubles contribute 1; non-doubles 2 (ordered count).
inline int escapes_from_mask(int af) {
    int c = 0;
    for (int n0 = 0; n0 <= 5; n0++) {
        bool b_n0 = (af & (1 << n0)) != 0;
        for (int n1 = 0; n1 <= n0; n1++) {
            int combo_bit = n0 + n1 + 1;
            if (af & (1 << combo_bit)) continue;
            bool b_n1 = (af & (1 << n1)) != 0;
            if (b_n0 && b_n1) continue;
            c += (n0 == n1) ? 1 : 2;
        }
    }
    return c;
}

// Escapes1 variant: additionally requires combo_bit > `low`, the lowest set bit
// in af. af=0 → 0.
inline int escapes1_from_mask(int af) {
    if (af == 0) return 0;
    int low = 0;
    while (!(af & (1 << low))) ++low;
    int c = 0;
    for (int n0 = 0; n0 <= 5; n0++) {
        bool b_n0 = (af & (1 << n0)) != 0;
        for (int n1 = 0; n1 <= n0; n1++) {
            int combo_bit = n0 + n1 + 1;
            if (combo_bit <= low) continue;
            if (af & (1 << combo_bit)) continue;
            bool b_n1 = (af & (1 << n1)) != 0;
            if (b_n0 && b_n1) continue;
            c += (n0 == n1) ? 1 : 2;
        }
    }
    return c;
}

inline int Escapes(const unsigned int anBoard[25], int n) {
    return escapes_from_mask(build_escape_mask(anBoard, n));
}
inline int Escapes1(const unsigned int anBoard[25], int n) {
    return escapes1_from_mask(build_escape_mask(anBoard, n));
}

// BACK_CHEQUER — nBack / 24.
inline void compute_back_chequer(int nBack, float* dst) {
    *dst = nBack < 0 ? 0.0f : nBack / 24.0f;
}

// BACK_ANCHOR + FORWARD_ANCHOR. BACK_ANCHOR = back-most anchor index / 24
// (scanning from min(nBack, 23) downward — excludes the bar). FORWARD_ANCHOR has
// the 2.0 sentinel when no anchor exists in either scan window.
inline void compute_anchor_features(const unsigned int anBoard[25], int nBack,
                                    float* dst_back, float* dst_forward) {
    int start = (nBack == 24) ? 23 : nBack;
    int back_anchor_idx = -1;
    for (int i = start; i >= 0; --i) {
        if (anBoard[i] >= 2) { back_anchor_idx = i; break; }
    }
    *dst_back = (back_anchor_idx < 0) ? 0.0f : back_anchor_idx / 24.0f;

    int n = 0;
    int upper = (back_anchor_idx < 0) ? -1 : back_anchor_idx;
    for (int j = 18; j <= upper; ++j) {
        if (anBoard[j] >= 2) { n = 24 - j; break; }
    }
    if (n == 0) {
        for (int j = 17; j >= 12; --j) {
            if (anBoard[j] >= 2) { n = 24 - j; break; }
        }
    }
    *dst_forward = (n == 0) ? 2.0f : n / 6.0f;
}

// MOMENT2 — second moment of checkers ABOVE the (ceiling-rounded)
// weighted-centroid position, normalized by 400.
inline void compute_moment2(const unsigned int anBoard[25], float* dst) {
    int total = 0;
    int weighted = 0;
    for (int i = 0; i < 25; i++) {
        int ni = anBoard[i];
        if (ni) {
            total += ni;
            weighted += i * ni;
        }
    }
    int center = 0;
    if (total) center = (weighted + total - 1) / total;  // ceil div
    int j = 0, k = 0;
    for (int i = center + 1; i < 25; i++) {
        int ni = anBoard[i];
        if (ni) {
            j += ni;
            k += ni * (i - center) * (i - center);
        }
    }
    if (j) k = (k + j - 1) / j;  // ceil div
    *dst = k / 400.0f;
}

// ENTER — pip-loss estimator for bar entry. 0.0 when the side has no bar
// checker; otherwise a piecewise weighted sum over opp home-board double-blocks,
// normalized by 36 × 49/6.
inline void compute_enter(const unsigned int anBoard[25],
                          const unsigned int anBoardOpp[25], float* dst) {
    if (anBoard[24] == 0) { *dst = 0.0f; return; }
    int loss = 0;
    bool two = anBoard[24] > 1;
    for (int i = 0; i < 6; ++i) {
        if (anBoardOpp[i] > 1) {
            loss += 4 * (i + 1);
            for (int j = i + 1; j < 6; ++j) {
                if (anBoardOpp[j] > 1) {
                    loss += 2 * (i + j + 2);
                } else if (two) {
                    loss += 2 * (i + 1);
                }
            }
        } else if (two) {
            for (int j = i + 1; j < 6; ++j) {
                if (anBoardOpp[j] > 1) loss += 2 * (j + 1);
            }
        }
    }
    *dst = loss / (36.0f * (49.0f / 6.0f));
}

// ENTER2 — 1 − ((closed − 6) / 6)² where `closed` is the count of made opp
// home-board points. Fires regardless of whether the side has a bar checker
// (a structural summary of opp's home-board strength).
inline void compute_enter2(const unsigned int anBoardOpp[25], float* dst) {
    int n = 0;
    for (int i = 0; i < 6; i++) n += anBoardOpp[i] > 1 ? 1 : 0;
    *dst = (36 - (n - 6) * (n - 6)) / 36.0f;
}

// BACKBONE. Iterates np from 23 downward; the first anchor seeds `pa`; each
// subsequent anchor contributes `c × anBoard[pa]` to `w` and `anBoard[pa]` to
// `tot`, with kernel `c` = 11 for distances ≤ 6, 13−d for 7..11, 0 beyond.
// Result is 1 − w/(tot × 11).
inline void compute_backbone(const unsigned int anBoard[25], float* dst) {
    int pa = -1;
    int w = 0;
    int tot = 0;
    for (int np = 23; np > 0; --np) {
        if (anBoard[np] >= 2) {
            if (pa == -1) { pa = np; continue; }
            int d = pa - np;
            int c = 0;
            if (d <= 6) c = 11;
            else if (d <= 11) c = 13 - d;
            w += c * (int)anBoard[pa];
            tot += (int)anBoard[pa];
        }
    }
    *dst = (tot > 0) ? (1.0f - (float)w / (tot * 11.0f)) : 0.0f;
}

// BACKG + BACKG1. Counts anchors in indices 18..23 (= side's 19..24-point); if
// exactly 1 anchor, BACKG1 = tot / 8 where `tot` sums anBoard[18..24]
// (= 19..24 + bar). If ≥2 anchors, BACKG = (tot − 3) / 4 and BACKG1 = 0.
inline void compute_backg(const unsigned int anBoard[25], float* dst_backg,
                          float* dst_backg1) {
    int nAc = 0;
    for (int i = 18; i < 24; ++i) {
        if (anBoard[i] > 1) ++nAc;
    }
    *dst_backg = 0.0f;
    *dst_backg1 = 0.0f;
    if (nAc < 1) return;
    int tot = 0;
    for (int i = 18; i < 25; ++i) tot += (int)anBoard[i];
    if (nAc > 1) {
        *dst_backg = (tot - 3) / 4.0f;
    } else {  // nAc == 1
        *dst_backg1 = tot / 8.0f;
    }
}

// TIMING. Three-phase "spare-pip" accumulator that adds positions of unmatched
// checkers above the home (handling a quartet-of-anchors specially) and
// subtracts cost for builders still owed to home points. Normalized by 100.
inline void compute_timing(const unsigned int anBoard[25], int nOppBack, float* dst) {
    int t = 0;
    int no = 0;
    t += 24 * (int)anBoard[24];
    no += (int)anBoard[24];
    int i;
    for (i = 23; i >= 12 && i > nOppBack; --i) {
        if (anBoard[i] && anBoard[i] != 2) {
            int n = (anBoard[i] > 2) ? ((int)anBoard[i] - 2) : 1;
            no += n;
            t += i * n;
        }
    }
    for (; i >= 6; --i) {
        if (anBoard[i]) {
            int n = (int)anBoard[i];
            no += n;
            t += i * n;
        }
    }
    for (i = 5; i >= 0; --i) {
        if (anBoard[i] > 2) {
            t += i * ((int)anBoard[i] - 2);
            no += (int)anBoard[i] - 2;
        } else if (anBoard[i] < 2) {
            int n = 2 - (int)anBoard[i];
            if (no >= n) {
                t -= i * n;
                no -= n;
            }
        }
    }
    if (t < 0) t = 0;
    *dst = t / 100.0f;
}

// BACKESCAPES — Escapes(anBoard, 23 − nOppBack) / 36. Counts the dice that let
// an opp checker at our position (23 − nOppBack) escape forward past the next
// ≤12 of our positions.
inline void compute_backescapes(const unsigned int anBoard[25], int nOppBack,
                                float* dst) {
    *dst = Escapes(anBoard, 23 - nOppBack) / 36.0f;
}

// BACKRESCAPES — the Escapes1 variant of BACKESCAPES.
inline void compute_backrescapes(const unsigned int anBoard[25], int nOppBack,
                                 float* dst) {
    *dst = Escapes1(anBoard, 23 - nOppBack) / 36.0f;
}

// ACONTAIN / CONTAIN. Both compute (36 − min_i Escapes(anBoard, i)) / 36 over a
// range of `i`:
//   ACONTAIN: i ∈ [15, 24 − nOppBack)
//   CONTAIN:  if nOppBack < 0 (opp has a bar checker), continues from i=15 with
//             reset min; otherwise continues where ACONTAIN's scan left off,
//             extending to i < 24.
// "Of the outer-board positions in scope, what's the WORST single-position
// escape fraction? Containment = 1 minus that." ACONTAIN2 / CONTAIN2 are squares.
inline void compute_acontain_contain(const unsigned int anBoard[25], int nOppBack,
                                     float* dst_acontain, float* dst_acontain2,
                                     float* dst_contain, float* dst_contain2) {
    int n = 36;
    int i;
    for (i = 15; i < 24 - nOppBack; i++) {
        int j = Escapes(anBoard, i);
        if (j < n) n = j;
    }
    *dst_acontain = (36 - n) / 36.0f;
    *dst_acontain2 = *dst_acontain * *dst_acontain;

    if (nOppBack < 0) { i = 15; n = 36; }
    for (; i < 24; i++) {
        int j = Escapes(anBoard, i);
        if (j < n) n = j;
    }
    *dst_contain = (36 - n) / 36.0f;
    *dst_contain2 = *dst_contain * *dst_contain;
}

// BREAK_CONTACT — pip mass beyond opp's rear, normalized by 167 (= 15 + 152, the
// starting-position degree-of-contact).
inline void compute_break_contact(const unsigned int anBoard[25], int nOppBack,
                                  float* dst) {
    int n = 0;
    for (int i = nOppBack + 1; i < 25; i++) {
        if (anBoard[i]) n += (i + 1 - nOppBack) * (int)anBoard[i];
    }
    *dst = n / 167.0f;
}

// MOBILITY. For each of our checkers at index i ≥ 6, accumulate
// (i − 5) × count × Escapes(anBoardOpp, i). Normalized by 3600.
inline void compute_mobility(const unsigned int anBoard[25],
                             const unsigned int anBoardOpp[25], float* dst) {
    int n = 0;
    for (int i = 6; i < 25; i++) {
        if (anBoard[i]) {
            n += (i - 5) * (int)anBoard[i] * Escapes(anBoardOpp, i);
        }
    }
    *dst = n / 3600.0f;
}

// ---- PIPLOSS / P1 / P2 (blot-hit probability, exact combo-table form) -----
//
// The three lookup tables below are pure combinatorial dice data — they encode
// WHICH die combinations can land a hit at a given pip distance. Output triple
// per roll:
//   * pips_landed — most-advanced source point of any hit landed by this roll
//                   (0..23 indexing); the PIPLOSS contribution for the roll.
//   * blots_hit   — number of distinct victim blots the roll can hit; feeds
//                   P1 (≥1 hit) and P2 (≥2 hits).
// Aggregation weights doubles by 1 and non-doubles by 2 (the 21 unordered rolls
// cover the 36-outcome sample space). PIPLOSS divisor is 12 × 36 = 432.

// aWayCombos[d][k]: for pip-distance d ∈ [1, 24], the aHitMode index of the k-th
// distinct way to land a hit at distance d (k ∈ [0, 5)). -1 terminates.
inline constexpr int aWayCombos[24][5] = {
    {0,  -1, -1, -1, -1},   /* d= 1 */
    {1,   2, -1, -1, -1},   /* d= 2 */
    {3,   4,  5, -1, -1},   /* d= 3 */
    {6,   7,  8,  9, -1},   /* d= 4 */
    {10, 11, 12, -1, -1},   /* d= 5 */
    {13, 14, 15, 16, 17},   /* d= 6 */
    {18, 19, 20, -1, -1},   /* d= 7 */
    {21, 22, 23, 24, -1},   /* d= 8 */
    {25, 26, 27, -1, -1},   /* d= 9 */
    {28, 29, -1, -1, -1},   /* d=10 */
    {30, -1, -1, -1, -1},   /* d=11 */
    {31, 32, 33, -1, -1},   /* d=12 */
    {-1, -1, -1, -1, -1},   /* d=13 */
    {-1, -1, -1, -1, -1},   /* d=14 */
    {34, -1, -1, -1, -1},   /* d=15 */
    {35, -1, -1, -1, -1},   /* d=16 */
    {-1, -1, -1, -1, -1},   /* d=17 */
    {36, -1, -1, -1, -1},   /* d=18 */
    {-1, -1, -1, -1, -1},   /* d=19 */
    {37, -1, -1, -1, -1},   /* d=20 */
    {-1, -1, -1, -1, -1},   /* d=21 */
    {-1, -1, -1, -1, -1},   /* d=22 */
    {-1, -1, -1, -1, -1},   /* d=23 */
    {38, -1, -1, -1, -1}    /* d=24 */
};

// aHitMode[m]: one specific way to hit at some distance.
//   all_required = true : every entry in via[] (terminated by 0 / index ≥3)
//                         must be UNBLOCKED. Used for direct shots (n_faces=1,
//                         no intermediates) and for doubles that must traverse
//                         every intermediate landing.
//   all_required = false: only one of the two entries in via[] need be
//                         unblocked — the standard non-doubles indirect.
//   n_faces      = die-faces consumed by this hit (1..4).
//   pips_used    = pip total for this hit (used to compute the source point).
struct HitMode {
    int  all_required;
    int  via[3];
    int  n_faces;
    int  pips_used;
};

inline constexpr HitMode aHitMode[39] = {
    {1, {0, 0, 0}, 1, 1},          /*  0: 1x hits 1 */
    {1, {0, 0, 0}, 1, 2},          /*  1: 2x hits 2 */
    {1, {1, 0, 0}, 2, 2},          /*  2: 11 hits 2 */
    {1, {0, 0, 0}, 1, 3},          /*  3: 3x hits 3 */
    {0, {1, 2, 0}, 2, 3},          /*  4: 21 hits 3 */
    {1, {1, 2, 0}, 3, 3},          /*  5: 11 hits 3 */
    {1, {0, 0, 0}, 1, 4},          /*  6: 4x hits 4 */
    {0, {1, 3, 0}, 2, 4},          /*  7: 31 hits 4 */
    {1, {2, 0, 0}, 2, 4},          /*  8: 22 hits 4 */
    {1, {1, 2, 3}, 4, 4},          /*  9: 11 hits 4 */
    {1, {0, 0, 0}, 1, 5},          /* 10: 5x hits 5 */
    {0, {1, 4, 0}, 2, 5},          /* 11: 41 hits 5 */
    {0, {2, 3, 0}, 2, 5},          /* 12: 32 hits 5 */
    {1, {0, 0, 0}, 1, 6},          /* 13: 6x hits 6 */
    {0, {1, 5, 0}, 2, 6},          /* 14: 51 hits 6 */
    {0, {2, 4, 0}, 2, 6},          /* 15: 42 hits 6 */
    {1, {3, 0, 0}, 2, 6},          /* 16: 33 hits 6 */
    {1, {2, 4, 0}, 3, 6},          /* 17: 22 hits 6 */
    {0, {1, 6, 0}, 2, 7},          /* 18: 61 hits 7 */
    {0, {2, 5, 0}, 2, 7},          /* 19: 52 hits 7 */
    {0, {3, 4, 0}, 2, 7},          /* 20: 43 hits 7 */
    {0, {2, 6, 0}, 2, 8},          /* 21: 62 hits 8 */
    {0, {3, 5, 0}, 2, 8},          /* 22: 53 hits 8 */
    {1, {4, 0, 0}, 2, 8},          /* 23: 44 hits 8 */
    {1, {2, 4, 6}, 4, 8},          /* 24: 22 hits 8 */
    {0, {3, 6, 0}, 2, 9},          /* 25: 63 hits 9 */
    {0, {4, 5, 0}, 2, 9},          /* 26: 54 hits 9 */
    {1, {3, 6, 0}, 3, 9},          /* 27: 33 hits 9 */
    {0, {4, 6, 0}, 2, 10},         /* 28: 64 hits 10 */
    {1, {5, 0, 0}, 2, 10},         /* 29: 55 hits 10 */
    {0, {5, 6, 0}, 2, 11},         /* 30: 65 hits 11 */
    {1, {6, 0, 0}, 2, 12},         /* 31: 66 hits 12 */
    {1, {4, 8, 0}, 3, 12},         /* 32: 44 hits 12 */
    {1, {3, 6, 9}, 4, 12},         /* 33: 33 hits 12 */
    {1, {5, 10, 0}, 3, 15},        /* 34: 55 hits 15 */
    {1, {4, 8, 12}, 4, 16},        /* 35: 44 hits 16 */
    {1, {6, 12, 0}, 3, 18},        /* 36: 66 hits 18 */
    {1, {5, 10, 15}, 4, 20},       /* 37: 55 hits 20 */
    {1, {6, 12, 18}, 4, 24}        /* 38: 66 hits 24 */
};

// aRollHits[r][k]: 21 unordered (d1, d2) rolls. k iterates the (≤4) HitMode
// indices this roll can attempt. -1 terminates; aRollHits[r][3] >= 0 ⇔ doubles.
inline constexpr int aRollHits[21][4] = {
    {0,  2,  5,  9},        /* 11 */
    {0,  1,  4, -1},        /* 21 */
    {1,  8, 17, 24},        /* 22 */
    {0,  3,  7, -1},        /* 31 */
    {1,  3, 12, -1},        /* 32 */
    {3, 16, 27, 33},        /* 33 */
    {0,  6, 11, -1},        /* 41 */
    {1,  6, 15, -1},        /* 42 */
    {3,  6, 20, -1},        /* 43 */
    {6, 23, 32, 35},        /* 44 */
    {0, 10, 14, -1},        /* 51 */
    {1, 10, 19, -1},        /* 52 */
    {3, 10, 22, -1},        /* 53 */
    {6, 10, 26, -1},        /* 54 */
    {10, 29, 34, 37},       /* 55 */
    {0, 13, 18, -1},        /* 61 */
    {1, 13, 21, -1},        /* 62 */
    {3, 13, 25, -1},        /* 63 */
    {6, 13, 28, -1},        /* 64 */
    {10, 13, 30, -1},       /* 65 */
    {13, 31, 36, 38}        /* 66 */
};

// Build the per-HitMode "available source-point" bitmasks. Bit j of
// hitter_mask[m] is set iff our checker at index j can hit some victim blot using
// HitMode m without running into any required intermediate block.
// `home_points_made` counts made home points (anBoard[0..5] >= 2); when ≤2, the
// blot scan top drops from 23 to 21 (ignore back-game hits from the deepest two
// slots), matching the trained layout.
inline void build_hitter_masks(const unsigned int anBoard[25],
                               const unsigned int anBoardOpp[25],
                               int hitter_mask[39]) {
    std::memset(hitter_mask, 0, sizeof(int) * 39);

    int home_points_made = 0;
    for (int i = 0; i < 6; ++i) {
        if (anBoard[i] >= 2) ++home_points_made;
    }

    const int blot_scan_top = (home_points_made > 2) ? 23 : 21;

    for (int blot_idx = blot_scan_top; blot_idx >= 0; --blot_idx) {
        if (anBoardOpp[blot_idx] != 1) continue;  // not a victim blot

        for (int hitter_idx = 24 - blot_idx; hitter_idx < 25; ++hitter_idx) {
            const unsigned int my_count = anBoard[hitter_idx];
            if (my_count == 0) continue;
            // Don't break our own home-board points to chase a hit.
            if (hitter_idx < 6 && my_count == 2) continue;

            const int distance = hitter_idx - 24 + blot_idx;
            for (int slot = 0; slot < 5; ++slot) {
                const int mode = aWayCombos[distance][slot];
                if (mode < 0) break;

                const HitMode& hm = aHitMode[mode];

                if (hm.all_required) {
                    // Direct shot (n_faces==1) has no intermediates and
                    // never gets blocked.
                    if (hm.n_faces > 1) {
                        bool blocked = false;
                        for (int k = 0; k < 3 && hm.via[k] > 0; ++k) {
                            if (anBoardOpp[blot_idx - hm.via[k]] > 1) {
                                blocked = true;
                                break;
                            }
                        }
                        if (blocked) continue;
                    }
                } else {
                    // Either of two intermediates suffices; only blocked
                    // if BOTH alternative landings are held by opponent.
                    if (anBoardOpp[blot_idx - hm.via[0]] > 1 &&
                        anBoardOpp[blot_idx - hm.via[1]] > 1) {
                        continue;
                    }
                }

                hitter_mask[mode] |= 1 << hitter_idx;
            }
        }
    }
}

// Per-roll result: pips_landed = source-point contribution for PIPLOSS,
// chequers_hit = number of distinct blot hits for P1/P2 accounting.
struct RollHits {
    int pips_landed;
    int chequers_hit;
};

// "No bar" branch. `anBoard` is the attacker; the "stack ≥2 at source" check
// needs the attacker's chequer count.
inline void tally_rolls_no_bar(const unsigned int anBoard[25],
                               const unsigned int anBoardOpp[25],
                               const int hitter_mask[39],
                               RollHits per_roll[21]) {
    for (int r = 0; r < 21; ++r) {
        int last_hitter = -1;
        for (int slot = 0; slot < 4; ++slot) {
            const int mode = aRollHits[r][slot];
            if (mode < 0) break;
            if (!hitter_mask[mode]) continue;

            const HitMode& hm = aHitMode[mode];

            if (hm.n_faces == 1) {
                // Direct shot — find the most-advanced hitter source.
                for (int src = 23; src > 0; --src) {
                    if (!(hitter_mask[mode] & (1 << src))) continue;

                    // Count an extra chequer only if either it's a new
                    // hitter source, or we have a stack ≥2 of OURS here.
                    if (last_hitter != src || anBoard[src] > 1) {
                        ++per_roll[r].chequers_hit;
                    }
                    last_hitter = src;

                    const int src_pt = src - hm.pips_used + 1;
                    if (src_pt > per_roll[r].pips_landed) {
                        per_roll[r].pips_landed = src_pt;
                    }

                    // Doubles: a second simultaneous direct hit counts
                    // again (other source bits set in mask).
                    if (aRollHits[r][3] >= 0 &&
                        hitter_mask[mode] & ~(1 << src)) {
                        ++per_roll[r].chequers_hit;
                    }
                    break;
                }
            } else {
                // Indirect (combo) shot.
                if (!per_roll[r].chequers_hit) per_roll[r].chequers_hit = 1;

                int src = 23;
                while (src >= 0 && !(hitter_mask[mode] & (1 << src))) --src;

                if (src >= 0) {
                    const int src_pt = src - hm.pips_used + 1;
                    if (src_pt > per_roll[r].pips_landed) {
                        per_roll[r].pips_landed = src_pt;
                    }

                    // A blot on one of the intermediate touchdown points
                    // would be hit in passing.
                    for (int k = 0; k < 3 && hm.via[k] > 0; ++k) {
                        if (anBoardOpp[23 - src + hm.via[k]] == 1) {
                            ++per_roll[r].chequers_hit;
                            break;
                        }
                    }
                }
            }
        }
    }
}

// "One on bar" branch.
inline void tally_rolls_one_bar(const unsigned int anBoardOpp[25],
                                const int hitter_mask[39],
                                RollHits per_roll[21]) {
    for (int r = 0; r < 21; ++r) {
        // entry_die_committed = the die we already used to enter.
        int entry_die_committed = 0;
        for (int slot = 0; slot < 4; ++slot) {
            const int mode = aRollHits[r][slot];
            if (mode < 0) break;
            if (!hitter_mask[mode]) continue;

            const HitMode& hm = aHitMode[mode];

            if (hm.n_faces == 1) {
                // Direct shot.
                for (int src = 24; src > 0; --src) {
                    if (!(hitter_mask[mode] & (1 << src))) continue;

                    // If we already burned a die on entry, we can no longer
                    // hit elsewhere with a single die.
                    if (entry_die_committed && src != 24) break;

                    if (src != 24) {
                        // Must use the OTHER die to enter the bar checker.
                        const int entry_pips =
                            aHitMode[aRollHits[r][1 - slot]].pips_used;
                        if (anBoardOpp[entry_pips - 1] > 1) break;
                        entry_die_committed = 1;
                    }

                    ++per_roll[r].chequers_hit;
                    const int src_pt = src - hm.pips_used + 1;
                    if (src_pt > per_roll[r].pips_landed) {
                        per_roll[r].pips_landed = src_pt;
                    }
                }
            } else {
                // Indirect from the bar only.
                if (!(hitter_mask[mode] & (1 << 24))) continue;

                if (!per_roll[r].chequers_hit) per_roll[r].chequers_hit = 1;

                const int src_pt = 25 - hm.pips_used;
                if (src_pt > per_roll[r].pips_landed) {
                    per_roll[r].pips_landed = src_pt;
                }

                for (int k = 0; k < 3 && hm.via[k] > 0; ++k) {
                    if (anBoardOpp[hm.via[k] + 1] == 1) {
                        ++per_roll[r].chequers_hit;
                        break;
                    }
                }
            }
        }
    }
}

// ">1 on bar" branch. Only direct shots from the bar count, and only the first
// two slots of each roll (the two single-die ways to enter + hit in one shot).
inline void tally_rolls_multi_bar(const int hitter_mask[39], RollHits per_roll[21]) {
    for (int r = 0; r < 21; ++r) {
        for (int slot = 0; slot < 2; ++slot) {
            const int mode = aRollHits[r][slot];
            if (!(hitter_mask[mode] & (1 << 24))) continue;

            const HitMode& hm = aHitMode[mode];
            if (hm.n_faces != 1) continue;

            ++per_roll[r].chequers_hit;
            const int src_pt = 25 - hm.pips_used;
            if (src_pt > per_roll[r].pips_landed) {
                per_roll[r].pips_landed = src_pt;
            }
        }
    }
}

// Combined PIPLOSS / P1 / P2 computation.
inline void compute_piploss_p1_p2(const unsigned int anBoard[25],
                                  const unsigned int anBoardOpp[25],
                                  float* dst_piploss,
                                  float* dst_p1,
                                  float* dst_p2) {
    int hitter_mask[39];
    build_hitter_masks(anBoard, anBoardOpp, hitter_mask);

    RollHits per_roll[21];
    std::memset(per_roll, 0, sizeof(per_roll));

    if (anBoard[24] == 0) {
        tally_rolls_no_bar(anBoard, anBoardOpp, hitter_mask, per_roll);
    } else if (anBoard[24] == 1) {
        tally_rolls_one_bar(anBoardOpp, hitter_mask, per_roll);
    } else {
        tally_rolls_multi_bar(hitter_mask, per_roll);
    }

    int pip_sum = 0;
    int n_any = 0;
    int n_multi = 0;
    for (int r = 0; r < 21; ++r) {
        const int weight = (aRollHits[r][3] > 0) ? 1 : 2;
        const int nc = per_roll[r].chequers_hit;

        pip_sum += per_roll[r].pips_landed * weight;
        if (nc > 0) {
            n_any += weight;
            if (nc > 1) n_multi += weight;
        }
    }

    *dst_piploss = pip_sum / (12.0f * 36.0f);
    *dst_p1      = n_any   / 36.0f;
    *dst_p2      = n_multi / 36.0f;
}

// FREEPIP — pip mass on our points ahead of opp's rear, normalized by 100:
// Σ_{i<nOppBack} (i+1) × anBoard[i].
inline void compute_freepip(const unsigned int anBoard[25], int nOppBack, float* dst) {
    int p = 0;
    for (int i = 0; i < nOppBack; i++) {
        if (anBoard[i]) p += (i + 1) * (int)anBoard[i];
    }
    *dst = p / 100.0f;
}

// The 22 extended-contact structural features (slots 0..21 = BREAK_CONTACT..
// BACKRESCAPES) for one side, on the own-frame 25-slot board (index 0..23 =
// 1..24-point, index 24 = bar). `anBoardOpp` is the other side in the same frame
// (cross-side features PIPLOSS / CONTAIN / MOBILITY read both).
inline void compute_expert_22_anboard(const unsigned int anBoard[25],
                                      const unsigned int anBoardOpp[25], float* dst) {
    int nOppBack = compute_nOppBack(anBoardOpp);  // in our coords; -1 if opp on bar only
    int nBack    = compute_nBack(anBoard);        // our back-most index; -1 if all off

    compute_break_contact(anBoard, nOppBack, &dst[0]);   // 3 BREAK_CONTACT
    compute_back_chequer(nBack, &dst[1]);                // 4 BACK_CHEQUER
    compute_anchor_features(anBoard, nBack, &dst[2], &dst[3]);  // 5/6 BACK/FORWARD
    // PIPLOSS / P1 / P2 — attacker is `anBoard` (our side), victim is
    // `anBoardOpp`; the helper iterates the attacker's hitters against opp blots.
    compute_piploss_p1_p2(anBoard, anBoardOpp,
                           &dst[4], &dst[5], &dst[6]);   // 7/8/9 PIPLOSS/P1/P2
    compute_backescapes(anBoard, nOppBack, &dst[7]);     // 10 BACKESCAPES
    compute_acontain_contain(anBoard, nOppBack,          // 11 ACONTAIN
                              &dst[8], &dst[9],          // 12 ACONTAIN2
                              &dst[10], &dst[11]);       // 13/14 CONTAIN(2)
    compute_mobility(anBoard, anBoardOpp, &dst[12]);     // 15 MOBILITY
    compute_moment2(anBoard, &dst[13]);                  // 16 MOMENT2
    compute_enter(anBoard, anBoardOpp, &dst[14]);        // 17 ENTER
    compute_enter2(anBoardOpp, &dst[15]);                // 18 ENTER2
    compute_timing(anBoard, nOppBack, &dst[16]);         // 19 TIMING
    compute_backbone(anBoard, &dst[17]);                 // 20 BACKBONE
    compute_backg(anBoard, &dst[18], &dst[19]);          // 21/22 BACKG/BACKG1
    compute_freepip(anBoard, nOppBack, &dst[20]);        // 23 FREEPIP
    compute_backrescapes(anBoard, nOppBack, &dst[21]);   // 24 BACKRESCAPES (LAST)
}

// ---- Registry-facing frame assemblers ------------------------------------
// One implementation each, called by both the dense-import extractors and the
// expert registry (via dense_helpers.hpp). me/opp are own-frame 25-int arrays.

// Primary contact frame: the 25 contact-family features for one perspective.
inline void contact_frame(const int me[25], const int opp[25], float out25[25]) {
    compute_features(me, opp, /*race=*/false, /*crashed=*/false, out25);
}

// Extended-contact frame: OFF (contact `menOffNonCrashed` ramp) in [0..2] and
// the 22 structural features in [3..24]. Borne-off is derived from `me`.
inline void extended_contact_frame(const int me[25], const int opp[25],
                                   float out25[25]) {
    unsigned int anBoard[25];
    unsigned int anBoardOpp[25];
    int active = 0;
    for (int i = 0; i < 25; i++) {
        anBoard[i]    = (unsigned int)me[i];
        anBoardOpp[i] = (unsigned int)opp[i];
        active += me[i];
    }
    int borne_off = (active >= 15) ? 0 : (15 - active);
    compute_off_pl_noncrashed(borne_off, &out25[0]);
    compute_expert_22_anboard(anBoard, anBoardOpp, &out25[3]);
}

// One side's 3 crashed-net OFF features (the `menOffAll` ramp). Borne-off is
// derived from the side (15 - active, clamped >= 0).
inline void crashed_off_frame(const int side[25], float out3[3]) {
    int active = 0;
    for (int i = 0; i < 25; i++) active += side[i];
    int borne_off = (active >= 15) ? 0 : (15 - active);
    compute_off_pl_all(borne_off, out3);
}

}  // namespace ogx::nn::experts

#endif  // OGX_NN_EXPERTS_DERIVED_FRAMES_HPP
