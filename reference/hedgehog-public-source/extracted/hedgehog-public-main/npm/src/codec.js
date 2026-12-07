// OGXM bytes to and from the JSON projection, and the v2 rules over a document.
//
// Every rule runs in libogxm: this module marshals bytes and names errors, and
// holds no second copy of the format. The JSON projection (OGXM_JSON_SPEC.md)
// is a view for programs, not an interchange format; the binary is the file.
// The Python package's codec.py is this module's twin, name for name.
import { lib, heapBytes, heapJson, heapUtf8, withOutBuffer, outU32, utf8, ruleName } from './lib.js';

const MAGIC = [0x4f, 0x47, 0x58, 0x4d];  // "OGXM"

// ogxm::IOResult (src/match/ogxm_io.hpp): -7 (a malformed field) and -15 (a
// limit) want different fixes, so a bare code is not enough.
const IO_RESULT_NAMES = {
    [-1]: 'file not found',
    [-2]: 'read error',
    [-3]: 'invalid magic',
    [-4]: 'version mismatch',
    [-6]: 'checksum mismatch',
    [-7]: 'corrupt data',
    [-9]: 'write error',
    [-10]: 'file too large',
    [-11]: 'invalid chunk',
    [-12]: 'missing chunk',
    [-14]: 'size mismatch',
    [-15]: 'security limit exceeded',
    [-16]: 'not representable in OGXM v1',
};

const ioName = (code) => IO_RESULT_NAMES[code] ?? 'unknown error';

/** The codec refused a conversion; `code` is its IOResult. */
export class OgxmError extends Error {
    constructor(fn, code) {
        super(`${fn} failed: ${ioName(code)} (code ${code})`);
        this.name = 'OgxmError';
        this.code = code;
    }
}

/**
 * A file the v1 ingest path will not write as v2; `rule` names why: the v2
 * rule the file broke ("resign", "turn", ...), or "v1 reader" when the frozen
 * v1 reader refused the bytes themselves.
 */
export class ConversionRefused extends OgxmError {
    constructor(code, rule) {
        super('ogxm_v1_to_v2', code);
        this.name = 'ConversionRefused';
        this.message = `ogxm_v1_to_v2 refused: ${rule} (${ioName(code)}, code ${code})`;
        this.rule = rule;
    }
}

/** Whether `data` starts with the OGXM magic. */
export function isOgxmBinary(data) {
    return data.length >= 4 && MAGIC.every((b, i) => data[i] === b);
}

/** An OGXM JSON document (an object or its text) as OGXM bytes. */
export function jsonToBinary(doc) {
    const [json, len] = heapJson(doc);
    try {
        const [rc, out] = withOutBuffer((o, n) => lib._ogxm_json_to_binary(json, len, o, n));
        if (rc !== 0) throw new OgxmError('ogxm_json_to_binary', rc);
        return out;
    } finally {
        lib._free(json);
    }
}

/** OGXM bytes as their JSON projection, every ply's ogid_before/ogid_after replayed. */
export function binaryToJson(data) {
    const buf = heapBytes(data);
    try {
        const [rc, out] = withOutBuffer((o, n) => lib._ogxm_binary_to_json(buf, data.length, o, n));
        if (rc !== 0) throw new OgxmError('ogxm_binary_to_json', rc);
        return JSON.parse(utf8(out));
    } finally {
        lib._free(buf);
    }
}

/** OGXM bytes of either major version as v2 bytes; v2 bytes convert to themselves. */
export function v1ToV2(data) {
    const buf = heapBytes(data);
    const [rulePtr, rule] = outU32();
    try {
        const [rc, out] = withOutBuffer((o, n) => lib._ogxm_v1_to_v2(buf, data.length, o, n, rulePtr));
        if (rc !== 0) throw new ConversionRefused(rc, rule() ? ruleName(rule()) : 'v1 reader');
        return out;
    } finally {
        lib._free(buf);
        lib._free(rulePtr);
    }
}

/** The v2 rule a JSON document breaks, or null when the v2 writer would write it. */
export function v2Problem(doc) {
    const [json, len] = heapJson(doc);
    try {
        const rule = lib._ogxm_v2_check_json(json, len);
        if (rule === 0) return null;
        return rule < 0 ? 'invalid argument' : ruleName(rule);
    } finally {
        lib._free(json);
    }
}

/** Whether `name` is a v2 field name, which an ANNO key may not be (spec 8.4.2). */
export function isFieldName(name) {
    const [ptr] = heapUtf8(name);
    try {
        return lib._ogxm_v2_is_field_name(ptr) !== 0;
    } finally {
        lib._free(ptr);
    }
}

/** The newest OGXM major version this codec reads. */
export function readerMajor() {
    return lib._ogxm_reader_major();
}

/** The codec's release, major.minor.patch: the mirror's ogxm-v tag. */
export function libraryVersion() {
    return lib.UTF8ToString(lib._ogxm_version());
}
