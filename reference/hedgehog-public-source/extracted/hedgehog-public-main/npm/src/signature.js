// Checking the Ed25519 signatures an OGXM file carries (spec 8).
//
// An analysis block's SIGN vouches for one block's evaluations bound to the
// match's moves; an MSIG vouches for the match itself. The bytes each covers
// come from libogxm (the signing payload functions), so this module only runs
// the Ed25519 check, through WebCrypto (node 20+, every current browser). The
// Python package's signature.py is its twin.
//
// A verifier trusts a key, not a file: pass the publisher's keys for the
// purpose being checked (HedgeHog lists them at /api/v1/analysis/signing-keys,
// each with its purpose). Without `keys` any well-formed signature over the
// right bytes passes, which proves integrity and nothing about who signed.
import { lib, heapBytes, heapJson, withOutBuffer } from './lib.js';
import { binaryToJson } from './codec.js';

function callPayload(fn, ptr, len, index) {
    const [rc, out] = withOutBuffer((o, n) => lib[`_${fn}`](ptr, len, index, o, n));
    if (rc !== 0) throw new Error(`${fn} failed (code ${rc})`);
    return out;
}

function jsonPayload(fn, doc, index) {
    const [json, len] = heapJson(doc);
    try {
        return callPayload(fn, json, len, index);
    } finally {
        lib._free(json);
    }
}

/** The bytes analysis block `index` of an OGXM JSON document signs (spec 8.1.1). */
export function analysisPayload(doc, index, { v2 = true } = {}) {
    return jsonPayload(v2 ? 'ogxm_analysis_signing_payload' : 'ogxm_signing_payload', doc, index);
}

/** The bytes match_signatures[index] signs (spec 8.6). */
export function matchPayload(doc, index) {
    return jsonPayload('ogxm_match_signing_payload', doc, index);
}

/**
 * The payload of a v1 file's analysis block, from its own bytes: the only input
 * a v1 signature verifies against, the JSON projection not being an identity
 * on v1.
 */
export function v1Payload(data, index) {
    const buf = heapBytes(data);
    try {
        return callPayload('ogxm_v1_signing_payload', buf, data.length, index);
    } finally {
        lib._free(buf);
    }
}

/** A JSON document's analysis info objects, in file order. */
export function analysisBlocks(doc) {
    if (Array.isArray(doc.analyses_info)) return doc.analyses_info;
    const info = doc.analysis_info;
    return info && typeof info === 'object' ? [info] : [];
}

const fromBase64 = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
const sameBytes = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);

async function ed25519Verify(key, sig, data) {
    try {
        const pub = await crypto.subtle.importKey('raw', key, { name: 'Ed25519' }, false, ['verify']);
        return await crypto.subtle.verify({ name: 'Ed25519' }, pub, sig, data);
    } catch {
        return false;
    }
}

/**
 * Whether signature object `sig` is valid over payload() and by a key in
 * `keys` (Uint8Arrays of raw public keys). payload is called only once the
 * signature is well formed. Never throws.
 */
export async function check(sig, payload, keys = null) {
    if (!sig || typeof sig !== 'object' || !sig.signature) return false;
    let candidates, rawSig, data;
    try {
        const trusted = keys === null ? null : [...keys];
        if (sig.public_key) {
            const key = fromBase64(sig.public_key);
            if (trusted !== null && !trusted.some((k) => sameBytes(k, key))) return false;
            candidates = [key];
        } else {
            candidates = trusted ?? [];
        }
        rawSig = fromBase64(sig.signature);
        data = payload();
    } catch {
        return false;
    }
    for (const key of candidates) {
        if (await ed25519Verify(key, rawSig, data)) return true;
    }
    return false;
}

function decode(data) {
    try {
        return binaryToJson(data);
    } catch {
        return null;
    }
}

/** Whether analysis block `index` of an OGXM file carries a valid, trusted signature. */
export async function verifyAnalysis(data, index = 0, keys = null) {
    const doc = decode(data);
    if (!doc) return false;
    const blocks = analysisBlocks(doc);
    if (index >= blocks.length) return false;
    const v1 = (data[4] | (data[5] << 8)) === 1;
    return check(blocks[index].signature,
                 () => (v1 ? v1Payload(data, index) : analysisPayload(doc, index)), keys);
}

/** Whether match_signatures[index] of an OGXM v2 file is valid and trusted. */
export async function verifyMatch(data, index = 0, keys = null) {
    const doc = decode(data);
    if (!doc) return false;
    const sigs = doc.match_signatures;
    if (!Array.isArray(sigs) || index >= sigs.length) return false;
    return check(sigs[index], () => matchPayload(doc, index), keys);
}
