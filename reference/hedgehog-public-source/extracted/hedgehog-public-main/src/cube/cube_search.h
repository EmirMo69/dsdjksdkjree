// cube_search.h - Cube-aware search integration for expectiminimax
//
// Integrates cube decisions into the search:
// - Cubeful equity at leaf nodes (uses Janowski's formula)
// - Cube ownership tracking through search
// - Cube decision analysis with n-ply lookahead
//
// Key insight: The NN output (EvalResult) is position-only. Cube affects how
// we interpret the equity, not the NN evaluation itself.

#ifndef CUBE_SEARCH_H
#define CUBE_SEARCH_H

#include "cube_types.h"
#include "cube_decision.h"
#include "cubeful_equity.h"
#include "../eval/eval_fn.h"
#include "../eval/dice.h"
#include "../explore/state_explorer.h"

// Maximum recursion depth (for stack allocation)
#ifndef MAX_EXPECTIMINIMAX_PLY
#define MAX_EXPECTIMINIMAX_PLY 4
#endif

// Configuration for cube-aware search
typedef struct {
    EvalFn eval;                    // Position evaluator (any backend)
    void* eval_ctx;                 // Evaluator context
    StateExplorerFn explorer;       // Move generator
    float cube_efficiency;          // Janowski's x parameter, in [0, 1]
                                    // (DEFAULT_CUBE_EFFICIENCY unless overridden)
} CubeSearchConfig;

// Initialize cube search config with default cube efficiency
static inline CubeSearchConfig cube_search_config_create(
    EvalFn eval,
    void* eval_ctx,
    StateExplorerFn explorer
) {
    CubeSearchConfig config;
    config.eval = eval;
    config.eval_ctx = eval_ctx;
    config.explorer = explorer;
    config.cube_efficiency = DEFAULT_CUBE_EFFICIENCY;
    return config;
}

// =============================================================================
// Cubeful Equity Helpers
// =============================================================================

// cube_ownership_for_player() moved to cubeful_equity.h (included above), so the
// cube decision path can share it rather than keep a second copy.

// Compute cubeful equity for a position
// Uses Janowski's formula with cube ownership consideration
static inline float cubeful_equity_for_position(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t perspective
) {
    CubeOwnership ownership = cube_ownership_for_player(cube, perspective);
    return cubeful_equity_by_ownership(e, cube_efficiency, ownership);
}

// =============================================================================
// Cubeful Expectiminimax Search
// =============================================================================

// Forward declaration
static inline EvalResult _cubeful_expectiminimax_chance_node(
    CubeSearchConfig* config,
    BoardState state,
    const CubeState* cube,
    int root_color,
    int moving_color,
    int depth,
    int max_depth
);

// Cubeful leaf evaluation
// Returns EvalResult, but uses cubeful equity for move selection
static inline EvalResult _cubeful_expectiminimax_leaf(
    CubeSearchConfig* config,
    BoardState state,
    int root_color
) {
    return config->eval(state, root_color, config->eval_ctx);
}

// Compute cubeful equity for an EvalResult given cube state
static inline float _cubeful_eval_equity(
    const EvalResult* e,
    float cube_efficiency,
    const CubeState* cube,
    uint8_t perspective
) {
    return cubeful_equity_for_position(e, cube_efficiency, cube, perspective);
}

// Cubeful expectiminimax chance node
// Same structure as cubeless, but uses cubeful equity for comparison
static inline EvalResult _cubeful_expectiminimax_chance_node(
    CubeSearchConfig* config,
    BoardState state,
    const CubeState* cube,
    int root_color,
    int moving_color,
    int depth,
    int max_depth
) {
    int is_maximizing = (moving_color == root_color);
    EvalResult total = {0};
    BoardState successors[MAX_SUCCESSOR_STATES];

    // For each possible dice roll
    for (int r = 0; r < NUM_DICE_ROLLS; r++) {
        DiceRoll roll = DICE_ROLLS[r];

        // Generate moves for the player whose turn it is
        int n = config->explorer(state, moving_color, roll.d1, roll.d2, successors);

        EvalResult selected;
        float selected_equity;

        if (n == 0) {
            // No legal moves - evaluate current position or recurse
            if (depth + 1 >= max_depth) {
                selected = config->eval(state, root_color, config->eval_ctx);
            } else {
                int next_color = 1 - moving_color;
                selected = _cubeful_expectiminimax_chance_node(
                    config, state, cube, root_color, next_color, depth + 1, max_depth
                );
            }
        } else {
            // Initialize with first successor
            if (depth + 1 >= max_depth) {
                selected = config->eval(successors[0], root_color, config->eval_ctx);
            } else {
                int next_color = 1 - moving_color;
                selected = _cubeful_expectiminimax_chance_node(
                    config, successors[0], cube, root_color, next_color, depth + 1, max_depth
                );
            }
            // Use cubeful equity for comparison
            selected_equity = _cubeful_eval_equity(&selected, config->cube_efficiency, cube, (uint8_t)root_color);

            // Find best/worst move depending on who is moving
            for (int i = 1; i < n; i++) {
                EvalResult e;
                if (depth + 1 >= max_depth) {
                    e = config->eval(successors[i], root_color, config->eval_ctx);
                } else {
                    int next_color = 1 - moving_color;
                    e = _cubeful_expectiminimax_chance_node(
                        config, successors[i], cube, root_color, next_color, depth + 1, max_depth
                    );
                }
                float equity = _cubeful_eval_equity(&e, config->cube_efficiency, cube, (uint8_t)root_color);

                if (is_maximizing) {
                    if (equity > selected_equity) {
                        selected = e;
                        selected_equity = equity;
                    }
                } else {
                    if (equity < selected_equity) {
                        selected = e;
                        selected_equity = equity;
                    }
                }
            }
        }

        // Accumulate weighted by dice probability
        total.win += roll.probability * selected.win;
        total.gammon_win += roll.probability * selected.gammon_win;
        total.gammon_loss += roll.probability * selected.gammon_loss;
        total.bg_win += roll.probability * selected.bg_win;
        total.bg_loss += roll.probability * selected.bg_loss;
    }

    return total;
}

// =============================================================================
// Public API: Cubeful N-ply Search
// =============================================================================

// N-ply expectiminimax with cubeful equity at leaves
// Returns EvalResult (probabilities) from which cubeful equity can be computed
// Depth interpretation (standard game theory convention):
// - 1-ply: Direct evaluation (no lookahead)
// - 2-ply: Our best response to each dice roll (averaged)
// - 3-ply: 2-ply + opponent's best response
static inline EvalResult cubeful_strategy_nply(
    CubeSearchConfig* config,
    BoardState state,
    const CubeState* cube,
    int color,
    int depth
) {
    if (depth <= 1) {
        return config->eval(state, color, config->eval_ctx);
    }
    if (depth > MAX_EXPECTIMINIMAX_PLY) {
        depth = MAX_EXPECTIMINIMAX_PLY;
    }
    return _cubeful_expectiminimax_chance_node(
        config, state, cube, color, color, 0, depth - 1
    );
}

// 1-ply cubeful evaluation (just position evaluation)
static inline EvalResult cubeful_strategy_1ply(
    CubeSearchConfig* config,
    BoardState state,
    const CubeState* cube,
    int color
) {
    (void)cube;  // Cube doesn't affect raw evaluation output
    return config->eval(state, color, config->eval_ctx);
}

// 2-ply cubeful search
static inline EvalResult cubeful_strategy_2ply(
    CubeSearchConfig* config,
    BoardState state,
    const CubeState* cube,
    int color
) {
    return cubeful_strategy_nply(config, state, cube, color, 2);
}

// 3-ply cubeful search
static inline EvalResult cubeful_strategy_3ply(
    CubeSearchConfig* config,
    BoardState state,
    const CubeState* cube,
    int color
) {
    return cubeful_strategy_nply(config, state, cube, color, 3);
}

// =============================================================================
// Cube-Aware Move Selection
// =============================================================================

// Result of move selection with cube consideration
typedef struct {
    int best_move_idx;              // Index of best move in successors array
    EvalResult best_eval;           // Evaluation of best move
    float best_cubeful_equity;      // Cubeful equity of best move
} CubefulMoveSelection;

// Select best move among successors using cubeful evaluation
// Uses n-ply lookahead to evaluate each candidate move
static inline CubefulMoveSelection cubeful_select_best_move(
    CubeSearchConfig* config,
    BoardState state,
    const CubeState* cube,
    BoardState* successors,
    int num_successors,
    int color,
    int search_depth
) {
    CubefulMoveSelection result = {-1, {0}, -1000.0f};
    (void)state;  // Previously used for accumulator management

    if (num_successors == 0) {
        return result;
    }

    result.best_move_idx = 0;

    if (search_depth <= 1) {
        // 1-ply: direct evaluation
        result.best_eval = config->eval(successors[0], color, config->eval_ctx);
    } else {
        // N-ply: run search from successor position (opponent's turn)
        result.best_eval = _cubeful_expectiminimax_chance_node(
            config, successors[0], cube, color, 1 - color, 0, search_depth
        );
    }
    result.best_cubeful_equity = _cubeful_eval_equity(
        &result.best_eval, config->cube_efficiency, cube, (uint8_t)color
    );

    for (int i = 1; i < num_successors; i++) {
        EvalResult e;
        if (search_depth <= 1) {
            e = config->eval(successors[i], color, config->eval_ctx);
        } else {
            e = _cubeful_expectiminimax_chance_node(
                config, successors[i], cube, color, 1 - color, 0, search_depth
            );
        }
        float equity = _cubeful_eval_equity(&e, config->cube_efficiency, cube, (uint8_t)color);

        if (equity > result.best_cubeful_equity) {
            result.best_move_idx = i;
            result.best_eval = e;
            result.best_cubeful_equity = equity;
        }
    }

    return result;
}

// =============================================================================
// Full Cube Analysis with N-ply Search
// =============================================================================

// Extended cube analysis using n-ply search
typedef struct {
    // Basic cube analysis (take/double points, etc.)
    CubeAnalysis basic;

    // N-ply evaluated equities
    float no_double_cubeful_equity;     // Cubeful equity if we don't double
    float double_take_cubeful_equity;   // Cubeful equity if double/take
    float double_pass_equity;           // Always +1 (normalized)

    // Search depth used
    int search_depth;
} CubeSearchAnalysis;

// Perform full cube analysis using n-ply search
// This evaluates the position with lookahead before making cube decisions
static inline CubeSearchAnalysis cubeful_analyze_with_search(
    CubeSearchConfig* config,
    BoardState state,
    const CubeState* cube,
    int color,
    int search_depth
) {
    CubeSearchAnalysis analysis;
    analysis.search_depth = search_depth;

    // Get n-ply evaluation
    EvalResult eval = cubeful_strategy_nply(config, state, cube, color, search_depth);

    // Compute basic cube analysis from the n-ply evaluation
    analysis.basic = cube_analyze_position(&eval, config->cube_efficiency, cube, (uint8_t)color);

    // Compute cubeful equities for different scenarios
    // No-double: we keep playing with current cube state
    analysis.no_double_cubeful_equity = cubeful_equity_for_position(
        &eval, config->cube_efficiency, cube, (uint8_t)color
    );

    // Double/take: opponent owns the cube at 2x value
    CubeState doubled_cube = cube_double(cube, (uint8_t)color);
    analysis.double_take_cubeful_equity = cubeful_equity_for_position(
        &eval, config->cube_efficiency, &doubled_cube, (uint8_t)color
    );

    // Double/pass: we win current stakes
    analysis.double_pass_equity = 1.0f;

    return analysis;
}

// =============================================================================
// Convenience: Cube Decision with Search
// =============================================================================

// Make cube decision using n-ply search
// Returns the recommended action based on searched equities
static inline CubeDecision cubeful_decide_with_search(
    CubeSearchConfig* config,
    BoardState state,
    const CubeState* cube,
    int color,
    int search_depth
) {
    CubeSearchAnalysis analysis = cubeful_analyze_with_search(
        config, state, cube, color, search_depth
    );
    return analysis.basic.double_decision;
}

#endif // CUBE_SEARCH_H
