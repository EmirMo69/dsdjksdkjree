// Loading libogxm (`#libogxm`, the web or node build of build.sh) and moving
// bytes across its C ABI, src/match/ogxm_bindings.cpp. The module is
// instantiated once, at import, so every exported function is synchronous.
//
// The wasm heap can grow during any call, which replaces the HEAPU8 view, so
// the views are read off the module at each use and never kept.
import createLibogxm from '#libogxm';

export const lib = await createLibogxm();

const encoder = new TextEncoder();
const decoder = new TextDecoder();

/** Copy `bytes` into the wasm heap; the caller frees the pointer. */
export function heapBytes(bytes) {
    const ptr = lib._malloc(Math.max(bytes.length, 1));
    lib.HEAPU8.set(bytes, ptr);
    return ptr;
}

/** A JSON document (an object or its text) as UTF-8 in the heap: [ptr, length]. */
export function heapJson(doc) {
    const text = typeof doc === 'string' ? doc : JSON.stringify(doc);
    return heapUtf8(text);
}

/** `text` as NUL-terminated UTF-8 in the heap: [ptr, length without the NUL]. */
export function heapUtf8(text) {
    const raw = encoder.encode(text);
    const ptr = lib._malloc(raw.length + 1);
    lib.HEAPU8.set(raw, ptr);
    lib.HEAPU8[ptr + raw.length] = 0;
    return [ptr, raw.length];
}

/**
 * Run `fn(outPtrPtr, outLenPtr)`, a codec call that hands back a malloc'd buffer
 * and its length, and return [its return code, a copy of the buffer or null].
 * The buffer is freed with ogxm_bindings_free, as the ABI requires.
 */
export function withOutBuffer(fn) {
    const slots = lib._malloc(8);
    lib.HEAPU32[slots >> 2] = 0;
    lib.HEAPU32[(slots >> 2) + 1] = 0;
    try {
        const rc = fn(slots, slots + 4);
        const out = lib.HEAPU32[slots >> 2];
        const len = lib.HEAPU32[(slots >> 2) + 1];
        const bytes = out ? lib.HEAPU8.slice(out, out + len) : null;
        if (out) lib._ogxm_bindings_free(out);
        return [rc, bytes];
    } finally {
        lib._free(slots);
    }
}

/** A heap uint32 slot for an out-parameter: [ptr, read()]; the caller frees ptr. */
export function outU32() {
    const ptr = lib._malloc(4);
    lib.HEAPU32[ptr >> 2] = 0;
    return [ptr, () => lib.HEAPU32[ptr >> 2]];
}

export const utf8 = (bytes) => decoder.decode(bytes);

/** The spec's name for a v2 rule number ("csum", "turn", ...). */
export function ruleName(rule) {
    return lib.UTF8ToString(lib._ogxm_v2_rule_name(rule));
}
