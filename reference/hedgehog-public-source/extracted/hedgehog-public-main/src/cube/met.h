/*
 * met.h - Match Equity Table
 *
 * Rockwell-Kazaross Match Equity Table for backgammon match play.
 * MET[i][j] = probability of winning when you need i points and opponent needs j points.
 *
 * Index 0 is unused (represents needing 0 points).
 * Index 1-25 represent needing 1-25 points to win.
 */

#ifndef MET_H
#define MET_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum match length supported */
#define MET_MAX_AWAY 25

/* Rockwell-Kazaross Match Equity Table */
static const float MET[26][26] = {
    {.500000f, .500000f, .512323f, .676888f, .689701f, .809204f, .818838f, .884079f, .890940f, .930270f, .934839f, .957931f, .960940f, .974629f, .976572f, .984696f, .985950f, .990760f, .991580f, .994440f, .994950f, .996640f, .996970f, .997970f, .998180f, .998770f},
    {.500000f, .500000f, .676888f, .751179f, .813772f, .841941f, .886867f, .907188f, .932313f, .943975f, .959275f, .966442f, .975534f, .979845f, .985273f, .987893f, .991140f, .992730f, .994670f, .995630f, .996790f, .997370f, .998070f, .998420f, .998840f, .999050f},
    {.487677f, .323112f, .500000f, .598994f, .668586f, .743447f, .798991f, .842141f, .875198f, .901720f, .923034f, .939311f, .952470f, .962495f, .970701f, .976887f, .981960f, .985800f, .988930f, .991290f, .993220f, .994660f, .995850f, .996750f, .997460f, .998020f},
    {.323112f, .248821f, .401006f, .500000f, .571438f, .647713f, .711608f, .762548f, .804850f, .840196f, .870638f, .894417f, .914831f, .930702f, .944426f, .954931f, .963990f, .970930f, .976870f, .981390f, .985220f, .988140f, .990620f, .992480f, .994070f, .995270f},
    {.310299f, .186228f, .331414f, .428562f, .500000f, .577415f, .643063f, .699664f, .746157f, .788290f, .824059f, .853955f, .879141f, .900233f, .918040f, .932657f, .944950f, .954990f, .963410f, .970210f, .975890f, .980440f, .984220f, .987260f, .989750f, .991740f},
    {.190796f, .158059f, .256553f, .352287f, .422585f, .500000f, .566621f, .626658f, .678181f, .725507f, .767055f, .802732f, .833654f, .859934f, .882866f, .902013f, .918470f, .932230f, .943970f, .953670f, .961890f, .968640f, .974320f, .978960f, .982830f, .986000f},
    {.181162f, .113133f, .201009f, .288392f, .356937f, .433379f, .500000f, .562783f, .616561f, .667856f, .713057f, .753427f, .788634f, .819569f, .846648f, .869999f, .890210f, .907560f, .922460f, .935080f, .945830f, .954880f, .962540f, .968940f, .974320f, .978790f},
    {.115921f, .092812f, .157859f, .237452f, .300336f, .373342f, .437217f, .500000f, .554919f, .608614f, .656283f, .700209f, .739054f, .774121f, .805203f, .832566f, .856590f, .877610f, .895910f, .911710f, .925350f, .937020f, .947030f, .955530f, .962760f, .968870f},
    {.109060f, .067687f, .124802f, .195150f, .253843f, .321819f, .383439f, .445081f, .500000f, .554384f, .603718f, .649899f, .691356f, .729447f, .763593f, .794397f, .821580f, .845780f, .867140f, .885890f, .902300f, .916580f, .928980f, .939680f, .948910f, .956820f},
    {.069730f, .056025f, .098280f, .159804f, .211710f, .274493f, .332144f, .391386f, .445616f, .500000f, .550196f, .597926f, .641481f, .682119f, .718927f, .752814f, .783010f, .810370f, .834830f, .856620f, .875910f, .892940f, .907910f, .920980f, .932400f, .942300f},
    {.065161f, .040725f, .076966f, .129362f, .175941f, .232945f, .286943f, .343717f, .396282f, .449804f, .500000f, .548547f, .593459f, .635880f, .674830f, .711113f, .743710f, .773750f, .800930f, .825430f, .847410f, .867030f, .884480f, .899910f, .913530f, .925500f},
    {.042069f, .033558f, .060689f, .105583f, .146045f, .197268f, .246573f, .299791f, .350101f, .402074f, .451453f, .500000f, .545552f, .589242f, .629736f, .667927f, .703030f, .735300f, .764940f, .791980f, .816480f, .838620f, .858490f, .876290f, .892140f, .906220f},
    {.039060f, .024466f, .047530f, .085169f, .120859f, .166346f, .211366f, .260946f, .308644f, .358519f, .406541f, .454448f, .500000f, .544068f, .585701f, .625259f, .661780f, .696100f, .727780f, .757030f, .783810f, .808260f, .830440f, .850510f, .868560f, .884760f},
    {.025371f, .020155f, .037505f, .069298f, .099767f, .140066f, .180431f, .225879f, .270553f, .317881f, .364120f, .410758f, .455932f, .500000f, .541943f, .582545f, .620360f, .656190f, .689660f, .720810f, .749630f, .776190f, .800540f, .822760f, .842950f, .861230f},
    {.023428f, .014727f, .029299f, .055574f, .081960f, .117134f, .153352f, .194797f, .236407f, .281073f, .325170f, .370264f, .414299f, .458057f, .500000f, .540750f, .579420f, .616340f, .651170f, .683910f, .714480f, .742900f, .769170f, .793390f, .815590f, .835860f},
    {.015304f, .012107f, .023113f, .045069f, .067343f, .097987f, .130001f, .167434f, .205603f, .247186f, .288887f, .332073f, .374741f, .417455f, .459250f, .500000f, .539160f, .576790f, .612610f, .646590f, .678590f, .708620f, .736640f, .762650f, .786690f, .808830f},
    {.014050f, .008860f, .018040f, .036010f, .055050f, .081530f, .109790f, .143410f, .178420f, .216990f, .256290f, .296970f, .338220f, .379640f, .420580f, .460840f, .500000f, .537960f, .574410f, .609290f, .642410f, .673760f, .703230f, .730840f, .756570f, .780460f},
    {.009240f, .007270f, .014200f, .029070f, .045010f, .067770f, .092440f, .122390f, .154220f, .189630f, .226250f, .264700f, .303900f, .343810f, .383660f, .423210f, .462040f, .500000f, .536760f, .572220f, .606180f, .638560f, .669250f, .698220f, .725420f, .750870f},
    {.008420f, .005330f, .011070f, .023130f, .036590f, .056030f, .077540f, .104090f, .132860f, .165170f, .199070f, .235060f, .272220f, .310340f, .348830f, .387390f, .425590f, .463240f, .500000f, .535740f, .570230f, .603360f, .635010f, .665100f, .693560f, .720380f},
    {.005560f, .004370f, .008710f, .018610f, .029790f, .046330f, .064920f, .088290f, .114110f, .143380f, .174570f, .208020f, .242970f, .279190f, .316090f, .353410f, .390710f, .427780f, .464260f, .500000f, .534750f, .568380f, .600730f, .631710f, .661220f, .689210f},
    {.005050f, .003210f, .006780f, .014780f, .024110f, .038110f, .054170f, .074650f, .097700f, .124090f, .152590f, .183520f, .216190f, .250370f, .285520f, .321410f, .357590f, .393820f, .429770f, .465250f, .500000f, .533870f, .566670f, .598300f, .628640f, .657600f},
    {.003360f, .002630f, .005340f, .011860f, .019560f, .031360f, .045120f, .062980f, .083420f, .107060f, .132970f, .161380f, .191740f, .223810f, .257100f, .291380f, .326240f, .361440f, .396640f, .431620f, .466130f, .500000f, .533030f, .565080f, .596030f, .625760f},
    {.003030f, .001930f, .004150f, .009380f, .015780f, .025680f, .037460f, .052970f, .071020f, .092090f, .115520f, .141510f, .169560f, .199460f, .230830f, .263360f, .296770f, .330750f, .364990f, .399270f, .433330f, .466970f, .500000f, .532260f, .563600f, .593910f},
    {.002030f, .001580f, .003250f, .007520f, .012740f, .021040f, .031060f, .044470f, .060320f, .079020f, .100090f, .123710f, .149490f, .177240f, .206610f, .237350f, .269160f, .301780f, .334900f, .368290f, .401700f, .434920f, .467740f, .500000f, .531530f, .562210f},
    {.001820f, .001160f, .002540f, .005930f, .010250f, .017170f, .025680f, .037240f, .051090f, .067600f, .086470f, .107860f, .131440f, .157050f, .184410f, .213310f, .243430f, .274580f, .306440f, .338780f, .371360f, .403970f, .436400f, .468470f, .500000f, .530860f},
    {.001230f, .000950f, .001980f, .004730f, .008260f, .014000f, .021210f, .031130f, .043180f, .057700f, .074500f, .093780f, .115240f, .138770f, .164140f, .191170f, .219540f, .249130f, .279620f, .310790f, .342400f, .374240f, .406090f, .437790f, .469140f, .500000f}
};

/*
 * Post-Crawford match-equity vector (trailer's match-winning chance).
 *
 * The MET[][1] column is the *Crawford*-game value of an n-away trailer: there
 * the cube is dead and only gammons can swing the match. After the Crawford
 * game the cube is live again and the trailer holds a free double, so the
 * trailer is worth materially more (e.g. 2-away is ~0.50 here vs ~0.32 in the
 * Crawford column). MET_POST_CRAWFORD[n] is the trailer's MWC when n-away with
 * the leader exactly 1-away, post-Crawford, assuming optimal immediate
 * double-to-2 plus the leader's free drop.
 *
 * These are the post-Crawford values of the same published table the
 * pre-Crawford MET above comes from, so the two halves are consistent (the
 * pre-Crawford block agrees with it to within 6e-4 everywhere). Index 0 is an
 * unused sentinel; MET_POST_CRAWFORD[a] is the a-away trailer's MWC.
 *
 * The previous version of this vector was generated analytically from a
 * self-consistent recursion with W = 0.5 and G = 0.25. That recursion has no
 * free-drop term, so it produced pairs of equal entries (f(2k-1) == f(2k)) and
 * overstated the trailer by up to 0.012 MWC: it gave exactly 0.500 at 2-away,
 * where the real value is 0.488 because the 1-away leader can decline a double
 * for free. Cube decisions near the post-Crawford take point read that error
 * directly, so the table is used rather than the recursion.
 *
 * The 25-away entry is not taken from the table: an n-point table's own
 * n-away post-Crawford row is undefined, so it is regenerated from the tail
 * recursion B[a] = G/2 * B[a-4] + (1-G)/2 * B[a-2] at G = 0.25, which is what
 * the reference implementation does with its last explicit entry.
 * test_cubeful_equity pins the shape (monotone decreasing, 1-away = 0.5).
 */
static const float MET_POST_CRAWFORD[26] = {
    1.000000f, 0.500000f, 0.488030f, 0.322640f, 0.310020f, 0.190120f,
    0.180720f, 0.115590f, 0.109060f, 0.069530f, 0.065161f, 0.042069f,
    0.039060f, 0.025371f, 0.023428f, 0.015304f, 0.014050f, 0.009240f,
    0.008420f, 0.005560f, 0.005050f, 0.003360f, 0.003030f, 0.002030f,
    0.001820f, 0.001181f
};

/*
 * Get match equity (probability of winning match) given points needed.
 *
 * @param my_away Points I need to win the match (1 to MET_MAX_AWAY)
 * @param opp_away Points opponent needs to win (1 to MET_MAX_AWAY)
 * @return Probability of winning the match (0.0 to 1.0)
 */
static inline float met_get(int my_away, int opp_away) {
    /* Clamp to valid range */
    if (my_away < 1) my_away = 1;
    if (opp_away < 1) opp_away = 1;
    if (my_away > MET_MAX_AWAY) my_away = MET_MAX_AWAY;
    if (opp_away > MET_MAX_AWAY) opp_away = MET_MAX_AWAY;
    return MET[my_away][opp_away];
}

/*
 * Calculate points away from winning for each player.
 *
 * @param match_length Total points needed to win the match
 * @param my_score My current score
 * @param opp_score Opponent's current score
 * @param my_away Output: points I need
 * @param opp_away Output: points opponent needs
 */
static inline void met_calc_away(int match_length, int my_score, int opp_score,
                                  int* my_away, int* opp_away) {
    *my_away = match_length - my_score;
    *opp_away = match_length - opp_score;
    if (*my_away < 1) *my_away = 1;
    if (*opp_away < 1) *opp_away = 1;
}

/*
 * Calculate Match Winning Chance (MWC) after winning/losing N points.
 *
 * @param my_away Current points I need
 * @param opp_away Current points opponent needs
 * @param points Points won (positive) or lost (negative)
 * @return MWC after the result
 *
 * Both aways are clamped into the table's domain ON ENTRY, before the outcome
 * arithmetic. met_get() clamps too, but that is too late and is not a
 * substitute: stepping first and clamping second sends every result from a
 * backgammon loss to a backgammon win to the same cell once both sides are
 * more than MET_MAX_AWAY away, so every outcome prices at MET[25][25] and the
 * whole scale goes flat. cube_position_to_mwc() then returns 0.500 for every
 * position on the board, the match search has nothing left to maximize, every
 * candidate move ties, and the bot plays whichever move the generator emitted
 * first. That was reachable from the product's own New Match stepper, which
 * offers up to 99 points, and it lifted only once a player reached 74. Past
 * the table the MET is close to linear anyway, so pricing a 26-away score as
 * 25-away is a good approximation and a gammon stays worth about 1.02.
 * Pinned by test_long_match_* in test_cubeful_equity.
 */
static inline float met_after_points(int my_away, int opp_away, int points) {
    if (my_away > MET_MAX_AWAY) my_away = MET_MAX_AWAY;
    if (opp_away > MET_MAX_AWAY) opp_away = MET_MAX_AWAY;
    if (points > 0) {
        /* I won points */
        int new_away = my_away - points;
        if (new_away <= 0) return 1.0f;  /* I won the match */
        return met_get(new_away, opp_away);
    } else if (points < 0) {
        /* I lost points */
        int new_opp_away = opp_away + points;  /* points is negative */
        if (new_opp_away <= 0) return 0.0f;  /* Opponent won the match */
        return met_get(my_away, new_opp_away);
    }
    return met_get(my_away, opp_away);
}

/*
 * Post-Crawford-aware match equity lookup.
 *
 * When post_crawford is set and exactly one side is 1-away (the leader), the
 * relevant equity comes from MET_POST_CRAWFORD (the trailer holds a live free
 * double) rather than the Crawford-style MET[][1] column. Otherwise this is
 * identical to met_get(). Symmetric: the leader's MWC is the trailer's
 * complement.
 */
static inline float met_get_ex(int my_away, int opp_away, int post_crawford) {
    if (my_away < 1) my_away = 1;
    if (opp_away < 1) opp_away = 1;
    if (my_away > MET_MAX_AWAY) my_away = MET_MAX_AWAY;
    if (opp_away > MET_MAX_AWAY) opp_away = MET_MAX_AWAY;
    if (post_crawford) {
        if (opp_away == 1) return MET_POST_CRAWFORD[my_away];          /* I trail */
        if (my_away == 1)  return 1.0f - MET_POST_CRAWFORD[opp_away];  /* I lead  */
    }
    return MET[my_away][opp_away];
}

/*
 * Post-Crawford-aware variant of met_after_points(). The win/lose-the-match
 * short circuits are identical; only the surviving-score lookup is routed
 * through met_get_ex() so it honors the post-Crawford table.
 *
 * Clamps both aways on entry for the reason met_after_points() documents. This
 * pair is the one choke point every away-consumer funnels through, which is
 * why the clamp belongs here rather than at the dozen sites that each compute
 * a pair of aways from a match length and a score.
 */
static inline float met_after_points_ex(int my_away, int opp_away, int points,
                                         int post_crawford) {
    if (my_away > MET_MAX_AWAY) my_away = MET_MAX_AWAY;
    if (opp_away > MET_MAX_AWAY) opp_away = MET_MAX_AWAY;
    if (points > 0) {
        int new_away = my_away - points;
        if (new_away <= 0) return 1.0f;  /* I won the match */
        return met_get_ex(new_away, opp_away, post_crawford);
    } else if (points < 0) {
        int new_opp_away = opp_away + points;  /* points is negative */
        if (new_opp_away <= 0) return 0.0f;  /* Opponent won the match */
        return met_get_ex(my_away, new_opp_away, post_crawford);
    }
    return met_get_ex(my_away, opp_away, post_crawford);
}

/*
 * Map a raw MWC scalar to a normalized-equity (EMG) scale, anchored on the
 * current cube stake. Pass-loss (mwc_lose) maps to -1, cash-win (mwc_win) to
 * +1; the map is affine and strictly increasing in mwc, so ordering by MWC and
 * by mwc_to_equity is identical.
 *
 * IMPORTANT (see plan section 3, "Pin the anchor"): mwc_lose / mwc_win MUST be
 * the *pre-decision* single-game stake for EVERY decision on a position -
 * checker and cube alike - so checker EMG and cube EMG land on one scale and
 * pool into a single mEMG. Anchor:
 *   mwc_lose = met_after_points_ex(my_away, opp_away, -cube_value, pc)
 *   mwc_win  = met_after_points_ex(my_away, opp_away, +cube_value, pc)
 * In money play EMG reduces to money equity (symmetric +-1 stake).
 */
static inline float mwc_to_equity(float mwc, float mwc_lose, float mwc_win) {
    float span = mwc_win - mwc_lose;
    return (span < 1e-4f) ? mwc : (mwc - mwc_lose) / span * 2.0f - 1.0f;
}

/*
 * The EMG anchor pair, computed in one place (D4 / S31).
 *
 * Every EMG number in the product - checker equity, cube equity, the *_norm_eq
 * triple both front ends print - is mwc_to_equity() against THIS pair, and the
 * pair has to be the pre-decision single-game stake at the CURRENT cube value
 * or two numbers on the same screen sit on different scales. It was written out
 * by hand at eight production sites, each re-deriving the sign convention and
 * the post-Crawford flag; a transposed sign here is invisible at money and
 * wrong at exactly one column of the MET.
 *
 * post_crawford is the flag met_get_ex() wants (see cube_decision.h), NOT the
 * "this game is the Crawford game" bit.
 */
static inline void emg_anchors(int my_away, int opp_away, int cube_value,
                               int post_crawford,
                               float* mwc_lose, float* mwc_win) {
    *mwc_lose = met_after_points_ex(my_away, opp_away, -cube_value, post_crawford);
    *mwc_win  = met_after_points_ex(my_away, opp_away, +cube_value, post_crawford);
}

/*
 * Gammon and backgammon PRICES.
 *
 * These four numbers are the coefficients of equity_from_nested_match():
 *
 *   E = 2*win - 1 + gv_w*gwin + bv_w*bgwin - gv_l*gloss - bv_l*bgloss
 *
 * where E is normalized (EMG) equity on the mwc_to_equity() scale: a single
 * loss is -1, a single win is +1. Each price is therefore the marginal MWC of
 * the extra point(s), divided by HALF the single-win-to-single-loss span (half,
 * because that span covers two equity units):
 *
 *   gv_w = 2*(MWC(+2c) - MWC(+1c)) / (MWC(+c) - MWC(-c))
 *   bv_w = 2*(MWC(+3c) - MWC(+2c)) / (MWC(+c) - MWC(-c))
 *   gv_l = 2*(MWC(-1c) - MWC(-2c)) / (MWC(+c) - MWC(-c))
 *   bv_l = 2*(MWC(-2c) - MWC(-3c)) / (MWC(+c) - MWC(-c))
 *
 * Defined this way the prices are exact, not an approximation: pricing an
 * EvalResult with them reproduces mwc_to_equity(cube_position_to_mwc(...)) to
 * float precision, which is what test_mwc_currency asserts. In a money game they
 * reduce to the familiar 1.0 apiece.
 *
 * Two things the previous implementation got wrong, both of which showed up as
 * "a gammon worth nothing is played for anyway":
 *
 *  - It divided by (MWC(+c) - MWC(current)) instead of half the stake span.
 *    Those agree only when the score is symmetric; away from the diagonal the
 *    prices drifted by tens of percent (at 2-away/9-away, 1.33 against 1.63).
 *  - It looked the outcomes up with met_after_points(), which cannot reach the
 *    post-Crawford vector, so any result landing at 1-away was priced in the
 *    dead-cube Crawford column. In the prices that meant:
 *    in the Crawford game of a 7-pointer at 4-6, a gammon is worth 0.049 to the
 *    trailer (0.500 against 0.488 MWC) and it was priced at 2.381: a gammon with
 *    no value at all, weighted more heavily than winning the game.
 *
 * The post-Crawford flag is not a parameter because it is not free
 * information: which column an OUTCOME lands in is decided by the aways alone,
 * exactly as cube_score_met_post_crawford() decides it (a side 1-away means the
 * game is Crawford or post-Crawford, and either way the result is scored
 * post-Crawford). Deriving it here means the prices and cube_position_to_mwc()
 * cannot disagree about the table.
 *
 * A negative price is clamped to zero.
 */

/* Half the single-win-to-single-loss MWC span: one equity unit at this score.
 * Zero (a dead score, e.g. already-decided match) means no price is defined. */
static inline float met_price_unit(int my_away, int opp_away, int cube_value,
                                   int post_crawford) {
    return (met_after_points_ex(my_away, opp_away,  cube_value, post_crawford) -
            met_after_points_ex(my_away, opp_away, -cube_value, post_crawford)) * 0.5f;
}

/* Which MET column a result of this game lands in, from the aways alone.
 * Mirrors cube_score_met_post_crawford(); met.h cannot include cube_decision.h. */
static inline int met_price_post_crawford(int my_away, int opp_away) {
    return (my_away == 1 || opp_away == 1) ? 1 : 0;
}

/* Price of the MWC gap between two outcomes, quoted as (hi - lo) in equity
 * units. The multipliers are signed cube multiples, so the win side steps
 * 1 -> 2 -> 3 and the loss side steps -2 -> -1 and -3 -> -2. `hi` is always the
 * better outcome for me, which keeps every price non-negative. */
static inline float met_price_step(int my_away, int opp_away, int cube_value,
                                   int lo_mult, int hi_mult) {
    int pc = met_price_post_crawford(my_away, opp_away);
    float unit = met_price_unit(my_away, opp_away, cube_value, pc);
    if (unit < 1.0e-7f) return 0.0f;  /* dead score: nothing to price */
    float lo = met_after_points_ex(my_away, opp_away, lo_mult * cube_value, pc);
    float hi = met_after_points_ex(my_away, opp_away, hi_mult * cube_value, pc);
    float price = (hi - lo) / unit;
    return price > 0.0f ? price : 0.0f;
}

/*
 * Value of a gammon relative to a single game, in equity units.
 *
 * @param my_away Points I need
 * @param opp_away Points opponent needs
 * @param cube_value Current cube value
 * @param for_win 1 for the gammon win price, 0 for the gammon loss price
 * @return Price of the gammon (0 when the extra point cannot matter)
 */
static inline float met_gammon_value(int my_away, int opp_away, int cube_value, int for_win) {
    return for_win ? met_price_step(my_away, opp_away, cube_value,  1,  2)
                   : met_price_step(my_away, opp_away, cube_value, -2, -1);
}

/*
 * Value of a backgammon OVER a gammon, in equity units.
 *
 * @param my_away Points I need
 * @param opp_away Points opponent needs
 * @param cube_value Current cube value
 * @param for_win 1 for the backgammon win price, 0 for the backgammon loss price
 * @return Extra price of the backgammon (0 when the third point cannot matter)
 */
static inline float met_backgammon_value(int my_away, int opp_away, int cube_value, int for_win) {
    return for_win ? met_price_step(my_away, opp_away, cube_value,  2,  3)
                   : met_price_step(my_away, opp_away, cube_value, -3, -2);
}

#ifdef __cplusplus
}
#endif

#endif /* MET_H */
