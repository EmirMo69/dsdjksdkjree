# Technical Debt & Phase 2–3 Engineering Notes

1. **Cubeful vs. Cubeless Equity:**
   - `RankedMoveEval` explicitly separates `equity_kind` (`"Cubeful"` | `"Cubeless"`), `engine_equity` (reported directly by the engine), and `cubeless_equity` (computed from the 5-element `ProbabilityVector`).
   - Neither is ever substituted for the other in the UI or PR calculations.

2. **GNU Backgammon 6-Value Mapping & 0-Based Ply:**
   - `Win` -> `p0_win`, `Wg` -> `p1_win_gammon`, `Wbg` -> `p2_win_bg`, `Lose = 1 - p0_win`, `Lg` -> `p3_lose_gammon`, `Lbg` -> `p4_lose_bg`.
   - `ProbabilityVector::validate()` enforces `0 <= p2 <= p1 <= p0 <= 1` and `0 <= p4 <= p3 <= 1 - p0 <= 1` with `0.002` rounding tolerance for 3-decimal text outputs.
   - GnuBG `0-ply` = static evaluation (0-roll lookahead); GnuBG `1-ply` = 1-roll lookahead; GnuBG `2-ply` = 2-roll lookahead. UI labels explicitly display `GnuBG N-ply (N-roll lookahead)`.

3. **PR Calculation Status (Provisional):**
   - Phase 3 implements `Provisional PR = 500 * (checker_error + cube_error) / (N_checker + N_cube)` and separate `Checker PR` / `Cube PR` with forced-move exclusion and `Unit_MWC` EMG conversion.
   - Marked **Provisional** and **NOT equivalent to XG2 PR** until calibrated against an XG2 reference match corpus in Phase 5.

4. **Match Equity Table (Kazaross-XG2) Source & License Status:**
   - Source: Published Kazaross-XG2 table compiled by Neil Kazaross (documented in the eXtreme Gammon 2 manual `extremegammon.com/extremegammon2.pdf` and `bkgm.com`).
   - Redistribution License Note: Although widely published as a standard reference table, its formal redistribution license for commercial/bundled distribution has not been independently verified yet and must be confirmed before public release.
   - Exact tabulated data covers `1..=11` away (pre-Crawford) and `1..=10` away (Post-Crawford).
   - Scores `12..=25` away use a Woolsey-style logistic approximation and are explicitly returned with `MetLookupStatus::Approximate` (never labeled as Kazaross-XG2 data); `>25` away returns `MetLookupStatus::Unavailable` and `mwc()` / `unit_mwc()` propagate `Err` without ever substituting `0.5`.

5. **Windows Build Verification:**
   - CI runs `npx tauri build --no-bundle` and verifies `backgammon-studio.exe` is produced (**Build Verification**). Interactive GUI launch smoke-testing on a Windows desktop session remains a manual/future verification step.

5. **Rollout Engine (Phase 3.1):**
   - Uses `Heuristic Playout Policy (No NN, Cubeless Only)` — Doubling Cube & Cubeful Rollout are not supported yet.
   - Stratified first-roll sampling + optional adaptive CI stopping -> CI is explicitly labeled `Approximate 95% CI (Stratified / Adaptive Stopping)`.
   - Unfinished games exceeding `max_steps_per_game` (2000) are excluded and counted in `unfinished_games` (never recorded as `0.0`).

6. **GNU Backgammon Distribution (GPLv3):**
   - Integrated strictly via External Process (`gnubg -t -q`) with zero static/dynamic linking.
   - Installer/distribution packaging of optional GnuBG binary must comply with GPLv3 separate-program & source-offer requirements before release.


7. **Retired Phase 4 neural prototype (2026-12-04):** The unused `src-tauri/src/neural` module, `pub mod neural` export, and `tests/phase4a_neural.rs` were removed from the release branch. The Phase 4 design document is retained as an archived historical record only. This prototype was not an active production engine and must not be represented as a shipped capability.
