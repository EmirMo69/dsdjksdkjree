// explore_delta.h
#ifndef EXPLORE_DELTA_H
#define EXPLORE_DELTA_H

#include "state_explorer.h"
#include "../state_enum.hpp"

static inline int explore_delta(
    BoardState state, int color, uint8_t d1, uint8_t d2,
    BoardState successors[MAX_SUCCESSOR_STATES]
) {
    uint8_t dice[2] = {d1, d2};
    return bg_get_possible_states_delta(state, successors, (uint8_t)color, dice);
}

#endif
