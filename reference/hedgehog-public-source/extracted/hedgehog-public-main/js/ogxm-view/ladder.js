/**
 * The error ladder: what a loss is called, and the numbers a player is graded by.
 *
 * Every threshold is in EMG (normalised equity, mEMG/1000). A match analysis
 * quoted in MWC is brought onto that scale through `emgLoss` before any band
 * reads it.
 */

import { emgLoss } from './units.js';

// ── Error classification ────────────────────────────────────────────

// Classification bands, thresholds in EMG. Money equity IS EMG and a match loss
// is read in EMG through its anchors, so one ladder serves both. A site passes
// its own ladder to classifyError; DEFAULT_LADDER is this one.
export const CLASSIFICATIONS = [
    { threshold: 0.200, symbol: '????', label: 'Double Whopper', cssClass: 'blunder', key: 'double_whopper' },
    { threshold: 0.120, symbol: '???',  label: 'Whopper',        cssClass: 'blunder', key: 'whopper' },
    { threshold: 0.080, symbol: '??',   label: 'Blunder',        cssClass: 'blunder', key: 'blunder' },
    { threshold: 0.050, symbol: '?',    label: 'Error',          cssClass: 'error',   key: 'error' },
    { threshold: 0.020, symbol: '?!',   label: 'Inaccuracy',     cssClass: 'inaccuracy', key: 'inaccuracy' },
    { threshold: 0.010, symbol: '',      label: 'Minor',          cssClass: 'minor',   key: 'minor' },
];

export const DEFAULT_LADDER = CLASSIFICATIONS;

/**
 * Classify an equity difference into an error category.
 * @param {number} equityDiff - Positive equity lost, in EMG
 * @param {Array<{threshold: number}>} [ladder] - bands, worst first
 * @returns {{ symbol: string, label: string, cssClass: string, key: string }|null}
 */
export function classifyError(equityDiff, ladder = DEFAULT_LADDER) {
    if (equityDiff == null) return null;
    const d = Math.abs(equityDiff);
    for (const c of ladder) {
        if (d >= c.threshold) return { ...c };
    }
    return null;
}

// ── Decision Quality Index (DQI) ───────────────────────────────────

// Exponentially growing penalties: penalty(k) = 0.1 × 2^k, score = 1 − Σ penalties.
// Each worse band costs 2× more than the previous. Scores can go negative —
// a single catastrophic mistake drags the average down across many correct moves.
// Final DQI is clamped to [0, 100]%.
export const DQI_BANDS = [
    { threshold: 0.500, score: -11.7 },  // catastrophic
    { threshold: 0.200, score: -5.3 },   // double_whopper
    { threshold: 0.120, score: -2.1 },   // whopper
    { threshold: 0.080, score: -0.5 },   // blunder
    { threshold: 0.050, score: 0.3 },    // error
    { threshold: 0.020, score: 0.7 },    // inaccuracy
    { threshold: 0.010, score: 0.9 },    // minor
];

/**
 * Compute the DQI score for a single decision.
 * @param {number} equityLoss - Equity loss (positive)
 * @returns {number} Score (1.0 for correct, negative for severe mistakes)
 */
export function dqiScore(equityLoss) {
    if (equityLoss == null || equityLoss < 0) return 1;
    for (const band of DQI_BANDS) {
        if (equityLoss >= band.threshold) return band.score;
    }
    return 1; // correct: < 10 mEMG
}

/**
 * Compute DQI percentage from sum and count, clamped to [0, 100].
 * @param {number} sum - Sum of dqiScore values
 * @param {number} count - Number of decisions
 * @returns {number|null} DQI percentage or null if no decisions
 */
export function dqiPercent(sum, count) {
    if (!count) return null;
    return Math.max(0, Math.min(100, (sum / count) * 100));
}

// ── The DQI rating ladder ──────────────────────────────────────────
//
// What a DQI PERCENTAGE is called. A different table from DQI_BANDS above:
// that one scores a single decision, this one names an average of them. It is
// the one copy: a site renders it rather than writing its bands out again.
//
// Descending, best first, and `threshold` is the floor of the band in percent.
// `colorClass` is a theme-token class; a site whose tokens differ maps it. The
// ramp is accent, warning, danger.
export const DQI_RATINGS = [
    { threshold: 90, label: 'Excellent', colorClass: 'text-accent' },
    { threshold: 75, label: 'Good', colorClass: 'text-accent' },
    { threshold: 60, label: 'Decent', colorClass: 'text-warning' },
    { threshold: 40, label: 'Poor', colorClass: 'text-warning' },
    { threshold: 0, label: 'Very poor', colorClass: 'text-danger' },
];

/**
 * Name a DQI percentage.
 *
 * Null when there is no number to name, so a caller renders nothing rather
 * than calling a match with no decisions in it "Very poor".
 * @param {number|null} dqi - DQI percentage, as dqiPercent() returns it
 * @returns {{ threshold: number, label: string, colorClass: string }|null}
 */
export function dqiRating(dqi) {
    if (dqi == null) return null;
    // dqiPercent clamps to [0, 100], so the last band catches everything; the
    // fallback is for a caller that got its number somewhere else.
    return DQI_RATINGS.find((band) => dqi >= band.threshold) || DQI_RATINGS[DQI_RATINGS.length - 1];
}

// ── XR (error rate per decision) ────────────────────────────────────

const XR_GIN_THRESHOLD = 0.001;
const XR_CUBE_CLOSE_THRESHOLD = 0.200;
const XR_CUBE_LOSING_EQ = -0.500;

/**
 * Whether a ply's checker analysis is a decision the mEMG and DQI denominators
 * count. A server that stores these numbers must count the same way, or a match
 * list and the analysis page that recomputes them disagree.
 *
 * A ply with fewer than two legal plays was never a decision. It is analysed
 * anyway (the cube question it asked is real, and is reported inline on it),
 * and it is a sixth of the dice plies in a match, so counting it would dilute
 * mEMG and lift DQI on every one of them.
 *
 * A ply with no move list at all is counted: every producer emits one, so the
 * absent key means an analysis that never described the choice rather than a
 * ply that had none.
 */
export function isAnalysedCheckerDecision(alternatives) {
    if (alternatives == null) return true;
    return alternatives.length >= 2;
}

/**
 * Check if a checker decision counts as an XR decision.
 * Requires >1 alternative AND an EMG spread > 0.001. `rec` is the decision the
 * list belongs to, whose anchors put an MWC spread on that scale.
 */
export function isXrCheckerDecision(alternatives, rec = null) {
    if (!alternatives || alternatives.length < 2) return false;
    const bestEq = alternatives[0].equity ?? 0;
    const worstEq = alternatives[alternatives.length - 1].equity ?? 0;
    return emgLoss(rec, Math.abs(bestEq - worstEq)) > XR_GIN_THRESHOLD;
}

/**
 * Check if a no-double cube situation counts as an XR decision.
 *
 * The recipient answers a double, so doubling is worth min(DT, DP) to the
 * doubler - they take when the take is cheaper for them and pass otherwise.
 * The distance from that to no-double is what makes the cube a question:
 * moot below 0.001, moot again when both sides are losing badly, a decision
 * when close, and a decision at any gap when doubling simply beats holding
 * (a player who did not double there got it wrong, and their loss is already
 * in the numerator).
 *
 * Equity units: hand this EMG, never raw MWC. At a match score the engine's
 * plain cube fields are MWC, whose gaps are an order of magnitude smaller and
 * would read as close on nearly every cube-live ply; cubeTriple() is what
 * picks the right scale.
 */
export function isXrCubeNoDecision(ndEq, dtEq, dpEq) {
    const effectiveDoubleEq = Math.min(dtEq, dpEq);
    const cubeDiff = Math.abs(ndEq - effectiveDoubleEq);
    if (cubeDiff < XR_GIN_THRESHOLD) return false;
    if (ndEq < XR_CUBE_LOSING_EQ && dtEq < XR_CUBE_LOSING_EQ) return false;
    return cubeDiff < XR_CUBE_CLOSE_THRESHOLD || effectiveDoubleEq > ndEq;
}

/**
 * Compute XR from total equity lost and XR decision count.
 * @returns {number|null}
 */
export function computeXr(totalEquityLost, xrDecisions) {
    if (xrDecisions <= 0) return null;
    return 500 * (totalEquityLost / xrDecisions);
}
