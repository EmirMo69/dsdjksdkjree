# ogxm-view

The view layer over the OGXM JSON projection: what an analysis page needs to
draw a match, computed from the document the OGXM codec's `binary_to_json`
(or the WASM build's `ogxm_parse`) returns. Plain ES modules with no
dependencies: no framework, no DOM, no store. A site keeps its own board and
components and reads this model.

It ships with the codec at each `ogxm-vX.Y.Z` tag, so one pinned tag gives a
reader the wheel, the WASM codec and the view logic that agree with each other.
Its exports stay backward compatible within a codec major.

## Use

```js
import { analysisView, matchStats, clockSeries } from './ogxm-view/index.js';

const doc = JSON.parse(ogxmJson);                 // a Combined document
const view = analysisView(doc, { ladder: MY_LADDER });
const stats = matchStats(doc, { ladder: MY_LADDER });
const clock = clockSeries(doc);
```

Every function takes the codec's JSON as it comes. Every equity and loss it
returns is EMG: a match analysis stored in MWC is converted over each
decision's `emg_anchors`.

## API

| Module | What it gives |
|---|---|
| `view.js` | `analysisView(doc, { ladder, block })`: per ply the seat, the positions before and after, the dice, the move as notation, the cube value, the checker alternatives and the cube triple, the loss and its mark; per game the opening score and the result; the analysis blocks, opening on the deepest. `analysisBlocks`, `highestBlock`, `plyDecisions` |
| `stats.js` | `matchStats(doc, { ladder, classification, resignInXr, decisionsOf })`: per seat the decisions, the equity lost, ER, DQI, XR, the mark tallies and think time |
| `clock.js` | `thinkTimes(doc)`, and `clockSeries(doc)`: each seat's remaining reserve after every ply, replayed under the file's clock rule (spec 8.2.1), or a generic delay and increment flagged approximate |
| `ladder.js` | `DEFAULT_LADDER` and `classifyError(loss, ladder)`; the DQI score, percentage and rating; the XR decision rules and `computeXr` |
| `notation.js` | moves to notation and back, compaction, a move's identity key, hops in absolute pips, an OGID as a signed board |
| `plies.js` | what an action is, whose decision a ply holds, a ply's notation, `ply_ref` addressing, unplayed rolls |
| `score.js` | the Crawford game, points capped at what the winner needed, the score walk over the games |
| `units.js` | EMG over `emg_anchors`, and the unit a number is shown in |
| `cube.js` | the cube triple and the verdicts and losses read from it |
| `move-rows.js` | one row shape and one equity accessor for a ranked move list, and where a shortlist's estimates begin |
| `ply-convention.js` | engine plies as a player reads them (one above the engine's count) |
| `schema.js` | the format's action ids, dice table and enum names, generated from the schema |

**Thresholds are the caller's.** `classifyError`, `analysisView` and
`matchStats` take a ladder: an array of `{ threshold, key, ... }`, worst first.
`DEFAULT_LADDER` is exported for a site that wants it. The `classification` a
writer stored in the file is that writer's ladder, so marks are not read from
it unless `matchStats` is asked to (`classification: 'stored'`).

## Tests

```bash
node --test js/ogxm-view/tests/*.test.mjs
```

The fixtures in `tests/fixtures/` are Combined documents written by OpenGammon
and the parity fixtures the analysis statistics are held to; their README says
where each comes from.

## License

MIT, as the rest of this repository.
