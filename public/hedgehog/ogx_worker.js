/**
 * OGX Web Worker
 *
 * Runs the WASM engine in a separate thread to avoid blocking the UI.
 * Communicates with the main thread via postMessage.
 */

import createOGXModule from './ogx.js';

let Module = null;
let engine = null;

// ogxm::IOResult::VERSION_MISMATCH (src/match/ogxm_io.hpp).
const IO_VERSION_MISMATCH = -4;
// The rung from which a move list goes through getMovesDeep: the engine search
// and the root shortlist, ogx_wasm.cpp's WASM_DEEP_MIN_PLY.
const DEEP_PLY = 3;

/**
 * Copy an embind move list into plain objects. Embind vals aren't
 * structured-cloneable, so they can't cross postMessage as-is; this also copies
 * the engine's canonical single-die decomposition, which lets consumers like
 * .mat import store exact per-die sub-moves instead of re-parsing notation.
 *
 * Shared by getMoves and getMovesShard: a second copy of this would let the
 * whole-list and sharded paths return differently-shaped moves.
 *
 * The two cubeful_* keys are PLUMBING, not a second column. ogx_wasm.cpp has
 * computed them on every move at every ply since Feb 2026 and this function
 * used to drop them, so the value was unreachable from JavaScript at all, not
 * even from a console. Forwarding them is what lets a harness pin the browser's
 * cubeful arithmetic. Do NOT render them: what the C++ computes there is
 * cubeful_equity_match, the LINEAR form, which disagrees with the MET-exact
 * currency the cube panel is built on by mean 0.0909 over 3,864 measured
 * alternatives, above the app's own 0.080 blunder threshold. Displaying it
 * would put two currencies in adjacent panels. It becomes displayable when the
 * C++ switches its checker scalar, not before. See section 3 and item A1 of
 * docs/plans/archive/2026-08-09-cube/CUBEFUL_CHECKER_ANALYSIS.md.
 */
function toPlainMoves(moves) {
    const out = [];
    for (let i = 0; i < moves.length; i++) {
        const m = moves[i];
        const structuredMove = [];
        const rawMove = m.move;
        if (rawMove && typeof rawMove.length === 'number') {
            for (let k = 0; k < rawMove.length; k++) {
                const s = rawMove[k];
                if (s) structuredMove.push({ from: s.from, pips: s.pips });
            }
        }
        out.push({
            resulting_ogid: m.resulting_ogid,
            move_notation: m.move_notation,
            move: structuredMove,
            equity_nply: m.equity_nply,
            cubeful_equity_nply: m.cubeful_equity_nply,
            // The cubeless equity underneath the ranking key, and the TIE-BREAK
            // the list is sorted by (MOVE_EQUITY_DESC in
            // app/frontend/static/js/engine.js). Unlike the two cubeful_* keys
            // above this one is load-bearing rather than plumbing: where the
            // cube decision is a cash the cubeful key saturates and every move
            // in the list carries the same -1.0000, so without this the sort
            // has nothing to compare and falls back to the generation order the
            // shards are reassembled in.
            cubeless_equity: m.cubeless_equity,
            // The LAST key of that same sort: how many checkers the mover has
            // off in the position this play leaves. Where the game is decided
            // the two keys above print the same value on every play, and this
            // is what puts the play bearing two off above the one bearing
            // none. Load-bearing for the same reason, and dropped here for the
            // same reason it would be: the copy below is field by field.
            checkers_off: m.checkers_off,
            // Which currency equity_nply is in. This list is copied field by
            // field rather than structure-cloned, so anything not named here
            // does not cross the worker boundary - which is how the engine's
            // cubeful key stayed invisible to the product for as long as it did.
            currency: m.currency,
            // At a match score the list is ranked in MWC and the two keys
            // above are EMG derived from it; the MWC itself and the anchor pair
            // are what a stored match analysis keeps (static/js/match-units.js).
            ...(m.mwc !== undefined ? {
                mwc: m.mwc,
                cubeless_mwc: m.cubeless_mwc,
                emg_anchors: [m.emg_anchors[0], m.emg_anchors[1]],
            } : {}),
            shard_index: m.shard_index,
            ply: m.ply || 1,
            // A 3-ply list's shortlist: false on the tail left at the ranking
            // depth, which MOVE_EQUITY_DESC keeps behind every deep row. Absent
            // below 3-ply, where every row is searched at the list's depth.
            ...(m.deep !== undefined ? { deep: m.deep } : {}),
            // An illegal play's board, priced as one more candidate: the analyser
            // finds it by this mark and takes it out of the list.
            ...(m.board_set ? { board_set: true } : {}),
            eval: {
                win: m.eval.win,
                gammon_win: m.eval.gammon_win,
                bg_win: m.eval.bg_win,
                gammon_loss: m.eval.gammon_loss,
                bg_loss: m.eval.bg_loss,
                equity: m.eval.equity,
                cubeless_equity: m.eval.cubeless_equity,
                cubeful_equity: m.eval.cubeful_equity
            }
        });
    }
    return out;
}

// Initialize the WASM module
async function init() {
    try {
        Module = await createOGXModule();
        engine = new Module.OGXEngine();
        postMessage({ type: 'ready', success: true });
    } catch (err) {
        postMessage({ type: 'ready', success: false, error: err.message });
    }
}

// Handle messages from the main thread
onmessage = async function(e) {
    const { id, action, params } = e.data;

    if (!engine && action !== 'init') {
        postMessage({ id, type: 'error', error: 'Engine not initialized' });
        return;
    }

    try {
        let result;

        switch (action) {
            case 'init':
                // Already initialized on load, but allow re-init
                if (!engine) {
                    await init();
                }
                result = { initialized: true };
                break;

            case 'loadModel':
                // params: { data: ArrayBuffer }
                const uint8Array = new Uint8Array(params.data);
                const ptr = Module._malloc(uint8Array.length);
                Module.HEAPU8.set(uint8Array, ptr);
                const success = engine.loadModelData(ptr, uint8Array.length);
                Module._free(ptr);

                if (success) {
                    result = {
                        success: true,
                        config: engine.getNetworkConfig()
                    };
                } else {
                    result = {
                        success: false,
                        error: engine.getLastLoadError()
                    };
                }
                break;

            case 'loadRaceTable': {
                // params: { data: ArrayBuffer } - the trimmed cubeless bearoff
                // table (/static/data/bearoff_6.ogxr). Independent of the
                // model: it is a property of backgammon, so it survives a
                // model switch and is loaded once per engine instance.
                const table = new Uint8Array(params.data);
                const tptr = Module._malloc(table.length);
                Module.HEAPU8.set(table, tptr);
                const loaded = engine.loadRaceTableData(tptr, table.length);
                Module._free(tptr);
                result = loaded
                    ? { success: true, stats: engine.getRaceTableStats() }
                    : { success: false, error: engine.getRaceTableError() };
                break;
            }

            case 'hasRaceTable':
                result = { loaded: engine.hasRaceTable() };
                break;

            case 'loadCubeRaceTable': {
                // params: { data: ArrayBuffer } - the precomputed exact cubeful
                // money table (/static/data/race_cube_6.ogxc). Like the
                // cubeless one it is a property of backgammon rather than of a
                // model, so it survives a model switch and loads once per
                // engine instance. Refused unless its window matches the
                // engine's solver.
                const cubeTable = new Uint8Array(params.data);
                const cptr = Module._malloc(cubeTable.length);
                Module.HEAPU8.set(cubeTable, cptr);
                const cubeLoaded = engine.loadCubeRaceTableData(cptr, cubeTable.length);
                Module._free(cptr);
                result = cubeLoaded
                    ? { success: true, stats: engine.getCubeRaceTableStats() }
                    : { success: false, error: engine.getCubeRaceTableError() };
                break;
            }

            case 'hasCubeRaceTable':
                result = { loaded: engine.hasCubeRaceTable() };
                break;

            case 'isModelLoaded':
                result = { loaded: engine.isModelLoaded() };
                break;


            case 'getLastLoadError':
                result = {
                    error: typeof engine.getLastLoadError === 'function'
                        ? engine.getLastLoadError() : ''
                };
                break;

            case 'isEnsemble':
                result = typeof engine.isEnsemble === 'function'
                    ? { success: true, isEnsemble: engine.isEnsemble() }
                    : { success: false, error: 'Engine has no isEnsemble' };
                break;

            case 'getOpeningRoll':
                if (typeof engine.getOpeningRoll !== 'function') {
                    result = { success: false, error: 'Engine has no getOpeningRoll' };
                } else {
                    const roll = engine.getOpeningRoll();
                    result = roll
                        ? { openingRoll: { startingColor: roll.startingColor, dice: [roll.dice[0], roll.dice[1]] } }
                        : { success: false, error: 'Engine returned no opening roll' };
                }
                break;

            case 'getNetworkConfig':
                result = { config: engine.getNetworkConfig() };
                break;

            case 'getModelMetadata': {
                // Returns capability/shape metadata for the loaded model so
                // the UI can hide probability bars or cube tabs for networks
                // that don't support them (Strehl SCALAR_EQUITY / cubeless
                // probability-only nets). Falls back to safe defaults when the
                // WASM build doesn't yet expose getModelMetadata().
                let meta = null;
                try {
                    if (typeof engine.getModelMetadata === 'function') {
                        meta = engine.getModelMetadata();
                    }
                } catch (metaErr) {
                    meta = null;
                }
                if (!meta || typeof meta !== 'object') {
                    // Defensive fallback: behave like a default OGX 5-output
                    // Janowski network. Pull whatever we can from the existing
                    // network config for num_outputs/num_networks.
                    let cfg = null;
                    try { cfg = engine.getNetworkConfig(); } catch {}
                    const numOutputs = (cfg && (cfg.num_outputs ?? cfg.numOutputs)) || 5;
                    const numNetworks = (cfg && (cfg.num_networks ?? cfg.numNetworks)) || 1;
                    meta = {
                        output_mode: 0,
                        num_outputs: numOutputs,
                        dense_layout: 255,
                        is_dense: false,
                        supports_probabilities: true,
                        supports_cube: true,
                        num_networks: numNetworks,
                        _fallback: true,
                    };
                }
                result = { metadata: meta };
                break;
            }

            case 'evaluate':
                // params: { ogid: string }
                const evalResult = engine.evaluate(params.ogid);
                if (evalResult) {
                    result = {
                        success: true,
                        eval: {
                            win: evalResult.win,
                            gammon_win: evalResult.gammon_win,
                            bg_win: evalResult.bg_win,
                            gammon_loss: evalResult.gammon_loss,
                            bg_loss: evalResult.bg_loss,
                            equity: evalResult.equity
                        }
                    };
                } else {
                    result = { success: false, error: 'Invalid OGID or model not loaded' };
                }
                break;

            case 'getMoves':
                // params: { ogid: string, d1: number, d2: number, ply: number }
                // `board` (optional): an illegal play's board, priced as one more
                // candidate and marked `board_set` (getMovesWithBoard).
                // `played` (optional): the board the played move reached, which a
                // 3-ply list's shortlist always searches deep (getMovesDeep).
                const plyForMoves = params.ply || 1;
                const moves = plyForMoves >= DEEP_PLY && typeof engine.getMovesDeep === 'function'
                    ? engine.getMovesDeep(params.ogid, params.d1, params.d2, plyForMoves, 0, 1,
                        params.board || '', params.played || '')
                    : params.board
                        ? engine.getMovesWithBoard(params.ogid, params.d1, params.d2, plyForMoves, params.board)
                        : plyForMoves === 1
                            ? engine.getMoves(params.ogid, params.d1, params.d2)
                            : engine.getMovesNPly(params.ogid, params.d1, params.d2, plyForMoves);
                const movesArray = toPlainMoves(moves);
                // Zero entries is never a legal answer. Every rolled position
                // has at least one successor - a player with nothing to play
                // still yields the unchanged position - so an empty list means
                // the engine bailed out early (no model loaded, or an OGID
                // ogid_parse_full refused), both of which return a bare
                // val::array(). Reporting that as success let callers mistake it
                // for a dance and record a phantom no-move ply.
                result = movesArray.length > 0
                    ? { success: true, moves: movesArray, ply: plyForMoves }
                    : { success: false, error: 'Engine returned no move list' };
                break;

            case 'getMovesShard': {
                // params: { ogid, d1, d2, ply, shard, numShards }
                // One stride of the move list, for splitting a single position
                // across several engine instances. Unsorted and unfiltered: the
                // caller reassembles the strides in generation order using each
                // move's shard_index, then sorts the whole list.
                const shardPly = params.ply || 1;
                if (typeof engine.getMovesShard !== 'function') {
                    // A precached engine predating this binding. Say so plainly
                    // so the caller falls back to the whole-list path instead of
                    // reading it as a position with no legal moves.
                    result = { success: false, error: 'Engine has no getMovesShard' };
                    break;
                }
                const shardMoves = shardPly >= DEEP_PLY && typeof engine.getMovesDeep === 'function'
                    ? engine.getMovesDeep(
                        params.ogid, params.d1, params.d2, shardPly,
                        params.shard || 0, params.numShards || 1, '', params.played || '')
                    : engine.getMovesShard(
                        params.ogid, params.d1, params.d2, shardPly,
                        params.shard || 0, params.numShards || 1
                    );
                // An empty stride IS legal here, unlike a whole list: a forced
                // move leaves every stride but one with nothing in it.
                result = {
                    success: true,
                    moves: toPlainMoves(shardMoves),
                    ply: shardPly,
                    shard: params.shard || 0,
                    num_shards: params.numShards || 1,
                };
                break;
            }

            case 'setCubePly':
                // params: { ply }. Instance state - a pool of instances must
                // set it on all of them or on none.
                if (typeof engine.setCubePly === 'function') {
                    engine.setCubePly(params.ply | 0);
                    result = { success: true, cubePly: engine.getCubePly() };
                } else {
                    result = { success: false, error: 'Engine has no setCubePly' };
                }
                break;

            case 'getCubefulOrder':
                // No params. Whether this instance ranks checker play by the
                // cube-in-tree search (1) or by the cube-blind EMG (0). Read
                // rather than set: the dial has no product surface, and what a
                // caller needs is to STAMP what produced an analysis, so the
                // stored numbers can be told apart from the other currency's.
                result = (typeof engine.getCubefulOrder === 'function')
                    ? { success: true, cubefulOrder: engine.getCubefulOrder() }
                    : { success: false, error: 'Engine has no getCubefulOrder' };
                break;

            case 'setCubefulFused':
                // params: { on }. Prices each searched candidate's cubeful key
                // and its displayed 5-tuple in one cube-tree traversal. On by
                // default; instance state, so a pool sets it on all or on none.
                if (typeof engine.setCubefulFused === 'function') {
                    engine.setCubefulFused(params.on ? 1 : 0);
                    result = { success: true, cubefulFused: engine.getCubefulFused() };
                } else {
                    result = { success: false, error: 'Engine has no setCubefulFused' };
                }
                break;

            case 'getEngineSettings':
                // params: { matchLength }. Every dial this instance answers a
                // position under, in analyze_match's `summary` vocabulary, so
                // ONE client-side reader renders a stored analysis's
                // engine_summary, a live `eval --tool` answer's engine block
                // and this. The browser was the only producer of an analysis
                // with no way to say what it had been running, which is how a
                // study panel and a server panel came to disagree on one
                // position with nothing on either screen naming the difference.
                //
                // embind hands back a plain object; it is wrapped in the usual
                // envelope so a worker error and a legitimate answer stay
                // distinguishable.
                result = (typeof engine.getEngineSettings === 'function')
                    ? { success: true, settings: engine.getEngineSettings(params.matchLength | 0) }
                    : { success: false, error: 'Engine has no getEngineSettings' };
                break;

            case 'setJacoby':
                // params: { jacoby }. The RESOLVED money Jacoby bit, not the
                // tri-state: the precedence (session > global > the rule the
                // match recorded) belongs to the settings store, which is the
                // only layer holding all three. Instance state, so a pool must
                // set it on all instances or on none - same rule as setCubePly.
                if (typeof engine.setJacoby === 'function') {
                    engine.setJacoby(params.jacoby ? 1 : 0);
                    result = { success: true, jacoby: engine.getJacoby() };
                } else {
                    result = { success: false, error: 'Engine has no setJacoby' };
                }
                break;

            case 'setCubeLimit':
                // params: { limit }. The highest value the cube may reach - the
                // .mat [Cubelimit "N"] rule the match recorded - as a RESOLVED
                // value rather than a dial, for the same reason setJacoby takes
                // a resolved bit. 1 is a cubeless match, where the engine says
                // no double is available at any ply, so the analyser asks for
                // no cube decision and charges no missed double. Instance
                // state, so a pool sets it on all instances or on none. Unlike
                // Jacoby it applies at every match length.
                if (typeof engine.setCubeLimit === 'function') {
                    engine.setCubeLimit(params.limit | 0);
                    result = { success: true, limit: engine.getCubeLimit() };
                } else {
                    result = { success: false, error: 'Engine has no setCubeLimit' };
                }
                break;

            case 'findBestMove':
                // params: { ogid: string, d1: number, d2: number, ply: number }
                const ply = params.ply || 1;
                const bestMove = engine.findBestMoveNPly(params.ogid, params.d1, params.d2, ply);
                if (bestMove) {
                    // equity_nply is the cubeless key here exactly as it is in
                    // toPlainMoves, and the cubeful value travels beside it
                    // under its own name. It used to be the other way round:
                    // the engine wrote its ranking scalar into equity_<N>ply,
                    // and that scalar is cubeful whenever the cube is owned. See
                    // the cubeful_* note on toPlainMoves for why neither of
                    // these is for display.
                    const equityKey = `equity_${ply}ply`;
                    const cubefulKey = `cubeful_equity_${ply}ply`;
                    result = {
                        success: true,
                        move: {
                            resulting_ogid: bestMove.resulting_ogid,
                            move_notation: bestMove.move_notation,
                            ply: bestMove.ply,
                            equity_nply: bestMove[equityKey],
                            cubeful_equity_nply: bestMove[cubefulKey],
                            eval: {
                                win: bestMove.eval.win,
                                gammon_win: bestMove.eval.gammon_win,
                                bg_win: bestMove.eval.bg_win,
                                gammon_loss: bestMove.eval.gammon_loss,
                                bg_loss: bestMove.eval.bg_loss,
                                equity: bestMove.eval.equity,
                                cubeful_equity: bestMove.eval.cubeful_equity
                            }
                        }
                    };
                } else {
                    result = { success: false, error: 'No moves available' };
                }
                break;

            case 'getRollLuck': {
                // params: { ogid, d1, d2 }. null from a precached engine
                // predating the binding, which records "not measured".
                const luck = typeof engine.getRollLuck === 'function'
                    ? engine.getRollLuck(params.ogid, params.d1, params.d2)
                    : null;
                result = { luck: Number.isFinite(luck) ? luck : null };
                break;
            }

            case 'countMoves':
                // params: { ogid: string, d1: number, d2: number }
                result = { count: engine.countMoves(params.ogid, params.d1, params.d2) };
                break;

            case 'isValidOgid':
                // params: { ogid: string }
                result = { valid: engine.isValidOgid(params.ogid) };
                break;

            case 'getStartingPosition':
                result = { ogid: engine.getStartingPosition() };
                break;

            case 'getExpertFeatures': {
                // params: { ogid: string }
                const featResult = engine.getExpertFeatures(params.ogid);
                if (featResult) {
                    // Extract all named features into a plain object
                    const features = {};
                    const names = [
                        'pip_count_us', 'pip_count_opp',
                        'blot_count_us', 'blot_count_opp',
                        'prime_length_us', 'prime_length_opp',
                        'anchor_count_us', 'anchor_count_opp',
                        'contact', 'race_leader',
                        'builders_us', 'builders_opp',
                        'home_board_points_us', 'home_board_points_opp',
                        'timing_us', 'timing_opp',
                        'anchor_position_us', 'anchor_position_opp',
                        'trapped_us', 'trapped_opp',
                        'perspective'
                    ];
                    for (const name of names) {
                        features[name] = featResult[name];
                    }
                    result = { success: true, features };
                } else {
                    result = { success: false, error: 'Invalid OGID' };
                }
                break;
            }

            case 'getActivations': {
                // params: { ogid: string }
                const actResult = engine.getActivations(params.ogid);
                if (actResult === null || actResult === undefined) {
                    result = { success: false, error: 'Invalid OGID or model not loaded' };
                    break;
                }
                try {
                    // Convert Emscripten val arrays to plain JS arrays for postMessage
                    const toArray = (emVal) => {
                        const len = emVal.length;
                        const arr = new Array(len);
                        for (let i = 0; i < len; i++) arr[i] = emVal[i];
                        return arr;
                    };

                    const arch = actResult.arch;
                    const input = actResult.input;

                    result = {
                        success: true,
                        arch: {
                            input_size: arch.input_size,
                            h1_size: arch.h1_size,
                            h2_size: arch.h2_size,
                            expert_input_size: arch.expert_input_size,
                            expert_hidden_size: arch.expert_hidden_size,
                            moe_num_experts: arch.moe_num_experts,
                        },
                        input: {
                            indices: toArray(input.indices),
                            counts: toArray(input.counts),
                            num_active: input.num_active,
                        },
                        hidden1: toArray(actResult.hidden1),
                        hidden2: toArray(actResult.hidden2),
                        expert_features: toArray(actResult.expert_features),
                        expert_names: toArray(actResult.expert_names),
                        expert_hidden: toArray(actResult.expert_hidden),
                        output: toArray(actResult.output),
                    };

                    // Ensemble routing metadata
                    if (actResult.ensemble_routing) {
                        const er = actResult.ensemble_routing;
                        result.ensemble_routing = {
                            network_index: er.network_index,
                            network_name: er.network_name,
                            num_networks: er.num_networks,
                        };
                        if (er.router_feature_names) {
                            result.ensemble_routing.router_feature_names = toArray(er.router_feature_names);
                            result.ensemble_routing.router_feature_values = toArray(er.router_feature_values);
                        }
                    }

                    // MoE data (only present when WASM returns it)
                    if (arch.moe_num_experts >= 2 && actResult.moe_gate_weights) {
                        result.moe_gate_weights = toArray(actResult.moe_gate_weights);
                        result.moe_selected_expert = actResult.moe_selected_expert;
                        result.moe_router_mode = actResult.moe_router_mode;
                        const headHidden = actResult.moe_head_hidden;
                        if (headHidden) {
                            result.moe_head_hidden = [];
                            for (let k = 0; k < headHidden.length; k++) {
                                result.moe_head_hidden.push(toArray(headHidden[k]));
                            }
                        }
                        const headOutputs = actResult.moe_head_outputs;
                        if (headOutputs) {
                            result.moe_head_outputs = [];
                            for (let k = 0; k < headOutputs.length; k++) {
                                result.moe_head_outputs.push(toArray(headOutputs[k]));
                            }
                        }
                    }
                } catch (convErr) {
                    result = { success: false, error: 'Conversion error: ' + convErr.message };
                }
                break;
            }

            case 'getCubeDecision':
                // params: { ogid, cubeValue, cubeOwner, matchLength, myScore,
                //           oppScore, depth, isCrawford }
                // depth = cube-search lookahead (0 static, 1, or 2); defaults to 2.
                // Use ?? so an explicit depth of 0 isn't coerced back to 2.
                // isCrawford cannot be derived from the score - the Crawford
                // game and the games after it share one - so a caller that
                // omits it gets the pre-Crawford-aware behaviour (0), unless
                // the OGID itself carries the flag.
                const cubeResult = engine.getCubeDecision(
                    params.ogid,
                    params.cubeValue || 1,
                    params.cubeOwner || 'center',
                    params.matchLength || 0,
                    params.myScore || 0,
                    params.oppScore || 0,
                    params.depth ?? 2,
                    params.isCrawford ? 1 : 0
                );
                if (cubeResult.error) {
                    result = { success: false, error: cubeResult.error };
                } else {
                    result = {
                        success: true,
                        action: cubeResult.action,
                        shouldDouble: cubeResult.shouldDouble,
                        shouldTake: cubeResult.shouldTake,
                        cubeDisabled: cubeResult.cubeDisabled || false,
                        reason: cubeResult.reason,
                        noDoubleEquity: cubeResult.noDoubleEquity,
                        doubleTakeEquity: cubeResult.doubleTakeEquity,
                        doublePassEquity: cubeResult.doublePassEquity,
                        noDoubleNormEq: cubeResult.noDoubleNormEq,
                        doubleTakeNormEq: cubeResult.doubleTakeNormEq,
                        doublePassNormEq: cubeResult.doublePassNormEq,
                        emgAnchors: cubeResult.emgAnchors
                            ? [cubeResult.emgAnchors[0], cubeResult.emgAnchors[1]] : undefined,
                        takePoint: cubeResult.takePoint,
                        cashPoint: cubeResult.cashPoint,
                        windowStatic: cubeResult.windowStatic,
                        doublePoint: cubeResult.doublePoint,
                        winProb: cubeResult.winProb,
                        equity: cubeResult.equity,
                        eval: cubeResult.eval ? {
                            win: cubeResult.eval.win,
                            gammon_win: cubeResult.eval.gammon_win,
                            bg_win: cubeResult.eval.bg_win,
                            gammon_loss: cubeResult.eval.gammon_loss,
                            bg_loss: cubeResult.eval.bg_loss
                        } : null
                    };
                }
                break;

            case 'marketLoserPair': {
                // params: { ogid, d1, d2, c, d }
                // One (roll, reply) pair of the market-loser pass; the caller
                // spreads the 441 across the pool and draws each as it lands.
                if (typeof engine.marketLoserPair !== 'function') {
                    result = { success: false, error: 'Engine has no marketLoserPair' };
                    break;
                }
                const m = engine.marketLoserPair(params.ogid, params.d1, params.d2, params.c, params.d);
                if (m.error) {
                    result = { success: false, error: m.error };
                } else if (m.unavailable) {
                    result = { success: false, unavailable: m.unavailable };
                } else {
                    result = {
                        success: true,
                        roll: m.roll,
                        reply: m.reply,
                        verdict: m.verdict,
                        margin: m.margin,
                        play: m.play,
                        playMove: m.playMove,
                        replyBoard: m.replyBoard,
                        replyMove: m.replyMove,
                    };
                }
                break;
            }

            case 'marketLoserPlays': {
                // params: { ogid, d1, d2 }
                // The plays of one roll and no verdicts, for a grid whose leaves
                // the server decides.
                if (typeof engine.marketLoserPlays !== 'function') {
                    result = { success: false, error: 'Engine has no marketLoserPlays' };
                    break;
                }
                const m = engine.marketLoserPlays(params.ogid, params.d1, params.d2);
                if (m.error) {
                    result = { success: false, error: m.error };
                } else if (m.unavailable) {
                    result = { success: false, unavailable: m.unavailable };
                } else {
                    result = {
                        success: true,
                        roll: m.roll,
                        play: m.play,
                        playMove: m.playMove,
                        terminal: m.terminal,
                        replyBoards: Array.from({ length: m.replyBoards.length }, (_, i) => m.replyBoards[i]),
                        replyMoves: Array.from({ length: m.replyMoves.length }, (_, i) => m.replyMoves[i]),
                    };
                }
                break;
            }

            case 'canDouble': {
                // params: { ogid, cubeValue, cubeOwner, matchLength, myScore,
                //           oppScore, isCrawford }
                // May the side on roll offer a double at all? Rule query only -
                // no eval, no search - so a caller can gate on the engine's
                // rules instead of re-deriving them.
                const availability = engine.canDouble(
                    params.ogid,
                    params.cubeValue || 1,
                    params.cubeOwner || 'center',
                    params.matchLength || 0,
                    params.myScore || 0,
                    params.oppScore || 0,
                    params.isCrawford ? 1 : 0
                );
                if (availability.error) {
                    result = { success: false, error: availability.error };
                } else {
                    result = {
                        success: true,
                        available: availability.available,
                        freeCube: availability.freeCube,
                    };
                }
                break;
            }

            case 'getScoreInfo': {
                // params: { matchLength, myScore, oppScore, isCrawford, cubeValue }
                // Pure table lookup: cube availability plus the four gammon and
                // backgammon prices at this score. No position, no model, so it
                // answers before one is loaded and a whole grid of scores costs
                // nothing.
                const info = engine.getScoreInfo(
                    params.matchLength || 0,
                    params.myScore || 0,
                    params.oppScore || 0,
                    params.isCrawford ? 1 : 0,
                    params.cubeValue || 1
                );
                result = { success: true, ...info };
                break;
            }

            case 'shouldDouble':
                // params: { ogid, cubeValue, cubeOwner, matchLength, myScore,
                //           oppScore, isCrawford }
                const doubleResult = engine.shouldDouble(
                    params.ogid,
                    params.cubeValue || 1,
                    params.cubeOwner || 'center',
                    params.matchLength || 0,
                    params.myScore || 0,
                    params.oppScore || 0,
                    params.isCrawford ? 1 : 0
                );
                if (doubleResult.error) {
                    result = { success: false, error: doubleResult.error };
                } else {
                    result = {
                        success: true,
                        shouldDouble: doubleResult.shouldDouble,
                        action: doubleResult.action
                    };
                }
                break;

            case 'shouldTake':
                // params: { ogid, cubeValue, cubeOwner, matchLength, myScore,
                //           oppScore, isCrawford }
                // cubeValue is the PRE-double cube and cubeOwner its PRE-double
                // owner from the TAKER's perspective ('center' for an opening
                // double, 'opponent' for a redouble).
                const takeResult = engine.shouldTake(
                    params.ogid,
                    params.cubeValue || 1,
                    params.cubeOwner || 'center',
                    params.matchLength || 0,
                    params.myScore || 0,
                    params.oppScore || 0,
                    params.isCrawford ? 1 : 0
                );
                if (takeResult.error) {
                    result = { success: false, error: takeResult.error };
                } else {
                    result = {
                        success: true,
                        shouldTake: takeResult.shouldTake,
                        takePoint: takeResult.takePoint,
                        winProb: takeResult.winProb,
                        equity: takeResult.equity,
                        cubeDisabled: takeResult.cubeDisabled || false,
                        reason: takeResult.reason
                    };
                }
                break;

            case 'getCubeEfficiency': {
                // The loaded model's Janowski cube calibration (T31 CUBE chunk):
                // whether it ships a table, its default x, and any per-class
                // overrides. Diagnostic only. Older engines lack this binding -
                // report that rather than throwing.
                if (typeof engine.getCubeEfficiency !== 'function') {
                    result = { success: false, error: 'Engine does not expose getCubeEfficiency' };
                    break;
                }
                const cubeEff = engine.getCubeEfficiency();
                // Copy the per-class map into a plain object: embind vals aren't
                // structured-cloneable, so they can't cross postMessage as-is.
                const effClasses = {};
                if (cubeEff.classes) {
                    for (const cls of Object.keys(cubeEff.classes)) {
                        effClasses[cls] = cubeEff.classes[cls];
                    }
                }
                result = {
                    success: true,
                    hasTable: cubeEff.hasTable,
                    default: cubeEff.default,
                    classes: effClasses,
                };
                break;
            }

            case 'engineVersion':
                // Build identity of the running WASM engine (no model needed).
                // Older engines lack this binding — the client falls back.
                // ogxmReaderMajor is the newest OGXM major this build reads,
                // which the client floor (min_client) is compared against.
                result = {
                    success: true,
                    version: (typeof engine.engineVersion === 'function')
                        ? engine.engineVersion() : null,
                    ogxmReaderMajor: (typeof Module._ogxm_reader_major === 'function')
                        ? Module._ogxm_reader_major() : null,
                };
                break;

            case 'ogxmParse': {
                // params: { data: ArrayBuffer } — binary OGXM → JSON string
                const ogxmData = new Uint8Array(params.data);
                const ogxmPtr = Module._malloc(ogxmData.length);
                Module.HEAPU8.set(ogxmData, ogxmPtr);
                const jsonPtr = Module._ogxm_parse(ogxmPtr, ogxmData.length);
                Module._free(ogxmPtr);

                if (jsonPtr) {
                    const jsonStr = Module.UTF8ToString(jsonPtr);
                    Module._ogxm_free(jsonPtr);
                    try {
                        result = { success: true, json: JSON.parse(jsonStr) };
                    } catch (e) {
                        result = { success: false, error: 'Failed to parse OGXM JSON output' };
                    }
                } else if (Module._ogxm_parse_error() === IO_VERSION_MISMATCH) {
                    // Newer than this reader: the engine is stale, not the file broken.
                    result = { success: false, code: 'VERSION_MISMATCH', error: 'OGXM file is newer than this engine' };
                } else {
                    result = { success: false, error: 'Failed to parse OGXM binary' };
                }
                break;
            }

            case 'ogxmSerialize': {
                // params: { json: string } — JSON string → binary OGXM
                const jsonBytes = Module.lengthBytesUTF8(params.json) + 1;
                const jsonBuf = Module._malloc(jsonBytes);
                Module.stringToUTF8(params.json, jsonBuf, jsonBytes);
                const sizePtr = Module._malloc(4);
                const binPtr = Module._ogxm_serialize(jsonBuf, jsonBytes - 1, sizePtr);
                const binSize = Module.HEAPU32[sizePtr >> 2];
                Module._free(jsonBuf);
                Module._free(sizePtr);

                if (binPtr && binSize > 0) {
                    const binData = new Uint8Array(binSize);
                    binData.set(Module.HEAPU8.subarray(binPtr, binPtr + binSize));
                    Module._ogxm_free(binPtr);
                    result = { success: true, data: binData.buffer };
                } else {
                    if (binPtr) Module._ogxm_free(binPtr);
                    result = { success: false, error: 'Failed to serialize OGXM' };
                }
                break;
            }

            default:
                result = { error: `Unknown action: ${action}` };
        }

        postMessage({ id, type: 'result', result });

    } catch (err) {
        postMessage({ id, type: 'error', error: err.message });
    }
};

// Auto-initialize on load
init();
