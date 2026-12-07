// state_explorer.h
#ifndef STATE_EXPLORER_H
#define STATE_EXPLORER_H

#include "../backgammon.hpp"
#include <stdint.h>

// Maximum possible states after one move
// Must match DELTA_MAX_STATES in state_enum.hpp (4096)
// Theoretical max is ~3060 (15 checkers, doubles, stars-and-bars)
#define MAX_SUCCESSOR_STATES 4096

// Function type: generates all legal successor states for a dice roll
// Returns: number of unique successor states
typedef int (*StateExplorerFn)(
    BoardState state,
    int color,
    uint8_t d1, uint8_t d2,
    BoardState successors[MAX_SUCCESSOR_STATES]
);

#endif
