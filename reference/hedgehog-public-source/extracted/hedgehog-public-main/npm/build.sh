#!/usr/bin/env bash
# Builds the npm package's codec: libogxm compiled to WebAssembly, the same
# sources and the same C ABI (src/match/ogxm_bindings.cpp) the Python wheel
# bundles natively, so the two packages run one codec.
#
# Needs Emscripten on PATH (source emsdk_env.sh). Run from anywhere; the output
# lands beside the package's JS. One compile is linked twice, because a module
# built for node imports node's own modules, which a browser bundler refuses:
# src/libogxm.web.mjs and src/libogxm.node.mjs, chosen by package.json's
# `#libogxm` import. Each embeds its wasm (SINGLE_FILE), so a consumer needs no
# loader configuration in node, a browser or a bundler.
#
# Highway is built for its static WASM SIMD target, as the engine's WASM is.
# Do not "simplify" it to HWY_COMPILE_ONLY_SCALAR: the replay's move generator
# fails under that target, and the codec then projects every ply without its
# ogid_before/ogid_after, silently (test/smoke.test.mjs pins it).
#
# The version is python/pyproject.toml's, and the build fails when package.json
# or the library itself (ogxm_version()) names another, so a tag ships one
# version across PyPI, npm and the tools tarball.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
cd "$ROOT"

VERSION="$(sed -n 's/^version = "\(.*\)"$/\1/p' python/pyproject.toml)"
PKG_VERSION="$(node -p "require('$HERE/package.json').version")"
if [ "$PKG_VERSION" != "$VERSION" ]; then
    echo "build: npm/package.json says $PKG_VERSION, python/pyproject.toml says $VERSION" >&2
    exit 1
fi

# libogxm's sources: every src/match/ogxm*.cpp but the engine's own WASM shim.
SOURCES=$(ls src/match/ogxm*.cpp | grep -v '/ogxm_wasm\.cpp$')

EXPORTS='["_malloc","_free","_ogxm_json_to_binary","_ogxm_binary_to_json","_ogxm_bindings_free",
"_ogxm_signing_payload","_ogxm_match_signing_payload","_ogxm_analysis_signing_payload",
"_ogxm_v1_signing_payload","_ogxm_v1_to_v2","_ogxm_v2_check_json","_ogxm_v2_is_field_name",
"_ogxm_v2_rule_name","_ogxm_reader_major","_ogxm_version","_ogxm_stream_next",
"_ogxm_stream_resync","_ogxm_v2_verify","_ogxm_match_digest"]'

OBJ="$HERE/build"
rm -rf "$OBJ"
mkdir -p "$OBJ"
for src in $SOURCES src/backgammon.cpp src/ogid.cpp hwy/hwy/targets.cc hwy/hwy/abort.cc; do
    em++ -std=c++17 -O3 -Isrc -Ihwy -Ilib -I. -DHWY_COMPILE_ONLY_STATIC=1 -msimd128 \
        -c "$src" -o "$OBJ/$(basename "${src%.*}").o" &
done
wait

link() {
    em++ -O3 "$OBJ"/*.o \
        -s MODULARIZE=1 -s EXPORT_ES6=1 -s EXPORT_NAME=createLibogxm \
        -s SINGLE_FILE=1 -s ALLOW_MEMORY_GROWTH=1 -s ENVIRONMENT="$1" \
        -s EXPORTED_FUNCTIONS="$(echo "$EXPORTS" | tr -d '\n')" \
        -s EXPORTED_RUNTIME_METHODS='["HEAPU8","HEAPU32","UTF8ToString","stringToUTF8","lengthBytesUTF8"]' \
        -lm -o "$2"
}
link web,worker "$HERE/src/libogxm.web.mjs"
link node "$HERE/src/libogxm.node.mjs"
rm -rf "$OBJ"

BUILT="$(cd "$HERE" && node --input-type=module -e "import { libraryVersion } from './src/index.js'; console.log(libraryVersion())")"
if [ "$BUILT" != "$VERSION" ]; then
    echo "build: libogxm reports $BUILT, the package says $VERSION" >&2
    exit 1
fi
# The licence is the mirror's (a public-only file), where the release builds.
if [ -f LICENSE ]; then cp LICENSE "$HERE/LICENSE"; fi
ls -l "$HERE"/src/libogxm.*.mjs
