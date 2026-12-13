# Third-party source and asset notices

## HedgeHog WebAssembly engine and open-weight networks

The following runtime assets are third-party components bundled under HedgeHog's non-commercial community terms:

- `public/hedgehog/ogx.js`
- `public/hedgehog/ogx.wasm`
- `public/hedgehog/ogx_worker.js`
- `public/hedgehog/fox_v1.0_2026-11-02_2.ogxf`
- `public/hedgehog/aureus_v0.12_2026-09-26.ogxf`

The current official terms are reproduced in `public/hedgehog/LICENSE.txt` and published at https://hedgehog-bg.com/community. They permit non-commercial embedding and redistribution with HedgeHog credit and the license kept with copies. Commercial use requires prior agreement. The official terms say engine files must be redistributed unmodified.

**Release verification still required:** commit `2b30d14` adds application-facing actions to the bundled `ogx_worker.js` (`getLastLoadError`, `isEnsemble`, and `getOpeningRoll`). Before redistributing a release, confirm with HedgeHog that this worker-wrapper adaptation is permitted, or keep upstream engine files unmodified and move the added actions into a separate application-owned adapter. The current audit has not verified cryptographic hashes of the bundled engine files and models against the official downloads.

## HedgeHog source-derived logic and formats

The application contains source-aligned logic/data attributed to the public HedgeHog project:

- `src-tauri/src/analysis/met.rs` — MET and Post-Crawford data and related MWC/EMG conversion logic.
- `src-tauri/src/core/ogxm.rs` — OGXM score walking, match-start normalization, and settlement accounting.
- `src-tauri/src/analysis/pr.rs` — strict Take/Pass tie handling.

Upstream public project: https://gitlab.com/eranlambooij/hedgehog-public

The previous notice pointed to `reference/hedgehog-public-source/extracted/hedgehog-public-main/LICENSE`, but that exact LICENSE file is not present in the current repository tree. The upstream license scope and its full notice must be verified and the exact license file vendored before redistribution of copied source-derived code. Do not treat this attribution paragraph as a substitute for the upstream license text.

The official HedgeHog community page states that the OGXM codec is MIT-licensed and that the OGID/OGXM specifications are CC BY 4.0. The specifications' documentation terms are separate from the license of the engine and models.

## Kazaross-XG2 Match Equity Table data

The numeric Kazaross-XG2 MET values used by `src-tauri/src/analysis/met.rs` are transcribed from:

https://github.com/gnubg/dev/blob/356a3e3c0694daad2ec2cbbddbe7995c0c8b51ec/gnubg/met/Kazaross-XG2.xml

The source XML contains this notice:

> Copyright (C) 2011 Neil Kazaross. Table rolled up to 9 point match by eXtreme Gammon. Then uses R/K MET which was rolled up to 15 and extrapolated to 25 points. Transcribed for use by GNUbg by Michael Petch. Copying and distribution of this file, with or without modification, are permitted in any medium without royalty provided the copyright notice and this notice are preserved. This file is offered as-is, without any warranty.

Only the table data is transcribed; no GNU Backgammon source code or executable is bundled by this project. Preserve the copyright and permission notice with redistributed copies of the data.

## GNU Backgammon

GNU Backgammon is invoked only as a separate external process for optional integration tests and supported user-selected analysis. Its executable is not bundled in the current application installer. Any future distribution of GNU Backgammon must separately satisfy GPLv3 obligations, including the applicable license and corresponding-source requirements.

The `reference/` directory is development/reference material and is not to be added to release resources without explicit approval.
