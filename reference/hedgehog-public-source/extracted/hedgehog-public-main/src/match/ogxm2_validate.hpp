#pragma once
// The OGXM v2 rules that need the whole decoded file but no positions
// (docs/documentation/OGXM_FORMAT_SPEC.md 4-8): defaults not written, extras per action,
// turn order and the cube (M2, M6), the score and result (M8, 4), derivable
// values (R1), levels (L1, L2), the alternative list (A1, A3, A5), decision
// placement, annotations (N1-N5) and drawings (D1, D3).

#include "ogxm2_error.hpp"
#include "ogxm2_types.hpp"

namespace ogxm {
namespace v2 {

Error validate_file(const File& f);

// The refusals only a writer makes: an ANNO key naming a field (8.4.2).
Error validate_for_write(const File& f);

// The action a ply records: b0's, or `extras.action_ext` behind the escape.
uint32_t real_action(const PlyRecord& ply);

bool is_dice_action(uint32_t action);
bool is_marker(uint32_t action);

// A dice action with no steps whose next ply is a resignation or a forfeit of
// either seat (5.4.5). `next` is null at the end of a game.
bool is_unplayed_roll(const PlyRecord& ply, const PlyRecord* next);

// What a ply's decision placement keys on besides its action (spec 7): an
// unplayed roll, or a `set position` with `illegal`. `next` as above.
schema::PlyModifier ply_modifier(const PlyRecord& ply, const PlyRecord* next);

// The seat a ply's decisions belong to (spec 7): the ply's own, except where
// the placement table says the other one (an illegal `set position`, whose
// seat is the side on roll in the board it sets, not the roller).
uint8_t decision_seat(const PlyRecord& ply, schema::PlyModifier mod);

// The highest minor version among the placement rows the file's decisions use
// (2.1): a reader of an older minor refuses a placement it does not know.
uint16_t placement_minor(const File& f);

// A game ended by a resignation or a forfeit while a double was pending
// (5.4.5): the 2.2 shape a 2.1 reader refuses.
bool ends_on_pending_double(const File& f);

// What 2.3 adds that a 2.2 reader keeps or skips (2.1): the `cubeless_match`
// currency (9.10), `ANAL.met` (6.6), and the `CLCK` rule and grants (8.2).
bool uses_additive_2_3(const File& f);

// K of 6.6: the most points either side needed at the match's start, the size
// a stored match equity table is cut at. 0 in money play.
uint32_t met_away(const Mtch& m);

}  // namespace v2
}  // namespace ogxm
