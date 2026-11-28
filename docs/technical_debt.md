# Technical Debt & Phase 2–3 Engineering Notes

1. **Cubeful vs. Cubeless Equity:**
   - `RankedMoveEval` explicitly separates `equity_kind` (`"Cubeful"` | `"Cubeless"`), `engine_equity` (reported directly by the engine), and `cubeless_equity` (computed from the 5-element `ProbabilityVector`).
   - Neither is ever substituted for the other in the UI or PR calculations.

2. **GNU Backgammon 6-Value Mapping & 0-Based Ply:**
   - `Win` -> `p0_win`, `Wg` -> `p1_win_gammon`, `Wbg` -> `p2_win_bg`, `Lose = 1 - p0_win`, `Lg` -> `p3_lose_gammon`, `Lbg` -> `p4_lose_bg`.
   - `ProbabilityVector::validate()` enforces `0 <= p2 <= p1 <= p0 <= 1` and `0 <= p4 <= p3 <= 1 - p0 <= 1` with `0.002` rounding tolerance for 3-decimal text outputs.
   - GnuBG `0-ply` = static evaluation (0-roll lookahead); GnuBG `1-ply` = 1-roll lookahead; GnuBG `2-ply` = 2-roll lookahead. UI labels explicitly display `GnuBG N-ply (N-roll lookahead)`.

3. **PR Calculation Status (Provisional):**
   - Phase 3 implements the deterministic PR, Checker PR, Cube PR, and EMG conversion formulas from `engine_technical_specification.md` backed by the active engine adapter.
   - Marked **Provisional** until calibrated against a large XG2 reference match corpus in Phase 5.

4. **GNU Backgammon Distribution (GPLv3):**
   - Integrated strictly via External Process (`gnubg -t -q`) with zero static/dynamic linking.
   - Installer/distribution packaging of optional GnuBG binary must comply with GPLv3 separate-program & source-offer requirements before release.
