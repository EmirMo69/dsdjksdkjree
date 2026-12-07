/*
 * Optimized delta-based state enumeration for backgammon.
 *
 * Key optimizations:
 * 1. No allocation: a non-double builds its list in the caller's buffer, a
 *    double alternates it with one thread-local scratch buffer
 * 2. Precompute blocked/blot masks once per enumeration
 * 3. Inline move validation to avoid function call overhead
 * 4. Dedupe in first-occurrence order: a short non-double list by scan, a
 *    double's BFS levels by hash
 * 5. Direct delta combination for two-different-checker moves
 *
 * NOTE: Include backgammon.hpp before this file.
 */

#ifndef STATE_ENUM_HPP
#define STATE_ENUM_HPP

#include "backgammon.hpp"
#include <cstdlib>
#include <cstring>

using namespace ogx;

/*
 * Maximum unique states reachable from a single position with one dice roll.
 *
 * Theoretical upper bound: Consider 15 checkers each on a separate point,
 * rolling 1-1 (4 moves of 1 pip). Each final state is determined by how
 * many times each checker moved (0-4 times, summing to 4). This is a
 * stars-and-bars combinatorics problem: C(15+4-1, 4) = C(18,4) = 3060.
 *
 * We use 4096 (2^12) as a convenient power of 2 that exceeds this bound.
 * Empirical testing shows ~837 states max in practice due to blocking.
 */
#define DELTA_MAX_STATES 4096

/*
 * A single move: from position to destination
 */
struct DeltaMove {
    uint8_t from;
    uint8_t to;
};

/*
 * Precomputed move set for a pip value
 */
struct DeltaMoveSet {
    DeltaMove moves[15];  // Max 15 checkers
    uint8_t count;
};

/*
 * Fast inline state comparison using Highway SIMD
 */
static inline int delta_states_equal(BoardState a, BoardState b) {
    return bg_states_equal(a, b);
}

/*
 * Compute valid moves for a pip value with inlined validation.
 * Uses bg_canmove for correctness - optimized for the common case.
 */
static inline void delta_compute_moves(
    BoardState state,
    uint8_t color,
    uint8_t pip,
    uint32_t our_checkers,
    uint32_t opp_blocked,  // Opponent's points with 2+ checkers
    DeltaMoveSet* result
) {
    result->count = 0;

    int8_t steps = ((int8_t)pip) * (-1 + 2 * color);
    uint8_t bar_pos = (color == BG_WHITE) ? 0 : 25;

    // If on bar, must move from bar first
    if (our_checkers & (1 << bar_pos)) {
        uint8_t to = (uint8_t)(bar_pos + steps);
        // Use bg_canmove to validate bar moves
        if (bg_canmove(state, color, bar_pos, to) > 0) {
            result->moves[result->count++] = DeltaMove{bar_pos, to};
        }
        return;
    }

    // Try each checker position (skip bars)
    for (int from = 1; from <= 24; from++) {
        if (!(our_checkers & (1 << from))) continue;

        uint8_t to = (uint8_t)(from + steps);

        // Fast path: normal moves on the board
        if (to >= 1 && to <= 24) {
            // Only blocked check needed - direction is guaranteed correct
            if (!(opp_blocked & (1 << to))) {
                result->moves[result->count++] = DeltaMove{(uint8_t)from, to};
            }
        } else {
            // Bearing off or invalid - use bg_canmove for correctness
            if (bg_canmove(state, color, from, to) > 0) {
                result->moves[result->count++] = DeltaMove{(uint8_t)from, to};
            }
        }
    }
}

/*
 * Apply a move to a state (inline for speed)
 */
static inline BoardState delta_apply_move(BoardState state, uint8_t color, uint8_t from, uint8_t to) {
    return bg_move(state, color, from, to);
}

/*
 * Add state to array if not duplicate (linear scan for small arrays)
 * Returns count unchanged if array is full or state is duplicate
 * Sets *truncated to 1 if array is full (optional, can be NULL)
 */
static inline int delta_add_unique(BoardState* states, int count, BoardState state, int* truncated) {
    // Bounds check BEFORE writing
    if (count >= DELTA_MAX_STATES) {
        if (truncated) *truncated = 1;
        return count;
    }
    for (int i = 0; i < count; i++) {
        if (delta_states_equal(states[i], state)) return count;
    }
    states[count] = state;
    return count + 1;
}

/*
 * Order-preserving dedupe for a double's BFS levels, which reach hundreds of
 * states where the linear scan of delta_add_unique is quadratic. The table holds
 * only indices into the level being built, so the level keeps first-occurrence
 * order exactly as the scan would. A stamp per slot marks the level it belongs
 * to, which empties the table between levels without clearing it.
 */
struct DeltaDedupe {
    static const int BITS = 13;               // 8192 slots, twice DELTA_MAX_STATES
    uint32_t stamp[1 << BITS];
    uint16_t index[1 << BITS];
    uint32_t level;
};

static inline void delta_dedupe_reset(DeltaDedupe* t) {
    if (++t->level == 0) {                    // a wrapped stamp could alias a stale slot
        memset(t->stamp, 0, sizeof(t->stamp));
        t->level = 1;
    }
}

static inline int delta_dedupe_add(DeltaDedupe* t, BoardState* states, int count,
                                   BoardState state, int* truncated) {
    uint64_t w[2];
    memcpy(w, &state, sizeof(w));
    const uint64_t mix = w[0] * 0x9E3779B97F4A7C15ULL ^ w[1] * 0xC2B2AE3D27D4EB4FULL;
    const uint32_t mask = (1u << DeltaDedupe::BITS) - 1;
    for (uint32_t h = (uint32_t)(mix >> (64 - DeltaDedupe::BITS));; h = (h + 1) & mask) {
        if (t->stamp[h] != t->level) {
            if (count >= DELTA_MAX_STATES) {
                if (truncated) *truncated = 1;
                return count;
            }
            t->stamp[h] = t->level;
            t->index[h] = (uint16_t)count;
            states[count] = state;
            return count + 1;
        }
        if (delta_states_equal(states[t->index[h]], state)) return count;
    }
}

/*
 * Enumerate non-double roll using optimized delta combination
 */
static inline int delta_enumerate_non_double(
    BoardState initial,
    uint8_t color,
    uint8_t d1, uint8_t d2,
    BoardState* results
) {
    // Precompute masks once
    uint32_t our_checkers = bg_extract_blocked_pips(initial, color, 1);
    uint32_t opp_blocked = bg_extract_blocked_pips(initial, 1 - color, 2);

    // Precompute moves for both dice values
    DeltaMoveSet moves1, moves2;
    delta_compute_moves(initial, color, d1, our_checkers, opp_blocked, &moves1);
    delta_compute_moves(initial, color, d2, our_checkers, opp_blocked, &moves2);

    // One die moves at most 15 checkers; the two-dice list (<= 450) goes straight into `results`
    BoardState level1[15];
    BoardState* level2 = results;
    int level1_count = 0;
    int level2_count = 0;
    int truncated = 0;

    // === Path 1: Apply d1 first, then d2 ===

    // Apply d1 to initial state
    for (int i = 0; i < moves1.count; i++) {
        BoardState s1 = delta_apply_move(initial, color, moves1.moves[i].from, moves1.moves[i].to);
        level1[level1_count++] = s1;
    }

    // Apply d2 to each level1 state
    for (int i = 0; i < level1_count; i++) {
        BoardState s1 = level1[i];

        // Recompute moves for d2 from this intermediate state
        uint32_t s1_checkers = bg_extract_blocked_pips(s1, color, 1);
        uint32_t s1_blocked = bg_extract_blocked_pips(s1, 1 - color, 2);
        DeltaMoveSet m2;
        delta_compute_moves(s1, color, d2, s1_checkers, s1_blocked, &m2);

        for (int j = 0; j < m2.count; j++) {
            BoardState s2 = delta_apply_move(s1, color, m2.moves[j].from, m2.moves[j].to);
            level2_count = delta_add_unique(level2, level2_count, s2, &truncated);
            if (level2_count >= DELTA_MAX_STATES) break;
        }
    }

    // === Path 2: Apply d2 first, then d1 ===

    level1_count = 0;

    // Apply d2 to initial state
    for (int i = 0; i < moves2.count; i++) {
        BoardState s1 = delta_apply_move(initial, color, moves2.moves[i].from, moves2.moves[i].to);
        level1[level1_count++] = s1;
    }

    // Apply d1 to each level1 state
    for (int i = 0; i < level1_count; i++) {
        BoardState s1 = level1[i];

        uint32_t s1_checkers = bg_extract_blocked_pips(s1, color, 1);
        uint32_t s1_blocked = bg_extract_blocked_pips(s1, 1 - color, 2);
        DeltaMoveSet m1;
        delta_compute_moves(s1, color, d1, s1_checkers, s1_blocked, &m1);

        for (int j = 0; j < m1.count; j++) {
            BoardState s2 = delta_apply_move(s1, color, m1.moves[j].from, m1.moves[j].to);
            level2_count = delta_add_unique(level2, level2_count, s2, &truncated);
            if (level2_count >= DELTA_MAX_STATES) break;
        }
    }

    if (truncated) {
        fprintf(stderr, "WARNING: delta_enumerate_non_double buffer overflow - "
                "some legal moves may be missing (dice=%d,%d)\n", d1, d2);
    }

    // If we found 2-move states, we're done
    if (level2_count > 0) return level2_count;

    // No 2-move states - try single moves with larger die
    uint8_t larger = (d1 > d2) ? d1 : d2;
    uint8_t smaller = (d1 > d2) ? d2 : d1;

    // level1 still holds path 2's die-2 states: drop them, or the smaller die leaks in.
    level1_count = 0;

    // Try larger die
    DeltaMoveSet m_large;
    delta_compute_moves(initial, color, larger, our_checkers, opp_blocked, &m_large);
    if (m_large.count > 0) {
        for (int i = 0; i < m_large.count; i++) {
            BoardState s = delta_apply_move(initial, color, m_large.moves[i].from, m_large.moves[i].to);
            level1_count = delta_add_unique(level1, level1_count, s, nullptr);
        }
        memcpy(results, level1, level1_count * sizeof(BoardState));
        return level1_count;
    }

    // Try smaller die
    DeltaMoveSet m_small;
    delta_compute_moves(initial, color, smaller, our_checkers, opp_blocked, &m_small);
    if (m_small.count > 0) {
        for (int i = 0; i < m_small.count; i++) {
            BoardState s = delta_apply_move(initial, color, m_small.moves[i].from, m_small.moves[i].to);
            level1_count = delta_add_unique(level1, level1_count, s, nullptr);
        }
        memcpy(results, level1, level1_count * sizeof(BoardState));
        return level1_count;
    }

    // No moves at all
    results[0] = initial;
    return 1;
}

/*
 * Enumerate double roll (d, d, d, d)
 */
static inline int delta_enumerate_double(
    BoardState initial,
    uint8_t color,
    uint8_t d,
    BoardState* results
) {
    // BFS alternates the caller's buffer with a per-thread scratch one, too big for a WASM stack
    static thread_local BoardState scratch[DELTA_MAX_STATES];
    static thread_local DeltaDedupe seen;
    BoardState* current = results;
    BoardState* next = scratch;

    current[0] = initial;
    int current_count = 1;
    int next_count = 0;
    int truncated = 0;

    int max_depth = 0;
    int max_depth_count = 1;
    BoardState* max_depth_states = current;

    // Expand up to 4 levels
    for (int depth = 1; depth <= 4; depth++) {
        next_count = 0;
        delta_dedupe_reset(&seen);

        for (int i = 0; i < current_count; i++) {
            BoardState state = current[i];

            uint32_t checkers = bg_extract_blocked_pips(state, color, 1);
            uint32_t blocked = bg_extract_blocked_pips(state, 1 - color, 2);

            DeltaMoveSet moves;
            delta_compute_moves(state, color, d, checkers, blocked, &moves);

            for (int j = 0; j < moves.count; j++) {
                BoardState s = delta_apply_move(state, color, moves.moves[j].from, moves.moves[j].to);
                next_count = delta_dedupe_add(&seen, next, next_count, s, &truncated);
                if (next_count >= DELTA_MAX_STATES) break;
            }
        }

        if (next_count == 0) break;

        // Track max depth
        max_depth = depth;
        max_depth_count = next_count;
        max_depth_states = next;

        // Swap buffers
        BoardState* tmp = current;
        current = next;
        next = tmp;
        current_count = next_count;
    }

    if (truncated) {
        fprintf(stderr, "WARNING: delta_enumerate_double buffer overflow - "
                "some legal moves may be missing (dice=%d,%d)\n", d, d);
    }

    if (max_depth == 0) {
        results[0] = initial;
        return 1;
    }
    if (max_depth_states != results) {
        memcpy(results, max_depth_states, max_depth_count * sizeof(BoardState));
    }
    return max_depth_count;
}

/*
 * Main entry point: enumerate all reachable states for a given dice roll
 * Optimized version with stack allocation and inlined operations.
 */
static inline int bg_get_possible_states_delta(
    BoardState state,
    BoardState* possible_states,
    uint8_t color,
    uint8_t dice[2]
) {
    if (dice[0] == dice[1]) {
        return delta_enumerate_double(state, color, dice[0], possible_states);
    } else {
        return delta_enumerate_non_double(state, color, dice[0], dice[1], possible_states);
    }
}

#endif // STATE_ENUM_HPP
