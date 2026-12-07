#!/usr/bin/env bash
# Builds one architecture's release of the OGXM codec, into dist/:
#
#   ogxm-<ver>-py3-none-manylinux_*.whl   the Python package, libogxm bundled
#   ogxm-tools-<ver>-linux-<arch>.tar.gz  libogxm.so, ogxm_convert, ogxm_stream
#
# Run it from a checkout of the public mirror inside a manylinux container
# (quay.io/pypa/manylinux_2_28_<arch>), which is what the mirror's CI does on an
# `ogxm-v*` tag; the old glibc there is what makes the result run on newer
# hosts. Everything is built with NATIVE=0: a release never carries the build
# host's -march=native. JOBS caps make's parallelism (default: every core).
#
# The version is python/pyproject.toml's. The script fails when the library
# built reports a different one (ogxm_version()), or when CI_COMMIT_TAG names
# another, so a tag can only ever ship the codec it names.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
PY="${PYTHON:-/opt/python/cp311-cp311/bin/python}"
JOBS="${JOBS:-$(nproc)}"
OUT="$ROOT/build/release"
DIST="$ROOT/dist"

VERSION="$(sed -n 's/^version = "\(.*\)"$/\1/p' python/pyproject.toml)"
if [ -n "${CI_COMMIT_TAG:-}" ] && [ "$CI_COMMIT_TAG" != "ogxm-v$VERSION" ]; then
    echo "release: tag $CI_COMMIT_TAG does not name the package's version $VERSION" >&2
    exit 1
fi

rm -rf "$OUT" "$DIST"
mkdir -p "$OUT" "$DIST"
make -j"$JOBS" NATIVE=0 OBJ_DIR="$OUT/obj" BUILD_DIR="$OUT" \
    "$OUT/libogxm.so" "$OUT/ogxm_convert" "$OUT/ogxm_stream"

OGXM_LIB="$OUT/libogxm.so" "$PY" -m pip wheel -q --no-deps -w "$OUT/wheel" ./python
auditwheel repair -w "$DIST" "$OUT"/wheel/ogxm-*.whl

# The repaired wheel, installed away from the tree, must load and name its version.
"$PY" -m venv "$OUT/venv"
"$OUT/venv/bin/pip" install -q "$DIST"/ogxm-*.whl
BUILT="$(cd / && env -u LIBOGXM_PATH "$OUT/venv/bin/python" -c 'import ogxm; print(ogxm.library_version())')"
if [ "$BUILT" != "$VERSION" ]; then
    echo "release: libogxm reports $BUILT, the package says $VERSION" >&2
    exit 1
fi

TOOLS="ogxm-tools-$VERSION-linux-$(uname -m)"
mkdir -p "$OUT/$TOOLS"
cp "$OUT/libogxm.so" "$OUT/ogxm_convert" "$OUT/ogxm_stream" LICENSE "$OUT/$TOOLS/"
tar -C "$OUT" -czf "$DIST/$TOOLS.tar.gz" "$TOOLS"
ls -l "$DIST"
