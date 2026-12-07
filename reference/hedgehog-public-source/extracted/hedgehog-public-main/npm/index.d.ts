// OGXM, the backgammon match format: codec, streams and signature checks.

/** An OGXM JSON document (OGXM_JSON_SPEC.md). */
export type OgxmDocument = Record<string, unknown>;

/** The codec refused a conversion; `code` is its IOResult. */
export class OgxmError extends Error {
    code: number;
}

/** A file the v1 ingest path will not write as v2; `rule` names why. */
export class ConversionRefused extends OgxmError {
    rule: string;
}

export function isOgxmBinary(data: Uint8Array): boolean;
export function jsonToBinary(doc: OgxmDocument | string): Uint8Array;
export function binaryToJson(data: Uint8Array): OgxmDocument;
export function v1ToV2(data: Uint8Array): Uint8Array;
export function v2Problem(doc: OgxmDocument | string): string | null;
export function isFieldName(name: string): boolean;
export function readerMajor(): number;
export function libraryVersion(): string;

export class StreamError extends Error {
    offset: number;
}
export class StreamCorrupt extends StreamError {
    rule: string;
}
export class StreamTruncated extends StreamError {
    length: number;
}

export type StreamSource =
    | Uint8Array
    | ArrayBuffer
    | ReadableStream<Uint8Array>
    | AsyncIterable<Uint8Array>;

export interface IterStreamOptions {
    strict?: boolean;
    onSkip?: ((offset: number, length: number) => void) | null;
}

export function iterStream(source: StreamSource, options?: IterStreamOptions): AsyncGenerator<Uint8Array>;
export function verify(data: Uint8Array): { rule: string | null; checksummed: boolean };
export function matchDigest(data: Uint8Array): Uint8Array;
export function checkStreamMember(member: Uint8Array): void;
export class StreamWriter<R = unknown> {
    constructor(write: (member: Uint8Array) => R);
    write(member: Uint8Array): R;
}

export function analysisPayload(doc: OgxmDocument, index: number, options?: { v2?: boolean }): Uint8Array;
export function matchPayload(doc: OgxmDocument, index: number): Uint8Array;
export function v1Payload(data: Uint8Array, index: number): Uint8Array;
export function analysisBlocks(doc: OgxmDocument): Record<string, unknown>[];
export function verifyAnalysis(data: Uint8Array, index?: number, keys?: Iterable<Uint8Array> | null): Promise<boolean>;
export function verifyMatch(data: Uint8Array, index?: number, keys?: Iterable<Uint8Array> | null): Promise<boolean>;
