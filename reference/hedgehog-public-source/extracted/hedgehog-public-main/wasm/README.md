# OGXM WebAssembly build

A standalone WebAssembly build of the **OGXM match-format** read/write library.
It contains only the format code plus the backgammon + OGID cores it needs — no
neural network, no search, no models — so `ogxm.wasm` is small (~560 KB) and has
no runtime dependencies. It reads OGXM v2 and v1 files and writes v2.

## Build

Requires the [Emscripten SDK](https://emscripten.org) on your `PATH`
(`source /path/to/emsdk/emsdk_env.sh`).

```bash
make -f Makefile.wasm          # ogxm.js + ogxm.wasm (SIMD)
make -f Makefile.wasm scalar   # no SIMD, maximum browser compatibility
make -f Makefile.wasm clean
```

## Node smoke test

```bash
node ogxm_demo.mjs
```

`ogxm_demo.mjs` also contains a minimal, reusable JS wrapper (`toBinary` /
`toJson`) you can lift into your own project.

## Browser usage

Serve `ogxm.js` and `ogxm.wasm` from the same directory (they must be
cross-origin isolated only if you enable threads — this build does not). The
module is an ES6 default export:

```js
import createOGXMModule from './ogxm.js';

const mod = await createOGXMModule();
const parse     = mod.cwrap('ogxm_parse', 'number', ['number', 'number']);
const serialize = mod.cwrap('ogxm_serialize', 'number', ['number', 'number', 'number']);
const freeBuf   = mod.cwrap('ogxm_free', null, ['number']);

// Binary (Uint8Array) -> JSON object:
function toJson(bytes) {
    const p = mod._malloc(bytes.length);
    mod.HEAPU8.set(bytes, p);
    const jp = parse(p, bytes.length);
    try { return JSON.parse(mod.UTF8ToString(jp)); }
    finally { mod._free(p); if (jp) freeBuf(jp); }
}
```

See `ogxm_demo.mjs` for the matching `toBinary` (JSON -> binary) direction and
correct memory management.

## Exported C functions

| Function | Signature | Purpose |
|----------|-----------|---------|
| `ogxm_parse` | `(uint8* data, uint32 size) -> char* json` | Binary (v2 or v1) -> JSON (replays positions) |
| `ogxm_parse_error` | `() -> int` | Why the last `ogxm_parse` returned null (an `IOResult` code) |
| `ogxm_reader_major` | `() -> int` | The newest OGXM major version this build reads |
| `ogxm_serialize` | `(char* json, uint32 len, uint32* out_size) -> uint8* data` | JSON -> v2 binary |
| `ogxm_analysis_signing_payload` | `(char* json, uint32 len, uint32 idx, uint32* out_size) -> uint8*` | Bytes analysis `idx`'s `SIGN` signs (spec 8.1.1) |
| `ogxm_match_signing_payload` | `(char* json, uint32 len, uint32 idx, uint32* out_size) -> uint8*` | Bytes match signature `idx` (`MSIG`) signs (spec 8.6.1) |
| `ogxm_signing_payload` | `(char* json, uint32 len, uint32 idx, uint32* out_size) -> uint8*` | The **v1** payload: what a `SIGN` in a v1 file signed |
| `ogxm_free` | `(void* ptr)` | Free any buffer returned above |

All returned buffers are heap-allocated in WASM and **must** be released with
`ogxm_free`. The signing payload is only the canonical message — the actual
Ed25519 sign/verify lives in your code, with your keys.

The JSON shape is documented in [`../docs/OGXM_JSON_SPEC.md`](../docs/OGXM_JSON_SPEC.md);
the binary layout in [`../docs/OGXM_FORMAT_SPEC.md`](../docs/OGXM_FORMAT_SPEC.md).
