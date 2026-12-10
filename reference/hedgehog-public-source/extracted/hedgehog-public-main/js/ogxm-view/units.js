/**
 * The unit a match analysis is quoted in, the EMG every rating reads, and the
 * unit a number is shown in.
 *
 * Our engines quote a match-play analysis in match winning chance (MWC), the
 * currency they decide in, and each decision so quoted carries `emg_anchors`,
 * `[lose, win]`: the MWC of losing and of winning one game at its pre-decision
 * cube, from the side its numbers are quoted for. analyze_match writes the pair,
 * the OGXM JSON projection derives it in an MWC block and nowhere else, and the
 * browser's analysis writes it too, so **a record with anchors is in MWC and one
 * without is already EMG**: money equity, or a match analysed by a producer
 * that quoted EMG directly.
 *
 * EMG is `(mwc - lose) / (win - lose) * 2 - 1`, and a loss converts by
 * `2 / (win - lose)`. Every band, the error rate, DQI and XR are calibrated in
 * EMG, so each reads a loss through `emgLoss`.
 *
 * A live move list is the other way round: the engine ranks a match list in
 * MWC and hands every existing reader the EMG it always has, with each move's
 * `mwc` and `cubeless_mwc` beside it.
 *
 * Plain functions over plain objects.
 */

// mwc_to_equity() hands a value back unchanged below this span (src/cube/met.h).
const MIN_SPAN = 1e-4;

// MWC match stamps (OGXM 9.10), and the legacy ones: checker numbers EMG, cube triple MWC.
const MWC_STAMPS = new Set(['cubeful_match', 'cubeless_match']);
const LEGACY_STAMPS = new Set(['cubeful', 'cubeless']);
const MATCH_SUFFIX = '_match';

/** The `[lose, win]` pair of an MWC record, or null. */
export function anchorsOf(rec) {
    const a = rec?.emg_anchors;
    return Array.isArray(a) && a.length === 2 ? a : null;
}

function spanOf(rec) {
    const a = anchorsOf(rec);
    if (!a) return null;
    const span = a[1] - a[0];
    return span >= MIN_SPAN ? span : null;
}

/** One of `rec`'s values in EMG. */
export function emgValue(rec, value) {
    const span = spanOf(rec);
    if (span == null || value == null) return value;
    return (value - anchorsOf(rec)[0]) / span * 2 - 1;
}

/** `rec`'s equity loss, or `loss`, a difference of its values, in EMG. */
export function emgLoss(rec, loss = rec?.equity_loss) {
    const span = spanOf(rec);
    if (span == null || loss == null) return loss;
    return loss * 2 / span;
}

/** An EMG difference in `rec`'s own unit: what a producer stores. */
export function lossFromEmg(rec, emg) {
    const span = spanOf(rec);
    if (span == null || emg == null) return emg;
    return emg * span / 2;
}

/**
 * The rows of one decision in the unit `unit` ('mwc' | 'eq') asks for, and
 * whether that is MWC. `rec` is the decision a stored list belongs to; a live
 * row carries its own `mwc`. Nothing that is not a match number moves.
 */
export function rowsInUnit(rec, rows, unit) {
    const list = Array.isArray(rows) ? rows : [];
    if (anchorsOf(rec)) {
        if (unit === 'mwc') return { rows: list, mwc: true };
        return {
            rows: list.map(r => ({
                ...r,
                equity: emgValue(rec, r.equity),
                cubeless_equity: emgValue(rec, r.cubeless_equity),
            })),
            mwc: false,
        };
    }
    if (unit === 'mwc' && list.length && list.every(r => r?.mwc != null)) {
        return {
            rows: list.map(r => ({ ...r, equity: r.mwc, cubeless_equity: r.cubeless_mwc })),
            mwc: true,
        };
    }
    return { rows: list, mwc: false };
}

/** Does this OGXM currency stamp quote MWC? */
export function stampQuotesMwc(stamp) {
    return MWC_STAMPS.has(stamp);
}

/**
 * `stamp`'s ranking spelled for the unit `mwc` says: `cubeful` and
 * `cubeful_match` are one ranking, quoted in EMG and in MWC. A stamp outside
 * our four comes back unchanged.
 */
export function stampInUnit(stamp, mwc) {
    if (typeof stamp !== 'string') return stamp;
    const ranking = stamp.endsWith(MATCH_SUFFIX) ? stamp.slice(0, -MATCH_SUFFIX.length) : stamp;
    if (!LEGACY_STAMPS.has(ranking)) return stamp;
    return mwc ? ranking + MATCH_SUFFIX : ranking;
}

/**
 * Whether a match's analysis block is on the legacy scale, so that a decision
 * written into it must be converted to EMG (`asEmg`) to keep the block one
 * unit. `held` is every analysis the block keeps after the write.
 *
 * The block stamp decides, as it does on the server
 * (`patch_position_analysis`): it is what the OGXM codec reads the whole block
 * by, deriving anchors for every decision under an MWC stamp and none under a
 * legacy one. A block with nothing held has no unit of its own yet, so it takes
 * MWC whatever stale stamp it carries. An unstamped block is judged by what it
 * holds: a record without anchors is on the scale it always was.
 */
export function legacyMatchBlock(match, held) {
    if (!(match?.match_length > 0)) return false;
    const records = (held || []).filter(Boolean);
    if (!records.length) return false;
    const stamp = match.analysis_info?.currency;
    if (MWC_STAMPS.has(stamp)) return false;
    if (LEGACY_STAMPS.has(stamp)) return true;
    return records.some(r => !anchorsOf(r));
}

const VALUE_KEYS = ['best_equity', 'played_equity', 'best_cubeless_equity', 'played_cubeless_equity'];
const ROW_VALUE_KEYS = ['equity', 'cubeless_equity'];
const ROW_LOSS_KEYS = ['equity_loss', 'diff'];

/**
 * A copy of ply analysis `rec` as a legacy match block quotes it: checker
 * values and every loss in EMG, the anchors gone, the cube triple left in MWC
 * beside its normalized twin. The nested roll-cube records go the same way. A
 * record without anchors is already on that scale. The JS twin of
 * `match_units.as_emg` (app/api/services/match_units.py).
 */
export function asEmg(rec) {
    if (!rec || typeof rec !== 'object') return rec;
    const nested = {};
    for (const k of ['missed_double', 'cube_decision']) {
        if (rec[k]) nested[k] = asEmg(rec[k]);
    }
    if (!anchorsOf(rec)) return { ...rec, ...nested };
    const { emg_anchors: _anchors, ...out } = rec;
    if (rec.equity_loss != null) out.equity_loss = emgLoss(rec);
    // At the six decimals it is stored and ranked at, so a tie stays a tie once 2/span magnifies it.
    const value = v => emgValue(rec, Math.round(v * 1e6) / 1e6);
    for (const k of VALUE_KEYS) {
        if (out[k] != null) out[k] = value(out[k]);
    }
    if (Array.isArray(rec.alternatives)) {
        out.alternatives = rec.alternatives.map((row) => {
            const r = { ...row };
            for (const k of ROW_VALUE_KEYS) if (r[k] != null) r[k] = value(r[k]);
            for (const k of ROW_LOSS_KEYS) if (r[k] != null) r[k] = emgLoss(rec, r[k]);
            if (r.currency) r.currency = stampInUnit(r.currency, false);
            return r;
        });
    }
    if (rec.roll?.luck != null) out.roll = { ...rec.roll, luck: emgLoss(rec, rec.roll.luck) };
    if (out.currency) out.currency = stampInUnit(out.currency, false);
    return { ...out, ...nested };
}

/**
 * A list ordered as a stored MWC list must be: best first on the MWC at the
 * six decimals it is stored at, then its cubeless MWC, then checkers borne off.
 * The OGXM reader refuses a list whose equity rises within a level, and the EMG
 * order a live list arrives in is compared at four.
 */
export function sortByMwc(rows) {
    const shown = v => Math.round(v * 1e6);
    return [...rows].sort((a, b) => {
        if (shown(a.mwc) !== shown(b.mwc)) return b.mwc - a.mwc;
        const ac = a.cubeless_mwc, bc = b.cubeless_mwc;
        if (ac != null && bc != null && shown(ac) !== shown(bc)) return bc - ac;
        const ao = a.checkers_off, bo = b.checkers_off;
        if (ao != null && bo != null && ao !== bo) return bo - ao;
        return b.mwc - a.mwc;
    });
}
