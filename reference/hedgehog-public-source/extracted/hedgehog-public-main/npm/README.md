# @ogxm/codec

The JavaScript package for **OGXM**, the backgammon match format: read and write
`.ogxm` files, read `.ogxms` streams (many matches in one file, as match
databases publish them), and check the signatures a file carries.

The package is `libogxm`, the reference codec, compiled to WebAssembly, with a
thin layer over it. Every rule of the format runs in that one codec, so a file
this package accepts is a file every OGXM reader accepts. The Python package
[`ogxm`](https://pypi.org/project/ogxm/) is the same codec natively, with the
same functions under snake_case names, and both ship from one release tag.

```bash
npm install @ogxm/codec
```

ESM only, no dependencies. It runs in Node 20+ and in every current browser,
and the WebAssembly is embedded in the module, so no bundler or loader
configuration is needed.

## Files

```js
import { readFile } from 'node:fs/promises';
import { binaryToJson, jsonToBinary, v2Problem } from '@ogxm/codec';

const data = new Uint8Array(await readFile('match.ogxm'));
const doc = binaryToJson(data);   // the JSON projection (OGXM_JSON_SPEC.md)
console.log(doc.player_white, doc.player_black, doc.event);

v2Problem(doc);                   // null, or the name of the rule a document breaks
jsonToBinary(doc);                // the same bytes back
```

The JSON projection is a view for programs. The binary file is the interchange
format: store and exchange that.

## Streams

A stream is complete OGXM files back to back. A truncated download still reads:
every complete match comes out before `StreamTruncated` is thrown.

```js
import { iterStream, binaryToJson } from '@ogxm/codec';

const res = await fetch('https://example.org/matches-2026-09.ogxms');
for await (const member of iterStream(res.body)) {
    const doc = binaryToJson(member);
}
```

`iterStream` takes a `Uint8Array`, an `ArrayBuffer`, a `ReadableStream` (a fetch
body, a `DecompressionStream`'s output) or any async iterable of chunks (a Node
stream). `iterStream(source, { strict: false, onSkip })` skips a corrupt member
and resumes at the next one that verifies. `matchDigest(member)` is the key an
Analysis-shape file joins its match by. `new StreamWriter(write).write(member)`
passes a member to `write`, refusing one without a checksum.

## Signatures

An analysis carries an Ed25519 signature over its evaluations, and a match can
carry one over its moves. The checks use WebCrypto:

```js
import { verifyAnalysis, verifyMatch } from '@ogxm/codec';

await verifyAnalysis(data, 0, publisherKeys);   // block 0, signed by a trusted key
await verifyMatch(data, 0, publisherKeys);
```

A verifier trusts a key, not a file: pass the publisher's raw public keys
(`Uint8Array`s). Without them any well-formed signature over the right bytes
passes, which proves integrity and nothing about who signed.

## Versions

The package version is the codec's release: `libraryVersion()` names it, and
`readerMajor()` is the newest OGXM major the codec reads.

## License

MIT. The format specifications are CC BY 4.0.
