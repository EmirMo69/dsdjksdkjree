<p align="center">
  <a href="https://hedgehog-bg.com">
    <img src="assets/hedgehog-logo.png" alt="HedgeHog" width="140">
  </a>
</p>

<h1 align="center">HedgeHog engine</h1>

<p align="center">
  The open-source backgammon evaluator behind
  <a href="https://hedgehog-bg.com"><strong>hedgehog-bg.com</strong></a>
</p>

An NNUE-style neural-network evaluator with incremental accumulation and Highway
SIMD.

This repository ships the inference path only: model loading, position
evaluation, and a small expectiminimax search. That is enough to build an
analysis tool, a bot, or a study aid on top of. It does not ship training code or
model files, but it runs the published HedgeHog models unchanged. See
*Getting a model*.

This is the same evaluator HedgeHog compiles to WebAssembly and runs in your
browser, so a position evaluated here gets the same answer as the app.

> **A note on names.** The engine grew up under the working name *OGX*, which
> survives in the file formats it defines: `.ogxf` for models, `.ogxm` for
> matches, OGID for positions. Those are format identifiers, not a second
> product.

## What's included

- **OGXF model loader**: single networks and ensembles, N hidden layers,
  Mixture-of-Experts sub-networks, expert features, and every input encoding the
  published models use
- **NNUE forward pass** with incremental accumulator updates
- **Rule-based ensemble routing** and **Mixture-of-Experts** gating
- **Expert-feature registry**: the full set of structural, tactical and
  contact-family features a model may name
- **C ABI inference library** (`libogxf`): load a model, evaluate a position,
  five probabilities out. Callable from C99 and from anything with a C FFI —
  Python `ctypes`, Rust, Go, C# (see *C library* below)
- **Community expectiminimax search** at depths 0–2
- **OGID** position parser and round-trip
- **Janowski cubeful equity** formulas (centered / owned / opponent-owned)
- **OGXM match format** read/write library, with C++, Python (ctypes) and
  WebAssembly (JS) bindings (see *OGXM match format* below)
- **`ogxm-view`** (`js/ogxm-view/`): the view layer over the OGXM JSON
  projection that HedgeHog's analysis page reads, plain ES modules: a match as
  per-ply notation, losses and marks graded by your own thresholds, the score
  walk, per-seat statistics and the clock (see its README)
- **Highway SIMD** vendored under `hwy/`

## What's not included

- Training code, supervised/TD trainers, distributed training
- Production search (Star1/Star2 pruning, LMR, move filtering, TT)
- Endgame and gammon database implementations (stubs only, see *Endgame stubs*)
- Importers for third-party engine weight files, and the dense input layouts
  they use. A model whose `FEAT` chunk declares `DENSE_FLOAT` is refused here.
- Position-ID conversion for other engines' formats
- WASM packaging of the evaluator (only the OGXM library is WASM-packaged here)
- Model files

## Build

```bash
make            # build example + smoke tests
make example    # build only the example program
make tests      # build smoke tests
make run-tests  # build and run smoke tests
make ogxm       # build the OGXM round-trip example + libogxm.so
make libogxm    # build the OGXM shared library for Python ctypes
make libogxf    # build the C inference library + its C99 example
make clean
```

Requires a C++17 compiler and nothing else. Highway is vendored; there are no
system packages, no submodules and no configure step. Built and tested with GCC
13 on Linux and Apple Clang 15 on macOS, on x86-64 and arm64.

`-march=native` is on by default. Turn it off to build binaries for a different
machine:

```bash
make NATIVE=0
```

That is also the fix if the build stops on an instruction rather than on
anything in this source tree, e.g. `Error: selected processor does not support
'bcax ...'`. Some toolchains, GCC inside a VM or a container especially, detect
CPU features that their assembler then rejects.

A full check, from a clean clone to a real evaluation, is four commands:

```bash
make run-tests                                   # 23 tests, all should pass
curl -O https://hedgehog-bg.com/models/default-small_v1.0_2026-05-13.ogxf
./build/eval_position default-small_v1.0_2026-05-13.ogxf \
    "11ccccchhhjjjjj:66666888dddddoo:N0N::W:C:0:0:0:0"
scripts/check_public_models.sh                   # every published model loads
```

## Getting a model

The models HedgeHog serves are downloadable and load here unchanged:

```bash
curl -O https://hedgehog-bg.com/models/fox_v0.32_2026-07-23.ogxf
```

| Model | Notes |
|-------|-------|
| `fox_v0.32_2026-07-23.ogxf` | Current default in the browser app. 10-net ensemble |
| `fox_v0.3_2026-07-20.ogxf` | 12-net ensemble, previous default |
| `aureus_v0.1_2026-07-27.ogxf` | 2-net contact/no-contact, deeper sub-networks |
| `default-small_v1.0_2026-05-13.ogxf` | 350 KB, weakest but fastest; good for tests |

<https://hedgehog-bg.com/models/> is the live list. Filenames carry the release
date, so newer builds appear under new names rather than replacing these.
`scripts/check_public_models.sh` downloads each one and loads it with the engine
you just built.

**A model this build cannot evaluate is refused, not approximated.** If a model
names an expert feature or an input layout that is not compiled in, the load
fails and says what is missing:

```
error: could not load model: some_model.ogxf
       blitz_attack: expert feature id 0x002A is not implemented in this build
```

That is deliberate. Every one of those inputs otherwise evaluates to zero and the
network still returns five confident-looking probabilities computed from an input
it was never trained on. That is exactly how this engine was once wrong by 0.5
equity on a fifth of all positions, with no sign of trouble.

## Bring your own model

HedgeHog will play and analyse with a model **you** built. In the app's play
settings, add a `.ogxf` by file or by URL; it is stored in your browser and the
WebAssembly engine uses it from then on. Nothing is uploaded to a server, and
your model is never shared.

That makes the loop for experimenting with an evaluator short:

1. Train or convert a network into an OGXF file with your own tooling.
2. Check it here with `./build/eval_position your_model.ogxf "<ogid>"` and
   iterate locally, where the loader will tell you plainly if the file names
   something an engine cannot compute.
3. Load it into <https://hedgehog-bg.com>, play a match against it, and let the
   app's analysis show you where it goes wrong.

Because this repository is the same evaluator the app runs, a model that
evaluates correctly here evaluates correctly there.

## Run the example

```bash
./build/eval_position <model.ogxf> "<ogid>"
```

The example loads an OGXF file, parses an OGID, and prints the 0-ply NN
evaluation and a 2-ply community search result with money-game equity.

```bash
./build/eval_position fox_v0.32_2026-07-23.ogxf \
    "11ccccchhhjjjjj:66666888dddddoo:N0N::W:C:0:0:0:0"
```

## Checking against GNU Backgammon

There is no head-to-head harness here: this repository evaluates positions, it
does not play matches. But the most useful thing you can do with a second engine
is compare it position by position, and that needs nothing but
[GNU Backgammon](https://www.gnu.org/software/gnubg/) and a text file.

Give gnubg the same position with `set board simple`, which takes 26 signed
integers **from the perspective of the player on roll**:

| Integer | Meaning |
|---------|---------|
| 1 | checkers the player on roll has on the bar |
| 2-25 | points 1-24 in the on-roll player's own numbering; **positive** = on-roll player's checkers, **negative** = opponent's |
| 26 | checkers the opponent has on the bar |

Translating from an OGID, whose pips are absolute (0 = White's bar, 1-24 the
board, 25 = Black's bar):

- **Black on roll:** gnubg point *k* is OGID pip *k*. Integer 1 is pip 25, integer 26 is pip 0.
- **White on roll:** gnubg point *k* is OGID pip *25 - k*. Integer 1 is pip 0, integer 26 is pip 25.

Remember that OGID field 5 names who *reached* the position, so `:W:` means
**Black** is on roll. `eval_position` prints which side it read, so you never
have to infer it.

Put the position and an `eval` in a command file, `cmds.txt`:

```
new game
set board simple 0 -2 0 0 0 0 5 0 3 0 0 0 -5 5 0 0 0 -3 0 -5 0 0 0 0 2 0
show pipcount
eval
quit
```

```bash
gnubg -t -q -r -c cmds.txt
```

`show pipcount` is there to catch a mis-translation: if the two pip counts do
not match the position you meant, the board is wrong and every number after it
is meaningless.

`eval` prints a ladder of cubeless evaluations, one row per search depth, in the
same five-probability order and the same on-roll perspective `eval_position`
uses. The depths line up directly: this engine's 0-ply is gnubg's `static`, and
its 2-ply is gnubg's `2 ply`. For the starting position with `fox_v0.32`:

|  | Win | W(g) | W(bg) | L(g) | L(bg) | Equity |
|---|---|---|---|---|---|---|
| gnubg static | 0.521 | 0.154 | 0.008 | 0.130 | 0.007 | +0.068 |
| **eval_position 0-ply** | **0.527** | **0.149** | **0.007** | **0.124** | **0.005** | **+0.080** |
| gnubg 2 ply | 0.525 | 0.150 | 0.007 | 0.125 | 0.005 | +0.076 |
| **eval_position 2-ply** | **0.527** | **0.149** | **0.007** | **0.125** | **0.005** | **+0.079** |

Two things will make the engines disagree for reasons that are not the networks:

- **Races and bearoffs.** gnubg looks these up in an exact database. This build
  has none (see *Endgame stubs*), so it answers from the network alone and is
  measurably weaker there. Contact positions are the fair comparison.
- **The cube.** `eval_position` prints cubeless money equity. Compare it against
  gnubg's `Equity` column, not `Cubeful`.

## C library

`make libogxf` builds `build/libogxf.a` and `build/libogxf.so` (`.dylib` on
macOS) behind a C99 header, [`src/capi/ogxf.h`](src/capi/ogxf.h). Load a model,
hand it a position, get the five probabilities back:

```c
#include "ogxf.h"

int err;
OgxfModel *model = ogxf_load("default-small_v1.0_2026-05-13.ogxf", &err);

OgxfEval ev;
ogxf_eval_ogid(model, "11ccccchhhjjjjj:66666888dddddoo:N0N::W:C:0:0:0:0", &ev);
printf("win %.4f  equity %+.4f  (net %s)\n",
       ev.probs[0], ev.equity, ogxf_network_name(model, ev.network));

ogxf_free(model);
```

```bash
make libogxf
./build/ogxf_eval_c default-small_v1.0_2026-05-13.ogxf "<ogid>"
```

The shared library folds in the C++ runtime, so a C program links `-logxf` and
needs no C++ toolchain of its own; against the static library the call site names
the runtime itself (`-lstdc++`, or `-lc++` on macOS). It exports exactly the 16
`ogxf_*` entry points and nothing else — the objects are built
`-fvisibility=hidden`, so no caller can bind to an engine symbol whose signature
is free to change. A loaded model is read-only and can be shared across threads.

`src/capi/ogxf_capi.cpp` contains no evaluation logic. It links the same loader,
feature encoder and forward pass the rest of this repo uses, and contributes only
argument checking, board conversion and error mapping — so the library cannot
answer differently from `eval_position`, and there is no second implementation of
the format to keep in step.

It evaluates: one position, one perspective, five probabilities, at 0-ply. No
search, no cube decision, no endgame tables. `ogxf_equity()` is the one scalar
convenience and carries no cube and no match score. For a Python `ctypes`
sketch and the rest of the API, see
[`docs/CAPI_LIBRARY.md`](docs/CAPI_LIBRARY.md).

## OGXM match format

**OGXM** is a compact binary format for storing backgammon matches with optional
analysis. It stores *moves, not positions*, and reconstructs positions by replay.
The current format is **version 2**; the library reads v1 files too, through a
frozen v1 reader, and gives both the same v2 JSON projection. One C++
implementation (`src/match/ogxm*.cpp`) is shared across three surfaces:

| Surface | Entry point | Build |
|---------|-------------|-------|
| C++ | `ogxm::v2::load` / `save` (`src/match/ogxm2_io.hpp`), `ogxm::bytes_to_json` / `json_to_bytes` / `v1_to_v2` (`ogxm_json.hpp`) | `make ogxm-example` |
| Python | the `ogxm` package (`python/`), a wheel bundling `libogxm.so` | `pip install ogxm` |
| JavaScript | the `@ogxm/codec` npm package (`npm/`), `libogxm` compiled to WebAssembly | `npm install @ogxm/codec` |
| Browser demo | `ogxm.wasm` (`src/match/ogxm_wasm.cpp`) | `cd wasm && make -f Makefile.wasm` |

Every writer produces v2. `OGXM_WRITE_V2=0` in the environment selects the
frozen v1 writer, for a consumer that still reads only v1.

Examples:

```bash
make ogxm-example && ./build/ogxm_roundtrip          # C++ round-trip demo
./build/ogxm_roundtrip match.ogxm                     # dump a v1 or v2 file as JSON

make libogxm && python3 examples/ogxm_ctypes.py       # Python ctypes demo
python3 examples/ogxm_ctypes.py match.ogxm            # dump a v1 or v2 file as JSON
python3 examples/ogxm_ctypes.py old.ogxm new.ogxm     # convert any file to v2

cd wasm && make -f Makefile.wasm && node ogxm_demo.mjs # WASM/JS demo
```

The Python and npm packages also read OGXM streams (`.ogxms`, many matches back
to back, spec 2.6) and check signatures; see [`python/README.md`](python/README.md)
and [`npm/README.md`](npm/README.md). Both ship from each `ogxm-v*` tag with the
same version. `pip install ./python` builds `libogxm.so` with portable flags and
bundles it; `bash npm/build.sh` needs Emscripten.

Analysis blocks are ancillary and can be stripped without breaking match data.
An analysis may carry an optional **Ed25519 signature** (`SIGN`) so a producer
can prove it generated the analysis, and a match may carry its own (`MSIG`).
The library only computes the exact bytes to sign or verify:
`ogxm_analysis_signing_payload` and `ogxm_match_signing_payload` (spec 8.1.1
and 8.6.1), exported by both libogxm and `ogxm.wasm`. The private-key
operations stay in your own code.

Specs: [`docs/OGXM_FORMAT_SPEC.md`](docs/OGXM_FORMAT_SPEC.md) (binary layout) and
[`docs/OGXM_JSON_SPEC.md`](docs/OGXM_JSON_SPEC.md) (JSON projection). The frozen
v1 format is in [`docs/OGXM_V1_FORMAT_SPEC.md`](docs/OGXM_V1_FORMAT_SPEC.md) and
[`docs/OGXM_V1_JSON_SPEC.md`](docs/OGXM_V1_JSON_SPEC.md). The WASM build has its
own [`wasm/README.md`](wasm/README.md).

## Endgame stubs

The engine here is **NN-only**. `src/endgame/endgame_stub.cpp` provides no-op
implementations of the endgame and gammon-table ABI so the evaluator can be
passed `NULL` tables, and every consumer falls through to the network.

This is a real accuracy limit, not a formality. Without a bearoff database the
network's learned approximation carries pure races and deep bearoffs on its own,
and it is measurably weaker there than an exact table. The browser build has the
same limitation. Contact positions, where most of the equity in a game is
decided, are unaffected.

To get exact endgame lookups, replace `endgame_stub.cpp` with real
implementations satisfying the ABI in `src/endgame/endgame_table.h` and
`src/endgame/gammon_table.h`. Nothing else needs to change: pass a cache path to
`ensemble_context_create()` and the overlays engage.

## Deprecations

- **Legacy `.bin` format** is not supported. Use OGXF.

## Format spec

`docs/OGXF_FORMAT_SPEC.md` documents the binary chunk layout (NETW, FEAT,
LAYR, WGHT, EXPR, EXH1, MXOE, META, ENSR, SUBN, CSUM). A file may hold a single
network or an `ENSR` router plus one or more `SUBN` sub-networks;
`nn_load_auto_ensemble()` reads either and wraps a single network as a
one-member ensemble.

## Tests

```bash
make run-tests                     # board/move generation + expert registry
scripts/check_public_models.sh     # load every published model
```

`tests/test_expert_registry.cpp` pins the property that made the old engine
quietly wrong: every feature id a shipped model can name resolves to a real
implementation, and an id nobody implements reports itself invalid so the loader
can refuse the model.

## License

The code is MIT. See `LICENSE`.

The format specifications, [`docs/OGID.md`](docs/OGID.md) and the four OGXM
specs above, are [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).
Anyone may implement them, in software under any licence, commercial or not,
without royalty or permission: attribution is owed by a copy or adaptation of a
spec, never by an implementation of the format.
