# HedgeHog offline engine assets

This directory contains the HedgeHog WebAssembly engine and public Fox neural-network model bundled with Backgammon Studio.

## Bundled files

- `ogx.js`, `ogx.wasm`, `ogx_worker.js` — HedgeHog OGX WebAssembly engine and worker.
- `fox_v1.0_2026-11-02_2.ogxf` — public Fox v1.0 model (the uploaded filename includes the GitHub duplicate suffix `_2`).

## Runtime behavior

The application loads these assets from its own packaged `public/hedgehog` directory. The worker loads `ogx.wasm` relative to `ogx.js`, and the frontend loads the model from the same application origin. No CDN, remote engine service, account, API key, or runtime download is intended.

The public/community WASM integration is limited to the capabilities exposed by the bundled build; the current AI adapter requests at most 2-ply.

## Attribution and upstream

HedgeHog project: https://hedgehog-bg.com/
Public source: https://gitlab.com/eranlambooij/hedgehog-public
Model catalogue: https://hedgehog-bg.com/models/

HedgeHog and its model remain third-party components. Their original copyright notices and applicable license terms must accompany redistribution. This application does not claim ownership of the engine or model.
