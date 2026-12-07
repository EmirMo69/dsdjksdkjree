// OGXM streams (.ogxms): many OGXM v2 files back to back, spec 2.6.
//
// Every rule runs in libogxm (src/match/ogxm2_stream.cpp): this module buffers
// bytes from a source and asks the codec to frame, verify and resync, so it
// holds no second copy of the framing. The Python package's stream.py is its
// twin.
//
// iterStream reads a Uint8Array, an ArrayBuffer, a ReadableStream (a fetch
// body, a DecompressionStream's output) or any async iterable of byte chunks (a
// node stream), and yields each member's bytes. A truncated tail (S4) throws
// StreamTruncated after every complete member has been yielded, so a cancelled
// download still reads. A corrupt member throws StreamCorrupt under `strict`;
// otherwise the reader resumes at the next member that verifies with a checksum
// (S5) and reports the skipped range to `onSkip`.
import { lib, heapBytes, outU32, ruleName } from './lib.js';

const HEADER = 16;
const CHUNK = 1 << 16;
const OK = 0, NEED_MORE = 1;

/** A stream that did not read cleanly, at byte `offset`. */
export class StreamError extends Error {
    constructor(message, offset) {
        super(`${message} at offset ${offset}`);
        this.name = 'StreamError';
        this.offset = offset;
    }
}

/** A member that is not framed or fails validation; `rule` names why. */
export class StreamCorrupt extends StreamError {
    constructor(offset, rule) {
        super(`invalid member (${rule})`, offset);
        this.name = 'StreamCorrupt';
        this.rule = rule;
    }
}

/** The stream ends inside a member: `length` trailing bytes are incomplete. */
export class StreamTruncated extends StreamError {
    constructor(offset, length) {
        super(`truncated: ${length} trailing bytes`, offset);
        this.name = 'StreamTruncated';
        this.length = length;
    }
}

function withHeap(data, fn) {
    const buf = heapBytes(data);
    try {
        return fn(buf);
    } finally {
        lib._free(buf);
    }
}

function frame(data) {
    const [sizePtr, size] = outU32();
    try {
        const rc = withHeap(data, (buf) => lib._ogxm_stream_next(buf, data.length, sizePtr));
        return [rc, size()];
    } finally {
        lib._free(sizePtr);
    }
}

function resync(data, start) {
    const [atPtr, at] = outU32();
    try {
        const rc = withHeap(data, (buf) => lib._ogxm_stream_resync(buf, data.length, start, atPtr));
        return [rc, at()];
    } finally {
        lib._free(atPtr);
    }
}

/** { rule: the v2 rule `data` breaks or null, checksummed: whether a known CSUM verified }. */
export function verify(data) {
    const [flagPtr, flag] = outU32();
    try {
        const rule = withHeap(data, (buf) => lib._ogxm_v2_verify(buf, data.length, flagPtr));
        return { rule: rule ? ruleName(rule) : null, checksummed: flag() !== 0 };
    } finally {
        lib._free(flagPtr);
    }
}

/**
 * The 32 bytes a v2 file joins its match by (S2): the match_digest of its own
 * MTCH and GAME (spec 6.1), or, for an Analysis-shape file, the digest its
 * analysis is bound to.
 */
export function matchDigest(data) {
    const out = lib._malloc(32);
    try {
        const rule = withHeap(data, (buf) => lib._ogxm_match_digest(buf, data.length, out));
        if (rule) throw new Error(`not a valid OGXM v2 file (${ruleName(rule)})`);
        return lib.HEAPU8.slice(out, out + 32);
    } finally {
        lib._free(out);
    }
}

const le32 = (a, at) => (a[at] | (a[at + 1] << 8) | (a[at + 2] << 16) | (a[at + 3] << 24)) >>> 0;

/** The source's chunks, as an async iterator of Uint8Array. */
async function* chunksOf(source) {
    if (source instanceof Uint8Array) {
        yield source;
    } else if (source instanceof ArrayBuffer) {
        yield new Uint8Array(source);
    } else if (typeof source?.getReader === 'function') {
        const reader = source.getReader();
        try {
            for (;;) {
                const { done, value } = await reader.read();
                if (done) return;
                yield value;
            }
        } finally {
            reader.releaseLock();
        }
    } else {
        for await (const chunk of source) yield chunk instanceof Uint8Array ? chunk : new Uint8Array(chunk);
    }
}

/** The unread bytes of a source, refilled on demand. */
class Buffer {
    constructor(source) {
        this.chunks = chunksOf(source);
        this.buf = new Uint8Array(0);
        this.pos = 0;
        this.base = 0;  // stream offset of buf[0]
        this.eof = false;
    }

    get avail() { return this.buf.length - this.pos; }
    get offset() { return this.base + this.pos; }
    view() { return this.buf.subarray(this.pos); }

    async fill(want) {
        while (this.avail < want && !this.eof) {
            const { done, value } = await this.chunks.next();
            if (done) {
                this.eof = true;
                break;
            }
            const rest = this.buf.subarray(this.pos);
            const next = new Uint8Array(rest.length + value.length);
            next.set(rest);
            next.set(value, rest.length);
            this.base += this.pos;
            this.buf = next;
            this.pos = 0;
        }
        return this.avail >= want;
    }

    /** Bytes past `pos` the candidate at `at` needs before it can be framed. */
    need(at) {
        const have = this.avail - at;
        return at + (have < HEADER ? HEADER : le32(this.buf, this.pos + at + 12));
    }

    take(n) {
        const out = this.buf.slice(this.pos, this.pos + n);
        this.pos += n;
        return out;
    }
}

/** S5: advance to the next verified member; returns the skipped [offset, length]. */
async function skipToCandidate(b) {
    const start = b.offset;
    let dropped = 0, from = 1;  // the failed member's own magic is not a candidate
    for (;;) {
        const [rc, at] = resync(b.view(), from);
        if (rc === OK) {
            b.pos += at;
            return [start, dropped + at];
        }
        if (rc === NEED_MORE) {
            if (!(await b.fill(b.need(at)))) from = at + 1;
            continue;
        }
        // No candidate before `at`: release those bytes.
        b.pos += at;
        dropped += at;
        from = 0;
        if (b.eof) {
            dropped += b.avail;
            b.pos = b.buf.length;
            return [start, dropped];
        }
        await b.fill(b.avail + CHUNK);
    }
}

/**
 * Each valid member of the stream read from `source`, in order.
 *
 * Throws StreamTruncated after the last complete member when the stream ends
 * inside one, and StreamCorrupt at a corrupt member under `strict`. Without
 * `strict` it calls onSkip(offset, length) for every range it skips and carries
 * on.
 */
export async function* iterStream(source, { strict = true, onSkip = null } = {}) {
    const b = new Buffer(source);
    for (;;) {
        await b.fill(HEADER);
        if (b.avail === 0) return;
        // Only the member's own bytes cross into the heap: a whole file handed
        // over as one buffer would otherwise be copied once per member.
        const [rc, size] = frame(b.view().subarray(0, b.need(0)));
        let rule = 'framing';
        if (rc === NEED_MORE) {
            if (await b.fill(b.need(0))) continue;
            // A verified member further on means this file_size is corrupt, not cut short.
            if (strict || resync(b.view(), 1)[0] !== OK) throw new StreamTruncated(b.offset, b.avail);
            rule = 'file size';
        } else if (rc === OK) {
            rule = verify(b.buf.subarray(b.pos, b.pos + size)).rule;
            if (rule === null) {
                yield b.take(size);
                continue;
            }
        }
        if (strict) throw new StreamCorrupt(b.offset, rule);
        const [offset, length] = await skipToCandidate(b);
        if (onSkip) onSkip(offset, length);
    }
}

/**
 * Throws unless `member` is one OGXM v2 file a stream reader can trust (S1,
 * S3): framed, valid and carrying CSUM. What a writer checks before appending.
 */
export function checkStreamMember(member) {
    const [rc, size] = frame(member);
    if (rc !== OK || size !== member.length) throw new Error('not a single OGXM v2 file');
    const { rule, checksummed } = verify(member);
    if (rule) throw new Error(`not a valid OGXM v2 file (${rule})`);
    if (!checksummed) throw new Error('a stream member must carry CSUM (spec 2.6, S3)');
}

/** Appends members to a stream through `write(bytes)`, refusing any a reader could not trust. */
export class StreamWriter {
    constructor(write) {
        this.sink = write;
    }

    write(member) {
        checkStreamMember(member);
        return this.sink(member);
    }
}
