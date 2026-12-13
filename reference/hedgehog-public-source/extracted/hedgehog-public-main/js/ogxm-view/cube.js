/**
 * Exact cube-decision math: the one source of every take/pass and
 * double/no-double verdict and equity loss. No heuristics: verdict and loss
 * derive ONLY from the engine's cube-decision equities.
 *
 * Inputs are a `getCubeDecision`-style result. The three equities are the
 * DOUBLER's, so the position MUST be scored with the doubler on roll; scoring
 * with the recipient on roll yields the wrong side's equities and flips the
 * verdict. In match play the engine also emits normalized
 * equity (`*_norm_eq`, pass = +1.000); classification/severity is in EMG units,
 * so we evaluate on the normalized triple when present and fall back to the raw
 * value (money play, where raw already == EMG, pass = +1). Never mix raw and
 * normalized within one expression. Accepts snake_case (server/analysis payloads)
 * and camelCase (raw WASM) field names.
 *
 * Formulas (the engine's own, bit for bit):
 *   realized double value        = min(DT, DP)          (opponent minimizes doubler equity)
 *   loss of a played DOUBLE       = max(0, ND - min(DT,DP))
 *   loss of ROLLING (missed dbl)  = max(0, min(DT,DP) - ND)
 *   recipient takes iff           DT <  DP          (ties drop; see shouldTake)
 *   loss of a wrong take/pass     = |DT - DP|
 */

import { emgLoss } from './units.js';

// EMG-normalized (match) or raw-money ND/DT/DP triple. `*_norm_eq` preferred;
// raw fallback for money play (already EMG). Handles snake_case and camelCase.
export function cubeTriple(r) {
    const pick = (snakeNorm, camelNorm, snakeRaw, camelRaw) => {
        const n = r[snakeNorm] ?? r[camelNorm];
        if (n != null) return n;
        const v = r[snakeRaw] ?? r[camelRaw];
        return v != null ? v : 0;
    };
    return {
        nd: pick('no_double_norm_eq', 'noDoubleNormEq', 'no_double_equity', 'noDoubleEquity'),
        dt: pick('double_take_norm_eq', 'doubleTakeNormEq', 'double_take_equity', 'doubleTakeEquity'),
        dp: pick('double_pass_norm_eq', 'doublePassNormEq', 'double_pass_equity', 'doublePassEquity'),
    };
}

// Realized value of doubling: the recipient picks the response that MINIMIZES the
// doubler's equity, so it is min(DT, DP) — never max.
export function realizedDoubleValue(r) {
    const { dt, dp } = cubeTriple(r);
    return Math.min(dt, dp);
}

// Recipient takes iff taking keeps the doubler BELOW the cash value.
//
// Strict, mirroring the engine's cube_opponent_takes() (src/cube/cube_types.h):
// at exact indifference the cube is dropped. The tie is not hypothetical here
// the way it is inside the engine - a stored analysis quantises equities to
// 1e-4, so any pair within 5e-5 arrives as an exact tie - and taking at a tie
// is what labelled those decisions "take" where the engine said pass.
export function shouldTake(r) {
    const { dt, dp } = cubeTriple(r);
    return dt < dp;
}

// Doubler should double iff the realized double value beats holding (playing on).
// Handles "too good" naturally: there min(DT,DP)=DP < ND, so this is false.
export function shouldDouble(r) {
    const { nd } = cubeTriple(r);
    return realizedDoubleValue(r) > nd;
}

/**
 * Exact equity loss (EMG, >= 0) of a played cube action given the deep decision.
 * `action`: 'double' | 'no_double' | 'roll' | 'take' | 'pass'. 'no_double' and
 * 'roll' are the same held-cube action (the missed-double check). Returns 0 when
 * the played action was the best one.
 */
export function cubeActionLoss(r, action) {
    const { nd, dt, dp } = cubeTriple(r);
    const realized = Math.min(dt, dp);
    switch (action) {
        case 'double':                  return Math.max(0, nd - realized);
        case 'no_double': case 'roll':  return Math.max(0, realized - nd);
        // |DT - DP| on the wrong side, 0 on the right one. Deliberately not
        // routed through shouldTake: at an exact tie both branches are 0 either
        // way, so the loss is tie-insensitive even though the verdict is not.
        case 'take':                    return dt <= dp ? 0 : dt - dp;
        case 'pass':                    return dt <= dp ? dp - dt : 0;
        default:                        return 0;
    }
}

/**
 * The loss of a played cube action in the unit a decision is STORED in, with
 * the EMG the bands read. At a match score the engine hands back `emgAnchors`,
 * and the loss is then MWC, taken over the raw triple rather than the
 * normalized one (the same verdict: one is an increasing map of the other);
 * in money both are the equity loss.
 * @returns {{loss: number, emg: number, anchors: number[]|null}}
 */
export function storedCubeLoss(r, action) {
    const anchors = r.emgAnchors ?? r.emg_anchors ?? null;
    if (!anchors) {
        const loss = cubeActionLoss(r, action);
        return { loss, emg: loss, anchors: null };
    }
    const loss = cubeActionLoss({
        noDoubleEquity: r.noDoubleEquity ?? r.no_double_equity,
        doubleTakeEquity: r.doubleTakeEquity ?? r.double_take_equity,
        doublePassEquity: r.doublePassEquity ?? r.double_pass_equity,
    }, action);
    return { loss, emg: emgLoss({ emg_anchors: anchors }, loss), anchors };
}
