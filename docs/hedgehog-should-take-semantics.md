# HedgeHog `shouldTake` semantics (FOX v1.0 WASM)

## Test setup

This is measured in real Chromium through the bundled HedgeHog worker/WASM and bundled FOX v1.0 model. Positions are extracted from the real match fixture `tests/fixtures/hedgehog/analysis.ogxm`; none are hand-invented.

For every position, the test runs the original view and a true mirrored view (swap player checker fields, reflect each point, swap last-mover/turn and scores). The mirrored result must agree within (10^{-5}).

Cube inputs are explicitly pre-double and from the taker's perspective:

- `cubeValue = 1`
- `cubeOwner = "center"`
- Money: `matchLength = 0`
- Match: 7-point match, 0–0, not Crawford

## Meaning established

- `shouldTake` is evaluated from the doubled player's perspective; that player is on roll in the supplied OGID.
- In Money, `winProb` is the taker's chance to win the game. It exactly matches HedgeHog's `evaluate(ogid).win` in the measured positions.
- In Match, `winProb` is the taker's match-winning chance (MWC), not the probability of winning this game. The score therefore changes its meaning/currency.
- `takePoint` is the threshold from the taker's perspective: the minimum chance needed for Take to be at least as good as Pass. It is not the doubler's cash point.
- Gammons are included. In the real fixture, the balanced position has 8.1436% gammon losses against the taker and a 25.2371% Money take point; the gammon-heavy position has 56.8004% gammon losses and a 38.0073% Money take point. The 7-point Match take point also rises from 25.6457% to 37.6141%.

## Measured positions

Percentages are shown as percentages; equity remains in points/normalized engine equity. The table gives the original orientation. The browser test also checks the mirrored orientation.

| Real fixture position | Taker game win (Money winProb) | Taker gammon loss | Money takePoint | Money equity | 7pt Match MWC (winProb) | Match takePoint | Match equity | shouldTake Money / Match |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| Doubler far ahead | 0.0045% | 86.1714% | 42.5323% | -1.8616687 | 38.2177% | 41.8603% | -1.8766643 | Pass / Pass |
| Balanced | 49.8715% | 8.1436% | 25.2371% | -0.0179857 | 49.8852% | 25.6457% | -0.0182897 | Take / Take |
| Gammon-heavy against taker | 23.0355% | 56.8004% | 38.0073% | -1.0691381 | 43.2262% | 37.6141% | -1.0789187 | Pass / Pass |

Additional observed gammon-loss probabilities are 0.2539% backgammon losses in the balanced position and 0.6138% in the gammon-heavy position. The far-ahead position also has 0.0045% backgammon loss.

## UI consequence

For a Money game, the card's `Win probability` must display `winProb` as the taker's game-winning chance. For Match play, it must display `winProb` as the taker's match-winning chance (MWC); label it `Match win probability` to avoid presenting MWC as a game-win chance. `Take point` is always the taker's threshold. Do not invert either percentage and do not display the doubler's cash point.

## Persistent regression

`scripts/cube-should-take-smoke.mjs` runs this test in Chromium, asserts the recorded numerical results, checks all four outputs (`shouldTake`, `takePoint`, `winProb`, `equity`) in Money and Match, validates the mirrored position, and checks that the gammon-heavy position raises the take point.
