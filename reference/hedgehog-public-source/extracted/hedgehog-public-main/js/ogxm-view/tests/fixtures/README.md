# ogxm-view test fixtures

Never edit a fixture by hand to make a test pass; regenerate it from its
source. Each `opengammon_*` file is the OGXM codec's JSON projection
(`binary_to_json`, codec 2.3.0) of a Combined file: a match with its analysis
grafted on. One string is changed from what the codec wrote: each block's
`engine_build`, which names the analysing program and its version, reads
`external:<version>` here. A file OpenGammon writes keeps the program's own name
there, and says `"producer": "external"`; these fixtures predate that field and
have no `producer`. No view function reads either key.

| File | What it is |
|---|---|
| `opengammon_played3.json` | OpenGammon's graft fixture `played3`: a 3-point match played out, 75 plies, one double and take. Its block is a 2-ply analysis stored in MWC (`cubeful_match`) with `emg_anchors` on every decision |
| `opengammon_resign.json` | `resign`: a game ended by a resignation after two rolls |
| `opengammon_forfeit.json` | `forfeit`: a dropped double, then a game lost on time on a roll nobody played (`unplayed_roll`) |
| `opengammon_money.json` | `money`: a money session of three games in money equity (`cubeful`), no anchors |
| `opengammon_forfeit_two_blocks.json` | `forfeit` with a second, partial block at `3ply` covering every third ply (`coverage`), written through the codec, for the block picker |

The four OpenGammon files come from its backend test suite
(`tests/test_ogxm_graft.py`, `grafted(name)`), which grafts a recorded 2-ply
analysis of each simulated match onto the match record.

Two fixtures are shared with the server, which asserts the same numbers from
the same file, and are links to `app/frontend/shared/` in Hedgehog's tree (real
files in the public mirror):

| File | What it is |
|---|---|
| `analysis-parity-fixture.json` | one analysed match and the per-seat counts, ER, DQI and XR every implementation must produce from it; each ply's `_why` says what it pins |
| `error-ladder-fixture.json` | the default ladder probed at every boundary, with each loss's band and DQI score |
