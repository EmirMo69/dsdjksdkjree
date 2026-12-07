// shot_tables.cpp — engine-neutral shot/hit-count analyzer + shot-count tables.
//
// Global backgammon lookups: given the two own-frame half boards, count the
// hitting rolls / double-hitting rolls / weighted hit-distance available to the
// opponent. These are plain combinatorial dice-and-blot lookups; they back the
// contact-family expert scalars #5/#6/#7:
//   out[0] = Σ weighted hit-distance   (×1/432 -> feature 5)
//   out[1] = # hitting rolls           (×1/36  -> feature 6)
//   out[2] = # double-hit rolls        (×1/36  -> feature 7)

#include <vector>
#include <array>

namespace {

// --- SHOT1 / SHOT2 tables (4096 ints), built at static init -----------------
struct ShotTables {
    int t1[4096];
    int t2[4096];
    ShotTables() {
        for (int mask = 0; mask < 4096; mask++) {
            int c = 0;
            for (int hi = 0; hi < 6; hi++) {
                for (int lo = 0; lo <= hi; lo++) {
                    if (((1 << (lo + 1 + hi)) & mask) == 0 &&
                        (((1 << hi) & mask) == 0 || ((1 << lo) & mask) == 0)) {
                        c += (lo == hi) ? 1 : 2;
                    }
                }
            }
            t1[mask] = c;
        }
        t2[0] = 0;
        for (int mask = 1; mask < 4096; mask++) {
            // low = index of lowest set bit
            int low = 0;
            int lsb = mask & (-mask);
            while ((lsb >> (low + 1)) != 0) low++;
            int c = 0;
            for (int hi = 0; hi < 6; hi++) {
                for (int lo = 0; lo <= hi; lo++) {
                    int land = lo + 1 + hi;
                    if (low < land && ((1 << land) & mask) == 0 &&
                        (((1 << hi) & mask) == 0 || ((1 << lo) & mask) == 0)) {
                        c += (lo == hi) ? 1 : 2;
                    }
                }
            }
            t2[mask] = c;
        }
    }
};

const ShotTables g_shot;

}  // namespace

extern "C" const int* shot_count_table_1() { return g_shot.t1; }
extern "C" const int* shot_count_table_2() { return g_shot.t2; }

namespace {

// --- WAYS[dist] for dist 24..47 (0 elsewhere) -------------------------------
const int WAYS_24_47[24] = {
    1, 2, 3, 4, 3, 5, 3, 4, 3, 2, 1, 3, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 1
};
inline int ways(int dist) {
    if (dist < 24 || dist > 47) return 0;
    return WAYS_24_47[dist - 24];
}

// --- MOVELIST[dist] = move-record indices -----------------------------------
struct MoveListEntry { int n; int idx[5]; };
const MoveListEntry MOVELIST_24_47[24] = {
    /*24*/ {1, {0}},
    /*25*/ {2, {1, 2}},
    /*26*/ {3, {3, 4, 5}},
    /*27*/ {4, {6, 7, 8, 9}},
    /*28*/ {3, {10, 11, 12}},
    /*29*/ {5, {13, 14, 15, 16, 17}},
    /*30*/ {3, {18, 19, 20}},
    /*31*/ {4, {21, 22, 23, 24}},
    /*32*/ {3, {25, 26, 27}},
    /*33*/ {2, {28, 29}},
    /*34*/ {1, {30}},
    /*35*/ {3, {31, 32, 33}},
    /*36*/ {0, {}},
    /*37*/ {0, {}},
    /*38*/ {1, {34}},
    /*39*/ {1, {35}},
    /*40*/ {0, {}},
    /*41*/ {1, {36}},
    /*42*/ {0, {}},
    /*43*/ {1, {37}},
    /*44*/ {0, {}},
    /*45*/ {0, {}},
    /*46*/ {0, {}},
    /*47*/ {1, {38}},
};

// --- MOVES[m] = (flag, intermediates[], base_pip) ---------------------------
struct MoveRec { int flag; int n_interm; int interm[3]; int base; };
const MoveRec MOVES[39] = {
    {1, 0, {0,0,0}, 1},        // 0
    {1, 0, {0,0,0}, 2},        // 1
    {1, 1, {1,0,0}, 2},        // 2
    {1, 0, {0,0,0}, 3},        // 3
    {0, 2, {1,2,0}, 3},        // 4
    {1, 2, {1,2,0}, 3},        // 5
    {1, 0, {0,0,0}, 4},        // 6
    {0, 2, {1,3,0}, 4},        // 7
    {1, 1, {2,0,0}, 4},        // 8
    {1, 3, {1,2,3}, 4},        // 9
    {1, 0, {0,0,0}, 5},        // 10
    {0, 2, {1,4,0}, 5},        // 11
    {0, 2, {2,3,0}, 5},        // 12
    {1, 0, {0,0,0}, 6},        // 13
    {0, 2, {1,5,0}, 6},        // 14
    {0, 2, {2,4,0}, 6},        // 15
    {1, 1, {3,0,0}, 6},        // 16
    {1, 2, {2,4,0}, 6},        // 17
    {0, 2, {1,6,0}, 7},        // 18
    {0, 2, {2,5,0}, 7},        // 19
    {0, 2, {3,4,0}, 7},        // 20
    {0, 2, {2,6,0}, 8},        // 21
    {0, 2, {3,5,0}, 8},        // 22
    {1, 1, {4,0,0}, 8},        // 23
    {1, 3, {2,4,6}, 8},        // 24
    {0, 2, {3,6,0}, 9},        // 25
    {0, 2, {4,5,0}, 9},        // 26
    {1, 2, {3,6,0}, 9},        // 27
    {0, 2, {4,6,0}, 10},       // 28
    {1, 1, {5,0,0}, 10},       // 29
    {0, 2, {5,6,0}, 11},       // 30
    {1, 1, {6,0,0}, 12},       // 31
    {1, 2, {4,8,0}, 12},       // 32
    {1, 3, {3,6,9}, 12},       // 33
    {1, 2, {5,10,0}, 15},      // 34
    {1, 3, {4,8,12}, 16},      // 35
    {1, 2, {6,12,0}, 18},      // 36
    {1, 3, {5,10,15}, 20},     // 37
    {1, 3, {6,12,18}, 24},     // 38
};

// --- ROLL_MOVES: 21 rolls -> move indices (doubles 4, non-doubles 3) --------
struct RollEntry { int n; int idx[4]; };
const RollEntry ROLL_MOVES[21] = {
    {4, {0, 2, 5, 9}},  {4, {1, 8, 17, 24}}, {4, {3, 16, 27, 33}},
    {4, {6, 23, 32, 35}}, {4, {10, 29, 34, 37}}, {4, {13, 31, 36, 38}},
    {3, {0, 1, 4}},  {3, {0, 3, 7}},  {3, {1, 3, 12}}, {3, {0, 6, 11}},
    {3, {1, 6, 15}}, {3, {3, 6, 20}}, {3, {0, 10, 14}}, {3, {1, 10, 19}},
    {3, {3, 10, 22}}, {3, {6, 10, 26}}, {3, {0, 13, 18}}, {3, {1, 13, 21}},
    {3, {3, 13, 25}}, {3, {6, 13, 28}}, {3, {10, 13, 30}},
};
inline int roll_weight(int roll) { return roll < 6 ? 1 : 2; }
inline bool roll_is_double(int roll) { return roll < 6; }

// bit_length-1 (BSR) for a non-zero value
inline int bsr(unsigned v) {
    int r = -1;
    while (v) { r++; v >>= 1; }
    return r;
}
// BSF: index of lowest set bit, for non-zero value
inline int bsf(unsigned v) { return bsr(v & (-v)); }

void build_move_hits(const int* me, const int* opp, int opp_low,
                     int opp_high, int me_rear, int hit[39]) {
    for (int i = 0; i < 39; i++) hit[i] = 0;
    int hi = opp_high;
    if (opp_high > 21) {
        int home_occ = 0;
        for (int i = 0; i < 6; i++) if (me[i] != 0) home_occ++;
        if (home_occ < 3) hi = 21;
    }
    for (int iv3 = hi; iv3 >= opp_low; iv3--) {
        if (!(iv3 >= 0 && iv3 < 24) || opp[iv3] != 1) continue;
        for (int iv4 = 24 - iv3; iv4 <= me_rear; iv4++) {
            if (iv4 > 24 || me[iv4] == 0) continue;
            if (iv4 < 6 && me[iv4] == 2) continue;
            int dist = iv3 + iv4;
            const MoveListEntry& ml = (dist >= 24 && dist <= 47)
                ? MOVELIST_24_47[dist - 24] : MoveListEntry{0, {}};
            int w = ways(dist);
            int n = ml.n < w ? ml.n : w;
            for (int k = 0; k < n; k++) {
                int m = ml.idx[k];
                const MoveRec& mr = MOVES[m];
                bool ok;
                if (mr.flag == 0) {
                    ok = (opp[iv3 - mr.interm[0]] <= 1) ||
                         (opp[iv3 - mr.interm[1]] <= 1);
                } else {
                    ok = true;
                    for (int t = 0; t < mr.n_interm; t++) {
                        if (opp[iv3 - mr.interm[t]] > 1) { ok = false; break; }
                    }
                }
                if (ok) hit[m] |= (1 << iv4);
            }
        }
    }
}

void agg_nobar(const int hit[39], const int* me, const int* opp,
               int per_roll[21][2]) {
    for (int roll = 0; roll < 21; roll++) {
        int prev = -1;
        for (int k = 0; k < ROLL_MOVES[roll].n; k++) {
            int m = ROLL_MOVES[roll].idx[k];
            int mask = hit[m];
            if (mask == 0) continue;
            int top = bsr((unsigned)mask);
            const MoveRec& mr = MOVES[m];
            int base = mr.base;
            if (mr.n_interm == 0) {
                if (prev != top || me[top] > 1) per_roll[roll][1] += 1;
                prev = top;
                int d = top - base + 1;
                if (per_roll[roll][0] < d) per_roll[roll][0] = d;
                if (roll_is_double(roll) && (mask & ~(1 << top)) != 0)
                    per_roll[roll][1] += 1;
            } else {
                if (per_roll[roll][1] == 0) per_roll[roll][1] = 1;
                int d = top - base + 1;
                if (per_roll[roll][0] < d) per_roll[roll][0] = d;
                for (int t = 0; t < mr.n_interm; t++) {
                    int j = (23 - top) + mr.interm[t];
                    if (j >= 0 && j < 24 && opp[j] == 1) {
                        per_roll[roll][1] += 1;
                        break;
                    }
                }
            }
        }
    }
}

void agg_bar1(const int hit[39], const int* opp, int per_roll[21][2]) {
    for (int roll = 0; roll < 21; roll++) {
        const RollEntry& moves = ROLL_MOVES[roll];
        bool counted_nonbar = false;
        for (int iv4i = 0; iv4i < moves.n; iv4i++) {
            int m = moves.idx[iv4i];
            int mask = hit[m];
            if (mask == 0) continue;
            const MoveRec& mr = MOVES[m];
            int base = mr.base;
            if (mr.n_interm == 0) {
                int himask = bsr((unsigned)mask);
                int lomask = bsf((unsigned)mask);
                int lc = himask;
                int bit = 1 << himask;
                while (lomask <= lc) {
                    if (mask & bit) {
                        if (counted_nonbar && lc != 24) break;
                        if (lc != 24) {
                            int other = ROLL_MOVES[roll].idx[1 - iv4i];
                            int entry = MOVES[other].base;
                            if (opp[entry - 1] > 1) break;
                            counted_nonbar = true;
                        }
                        per_roll[roll][1] += 1;
                        int d = lc - base + 1;
                        if (per_roll[roll][0] < d) per_roll[roll][0] = d;
                    }
                    lc -= 1;
                    bit >>= 1;
                }
            } else if (mask & (1 << 24)) {
                if (per_roll[roll][1] == 0) per_roll[roll][1] = 1;
                int d = 25 - base;
                if (per_roll[roll][0] < d) per_roll[roll][0] = d;
                for (int t = 0; t < mr.n_interm; t++) {
                    int it = mr.interm[t];
                    if (it + 1 < 24 && opp[it + 1] == 1) {
                        per_roll[roll][1] += 1;
                        break;
                    }
                }
            }
        }
    }
}

void agg_bar2(const int hit[39], int per_roll[21][2]) {
    for (int roll = 0; roll < 21; roll++) {
        for (int k = 0; k < 2; k++) {
            int m = ROLL_MOVES[roll].idx[k];
            const MoveRec& mr = MOVES[m];
            if (((hit[m] >> 24) & 1) && mr.n_interm == 0) {
                per_roll[roll][1] += 1;
                int d = 25 - mr.base;
                if (per_roll[roll][0] < d) per_roll[roll][0] = d;
            }
        }
    }
}

}  // namespace

extern "C" void shot_analyze(const int me[25], const int opp[25],
                             int me_rear, int opp_low, int opp_high,
                             int out3[3]) {
    out3[0] = out3[1] = out3[2] = 0;
    if (opp_high == -1) return;
    int hit[39];
    build_move_hits(me, opp, opp_low, opp_high, me_rear, hit);
    bool any = false;
    for (int i = 0; i < 39; i++) if (hit[i]) { any = true; break; }
    if (!any) return;

    int per_roll[21][2];
    for (int i = 0; i < 21; i++) { per_roll[i][0] = 0; per_roll[i][1] = 0; }
    int bar = me[24];
    if (bar == 0)      agg_nobar(hit, me, opp, per_roll);
    else if (bar == 1) agg_bar1(hit, opp, per_roll);
    else               agg_bar2(hit, per_roll);

    int out0 = 0, out1 = 0, out2 = 0;
    for (int roll = 0; roll < 21; roll++) {
        int maxdist = per_roll[roll][0];
        int hitcount = per_roll[roll][1];
        if (hitcount > 0) {
            int w = roll_weight(roll);
            out0 += maxdist * w;
            out1 += w;
            if (hitcount > 1) out2 += w;
        }
    }
    out3[0] = out0;
    out3[1] = out1;
    out3[2] = out2;
}
