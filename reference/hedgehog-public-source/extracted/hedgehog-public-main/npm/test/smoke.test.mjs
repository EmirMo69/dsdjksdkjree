// The package with nothing but itself: a three-ply match written, read back
// and written again, the version, and a refusal. What the mirror's release job
// runs before publishing, where the golden corpus does not exist.
//
// Run:  cd npm && npm test
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

import * as ogxm from '../src/index.js';

// White opens 31, Black replies 66, White plays 21. `color` is the side number
// (1 White, 0 Black) and `action_id` the roll (spec 9.14).
const DOC = {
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

test('the package is the codec it names', () => {
    const pkg = JSON.parse(readFileSync(new URL('../package.json', import.meta.url), 'utf8'));
    assert.equal(ogxm.libraryVersion(), pkg.version);
    assert.ok(ogxm.libraryVersion().startsWith(`${ogxm.readerMajor()}.`));
});

test('a match round trips through the binary', async () => {
    const bin = ogxm.jsonToBinary(DOC);
    assert.ok(ogxm.isOgxmBinary(bin));
    const doc = ogxm.binaryToJson(bin);
    assert.equal(doc.player_white, 'Alice');
    assert.equal(doc.games[0].plies.length, 3);
    assert.ok(doc.games[0].plies[2].ogid_after, 'every position is replayed');
    assert.equal(ogxm.v2Problem(doc), null);
    assert.deepEqual(ogxm.jsonToBinary(doc), bin);

    const { got, error } = await (async () => {
        const out = [];
        try {
            for await (const m of ogxm.iterStream(new Uint8Array([...bin, ...bin]))) out.push(m);
            return { got: out, error: null };
        } catch (e) {
            return { got: out, error: e };
        }
    })();
    const { checksummed } = ogxm.verify(bin);
    // Without CSUM a member is still framed and valid, so a stream of two reads.
    assert.equal(error, null, `${error}`);
    assert.equal(got.length, 2);
    assert.equal(typeof checksummed, 'boolean');
    assert.equal(ogxm.matchDigest(bin).length, 32);
});

test('a document that breaks a rule is refused with its name', () => {
    const bad = structuredClone(DOC);
    bad.country = 'nl';
    assert.ok(ogxm.v2Problem(bad));
    assert.throws(() => ogxm.jsonToBinary(bad), ogxm.OgxmError);
    assert.throws(() => ogxm.binaryToJson(new Uint8Array(40)), ogxm.OgxmError);
    assert.ok(ogxm.isFieldName('event'));
    assert.ok(!ogxm.isFieldName('x-event'));
});
