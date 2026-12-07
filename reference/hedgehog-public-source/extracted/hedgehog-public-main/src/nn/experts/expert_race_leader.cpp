#include "../nn_expert_registry.hpp"

extern "C" int compute_race_leader(BoardState state, uint8_t perspective) {
    // Returns: +1 if perspective player is leading (lower pip count)
    //          -1 if perspective player is trailing
    //           0 if tied

    uint8_t us = perspective;
    uint8_t opp = 1 - perspective;

    int our_pips = compute_pip_count(state, us);
    int opp_pips = compute_pip_count(state, opp);

    if (our_pips < opp_pips) {
        return 1;  // We're leading (fewer pips = closer to bearing off)
    } else if (our_pips > opp_pips) {
        return -1;  // We're trailing
    }
    return 0;  // Tied
}
