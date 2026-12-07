// OGXM WASM demo + Node smoke test.
//
// Build first:  make -f Makefile.wasm
// Run:          node ogxm_demo.mjs
//
// The same two calls (toBinary / toJson) work unchanged in the browser once
// ogxm.js + ogxm.wasm are served; see README.md.
//
// toJson reads v2 and v1 files alike and returns the v2 projection; toBinary
// writes v2.

import createOGXMModule from './ogxm.js';

// --- Thin JS wrapper over the C ABI (src/match/ogxm_wasm.cpp) --------------

function makeOgxm(mod) {
    const parse     = mod.cwrap('ogxm_parse', 'number', ['number', 'number']);
    const parseErr  = mod.cwrap('ogxm_parse_error', 'number', []);
    const serialize = mod.cwrap('ogxm_serialize', 'number', ['number', 'number', 'number']);
    const freeBuf   = mod.cwrap('ogxm_free', null, ['number']);

    // JSON object/string -> Uint8Array of OGXM binary.
    function toBinary(json) {
        const str = typeof json === 'string' ? json : JSON.stringify(json);
        const len = mod.lengthBytesUTF8(str);
        const jsonPtr = mod._malloc(len + 1);
        mod.stringToUTF8(str, jsonPtr, len + 1);
        const sizePtr = mod._malloc(4);
        const outPtr = serialize(jsonPtr, len, sizePtr);
        try {
            if (!outPtr) throw new Error('ogxm_serialize failed');
            const size = mod.HEAPU32[sizePtr >> 2];
            return mod.HEAPU8.slice(outPtr, outPtr + size);
        } finally {
            mod._free(jsonPtr);
            mod._free(sizePtr);
            if (outPtr) freeBuf(outPtr);
        }
    }

    // Uint8Array of OGXM binary -> parsed JSON object (positions replayed).
    function toJson(bytes) {
        const dataPtr = mod._malloc(bytes.length);
        mod.HEAPU8.set(bytes, dataPtr);
        const jsonPtr = parse(dataPtr, bytes.length);
        try {
            if (!jsonPtr) throw new Error(`ogxm_parse failed (code ${parseErr()})`);
            return JSON.parse(mod.UTF8ToString(jsonPtr));
        } finally {
            mod._free(dataPtr);
            if (jsonPtr) freeBuf(jsonPtr);
        }
    }

    const readerMajor = mod.cwrap('ogxm_reader_major', 'number', []);

    return { toBinary, toJson, readerMajor };
}

// --- Smoke test ------------------------------------------------------------

// White opens 31, Black replies 66, White plays 21. `color` is the engine's
// side number (1 White, 0 Black) and `action_id` the roll (spec 9.14); the
// writer replays every play and refuses an illegal one.
const DEMO = {
    ogxm: { major: 2, minor: 0 },
    match_length: 7,
    variant: 'backgammon',
    player_white: 'Alice',
    player_black: 'Bob',
    crawford: true,
    games: [{
        plies: [
            { color: 1, action_id: 2, moves: [{ from: 17, pips: 3 }, { from: 19, pips: 1 }] },
            { color: 0, action_id: 20, moves: [{ from: 24, pips: 6 }, { from: 24, pips: 6 },
                                                { from: 13, pips: 6 }, { from: 13, pips: 6 }] },
            { color: 1, action_id: 1, moves: [{ from: 1, pips: 2 }, { from: 3, pips: 1 }] },
        ],
    }],
};

const mod = await createOGXMModule();
const ogxm = makeOgxm(mod);
console.log(`ogxm.wasm reads OGXM up to major ${ogxm.readerMajor()}`);

const bin = ogxm.toBinary(DEMO);
const magic = String.fromCharCode(...bin.slice(0, 4));
console.log(`serialized ${bin.length} bytes (magic ${magic}, major ${bin[4]})`);

const back = ogxm.toJson(bin);
const last = back.games[0].plies.at(-1).ogid_after;
console.log(`replayed position after the third play: ${last}`);

const again = ogxm.toBinary(back);
const ok = again.length === bin.length && again.every((b, i) => b === bin[i]);
console.log(`round-trip ${ok ? 'OK' : 'MISMATCH'} (binary -> JSON -> binary is ${ok ? '' : 'NOT '}identical)`);

process.exit(ok ? 0 : 2);
