# Phase 3 Completion Plan

This plan is based on the feature registry and a code audit of `feat/post-move-tutor-evaluation`.
It deliberately distinguishes a working implementation from a placeholder, a design document, or a passing compile.

## Current baseline

| ID | Feature | Audited status | Evidence / remaining acceptance work |
|---|---|---|---|
| A3 | Tutor Mode | In Progress | Post-move grading and candidate ranking exist on the Tutor branch. Complete pre-commit warning behavior, threshold settings, stale-result protection, and end-to-end scenarios for GNUbg and HedgeHog. |
| A4 | Teaching Mode | In Progress | Hint panel and Persian move explanation exist. Complete structured lesson flow, tactical themes, and verified explanations for all supported themes. |
| A5 | Coaching Mode | In Progress | Simple/expert UI modes exist. Enforce a true coaching presentation that hides raw equity/MWC and exposes only guidance. |
| A6 | Competition Mode | Not Started | Add non-blocking background analysis with a bounded queue, cancellation, and deterministic result ownership. |
| A9 | Play from Position | In Progress | XGID/OGID loading exists. Add a validated interactive board editor and setup acceptance tests. |
| A10 | Auto Play | In Progress | Computer-play path exists. Complete engine-vs-engine orchestration, stop/pause behavior, and match-level regression tests. |
| B12 | Resignation Analysis | Not Started | Implement normal/gammon/backgammon resignation evaluation against real engine values and cube/MET context. |
| C1 | Native-Fast Rollout | In Progress | A heuristic rollout profile exists; it is not yet a validated native engine rollout. |
| C2 | Native-Standard Rollout | In Progress | CI-based profile parameters exist; implement and validate statistically sound stopping and engine-backed playout. |
| C3 | Native-Deep Rollout | In Progress | Profile definition exists; deep truncation and cube handling remain. |
| C7 | Rollout Pause/Resume/Checkpoint | In Progress | SQLite checkpoint persistence exists. Complete explicit pause/resume, safe checkpoint identity, and crash-recovery acceptance tests. |
| F1 | MET & Crawford | In Progress | MET implementation exists. Verify exact table coverage, post-Crawford behavior, and source/approximation labels at UI boundaries. |
| I1 | Game Summary & PR | In Progress | Summary and provisional PR computation exist. Complete all-player reporting, forced-move handling, cube/checker separation, and engine-backed validation. |

## Completion sequence

1. **Tutor correctness (A3):** verify complete legal-move matching, exact pre-move snapshots, correct equity currency (money EMG vs match MWC), thresholds, and stale-result handling. No heuristic score may be presented as an engine-backed grade.
2. **Teaching and Coaching (A4/A5):** separate learning explanations from coaching UI; coaching must not leak raw equity/MWC or unsupported engine internals.
3. **Performance summary (I1):** calculate from complete game history, exclude forced decisions, separate checker and cube decisions, and label provisional metrics honestly until calibrated.
4. **Position and automated play (A9/A10):** board editor must validate 15 checkers per side and legal state invariants; engine-vs-engine must be cancellable and bounded.
5. **Competition mode (A6):** background queue must not block input and must discard results belonging to stale matches/positions.
6. **Resignation (B12):** use supported engine values only; explicitly withhold a result if gammon/backgammon or MET data is unavailable.
7. **Rollout (C1-C3/C7):** distinguish heuristic playout from engine-backed rollout; add statistical tests for confidence intervals, stratification, persistence, and resume correctness.
8. **MET (F1):** verify exact and approximate ranges and ensure the UI never labels approximation as exact.

## Definition of done

A feature is marked `Done` only after:
- implementation is present on this branch;
- unit and integration tests cover normal, edge, and failure cases;
- CI passes on GitHub-hosted runners;
- the acceptance criteria are met without heuristic values masquerading as engine evaluations;
- user-facing labels accurately disclose unsupported or approximate results.

PR #3 remains open and unmerged. This branch is based on its head so the existing Tutor work is preserved while Phase 3 continues independently.
