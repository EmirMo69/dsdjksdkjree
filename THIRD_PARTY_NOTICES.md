# Third-party source attribution

This project contains source-aligned ports and data from the public HedgeHog backgammon project.

## HedgeHog — MIT License

The following files are the upstream sources for the copied data or ported logic:

- `src-tauri/src/analysis/met.rs`
  - MET and Post-Crawford table data, plus the `met_after_points_ex`, `mwc_to_equity`, and `emg_anchors` logic.
  - Upstream: `reference/hedgehog-public-source/extracted/hedgehog-public-main/src/cube/met.h`
- `src-tauri/src/core/ogxm.rs`
  - Match-start score normalization and capped game awards.
  - Upstream: `reference/hedgehog-public-source/extracted/hedgehog-public-main/js/ogxm-view/score.js`
  - OGXM score walking and micro-point settlement accounting.
  - Upstream: `reference/hedgehog-public-source/extracted/hedgehog-public-main/src/match/ogxm2_score.cpp`
  - Six-decimal fixed-point JSON conversion.
  - Upstream: `reference/hedgehog-public-source/extracted/hedgehog-public-main/src/match/ogxm2_json.cpp`
- `src-tauri/src/analysis/pr.rs`
  - Strict take/pass tie handling follows `cube_opponent_takes`.
  - Upstream: `reference/hedgehog-public-source/extracted/hedgehog-public-main/src/cube/cube_types.h`
  - The browser-side decision rule is also documented in `js/ogxm-view/cube.js`.

The upstream license is at `reference/hedgehog-public-source/extracted/hedgehog-public-main/LICENSE`. The source files listed above are MIT-licensed. OGID/OGXM format specifications in the upstream repository may carry separate documentation terms; those are not relicensed by this notice.

The `reference/` directory is development/reference material and is not to be added to release resources without explicit approval.
