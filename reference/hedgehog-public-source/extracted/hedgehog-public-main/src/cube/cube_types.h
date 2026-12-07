#ifndef CUBE_TYPES_H
#define CUBE_TYPES_H

#include <stdint.h>
#include <stddef.h>   /* NULL, for the JacobyMode helpers below */

#ifdef __cplusplus
extern "C" {
#endif

// Player colors (matching backgammon.h)
#ifndef BG_BLACK
#define BG_BLACK 0
#define BG_WHITE 1
#endif

// Maximum cube value (standard is 64)
#define CUBE_MAX_VALUE 64

/*
 * A match may cap the cube below 64 - the JellyFish/.mat `[Cubelimit "N"]`
 * header, which OGX wrote hardcoded and read nowhere until this. N is a power
 * of two in [1, 64]; N = 1 is a cubeless match, where no double is ever legal.
 *
 * CUBE_LIMIT_UNSET is "no limit recorded", which resolves to CUBE_MAX_VALUE
 * because that is what OGX has always played. It is spelled 0 rather than 64 so
 * a surface can tell "this match said 64" from "this match said nothing", which
 * is what the stamp reports and what an old file reads as.
 */
#define CUBE_LIMIT_UNSET 0

// Cube ownership state
typedef enum {
    CUBE_CENTERED = 0,      // Either player can double
    CUBE_OWNED_BY_WHITE,    // Only white can double
    CUBE_OWNED_BY_BLACK     // Only black can double
} CubeOwner;

// Doubling cube state
typedef struct {
    uint8_t value;          // Cube value: 1, 2, 4, 8, 16, 32, 64
    CubeOwner owner;        // Who owns the cube (or centered)
} CubeState;

/*
 * How a surface decides whether the Jacoby rule is in force.
 *
 * The rule itself is a money-game rule and a CUBEFUL one: under Jacoby a
 * gammon scores as a plain win until the cube has been turned. It therefore
 * reaches the cubeful equity and nothing else. The cubeless column stays
 * gammon-weighted at every setting, the usual convention for a cubeless
 * equity, so eval_equity() has no Jacoby variant and needs none.
 *
 * The tri-state exists because two different questions want two different
 * answers. "What rule was this match played under?" is recorded in the match
 * file, and JACOBY_AUTO honours it. "Analyse it the other way" is a user
 * override, and forcing it is what JACOBY_ON / JACOBY_OFF are for.
 *
 * AUTO is the default everywhere. A surface with no recorded rule to consult
 * resolves AUTO to off, which is what OGX has always played.
 */
typedef enum {
    JACOBY_AUTO = 0,   /* honour the rule the match recorded */
    JACOBY_OFF  = 1,   /* force off, whatever the match says */
    JACOBY_ON   = 2    /* force on,  whatever the match says */
} JacobyMode;

/*
 * Resolve a mode against the rule a match recorded into the single bit the
 * cube layer consumes. `recorded` is the match's own flag (OGXM header bit 1);
 * pass 0 when there is nothing to consult.
 *
 * One place, because the alternative is each surface inventing its own
 * precedence and a match analysing differently in the browser and on the
 * server. Match play never reaches here: Jacoby is money-only, and the callers
 * gate on match_length before asking.
 */
static inline int jacoby_resolve(JacobyMode mode, int recorded) {
    switch (mode) {
        case JACOBY_ON:  return 1;
        case JACOBY_OFF: return 0;
        default:         return recorded ? 1 : 0;
    }
}

/* Parse a --jacoby argument. Returns 0 on success, -1 on an unknown word. */
static inline int jacoby_mode_parse(const char* s, JacobyMode* out) {
    if (s == NULL || out == NULL) return -1;
    if (s[0] == 'a' && s[1] == 'u') { *out = JACOBY_AUTO; return 0; }  /* auto */
    if (s[0] == 'o' && s[1] == 'n') { *out = JACOBY_ON;   return 0; }  /* on   */
    if (s[0] == 'o' && s[1] == 'f') { *out = JACOBY_OFF;  return 0; }  /* off  */
    if (s[0] == '1' && s[1] == '\0') { *out = JACOBY_ON;  return 0; }
    if (s[0] == '0' && s[1] == '\0') { *out = JACOBY_OFF; return 0; }
    return -1;
}

static inline const char* jacoby_mode_name(JacobyMode mode) {
    switch (mode) {
        case JACOBY_ON:  return "on";
        case JACOBY_OFF: return "off";
        default:         return "auto";
    }
}

/*
 * Is `v` a cube limit a match may state? A power of two in [1, 64].
 *
 * Anything else is a malformed header, and the readers treat it the way the
 * OGXF CUBE chunk treats an out-of-range efficiency: fall back to the global
 * default rather than half-honouring a number nobody can mean.
 */
static inline int cube_limit_valid(int v) {
    return v >= 1 && v <= CUBE_MAX_VALUE && (v & (v - 1)) == 0;
}

/*
 * Resolve a surface's dial against the limit a match recorded.
 *
 * `forced` is the --cube-limit argument, CUBE_LIMIT_UNSET meaning "auto";
 * `recorded` is the match's own rule, CUBE_LIMIT_UNSET when it stated none.
 * One place, for the reason jacoby_resolve() gives: the alternative is each
 * surface inventing its own precedence and a match analysing differently in
 * the browser and on the server.
 *
 * Unlike Jacoby this is NOT money-only. A cube limit is a rule about the cube,
 * and the cube exists at every match length.
 */
static inline int cube_limit_resolve(int forced, int recorded) {
    if (cube_limit_valid(forced)) return forced;
    if (cube_limit_valid(recorded)) return recorded;
    return CUBE_MAX_VALUE;
}

/* Parse a --cube-limit argument. "auto" gives CUBE_LIMIT_UNSET. Returns 0 on
 * success, -1 on anything that is not auto or a power of two in [1, 64]. */
static inline int cube_limit_parse(const char* s, int* out) {
    if (s == NULL || out == NULL) return -1;
    if (s[0] == 'a' && s[1] == 'u') { *out = CUBE_LIMIT_UNSET; return 0; }
    int v = 0;
    for (const char* p = s; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return -1;
        v = v * 10 + (*p - '0');
        if (v > CUBE_MAX_VALUE) return -1;
    }
    if (!cube_limit_valid(v)) return -1;
    *out = v;
    return 0;
}

/*
 * The one byte a cube limit occupies in OGXM's MHDR, and the OGID cube field's
 * neighbour in spirit: log2(limit) + 1, so 0 is "not recorded".
 *
 * Presence is the zero rather than a sentinel value because 1 is a perfectly
 * good limit - a cubeless match - and must not read as absent. A file written
 * before the field existed has the byte zero and resolves to 64, which is what
 * it always meant.
 */
static inline uint8_t cube_limit_encode(int limit) {
    if (!cube_limit_valid(limit)) return 0;
    uint8_t code = 1;
    while ((1 << (code - 1)) < limit) code++;
    return code;
}

static inline int cube_limit_decode(uint8_t code) {
    if (code < 1 || code > 7) return CUBE_LIMIT_UNSET;
    return 1 << (code - 1);
}

/*
 * How many more times the cube may be turned from `value` under `limit`.
 *
 * This is the axis money equity does not have. Money equity is scale-invariant
 * - a position with the cube at 2 is the same position with the cube at 1, in
 * units of the cube - and that is true only while the ladder above is
 * unbounded. Under a cap the two differ by exactly this count, so it is what a
 * cube-value axis has to be indexed by. 0 means the cube is dead: no double is
 * legal from here, and the position is worth its cubeless equity.
 */
static inline int cube_limit_doublings_left(int value, int limit) {
    if (!cube_limit_valid(limit)) limit = CUBE_MAX_VALUE;
    if (value < 1) value = 1;
    int k = 0;
    while (value < limit) { value *= 2; k++; }
    return k;
}

/*
 * Is `limit` a cap the VALUATION has to model, as opposed to one the
 * availability test already handles?
 *
 * Only a limit below the standard 64. The 64 cap has never been modelled inside
 * the money recursion - it says so at the top of cube_tree_search.hpp, and calls
 * itself negligible at search depths - and this deliberately does not change
 * that, for a reason that is about round-tripping rather than about accuracy:
 * both OGX .mat exporters write `[Cubelimit "64"]` on every match, so a match
 * that has been exported and re-imported RECORDS 64 where the original recorded
 * nothing. If "recorded 64" priced differently from "recorded nothing", an
 * export/import round trip would change an analysis, which is a worse defect
 * than the one it would fix. `--cube-limit 64` is therefore a no-op, exactly as
 * `auto` is on a match that stated no limit.
 */
static inline int cube_limit_caps_valuation(int limit) {
    return cube_limit_valid(limit) && limit < CUBE_MAX_VALUE;
}

/*
 * The cube efficiency a cube of VALUE `value` carries under this limit.
 *
 * A cube that can never be turned again is a DEAD cube, and a dead cube is
 * Janowski's own blend at efficiency ZERO: the blend is dead*(1-x) + live*x, so
 * x = 0 IS the dead cube. Spelling it as the x rather than as a second formula
 * is what keeps the two halves honest - every consumer keeps the one equity
 * function it already had, Jacoby keeps riding on the centered member, and the
 * match side's MET-priced dead MWC falls out of the same blend.
 *
 * ONE rule, and it is the money ladder's own: _cube_money_ladder_leaf prices a
 * rung at or past the cap with this, and the static formulas price their
 * doubled branch with it. A cap that reached the tree and not the static
 * formula - or the two disagreeing about which cube value is dead - is exactly
 * the drift this header exists to prevent.
 *
 * Inert unless the limit CAPS THE VALUATION, so the 64 cap and a match that
 * recorded no limit are byte-identical to what they have always been. See
 * cube_limit_caps_valuation() for why 64 is deliberately not a cap here.
 */
static inline float cube_limit_efficiency(float x, int value, int limit) {
    if (!cube_limit_caps_valuation(limit)) return x;
    return (value >= limit) ? 0.0f : x;
}

// Cube decision actions
typedef enum {
    CUBE_NO_DOUBLE,         // Should not double
    CUBE_DOUBLE_TAKE,       // Should double, opponent should take
    CUBE_DOUBLE_PASS,       // Should double, opponent should pass
    CUBE_TOO_GOOD,          // Too good to double (preserve gammon value)
    CUBE_REDOUBLE_TAKE,     // Should redouble, opponent should take
    CUBE_REDOUBLE_PASS      // Should redouble, opponent should pass
} CubeAction;

/*
 * Indifference margin for a cube decision.
 *
 * When doubling and not doubling are worth the same to within this margin the
 * double is OPTIONAL: it is neither an error to turn the cube nor to leave it.
 * We leave it, and mark the decision so the analysis layer does not charge the
 * player for a free choice.
 */
#define CUBE_OPTIONAL_MARGIN 1.0e-5f

/*
 * There is deliberately no CUBE_OPTIONAL_MARGIN_MWC constant. MWC and
 * normalised equity are related by an affine map whose scale is half the MWC
 * span between winning and losing the current cube, and that span is a property
 * of the match score (roughly 0.2 to 0.5), so no single MWC constant is the
 * band above at every score. cube_decide_from_mwc derives it per call instead;
 * see optional_margin_mwc() in cube_decision.c.
 */

// Result of cube decision analysis
typedef struct {
    CubeAction action;              // Recommended action
    float no_double_equity;         // Equity if we don't double
    float double_take_equity;       // Equity if we double and opponent takes
    float double_pass_equity;       // Equity if we double and opponent passes (always +1)
    /*
     * The double was optional: within CUBE_OPTIONAL_MARGIN of the no-double
     * value, so turning the cube gains nothing measurable. `action` is the
     * recommendation (no-double), and this flag says the alternative was
     * equally good. Analysis must not record a missed double when it is set.
     */
    int is_optional;
} CubeDecision;

/*
 * Does the opponent take our double?
 *
 * THE one take/pass comparison. Both arguments are in the DOUBLER's units and
 * on one scale - points, MWC, or normalised equity, whichever the caller works
 * in - so the opponent, who is minimising, takes exactly when the take branch
 * leaves us worse off than the cash does.
 *
 * Strict, so exact indifference is a pass. The tie-break has to be one rule
 * rather than one per site: the doubler's classification predicts what the
 * taker will do, and if the two disagree at equality then a decision labelled
 * "double/take" is answered by a pass, and the take side of an analysis
 * contradicts the double side. Float equality is measure-zero in the engine but
 * NOT in stored analysis, where equities are quantised to 1e-4 and any pair
 * within 5e-5 arrives here as an exact tie (see ogxm_json.cpp).
 *
 * The taker-perspective entry points (cube_should_take and friends) work in the
 * TAKER's units against a pass worth -1, so they are the same rule written in
 * the other seat rather than callers of this one.
 */
static inline int cube_opponent_takes(float double_take_equity,
                                      float double_pass_equity) {
    return double_take_equity < double_pass_equity;
}

// Initialize cube to starting state (centered, value 1)
static inline CubeState cube_initial(void) {
    CubeState cs = {1, CUBE_CENTERED};
    return cs;
}

/*
 * Check if player can double, under a cube limit.
 *
 * `limit` is the highest value the cube may reach, CUBE_LIMIT_UNSET (or any
 * value < 1) meaning the standard 64. It is an explicit argument rather than a
 * field of CubeState on purpose: 41 places in this repo declare a bare
 * `CubeState x;` and assign only .value and .owner, so a new field would read
 * uninitialised stack on every one of them and kill the cube at random. A
 * signature is what makes the compiler name each caller instead.
 */
static inline int cube_can_double(const CubeState* cube, uint8_t player,
                                  int limit) {
    // Can't double if already at the cap
    if (limit < 1 || limit > CUBE_MAX_VALUE) limit = CUBE_MAX_VALUE;
    if (cube->value >= limit) return 0;
    if (cube->owner == CUBE_CENTERED) return 1;
    if (player == BG_WHITE && cube->owner == CUBE_OWNED_BY_WHITE) return 1;
    if (player == BG_BLACK && cube->owner == CUBE_OWNED_BY_BLACK) return 1;
    return 0;
}

// Double the cube (assumes can_double was checked)
static inline CubeState cube_double(const CubeState* cube, uint8_t doubler) {
    CubeState new_cube;
    new_cube.value = cube->value * 2;
    // After doubling, opponent owns the cube
    new_cube.owner = (doubler == BG_WHITE) ? CUBE_OWNED_BY_BLACK : CUBE_OWNED_BY_WHITE;
    return new_cube;
}

#ifdef __cplusplus
}
#endif

#endif // CUBE_TYPES_H
