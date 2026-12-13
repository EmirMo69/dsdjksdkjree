/**
 * Ply display convention.
 *
 * The engine counts plies from 0 (0-ply = direct evaluation, 1-ply = one level
 * of search). A player reads them offset by one (1-ply = direct evaluation), the
 * convention most analysis software shows. Every formatter here returns a plain
 * string; a site that writes right-to-left text wraps it.
 */

export const PLY_DISPLAY_OFFSET = 1;

/**
 * An engine ply as a display string.
 * @param {number} enginePly - the engine's own ply, from 0
 * @returns {string} e.g. "3-ply"
 */
export function displayPly(enginePly) {
    return `${enginePly + PLY_DISPLAY_OFFSET}-ply`;
}

/**
 * An engine ply as the number a player reads.
 * @param {number} enginePly
 * @returns {number}
 */
export function displayPlyNum(enginePly) {
    return enginePly + PLY_DISPLAY_OFFSET;
}

/**
 * An analysis strength preset as a display label. Accepts a numeric engine ply,
 * an engine-ply preset string ('1ply'..'3ply') or a rollout preset ('+', '++').
 * Anything else comes back as written, so a site names its own import presets.
 * @param {number|string} preset
 * @returns {string} e.g. "3-ply", "+ rollout"
 */
export function displayPreset(preset) {
    if (typeof preset === 'number') return displayPly(preset);
    if (preset === '+') return '+ rollout';
    if (preset === '++') return '++ rollout';
    const n = parseInt(preset, 10);
    return Number.isFinite(n) ? displayPly(n) : String(preset);
}

// Quality order of the engine's strength presets: deeper search first, then the
// rollout presets above every fixed ply.
const PRESET_RANK = { '1ply': 1, '2ply': 2, '3ply': 3, '+': 4, '++': 5 };

/**
 * Rank an analysis strength preset so two depths of the same engine can be
 * ordered. An import preset ranks 0: another program's pass carries a nominal
 * ply that is not comparable with ours, so it must never win a "which of these
 * is deeper" comparison.
 * @param {string} preset
 * @returns {number} 0 when unrankable, else 1..5
 */
export function presetRank(preset) {
    return PRESET_RANK[preset] ?? 0;
}
