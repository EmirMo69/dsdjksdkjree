# Technical Debt & Phase 2–3 Engineering Notes

1. **Cubeful vs. Cubeless Equity:**
   - `RankedMoveEval` explicitly separates `equity_kind` (`"Cubeful"` | `"Cubeless"`), `engine_equity` (reported directly by the engine), and `cubeless_equity` (computed from the 5-element `ProbabilityVector`).
   - Neither is ever substituted for the other in the UI or PR calculations.

2. **GNU Backgammon 6-Value Mapping & 0-Based Ply:**
   - `Win` -> `p0_win`, `Wg` -> `p1_win_gammon`, `Wbg` -> `p2_win_bg`, `Lose = 1 - p0_win`, `Lg` -> `p3_lose_gammon`, `Lbg` -> `p4_lose_bg`.
   - `ProbabilityVector::validate()` enforces `0 <= p2 <= p1 <= p0 <= 1` and `0 <= p4 <= p3 <= 1 - p0 <= 1` with `0.002` rounding tolerance for 3-decimal text outputs.
   - GnuBG `0-ply` = static evaluation; `1..=4-ply` are configured as 1..=4-roll lookahead in the adapter. The current frontend depth selector exposes only `0/1/2`; 3/4-ply are backend capability only and lack UI/runtime acceptance coverage. HedgeHog's current Tutor path is fixed at 2-ply.

3. **PR Calculation Status (Provisional):**
   - Phase 3 implements `Provisional PR = 500 * (checker_error + cube_error) / (N_checker + N_cube)` and separate `Checker PR` / `Cube PR` with forced-move exclusion and `Unit_MWC` EMG conversion.
   - Marked **Provisional** and **NOT equivalent to XG2 PR** until calibrated against an XG2 reference match corpus in Phase 5.

4. **Match Equity Table (Kazaross-XG2) Source & License Status:**
   - Numeric data source is pinned to GNU Backgammon's `Kazaross-XG2.xml` at commit `356a3e3c0694daad2ec2cbbddbe7995c0c8b51ec`.
   - That XML explicitly permits copying and distribution, with or without modification, without royalty, provided its copyright and notice are preserved. The required Neil Kazaross / Michael Petch attribution is recorded in `THIRD_PARTY_NOTICES.md`. This verifies the table-data notice, not any eXtreme Gammon source code.
   - Exact tabulated data covers `1..=11` away (pre-Crawford) and `1..=10` away (Post-Crawford).
   - Scores `12..=25` away use a Woolsey-style logistic approximation and are explicitly returned with `MetLookupStatus::Approximate`; `>25` away returns `MetLookupStatus::Unavailable`.

5. **Windows Build / Installer Verification:**
   - Ordinary push and pull-request CI does not build the NSIS installer or run install/launch/uninstall smoke tests. Those steps are opt-in through `workflow_dispatch` with `build_installer=true`. PR #116 runs skipped those steps; do not treat a green regression run as installer-release evidence.

6. **Rollout Engine (Phase 3.1):**
   - Uses `Heuristic Playout Policy (No NN, Cubeless Only)` — Doubling Cube & Cubeful Rollout are not supported yet.
   - Stratified first-roll sampling + optional adaptive CI stopping -> CI is explicitly labeled `Approximate 95% CI (Stratified / Adaptive Stopping)`.
   - Unfinished games exceeding `max_steps_per_game` (2000) are excluded and counted in `unfinished_games` (never recorded as `0.0`).

7. **GNU Backgammon Distribution (GPLv3):**
   - Integrated strictly via External Process (`gnubg -t -q`) with zero static/dynamic linking.
   - Installer/distribution packaging of optional GnuBG binary must comply with GPLv3 separate-program & source-offer requirements before release.

8. **Retired Phase 4 neural prototype (2026-12-04):** The unused `src-tauri/src/neural` module, `pub mod neural` export, and `tests/phase4a_neural.rs` were removed from the release branch. The Phase 4 design document is retained as an archived historical record only. This prototype was not an active production engine and must not be represented as a shipped capability.

## Current verified status and open gaps (2026-12-10)

- **Tutor cube decision guidance — implemented in PR #116:** the human-facing Tutor now displays Double/No Double advice and cube-response advice. Match Play uses HedgeHog's MWC-aware cube API; supported Money Game paths use GNUbg cubeful analysis, including Beaver response. UI tests cover Match Play MWC labels and the human player's Double/No Double panel. This does not imply XG2-calibrated cube accuracy.
- **Match Play Tutor boundary:** HedgeHog exposes MWC-aware evaluation. The current GNUbg hint route extracts Equity and intentionally rejects Match Play rather than treating money-game Equity as MWC. Match Play loss is not classified with Money Game Equity thresholds.
- **Rollout boundary:** Native Rollout uses heuristic playouts, not a trained neural network, and is cubeless-only. Its confidence interval is explicitly approximate under stratified/adaptive stopping. Do not claim cubeful rollout parity with XG2.
- **Benchmark gap:** `docs/benchmark_and_acceptance_test_plan.md` is a plan, not an implemented end-to-end benchmark harness. Current unit/regression CI does not measure end-to-end dice, checker animation, Tutor, and AI-response latency across Tutor on/off and FOX/Aureus. No timing figures should be published until measured on a controlled runtime.
- **PR calibration:** Provisional PR formulas remain uncalibrated against an independent XG2 match corpus. Do not label the result XG2-equivalent.
- **HedgeHog redistribution gate:** official community terms allow non-commercial embedding but require engine files to be redistributed unmodified. The current bundled `ogx_worker.js` contains app-added actions (commit `2b30d14`); confirm this wrapper adaptation with HedgeHog or separate it into an app-owned adapter before release. The upstream source-derived MIT license file referenced by the previous notice is absent from this checkout and must be vendored/verified.
- **GNUbg packaging:** GNUbg is installed temporarily for CI integration tests but is not currently bundled in the installer. Reintroduce it only for the final release workflow after GPLv3 distribution/source-offer compliance review and offline installed-app acceptance testing.
- **Installer/GUI evidence:** PR #116 push run `48627387349` and PR run `48627405069` passed regression jobs, but NSIS build, signing, install/launch/uninstall, and installer upload were skipped because the workflow is opt-in. No installer was produced by this run. Do not build an EXE unless explicitly requested.
- **Retired neural prototype:** Phase 4 neural work remains retired; the archived design document is historical only and must not be presented as a production engine.
- **PR #116 verification:** push run `48627387349` and pull-request run `48627405069` both passed 7/7 jobs. Evidence includes 333 Rust library tests, 281 frontend tests, 78 Play-interaction tests, 48 HedgeHog OGXM-view tests, 5 GNUbg integration tests, the real HedgeHog Chromium smoke, 8 responsive widths, real checker animation, and the 648-case independent move-generation/Tutor hit-risk oracle. Windows installer steps were skipped.

- **Post-Crawford cubeful comparison:** on the same 7-point Post-Crawford opening OGID at 2-ply, GNUbg (Kazaross-XG2 MET, six-digit output) reports no-double EMG `0.380317` / MWC `0.336818`; HedgeHog reports EMG `0.392024` / native MWC `0.339429`. On a common Kazaross-XG2 pass anchor `0.488030`, HedgeHog converts to MWC `0.339675`, leaving a `0.002857` MWC gap. Probability-derived cubeless MWC differs by only `0.000214` on that common anchor; the remaining difference is predominantly the cubeful future-cube uplift (`0.003071` MWC). Both recommend Optional Double / Take. This is a measured engine difference, not yet proof that either engine is wrong.
- **Engine-depth capability mismatch:** `GnuBgAdapter::info()` advertises `max_lookahead_rolls=4` and `analyze_hint()` accepts up to 4, while the frontend selector exposes only 0/1/2 and does not consume `max_lookahead_rolls`. Either wire capability-driven depth options and add real 3/4-ply GNUbg integration tests, or advertise only the user-accessible maximum. Do not list 3/4-ply as shipped UI features yet.
- **Reproducible dependency resolution:** `package-lock.json` and `src-tauri/Cargo.lock` are committed. CI uses `npm ci` and `cargo test --locked` across frontend, Windows, Rust core and GNUbg integration jobs; missing lockfiles or dependency drift now fail validation.
- **WebView hardening:** `src-tauri/tauri.conf.json` now defines an explicit restrictive CSP for same-origin resources, Tauri IPC/assets, the bundled HedgeHog module worker and WebAssembly, plus the Vite development WebSocket. `npm run test:csp` statically validates the required directives in Ubuntu and Windows CI. An installed-Tauri-WebView runtime smoke under the CSP remains a release-validation item; the current Chromium smoke serves the frontend through Vite rather than the packaged Tauri host.
- **Dependency audit policy:** the current Windows CI audit reported zero npm vulnerabilities (0 low/moderate/high/critical). The latest workflow change now fails the Windows job if high or critical npm advisories are reported; moderate/low advisories remain visible in logs.
- **Architecture / maintainability:** `src/App.tsx` is about 3,273 lines with 57 React hook calls; `game_commands.rs` is about 5,804 lines/225 functions; `match_state.rs` is about 2,687 lines/117 functions. These are maintainability risks, not confirmed functional defects; split only along complete feature boundaries with regression coverage.
- **Documentation drift:** `feature_registry.json`, `WINDOWS_MVP_GUIDE.md`, the Phase 4B design, and the pre-implementation engine specification were stale relative to current code. This audit updates the registry and archive/status notes, but the full feature parity matrix still requires a row-by-row source/test review.

## Evidence discipline

A feature may be marked complete only when its implementation, relevant automated tests, and runtime acceptance evidence are identified. A green CI run does not imply that installer creation, GUI launch, offline operation, or user acceptance passed when those workflow steps were skipped. Preserve historical notes, but supersede stale roadmap statuses with dated evidence rather than silently rewriting history.
