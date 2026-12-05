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

## Current verified status and open gaps (2026-12-05)

- **Tutor cube decision guidance — missing:** The application can evaluate/answer cube actions for computer automation and stores cube context, but there is no verified human-facing Tutor recommendation when the computer offers a double. Issue #13 tracks this as Product Task 3.4. Do not describe automatic computer cube response as Tutor guidance.
- **Match Play Tutor boundary:** HedgeHog exposes MWC-aware evaluation. The current GNUbg hint route extracts Equity and intentionally rejects Match Play rather than treating money-game Equity as MWC. Match Play loss is not classified with Money Game Equity thresholds.
- **Rollout boundary:** Native Rollout uses heuristic playouts, not a trained neural network, and is cubeless-only. Its confidence interval is explicitly approximate under stratified/adaptive stopping. Do not claim cubeful rollout parity with XG2.
- **Benchmark gap:** `docs/benchmark_and_acceptance_test_plan.md` is a plan, not an implemented end-to-end benchmark harness. Current unit/regression CI does not measure end-to-end dice, checker animation, Tutor, and AI-response latency across Tutor on/off and FOX/Aureus. No timing figures should be published until measured on a controlled runtime.
- **PR calibration:** Provisional PR formulas remain uncalibrated against an independent XG2 match corpus. Do not label the result XG2-equivalent.
- **MET data:** Formal redistribution rights for the Kazaross-XG2 MET data remain unverified; confirm before public distribution.
- **GNUbg packaging:** GNUbg is installed temporarily for CI integration tests but is not currently bundled in the installer. Reintroduce it only for the final release workflow after GPLv3 distribution/source-offer compliance review and offline installed-app acceptance testing.
- **Installer/GUI evidence:** The latest PR #20/#21 CI runs validated code and regressions, but installer build and install/launch/uninstall steps were skipped. They are not installer-release evidence. Do not rebuild an EXE unless explicitly requested.
- **Retired neural prototype:** Phase 4 neural work remains retired; the archived design document is historical only and must not be presented as a production engine.
- **Latest responsive-toolbar verification:** PR #21 passed Chromium/Playwright at 360, 390, 700, 900, 1024, 1280, 1366, and 1920 px with no horizontal overflow or clipped top-bar controls (PR run #746 and push run #745, SHA `38264cde20692753064878665c1a38f3093c8958`). PR #20 timing/highlight changes also passed PR run #744 and push run #743 on SHA `707dfab548aacce59dcf74264b67f50023a03f7e`.

## Evidence discipline

A feature may be marked complete only when its implementation, relevant automated tests, and runtime acceptance evidence are identified. A green CI run does not imply that installer creation, GUI launch, offline operation, or user acceptance passed when those workflow steps were skipped. Preserve historical notes, but supersede stale roadmap statuses with dated evidence rather than silently rewriting history.
