# libogxf - C ABI inference library

A linkable library that loads an OGXF model and evaluates a position with it,
callable from C99 and from anything with a C FFI (Python `ctypes`, Rust, Go,
C#). It exists so that someone measuring OGXF models does not have to build the
engine into their own program, or reimplement the format.

- Header: [`src/capi/ogxf.h`](../../src/capi/ogxf.h) (C99, declares no C++ type)
- Implementation: [`src/capi/ogxf_capi.cpp`](../../src/capi/ogxf_capi.cpp)
- Example: [`examples/ogxf_eval.c`](../../examples/ogxf_eval.c)
- Parity gate: [`scripts/check_capi_parity.sh`](../../scripts/check_capi_parity.sh)

```bash
make libogxf     # build/libogxf.a, build/libogxf.{so,dylib}, build/ogxf_eval_c.out
```

## The one design decision

**It is a shim, not a reimplementation.** The library links the engine's own
loader (`nn_io.cpp`), feature encoder (`nn_features.cpp`), expert-feature
registry and forward pass (`nn_eval.cpp`), and `ogxf_capi.cpp` contains no
evaluation logic at all - only argument checking, board conversion, and the
mapping from `IOResult` onto the small error enum the header exposes.

That is the whole point. A second implementation of the format would have to
track every expert feature id, chunk type and activation the engine grows, and
this repo's own rule is that a reader which does not implement a feature a model
names produces a *wrong evaluation*, not a missing one. There is nothing here to
drift, and `scripts/check_capi_parity.sh` holds it to byte-identical output
rather than to a tolerance.

The cost is that the implementation is C++17, so building the library needs a
C++ toolchain. Consumers do not: the shared library folds in the C++ runtime
(`-static-libstdc++` off Darwin; macOS ships libc++ as a system library), so
linking `-logxf` from a C program pulls in nothing further. Against the static
library the call site does need to name the C++ runtime (`-lstdc++` or `-lc++`).

## API

| Call | Purpose |
|---|---|
| `ogxf_load` / `ogxf_free` | Load a `.ogxf` file (checksum verified), release it |
| `ogxf_eval` | Board + perspective -> 5 probabilities |
| `ogxf_eval_full` | ... plus equity, routed sub-network, output mode |
| `ogxf_eval_ogid` | OGID string, evaluated from the side on roll |
| `ogxf_eval_batch` | `count` positions per FFI crossing |
| `ogxf_route` | Which sub-network the ensemble router picks |
| `ogxf_reads_cube` | Does any sub-network read the cube? |
| `ogxf_eval_cube` | ... under a cube, plus the sixth output |
| `ogxf_eval_ogid_cube` | OGID string, under the cube the OGID carries |
| `ogxf_eval_batch_cube` | `count` positions under a cube each |
| `ogxf_board_initial` / `ogxf_board_from_ogid` | Build an `OgxfBoard` |
| `ogxf_board_from_ogid_cube` | ... and the cube, relative to the side on roll |
| `ogxf_equity` | Cubeless money equity from 5 nested probabilities |
| `ogxf_model_info` / `ogxf_network_info` / `ogxf_network_name` | Architecture, for reporting |
| `ogxf_strerror` / `ogxf_last_error_detail` | Error text; which feature a refused model named |

`OgxfBoard` is the plain 26-slot form: `pips[p]` checkers on point `p`,
`colors[p]` naming the side, point 0 White's bar and 25 Black's bar. Borne-off
counts are not stored - a side holding fewer than 15 checkers has borne off the
remainder, which is how the feature encoder derives them.

A loaded model is read-only, so one model can be shared across threads
evaluating concurrently. `ogxf_load` / `ogxf_free` are not synchronised, and the
error-detail call reports per-thread state.

## Scope

**It evaluates, it does not search or decide the cube.** One position, one
perspective, five probabilities, at 0-ply. There is no move generation, no
expectiminimax, no cube decision and no endgame table - `eval.out` and
`analyze_match` remain the tools for those. `ogxf_equity` is the single scalar
convenience, and it carries no cube and no match score.

**The cube is an INPUT, and only for a model that reads one.** The `_cube`
family passes the cube the position stands at down to the feature encoder, which
is what architecture C makes the five probabilities a function of
([`../plans/CUBEFUL_EVALUATOR.md`](../plans/CUBEFUL_EVALUATOR.md) §11.8); it
decides nothing. The calls are additive rather than a widened `OgxfEval`,
because growing that struct would change its size under every consumer that
allocates one. Everything without `_cube` in its name evaluates under a CENTRED
cube, and that is the contract rather than an omission: it is the surface the
published `.vectors.json` files reproduce, and they are cube-free. Ask
`ogxf_reads_cube()` rather than assuming - it answers 0 on every model published
to date, and a model that answers 0 gives the same numbers either way.

**The cube is MOVER-RELATIVE.** `OGXF_CUBE_MINE` names what the side being
evaluated holds, so one physical cube asked from both seats is `MINE` from its
owner and `THEIRS` from the other side. `ogxf_eval_ogid_cube()` is the form that
spares a caller that flip, because an OGID names the owner absolutely and the
library resolves it.

**It loads exactly what the build it links loads** - the library adds no
capability and removes none. Everywhere that means the sparse-NNUE family:
encodings 0-3, one to eight hidden layers, ENSR/SUBN ensembles, MXOE
mixture-of-experts heads, the EXPR/EXH1 expert pathways. Whether dense-input
imported models load depends on the tree: they do in the private engine, and
they do not in the hedgehog-public mirror, which carries no dense extractors and
refuses a `DENSE_FLOAT` `FEAT` chunk at load. The validated targets are
`fox_v0.32` and `aureus_v0.1`.

**A model naming a feature the build cannot compute is refused at load**
(`OGXF_ERR_UNSUPPORTED`, with `ogxf_last_error_detail()` naming the culprit),
because the alternative is evaluating that input as zeros and returning a
confident wrong equity. This is inherited from `nn_io.cpp`, not re-decided here.

## Verification

`scripts/check_capi_parity.sh` walks a fixture through two dumpers that print
the same nine-significant-digit format - `tools/dump_nn_eval.cpp` calling
`nn_ensemble_eval` directly, and `tests/capi_parity_dump.c` going through the
public C ABI - and requires `cmp` to find no difference.

`eval.out` cannot serve as that oracle: it rounds to three decimals and consults
the endgame tables at the root, so it answers a different question.

The script carries two more arms for the cube surface, and they are split by
what each one CAN discriminate. The first walks the same fixture through
`ogxf_eval_cube()` at `OGXF_CUBE_CENTERED` and requires the same bytes, which
covers the part of that call that is new code rather than shared code: the board
conversion, the perspective, the copy out. It can say nothing about a
non-centred cube, because no published model reads one. The second is the one
that can: `ogxf_reads_cube()` is a question about the ENCODING, so it answers 0
on the published model and 1 on one minted by `edit_model add-aux`, whose
outputs would not move at all - its eighteen new columns carry zero weights.
Both were shown to fail against their own neuters.

Result on 4,441 positions of `benchmarks/standard.tsv` at both perspectives
(8,882 evaluations per model), 2026-08-11:

| Model | Private build | Mirror build |
|---|---|---|
| `models/fox_v0.32_2026-07-23.ogxf` | identical | identical |
| `models/aureus_v0.1_2026-07-27.ogxf` | identical | identical |
| `models/public/default.ogxf` | identical | identical |

The second column is worth its own run: the mirror compiles *patched* sources
(the dense-import extractors are stripped from `nn_features.cpp` and
`nn_expert_registry.cpp` rather than carried), so agreeing with the private
engine there is a real check on the scrubbing, not a restatement of the first
column. Reproduce it by pointing the parity dumper at the mirror's library:

```bash
cc -std=c99 -I../ogx-public/src/capi -o /tmp/pub_dump tests/capi_parity_dump.c \
    -L../ogx-public/build -logxf -Wl,-rpath,../ogx-public/build -lm
```

Also checked by hand: a missing file, a truncated file, a non-OGXF file, an
unparseable OGID and a single flipped bit in the weight block (which the CSUM
chunk catches) all return the right code rather than a number. The concurrency
claim is not just inspection either - 8 threads evaluating one shared `fox`
model over 64 positions, 102,400 evaluations, produced zero disagreements with
the serial answers. Nothing on the eval path holds mutable global state: the
expert registry's id table is built under `std::call_once` and the shot tables
at static init.

The example is compiled by the **C** compiler at `-std=c99 -Wall -Wextra
-pedantic`. That is not decoration - it is the standing check that `ogxf.h` stays
free of C++ and of compiler extensions, and it fails the build if it does not.

## Export surface

The objects are built `-fvisibility=hidden` and only the `ogxf_*` entry points
carry `OGXF_API`, so the shared library exports exactly those 16 symbols. The
engine's own `extern "C"` names (`nn_forward`, `bg_move`, ...) and Highway's
dispatch state stay internal, and a consumer cannot bind to an engine symbol
whose signature is free to change.

## Calling it from Python

```python
import ctypes

lib = ctypes.CDLL("./build/libogxf.dylib")   # .so on Linux, .dll on Windows

class Eval(ctypes.Structure):
    _fields_ = [("probs", ctypes.c_float * 5), ("equity", ctypes.c_float),
                ("network", ctypes.c_int), ("output_mode", ctypes.c_int)]

lib.ogxf_load.restype = ctypes.c_void_p
lib.ogxf_eval_ogid.argtypes = [ctypes.c_void_p, ctypes.c_char_p,
                               ctypes.POINTER(Eval)]

err = ctypes.c_int()
model = lib.ogxf_load(b"models/aureus_v0.1_2026-07-27.ogxf", ctypes.byref(err))

ev = Eval()
lib.ogxf_eval_ogid(model, ogid.encode(), ctypes.byref(ev))
print(list(ev.probs), ev.equity)
```

For a sweep, `ogxf_eval_batch` takes an array of `OgxfBoard` and fills
`5 * count` floats in one crossing, which is worth reaching for once the
per-position FFI overhead starts to rival the forward pass.

## Publishing to hedgehog-public

The header, implementation and example are listed in `scripts/sync_public.py`,
so a sync carries them over. The public `Makefile` is `PUBLIC_ONLY` (hand-edited,
never generated), so the `libogxf` target has to be added there by hand. The
mirror's existing `ENGINE_OBJS` is already the right source set, so the public
target is `ENGINE_OBJS` plus `ogxf_capi.o`, rebuilt `-fPIC -fvisibility=hidden`.
