#include "nn_expert_registry.hpp"
#include "experts/expert_primitives.hpp"
#include "dense_helpers.hpp"  // neutral facade over the dense-import extractors
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <mutex>

// Wrapper templates to convert int-returning compute functions to float-returning
// perspective-based wrappers, eliminating 16 hand-written wrapper functions.

template<int(*Fn)(BoardState, uint8_t)>
static float wrap_us(BoardState s, uint8_t p) { return (float)Fn(s, p); }

template<int(*Fn)(BoardState, uint8_t)>
static float wrap_opp(BoardState s, uint8_t p) { return (float)Fn(s, 1-p); }

template<float(*Fn)(BoardState, uint8_t)>
static float wrap_us_f(BoardState s, uint8_t p) { return Fn(s, p); }

template<float(*Fn)(BoardState, uint8_t)>
static float wrap_opp_f(BoardState s, uint8_t p) { return Fn(s, 1-p); }

// Special-case wrappers for features that don't follow the us/opp pattern

static float compute_contact_feature(BoardState state, uint8_t perspective) {
    return (float)compute_contact(state, perspective);
}

static float compute_race_leader_feature(BoardState state, uint8_t perspective) {
    return (float)(compute_race_leader(state, perspective) + 1) * 0.5f;
}

static float compute_perspective_feature(BoardState /*state*/, uint8_t perspective) {
    return (float)perspective;
}

static float compute_attack_contain_feature(BoardState state, uint8_t perspective) {
    return (float)compute_attack_contain(state, perspective);
}

// Game-plan classifier output for the perspective player (0..4).
static float compute_game_plan_player_feature(BoardState state, uint8_t perspective) {
    int board[26];
    ogx::nn::dense::signed_board_from_state(state, perspective, board);
    return (float)ogx::nn::dense::game_plan_class(board);
}

// 17-net pair-router index from the perspective player's POV (0..16).
static float compute_game_plan_pair_index_feature(BoardState state, uint8_t perspective) {
    int board[26];
    ogx::nn::dense::signed_board_from_state(state, perspective, board);
    return (float)ogx::nn::dense::game_plan_router_index(board);
}

// 19-net backgame-aware pair-router index (0..18). Same as the 17-net router
// for non-backgame positions; returns 17/18 for the two specialist backgame
// setups.
static float compute_game_plan_pair_index_bg_feature(BoardState state, uint8_t perspective) {
    int board[26];
    ogx::nn::dense::signed_board_from_state(state, perspective, board);
    return (float)ogx::nn::dense::game_plan_router_index_backgame(board);
}

// 3-net router: 0=contact, 1=race, 2=crashed. Perspective-independent.
static float compute_pos_class_net_3_feature(BoardState state, uint8_t /*perspective*/) {
    return (float)ogx::nn::dense::position_class_3(state);
}

// 4-net router: 0=contact, 1=race, 2=crashed, 3=special (-1=over).
static float compute_pos_class_net_4_feature(BoardState state, uint8_t perspective) {
    return (float)ogx::nn::dense::position_class_4(state, perspective);
}

// Contact-family ef_* id block: 25 frame slots × {us, opp} = 50 contiguous ids
// starting at CONTACT_EXPERT_BASE. Used by the batch dispatch to compute the two
// frames once and slice (instead of recomputing the frame per selected feature).
static constexpr uint16_t CONTACT_EXPERT_BLOCK_BASE =
    ogx::nn::format::expert_id::CONTACT_EXPERT_BASE;
static constexpr uint16_t CONTACT_EXPERT_BLOCK_END = CONTACT_EXPERT_BLOCK_BASE + 50;

// Extended contact experts: 10 frame slots × {us, opp} = 20 contiguous ids.
// Local index L (0..9) maps to extended-frame slot CONTACT_EXT_LOCAL_TO_SLOT[L].
static constexpr uint16_t CONTACT_EXT_BLOCK_BASE =
    ogx::nn::format::expert_id::CONTACT_EXPERT_EXT_BASE;
static constexpr uint16_t CONTACT_EXT_BLOCK_END = CONTACT_EXT_BLOCK_BASE + 20;
static const int CONTACT_EXT_LOCAL_TO_SLOT[10] = {0, 1, 2, 5, 7, 8, 9, 10, 15, 24};

// Contact-family structural expert features (the `ef_*` family). The primary
// contact frame produces 25 already-scaled floats per perspective via
// dense::contact_frame(); slot K is surfaced as two OGX experts. `us` reads
// the perspective-player's frame, `opp` the swapped frame. No pre-decoded fast
// variant (these need the own-frame int[25] decode from BoardState), so they
// run the registry slow path. Values are pre-scaled → normalization 1.0.
template<int K>
static float contact_expert_us(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    float f[25];
    ogx::nn::dense::contact_frame(me, opp, f);
    return f[K];
}

template<int K>
static float contact_expert_opp(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    float f[25];
    ogx::nn::dense::contact_frame(opp, me, f);
    return f[K];
}

// One EXPERT_FEATURES row pair for contact-family slot K (us at BASE+2K, opp at
// BASE+2K+1). NAME is the slot's semantic short name.
#define CONTACT_EXPERT_PAIR(K, NAME)                                                    \
    { (uint16_t)(ogx::nn::format::expert_id::CONTACT_EXPERT_BASE + 2 * (K)),            \
      "ef_" NAME "_us",  "Contact-family structural expert f[" #K "] (us)",  1.0f,      \
      contact_expert_us<(K)>,  nullptr },                                               \
    { (uint16_t)(ogx::nn::format::expert_id::CONTACT_EXPERT_BASE + 2 * (K) + 1),        \
      "ef_" NAME "_opp", "Contact-family structural expert f[" #K "] (opp)", 1.0f,      \
      contact_expert_opp<(K)>, nullptr }

// Extended contact experts (the `ef_*` family, extended-frame contributions).
// Of the extended frame's 25 slots, 15 are bit-for-bit identical to primary
// contact-frame experts already registered above — verified equal over a
// reference position corpus — so they are NOT re-registered (no duplicate ids
// computing the same value). The two back-escape slots LOOK like primary
// direct-shot / shot-combo experts on random boards but diverge by up to
// ~0.2 / ~0.9 on real contact/prime positions (the escape vs shot-table
// machinery differs on back-blockade structure), so they are registered as
// DISTINCT below, not deduped.
//
// Only the 10 distinct slots below get new ids. SLOT is the extended-frame
// index from dense::contact_frame_ext(); us reads the perspective frame, opp
// the swapped frame. Values are pre-scaled → normalization 1.0; slow path only.
template<int SLOT>
static float contact_ext_us(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    float f[25];
    ogx::nn::dense::contact_frame_ext(me, opp, f);
    return f[SLOT];
}

template<int SLOT>
static float contact_ext_opp(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    float f[25];
    ogx::nn::dense::contact_frame_ext(opp, me, f);
    return f[SLOT];
}

// One EXPERT_FEATURES row pair for extended local index L (→ frame slot SLOT).
// us at CONTACT_EXPERT_EXT_BASE+2L, opp at +2L+1.
#define CONTACT_EXT_PAIR(L, SLOT, NAME, DESC)                                              \
    { (uint16_t)(ogx::nn::format::expert_id::CONTACT_EXPERT_EXT_BASE + 2 * (L)),          \
      "ef_" NAME "_us",  DESC " (us)",  1.0f,  contact_ext_us<(SLOT)>,  nullptr },          \
    { (uint16_t)(ogx::nn::format::expert_id::CONTACT_EXPERT_EXT_BASE + 2 * (L) + 1),      \
      "ef_" NAME "_opp", DESC " (opp)", 1.0f,  contact_ext_opp<(SLOT)>, nullptr }

// Race derived-scalar experts. `us` reads the perspective player's side, `opp`
// the other. Each delegates to the SAME routine the race dense extractor uses
// (crossover count / race side-vector), so the value is bit-identical to the
// dense component. Pre-scaled → normalization 1.0; slow path only.
static float race_ncross_us(BoardState s, uint8_t p)  { return ogx::nn::dense::race_ncross_side(s, p); }
static float race_ncross_opp(BoardState s, uint8_t p) { return ogx::nn::dense::race_ncross_side(s, (uint8_t)(1 - p)); }

template<int IDX>
static float race_scalar_us(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    float v[109];
    ogx::nn::dense::race_side_vector(me, v);
    return v[IDX];
}

template<int IDX>
static float race_scalar_opp(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    float v[109];
    ogx::nn::dense::race_side_vector(opp, v);
    return v[IDX];
}

// HyperGammon back-exposure experts (special-252 +2 scalar). us reads the
// perspective frame, opp the swapped frame (matching dense idx 250/251).
static float hyper_back_exposure_us(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    return ogx::nn::dense::special_back_exposure(me, opp);
}
static float hyper_back_exposure_opp(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    return ogx::nn::dense::special_back_exposure(opp, me);
}

// Crashed OFF-ramp experts (the crashed OFF group, the menOffAll borne-off
// ramp). The contact net's OFF group (menOffNonCrashed) is already
// surfaced by the contact_ext off_contact slots; the crashed net's 22 structural
// features are identical to contact's (same registry ids), so ONLY these 3 OFF
// slots per side are crashed-specific. us reads the perspective player's side,
// opp the other. Pre-scaled → normalization 1.0; slow path only.
template<int K>
static float crashed_off_us(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    float f[3];
    ogx::nn::dense::crashed_off_frame(me, f);
    return f[K];
}
template<int K>
static float crashed_off_opp(BoardState s, uint8_t p) {
    int me[25], opp[25];
    ogx::nn::dense::decode_sides(s, p, me, opp);
    float f[3];
    ogx::nn::dense::crashed_off_frame(opp, f);
    return f[K];
}

// One EXPERT_FEATURES row pair for crashed-OFF slot K (us at BASE+2K, opp at
// BASE+2K+1).
#define CRASHED_OFF_PAIR(K, DESC)                                                       \
    { (uint16_t)(ogx::nn::format::expert_id::CRASHED_OFF_BASE + 2 * (K)),               \
      "off_crashed" #K "_us",  DESC " (us)",  1.0f,  crashed_off_us<(K)>,  nullptr },    \
    { (uint16_t)(ogx::nn::format::expert_id::CRASHED_OFF_BASE + 2 * (K) + 1),           \
      "off_crashed" #K "_opp", DESC " (opp)", 1.0f,  crashed_off_opp<(K)>, nullptr }

// ============================================================================
// Pre-decoded fast variants (take pips[26] + colors[26] instead of BoardState)
// ============================================================================
// The 14 board-derived fast variants now live as the single canonical
// implementation in experts/expert_primitives.cpp (ef_prim_*). Both the
// compute_fast slot below and the BoardState compute_* wrappers delegate there.
// Only `fast_perspective` (not a board-derived quantity) remains inline.

static float fast_perspective(const uint8_t* /*pips*/, const uint8_t* /*colors*/, uint8_t perspective) {
    return (float)perspective;
}

// Template wrappers for pre-decoded us/opp variants
template<float(*Fn)(const uint8_t*, const uint8_t*, uint8_t)>
static float fast_wrap_us(const uint8_t* pips, const uint8_t* colors, uint8_t p) { return Fn(pips, colors, p); }

template<float(*Fn)(const uint8_t*, const uint8_t*, uint8_t)>
static float fast_wrap_opp(const uint8_t* pips, const uint8_t* colors, uint8_t p) { return Fn(pips, colors, 1-p); }

// Registry of all expert features
// Order matches the expert_id values in nn_format.hpp
// compute_fast = pre-decoded variant (nullptr for complex features that need more than pips/colors)
static const ExpertFeatureInfo EXPERT_FEATURES[] = {
    { ogx::nn::format::expert_id::PIP_COUNT_US,        "pip_count_us",        "Our pip count (distance to bear off)",              375.0f, wrap_us<compute_pip_count>,          fast_wrap_us<ef_prim_pip_count> },
    { ogx::nn::format::expert_id::PIP_COUNT_OPP,       "pip_count_opp",       "Opponent pip count (distance to bear off)",         375.0f, wrap_opp<compute_pip_count>,         fast_wrap_opp<ef_prim_pip_count> },
    { ogx::nn::format::expert_id::BLOT_COUNT_US,       "blot_count_us",       "Our exposed blots (single checkers)",               15.0f,  wrap_us<compute_blot_count>,         fast_wrap_us<ef_prim_blot_count> },
    { ogx::nn::format::expert_id::BLOT_COUNT_OPP,      "blot_count_opp",      "Opponent exposed blots",                           15.0f,  wrap_opp<compute_blot_count>,        fast_wrap_opp<ef_prim_blot_count> },
    { ogx::nn::format::expert_id::PRIME_LENGTH_US,     "prime_length_us",     "Our longest prime (consecutive blocked points)",    6.0f,   wrap_us<compute_prime_length>,       fast_wrap_us<ef_prim_prime_length> },
    { ogx::nn::format::expert_id::PRIME_LENGTH_OPP,    "prime_length_opp",    "Opponent longest prime",                           6.0f,   wrap_opp<compute_prime_length>,      fast_wrap_opp<ef_prim_prime_length> },
    { ogx::nn::format::expert_id::ANCHOR_COUNT_US,     "anchor_count_us",     "Our anchors in opponent home board",               6.0f,   wrap_us<compute_anchor_count>,       fast_wrap_us<ef_prim_anchor_count> },
    { ogx::nn::format::expert_id::ANCHOR_COUNT_OPP,    "anchor_count_opp",    "Opponent anchors in our home board",               6.0f,   wrap_opp<compute_anchor_count>,      fast_wrap_opp<ef_prim_anchor_count> },
    { ogx::nn::format::expert_id::CONTACT,             "contact",             "Contact position (1) vs pure race (0)",            1.0f,   compute_contact_feature,             ef_prim_contact },
    { ogx::nn::format::expert_id::RACE_LEADER,         "race_leader",         "Race advantage (+1 leading, -1 trailing, 0 tied)", 1.0f,   compute_race_leader_feature,         ef_prim_race_leader },
    { ogx::nn::format::expert_id::BUILDERS_US,         "builders_us",         "Our builders (spare checkers for making points)",   15.0f,  wrap_us<compute_builder_count>,      fast_wrap_us<ef_prim_builders> },
    { ogx::nn::format::expert_id::BUILDERS_OPP,        "builders_opp",        "Opponent builders",                                15.0f,  wrap_opp<compute_builder_count>,     fast_wrap_opp<ef_prim_builders> },
    { ogx::nn::format::expert_id::HOME_BOARD_POINTS_US,  "home_board_points_us",  "Our owned home board points",                  6.0f,   wrap_us<compute_home_board_points>,  fast_wrap_us<ef_prim_home_board_points> },
    { ogx::nn::format::expert_id::HOME_BOARD_POINTS_OPP, "home_board_points_opp", "Opponent owned home board points",             6.0f,   wrap_opp<compute_home_board_points>, fast_wrap_opp<ef_prim_home_board_points> },
    { ogx::nn::format::expert_id::TIMING_US,           "timing_us",           "Our timing quality for containing opponent",       10.0f,  wrap_us_f<compute_timing>,           nullptr },
    { ogx::nn::format::expert_id::TIMING_OPP,          "timing_opp",          "Opponent timing quality",                          10.0f,  wrap_opp_f<compute_timing>,          nullptr },
    { ogx::nn::format::expert_id::ANCHOR_POSITION_US,  "anchor_position_us",  "Our deepest anchor in opponent home board (0-6)",  6.0f,   wrap_us<compute_anchor_position>,    fast_wrap_us<ef_prim_anchor_position> },
    { ogx::nn::format::expert_id::ANCHOR_POSITION_OPP, "anchor_position_opp", "Opponent deepest anchor in our home board (0-6)",  6.0f,   wrap_opp<compute_anchor_position>,   fast_wrap_opp<ef_prim_anchor_position> },
    { ogx::nn::format::expert_id::TRAPPED_US,          "trapped_us",          "Our checkers with no single-die escape (truly trapped)", 15.0f, wrap_us<compute_trapped_no_escape>, nullptr },
    { ogx::nn::format::expert_id::TRAPPED_OPP,         "trapped_opp",         "Opponent checkers with no single-die escape",      15.0f,  wrap_opp<compute_trapped_no_escape>, nullptr },
    { ogx::nn::format::expert_id::HAS_ADVANCED_ANCHOR_US,  "has_advanced_anchor_us",  "We have an anchor on opponent's 4/5/bar point",   1.0f, wrap_us<compute_has_advanced_anchor>,  fast_wrap_us<ef_prim_has_advanced_anchor> },
    { ogx::nn::format::expert_id::HAS_ADVANCED_ANCHOR_OPP, "has_advanced_anchor_opp", "Opponent has an anchor on our 4/5/bar point",     1.0f, wrap_opp<compute_has_advanced_anchor>, fast_wrap_opp<ef_prim_has_advanced_anchor> },
    { ogx::nn::format::expert_id::BAR_COUNT_US,        "bar_count_us",        "Our checkers on the bar",                         15.0f,  wrap_us<compute_bar_count>,          fast_wrap_us<ef_prim_bar_count> },
    { ogx::nn::format::expert_id::BAR_COUNT_OPP,       "bar_count_opp",       "Opponent checkers on the bar",                    15.0f,  wrap_opp<compute_bar_count>,         fast_wrap_opp<ef_prim_bar_count> },
    { ogx::nn::format::expert_id::BORNE_OFF_US,        "borne_off_us",        "Our checkers borne off",                          15.0f,  wrap_us<compute_borne_off>,          fast_wrap_us<ef_prim_borne_off> },
    { ogx::nn::format::expert_id::BORNE_OFF_OPP,       "borne_off_opp",       "Opponent checkers borne off",                     15.0f,  wrap_opp<compute_borne_off>,         fast_wrap_opp<ef_prim_borne_off> },
    { ogx::nn::format::expert_id::MAX_PIP_DIST_US,     "max_pip_dist_us",     "Our max pip distance across on-board checkers (25=bar, <=6=all-in-home)", 25.0f, wrap_us<compute_max_pip_dist>, fast_wrap_us<ef_prim_max_pip_dist> },
    { ogx::nn::format::expert_id::MAX_PIP_DIST_OPP,    "max_pip_dist_opp",    "Opponent max pip distance (25=bar, <=6=all-in-home)", 25.0f, wrap_opp<compute_max_pip_dist>, fast_wrap_opp<ef_prim_max_pip_dist> },
    { ogx::nn::format::expert_id::HAS_LOW_ANCHOR_US,   "has_low_anchor_us",   "We have an anchor on opponent's 1/2/3 point (deep — backgame setup)", 1.0f, wrap_us<compute_has_low_anchor>,  fast_wrap_us<ef_prim_has_low_anchor> },
    { ogx::nn::format::expert_id::HAS_LOW_ANCHOR_OPP,  "has_low_anchor_opp",  "Opponent has an anchor on our 1/2/3 point (deep)",        1.0f, wrap_opp<compute_has_low_anchor>, fast_wrap_opp<ef_prim_has_low_anchor> },
    { ogx::nn::format::expert_id::PERSPECTIVE,          "perspective",         "Side to move (0=White, 1=Black)",                  1.0f,  compute_perspective_feature,          fast_perspective },
    { ogx::nn::format::expert_id::ATTACK_CONTAIN,       "attack_contain",      "Active blitz or >=4 prime trapping opponent (1/0)", 1.0f, compute_attack_contain_feature,       nullptr },
    { ogx::nn::format::expert_id::GAME_PLAN_PLAYER,        "game_plan_player",         "game plan classifier output (0..4)",                1.0f, compute_game_plan_player_feature,        nullptr },
    { ogx::nn::format::expert_id::GAME_PLAN_PAIR_INDEX,    "game_plan_pair_index",     "17-net pair-routing index (0..16)",                 1.0f, compute_game_plan_pair_index_feature,    nullptr },
    { ogx::nn::format::expert_id::GAME_PLAN_PAIR_INDEX_BG, "game_plan_pair_index_bg",  "19-net backgame-aware pair-routing index (0..18)",  1.0f, compute_game_plan_pair_index_bg_feature, nullptr },
    { ogx::nn::format::expert_id::POS_CLASS_NET_3,     "pos_class_net_3",      "3-net router (0=contact, 1=race, 2=crashed)", 1.0f, compute_pos_class_net_3_feature,     nullptr },
    { ogx::nn::format::expert_id::POS_CLASS_NET_4,        "pos_class_net_4",         "4-net router (0=contact, 1=race, 2=crashed, 3=special)", 1.0f, compute_pos_class_net_4_feature, nullptr },
    // Contact-family structural experts (slots 0..24, each us/opp → IDs
    // 0x0050..0x0081). The name is the slot's semantics; the computation is
    // dense::contact_frame() in experts/derived_frames.hpp.
    CONTACT_EXPERT_PAIR(0,  "bearoff0"),
    CONTACT_EXPERT_PAIR(1,  "bearoff1"),
    CONTACT_EXPERT_PAIR(2,  "bearoff2"),
    CONTACT_EXPERT_PAIR(3,  "span_pip"),
    CONTACT_EXPERT_PAIR(4,  "rearmost"),
    CONTACT_EXPERT_PAIR(5,  "rearmost_made"),
    CONTACT_EXPERT_PAIR(6,  "made_home_outer"),
    CONTACT_EXPERT_PAIR(7,  "shot_dist"),
    CONTACT_EXPERT_PAIR(8,  "shot_n1"),
    CONTACT_EXPERT_PAIR(9,  "shot_n2"),
    CONTACT_EXPERT_PAIR(10, "direct_shots"),
    CONTACT_EXPERT_PAIR(11, "shotmin_a"),
    CONTACT_EXPERT_PAIR(12, "shotmin_a_sq"),
    CONTACT_EXPERT_PAIR(13, "shotmin_b"),
    CONTACT_EXPERT_PAIR(14, "shotmin_b_sq"),
    CONTACT_EXPERT_PAIR(15, "back_exposure"),
    CONTACT_EXPERT_PAIR(16, "spread"),
    CONTACT_EXPERT_PAIR(17, "home_struct"),
    CONTACT_EXPERT_PAIR(18, "home_points"),
    CONTACT_EXPERT_PAIR(19, "builders"),
    CONTACT_EXPERT_PAIR(20, "made_connectivity"),
    CONTACT_EXPERT_PAIR(21, "back_count_a"),
    CONTACT_EXPERT_PAIR(22, "back_count_b"),
    CONTACT_EXPERT_PAIR(23, "positional"),
    CONTACT_EXPERT_PAIR(24, "shot_combo"),
    // Extended contact experts (10 slots × us/opp → ids 0x0090..0x00A3).
    CONTACT_EXT_PAIR(0, 0,  "off_contact0", "contact borne-off ramp lvl0"),
    CONTACT_EXT_PAIR(1, 1,  "off_contact1", "contact borne-off ramp lvl1"),
    CONTACT_EXT_PAIR(2, 2,  "off_contact2", "contact borne-off ramp lvl2"),
    CONTACT_EXT_PAIR(3, 5,  "back_anchor",  "back-most made point /24"),
    CONTACT_EXT_PAIR(4, 7,  "piploss",      "expected pip-loss to hits"),
    CONTACT_EXT_PAIR(5, 8,  "p1",           "rolls with >=1 hit /36"),
    CONTACT_EXT_PAIR(6, 9,  "p2",           "rolls with >=2 hits /36"),
    CONTACT_EXT_PAIR(7, 10, "backescapes",  "back-anchor escape rolls /36"),
    CONTACT_EXT_PAIR(8, 15, "mobility",     "escape-weighted mobility"),
    CONTACT_EXT_PAIR(9, 24, "backrescapes", "back-escapes, ace-point forced"),
    // Race derived-scalar experts (0x00E0..0x00E7). The scalar tail of the race
    // layouts (crossover count + tier/pip metrics); output-compatible with those
    { (uint16_t)(ogx::nn::format::expert_id::RACE_SCALAR_BASE + 0), "race_ncross_us",    "Race: nCross/10 crossover count (us)",        1.0f, race_ncross_us,        nullptr },
    { (uint16_t)(ogx::nn::format::expert_id::RACE_SCALAR_BASE + 1), "race_ncross_opp",   "Race: nCross/10 crossover count (opp)",       1.0f, race_ncross_opp,       nullptr },
    { (uint16_t)(ogx::nn::format::expert_id::RACE_SCALAR_BASE + 2), "race_tier_us",      "Race: tier-weighted checker count (us)",      1.0f, race_scalar_us<106>,   nullptr },
    { (uint16_t)(ogx::nn::format::expert_id::RACE_SCALAR_BASE + 3), "race_tier_opp",     "Race: tier-weighted checker count (opp)",     1.0f, race_scalar_opp<106>,  nullptr },
    { (uint16_t)(ogx::nn::format::expert_id::RACE_SCALAR_BASE + 4), "race_pipw_us",      "Race: pip-weighted sum scaled (us)",          1.0f, race_scalar_us<107>,   nullptr },
    { (uint16_t)(ogx::nn::format::expert_id::RACE_SCALAR_BASE + 5), "race_pipw_opp",     "Race: pip-weighted sum scaled (opp)",         1.0f, race_scalar_opp<107>,  nullptr },
    { (uint16_t)(ogx::nn::format::expert_id::RACE_SCALAR_BASE + 6), "race_pipcount_us",  "Race: (pip+count) scaled (us)",               1.0f, race_scalar_us<108>,   nullptr },
    { (uint16_t)(ogx::nn::format::expert_id::RACE_SCALAR_BASE + 7), "race_pipcount_opp", "Race: (pip+count) scaled (opp)",              1.0f, race_scalar_opp<108>,  nullptr },
    // HyperGammon back-exposure (0x00E8..0x00E9).
    { (uint16_t)(ogx::nn::format::expert_id::HYPERGAMMON_EXPERT_BASE + 0), "hyper_back_exposure_us",  "HyperGammon deep back-field exposure (us)",  1.0f, hyper_back_exposure_us,  nullptr },
    { (uint16_t)(ogx::nn::format::expert_id::HYPERGAMMON_EXPERT_BASE + 1), "hyper_back_exposure_opp", "HyperGammon deep back-field exposure (opp)", 1.0f, hyper_back_exposure_opp, nullptr },
    // Crashed OFF-ramp experts (0x00EA..0x00EF). The crashed OFF group
    // (menOffAll ramp); output-compatible with the crashed layout. 3 slots × us/opp.
    CRASHED_OFF_PAIR(0, "Crashed borne-off ramp OFF1 (menOffAll)"),
    CRASHED_OFF_PAIR(1, "Crashed borne-off ramp OFF2 (menOffAll)"),
    CRASHED_OFF_PAIR(2, "Crashed borne-off ramp OFF3 (menOffAll)"),
};

static_assert(sizeof(EXPERT_FEATURES) / sizeof(EXPERT_FEATURES[0]) == NN_NUM_REGISTERED_FEATURES,
              "EXPERT_FEATURES array size must match NN_NUM_REGISTERED_FEATURES");

// ============================================================================
// Direct-index lookup table for O(1) feature access by ID
// ============================================================================
// Feature IDs range from 0x0001 to 0x00A3 (extended contact experts top out the range).
// Table is lazily initialized on first access.

#define EXPERT_ID_TABLE_SIZE 0x0140  // covers contact (..0x00A3) + extended derived-scalar blocks (0x00B0+)

static const ExpertFeatureInfo* id_table[EXPERT_ID_TABLE_SIZE] = {};
static std::once_flag id_table_once;

#ifndef NDEBUG
// Debug-build self-check: every feature with both a slow `compute` and a fast
// `compute_fast` variant must agree on both perspectives. A divergence here
// silently corrupts routing whenever a no-fast-variant feature forces the slow
// path. Runs once, on a
// couple of asymmetric positions, and aborts on mismatch so the bug is caught
// the moment a new inconsistent feature is registered.
static void expert_registry_self_check() {
    // Two asymmetric boards (anchors/bars on one side only) so perspective
    // inversions cannot cancel out on a symmetric position.
    uint8_t white_a[15] = {0, 1, 1, 3, 3, 5, 5, 12, 12, 19, 19, 19, 19, 19, 19};
    uint8_t black_a[15] = {25, 24, 24, 13, 13, 13, 13, 8, 8, 8, 6, 6, 6, 6, 6};
    uint8_t white_b[15] = {2, 2, 7, 9, 9, 9, 14, 14, 20, 20, 20, 22, 23, 23, 24};
    uint8_t black_b[15] = {21, 21, 18, 16, 16, 10, 10, 10, 4, 4, 4, 3, 1, 1, 25};
    BoardState boards[2] = { bg_set_state(white_a, black_a),
                             bg_set_state(white_b, black_b) };

    for (int b = 0; b < 2; b++) {
        uint8_t pips[26], colors[26];
        bg_get_pips(boards[b], pips, colors);
        for (int i = 0; i < NN_NUM_REGISTERED_FEATURES; i++) {
            const ExpertFeatureInfo& f = EXPERT_FEATURES[i];
            if (!f.compute || !f.compute_fast) continue;
            for (uint8_t p = 0; p <= 1; p++) {
                float slow = f.compute(boards[b], p);
                float fast = f.compute_fast(pips, colors, p);
                if (std::fabs(slow - fast) > 1e-4f) {
                    fprintf(stderr,
                            "FATAL: expert feature '%s' slow/fast mismatch "
                            "(board %d, perspective %d): slow=%g fast=%g\n",
                            f.name, b, (int)p, slow, fast);
                    abort();
                }
            }
        }
    }
}
#endif

static void ensure_id_table() {
    // std::call_once guarantees the populate body runs exactly once even under
    // concurrent first callers (multi-threaded rollouts / ensemble routing);
    // all other threads block until it completes. Computed values unchanged.
    std::call_once(id_table_once, []() {
        for (int i = 0; i < NN_NUM_REGISTERED_FEATURES; i++) {
            uint16_t id = EXPERT_FEATURES[i].id;
            if (id < EXPERT_ID_TABLE_SIZE) {
                id_table[id] = &EXPERT_FEATURES[i];
            }
        }
#ifndef NDEBUG
        expert_registry_self_check();
#endif
    });
}

// ============================================================================
// Registry lookup functions
// ============================================================================

extern "C" const ExpertFeatureInfo* nn_get_expert_feature(uint16_t id) {
    ensure_id_table();
    if (id < EXPERT_ID_TABLE_SIZE) {
        return id_table[id];  // O(1) lookup
    }
    return nullptr;
}

extern "C" const ExpertFeatureInfo* nn_get_expert_feature_by_name(const char* name) {
    if (!name) return nullptr;

    for (int i = 0; i < NN_NUM_REGISTERED_FEATURES; i++) {
        if (std::strcmp(EXPERT_FEATURES[i].name, name) == 0) {
            return &EXPERT_FEATURES[i];
        }
    }
    return nullptr;
}

extern "C" const ExpertFeatureInfo* nn_get_all_expert_features(void) {
    return EXPERT_FEATURES;
}

extern "C" float nn_compute_expert_feature(uint16_t id, BoardState state, uint8_t perspective) {
    const ExpertFeatureInfo* info = nn_get_expert_feature(id);
    if (!info || !info->compute) {
        return 0.0f;
    }

    float raw_value = info->compute(state, perspective);
    return raw_value / info->normalization;
}

extern "C" void nn_compute_selected_expert_features(
    const uint16_t* feature_ids, int num_features,
    BoardState state, uint8_t perspective,
    float* out_values)
{
    ensure_id_table();

    // Check if all features have fast (pre-decoded) variants
    bool all_fast = true;
    for (int i = 0; i < num_features && all_fast; i++) {
        uint16_t id = feature_ids[i];
        const ExpertFeatureInfo* info = (id < EXPERT_ID_TABLE_SIZE) ? id_table[id] : nullptr;
        if (!info || !info->compute_fast) all_fast = false;
    }

    if (all_fast) {
        // Fast path: decode board once, pass to all features
        uint8_t pips[26], colors[26];
        bg_get_pips(state, pips, colors);
        for (int i = 0; i < num_features; i++) {
            const ExpertFeatureInfo* info = id_table[feature_ids[i]];
            out_values[i] = info->compute_fast(pips, colors, perspective) / info->normalization;
        }
    } else {
        // Slow path: each feature decodes the board independently — EXCEPT the
        // ef_* contact experts, whose per-feature compute() each recomputes the
        // FULL 25-slot frame (shot tables included) and returns one slot. With
        // many selected that is hugely redundant. Compute each family's two
        // frames (us, opp) ONCE here and slice; numerically identical to the
        // per-feature path. The primary and extended contact frames are separate
        // families with separate caches.
        float f_us[25], f_opp[25];
        float gf_us[25], gf_opp[25];
        bool contact_ready = false;
        bool contact_ext_ready = false;
        for (int i = 0; i < num_features; i++) {
            uint16_t id = feature_ids[i];
            const ExpertFeatureInfo* info = (id < EXPERT_ID_TABLE_SIZE) ? id_table[id] : nullptr;
            float raw;
            if (id >= CONTACT_EXPERT_BLOCK_BASE && id < CONTACT_EXPERT_BLOCK_END) {
                if (!contact_ready) {
                    int me[25], opp[25];
                    ogx::nn::dense::decode_sides(state, perspective, me, opp);
                    ogx::nn::dense::contact_frame(me, opp, f_us);
                    ogx::nn::dense::contact_frame(opp, me, f_opp);
                    contact_ready = true;
                }
                const int off = id - CONTACT_EXPERT_BLOCK_BASE;
                raw = (off & 1) ? f_opp[off >> 1] : f_us[off >> 1];
            } else if (id >= CONTACT_EXT_BLOCK_BASE && id < CONTACT_EXT_BLOCK_END) {
                if (!contact_ext_ready) {
                    int me[25], opp[25];
                    ogx::nn::dense::decode_sides(state, perspective, me, opp);
                    ogx::nn::dense::contact_frame_ext(me, opp, gf_us);
                    ogx::nn::dense::contact_frame_ext(opp, me, gf_opp);
                    contact_ext_ready = true;
                }
                const int off = id - CONTACT_EXT_BLOCK_BASE;
                const int slot = CONTACT_EXT_LOCAL_TO_SLOT[off >> 1];
                raw = (off & 1) ? gf_opp[slot] : gf_us[slot];
            } else if (info && info->compute) {
                raw = info->compute(state, perspective);
            } else {
                out_values[i] = 0.0f;
                continue;
            }
            out_values[i] = raw / (info ? info->normalization : 1.0f);
        }
    }
}

extern "C" void nn_compute_selected_expert_features_decoded(
    const uint16_t* feature_ids, int num_features,
    const uint8_t* pips, const uint8_t* colors,
    BoardState state, uint8_t perspective,
    float* out_values)
{
    ensure_id_table();

    // Contact-family ef_* experts share one 25-slot frame per perspective; compute
    // each family's two frames once and slice (same optimization as the non-decoded
    // path). The primary and extended contact frames are separate families with
    // separate caches.
    float f_us[25], f_opp[25];
    float gf_us[25], gf_opp[25];
    bool contact_ready = false;
    bool contact_ext_ready = false;

    for (int i = 0; i < num_features; i++) {
        uint16_t id = feature_ids[i];
        const ExpertFeatureInfo* info = (id < EXPERT_ID_TABLE_SIZE) ? id_table[id] : nullptr;
        if (id >= CONTACT_EXPERT_BLOCK_BASE && id < CONTACT_EXPERT_BLOCK_END) {
            if (!contact_ready) {
                int me[25], opp[25];
                ogx::nn::dense::decode_sides(state, perspective, me, opp);
                ogx::nn::dense::contact_frame(me, opp, f_us);
                ogx::nn::dense::contact_frame(opp, me, f_opp);
                contact_ready = true;
            }
            const int off = id - CONTACT_EXPERT_BLOCK_BASE;
            float raw = (off & 1) ? f_opp[off >> 1] : f_us[off >> 1];
            out_values[i] = raw / (info ? info->normalization : 1.0f);
        } else if (id >= CONTACT_EXT_BLOCK_BASE && id < CONTACT_EXT_BLOCK_END) {
            if (!contact_ext_ready) {
                int me[25], opp[25];
                ogx::nn::dense::decode_sides(state, perspective, me, opp);
                ogx::nn::dense::contact_frame_ext(me, opp, gf_us);
                ogx::nn::dense::contact_frame_ext(opp, me, gf_opp);
                contact_ext_ready = true;
            }
            const int off = id - CONTACT_EXT_BLOCK_BASE;
            const int slot = CONTACT_EXT_LOCAL_TO_SLOT[off >> 1];
            float raw = (off & 1) ? gf_opp[slot] : gf_us[slot];
            out_values[i] = raw / (info ? info->normalization : 1.0f);
        } else if (info && info->compute_fast) {
            // Fast path: reuse the caller's decoded board.
            out_values[i] = info->compute_fast(pips, colors, perspective) / info->normalization;
        } else if (info && info->compute) {
            // Fallback for features without a pre-decoded variant.
            out_values[i] = info->compute(state, perspective) / info->normalization;
        } else {
            out_values[i] = 0.0f;
        }
    }
}

extern "C" int nn_is_valid_expert_feature_id(uint16_t id) {
    return nn_get_expert_feature(id) != nullptr ? 1 : 0;
}

extern "C" int nn_resolve_expert_feature_names(const char* names, uint16_t* out_ids, int max_ids) {
    if (!names || !out_ids || max_ids <= 0) return -1;

    int count = 0;
    const char* p = names;

    while (*p && count < max_ids) {
        // Skip leading whitespace and commas
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;

        // Find end of token
        const char* start = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;

        // Extract token
        int len = (int)(p - start);
        if (len > 0 && len < 128) {
            char name[128];
            std::memcpy(name, start, len);
            name[len] = '\0';

            const ExpertFeatureInfo* info = nn_get_expert_feature_by_name(name);
            if (info) {
                out_ids[count++] = info->id;
            } else {
                fprintf(stderr, "Warning: Unknown expert feature name '%s', skipping\n", name);
            }
        }
    }

    return count;
}

extern "C" int nn_get_default_expert_feature_ids(uint16_t* out_ids) {
    // Default set: pip count (us/opp) + blot count (us/opp)
    out_ids[0] = ogx::nn::format::expert_id::PIP_COUNT_US;
    out_ids[1] = ogx::nn::format::expert_id::PIP_COUNT_OPP;
    out_ids[2] = ogx::nn::format::expert_id::BLOT_COUNT_US;
    out_ids[3] = ogx::nn::format::expert_id::BLOT_COUNT_OPP;
    return 4;
}
