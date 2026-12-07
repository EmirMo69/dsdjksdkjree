/*
 * ogid_cube.hpp - the OGID -> cube-layer bridge, written once.
 *
 * An OGID records a cube and a match score in its own spelling; the cube layer
 * wants CubeState and CubeMatchScore. The conversion is four lines and a switch,
 * which is exactly the size of thing that gets retyped: it stood in four places
 * (select_move.cpp, eval.cpp twice, ogx_wasm.cpp) before this header, and the
 * OGID cube field is a LOG (field 3 encodes the exponent), so a copy that
 * forgets ogid_cube_actual_value() is off by a factor rather than visibly wrong.
 *
 * The score half carries the trap worth naming: `post_crawford` here is the flag
 * met_get_ex() wants (see cube_decision.h), which is NOT "this game is the
 * Crawford game" - it is cube_score_met_post_crawford()'s answer, and reading
 * `is_crawford` into it puts the whole decision on the wrong MET column.
 *
 * Bridge header on purpose: the cube layer does not know about OGID and should
 * not learn, so this sits above both rather than inside either.
 */
#ifndef OGID_CUBE_HPP
#define OGID_CUBE_HPP

#include "ogid.h"
#include "cube/cube_decision.h"

/* The cube a position carries, as the cube layer spells it. */
static inline CubeState ogid_cube_state(const OGIDInfo* info) {
    CubeState c;
    c.value = (uint8_t)ogid_cube_actual_value(&info->cube);
    switch (info->cube.owner) {
        case OGID_CUBE_WHITE: c.owner = CUBE_OWNED_BY_WHITE; break;
        case OGID_CUBE_BLACK: c.owner = CUBE_OWNED_BY_BLACK; break;
        default:              c.owner = CUBE_CENTERED; break;
    }
    return c;
}

/*
 * The match score from `player`'s side, or NULL for money play.
 *
 * `player` is whose seat the score is expressed from, and getting it wrong is
 * not a rounding error: it swaps the two away counts and prices the position
 * from the opponent's chair. A take decision wants the TAKER's seat while the
 * double it answers wants the doubler's, so both spellings are ordinary.
 */
static inline const CubeMatchScore* ogid_cube_match_score(const OGIDInfo* info, int player,
                                                          CubeMatchScore* out) {
    if (info->match_length <= 0) return NULL;
    out->match_length = info->match_length;
    ogid_scores_for(info, player, &out->my_score, &out->opp_score);
    out->is_crawford = info->is_crawford ? 1 : 0;
    out->post_crawford = cube_score_met_post_crawford(
        out->match_length, out->my_score, out->opp_score);
    return out;
}

#endif /* OGID_CUBE_HPP */
