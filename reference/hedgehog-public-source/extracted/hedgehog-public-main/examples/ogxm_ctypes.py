#!/usr/bin/env python3
"""OGXM Python bindings demo (ctypes over libogxm.so).

The C++ OGXM library is the single implementation; Python reaches it through a
thin C ABI (src/match/ogxm_bindings.cpp) compiled into a shared object.

Build the library first:

    make libogxm            # produces build/libogxm.so

Then:

    python3 examples/ogxm_ctypes.py                 # JSON -> binary -> JSON demo
    python3 examples/ogxm_ctypes.py match.ogxm       # load a file, print its JSON
    python3 examples/ogxm_ctypes.py old.ogxm new.ogxm   # convert any file to v2

The JSON shape is documented in docs/OGXM_JSON_SPEC.md; the binary layout in
docs/OGXM_FORMAT_SPEC.md. The reader takes v2 and v1 files alike and gives both
the v2 projection; the writer writes v2.
"""

import ctypes
import json
import sys
from pathlib import Path

# ---------------------------------------------------------------------------
# Load the shared library
# ---------------------------------------------------------------------------

_LIB_PATH = Path(__file__).resolve().parent.parent / "build" / "libogxm.so"
if not _LIB_PATH.exists():
    sys.exit(f"libogxm not found at {_LIB_PATH} — run `make libogxm` first.")

_lib = ctypes.CDLL(str(_LIB_PATH))

# int ogxm_json_to_binary(const char*, uint32, uint8_t**, uint32*)
_lib.ogxm_json_to_binary.argtypes = [
    ctypes.c_char_p, ctypes.c_uint32,
    ctypes.POINTER(ctypes.POINTER(ctypes.c_uint8)), ctypes.POINTER(ctypes.c_uint32),
]
_lib.ogxm_json_to_binary.restype = ctypes.c_int

# int ogxm_binary_to_json(const uint8_t*, uint32, char**, uint32*)
_lib.ogxm_binary_to_json.argtypes = [
    ctypes.c_char_p, ctypes.c_uint32,
    ctypes.POINTER(ctypes.c_char_p), ctypes.POINTER(ctypes.c_uint32),
]
_lib.ogxm_binary_to_json.restype = ctypes.c_int

# int ogxm_analysis_signing_payload(const char*, uint32, uint32, uint8_t**, uint32*)
_lib.ogxm_analysis_signing_payload.argtypes = [
    ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32,
    ctypes.POINTER(ctypes.POINTER(ctypes.c_uint8)), ctypes.POINTER(ctypes.c_uint32),
]
_lib.ogxm_analysis_signing_payload.restype = ctypes.c_int

# int ogxm_v1_to_v2(const uint8_t*, uint32, uint8_t**, uint32*, int* rule)
_lib.ogxm_v1_to_v2.argtypes = [
    ctypes.c_char_p, ctypes.c_uint32,
    ctypes.POINTER(ctypes.POINTER(ctypes.c_uint8)), ctypes.POINTER(ctypes.c_uint32),
    ctypes.POINTER(ctypes.c_int),
]
_lib.ogxm_v1_to_v2.restype = ctypes.c_int

# int ogxm_reader_major(void), const char* ogxm_v2_rule_name(int)
_lib.ogxm_reader_major.argtypes = []
_lib.ogxm_reader_major.restype = ctypes.c_int
_lib.ogxm_v2_rule_name.argtypes = [ctypes.c_int]
_lib.ogxm_v2_rule_name.restype = ctypes.c_char_p

# void ogxm_bindings_free(void*)
_lib.ogxm_bindings_free.argtypes = [ctypes.c_void_p]
_lib.ogxm_bindings_free.restype = None


# ---------------------------------------------------------------------------
# Pythonic wrappers
# ---------------------------------------------------------------------------

def json_to_binary(json_str: str) -> bytes:
    """Serialize an OGXM JSON string to the compact binary format."""
    out_data = ctypes.POINTER(ctypes.c_uint8)()
    out_len = ctypes.c_uint32(0)
    encoded = json_str.encode("utf-8")
    rc = _lib.ogxm_json_to_binary(encoded, len(encoded),
                                  ctypes.byref(out_data), ctypes.byref(out_len))
    if rc != 0:
        raise ValueError(f"ogxm_json_to_binary failed (code {rc})")
    try:
        return bytes(ctypes.cast(
            out_data, ctypes.POINTER(ctypes.c_uint8 * out_len.value)).contents)
    finally:
        _lib.ogxm_bindings_free(out_data)


def binary_to_json(data: bytes) -> str:
    """Parse binary OGXM to its JSON string (positions replayed inline)."""
    out_json = ctypes.c_char_p()
    out_len = ctypes.c_uint32(0)
    rc = _lib.ogxm_binary_to_json(data, len(data),
                                  ctypes.byref(out_json), ctypes.byref(out_len))
    if rc != 0:
        raise ValueError(f"ogxm_binary_to_json failed (code {rc})")
    try:
        return ctypes.string_at(out_json, out_len.value).decode("utf-8")
    finally:
        _lib.ogxm_bindings_free(out_json)


def to_v2(data: bytes) -> bytes:
    """Convert OGXM bytes of either major version to v2 bytes."""
    out_data = ctypes.POINTER(ctypes.c_uint8)()
    out_len = ctypes.c_uint32(0)
    rule = ctypes.c_int(0)
    rc = _lib.ogxm_v1_to_v2(data, len(data), ctypes.byref(out_data),
                            ctypes.byref(out_len), ctypes.byref(rule))
    if rc != 0:
        why = _lib.ogxm_v2_rule_name(rule.value).decode() if rule.value else "v1 reader"
        raise ValueError(f"ogxm_v1_to_v2 failed (code {rc}, rule {why})")
    try:
        return bytes(ctypes.cast(
            out_data, ctypes.POINTER(ctypes.c_uint8 * out_len.value)).contents)
    finally:
        _lib.ogxm_bindings_free(out_data)


def signing_payload(json_str: str, analysis_index: int = 0) -> bytes:
    """Return the bytes an analysis block's v2 SIGN signs (spec 8.1.1).

    The actual Ed25519 sign/verify lives in the caller (this only exposes the
    exact message so every producer and verifier agrees on it). A signature in
    a v1 file signs a different payload, ogxm_v1_signing_payload over the
    file's own bytes.
    """
    out_data = ctypes.POINTER(ctypes.c_uint8)()
    out_len = ctypes.c_uint32(0)
    encoded = json_str.encode("utf-8")
    rc = _lib.ogxm_analysis_signing_payload(encoded, len(encoded), analysis_index,
                                   ctypes.byref(out_data), ctypes.byref(out_len))
    if rc != 0:
        raise ValueError(f"ogxm_analysis_signing_payload failed (code {rc})")
    try:
        return bytes(ctypes.cast(
            out_data, ctypes.POINTER(ctypes.c_uint8 * out_len.value)).contents)
    finally:
        _lib.ogxm_bindings_free(out_data)


# ---------------------------------------------------------------------------
# Demo
# ---------------------------------------------------------------------------

# White opens 31, Black replies 66, White plays 21. `color` is the engine's
# side number (1 White, 0 Black) and `action_id` the roll (spec 9.14); the
# writer replays every play and refuses an illegal one.
_DEMO = {
    "ogxm": {"major": 2, "minor": 0},
    "match_length": 7,
    "variant": "backgammon",
    "player_white": "Alice",
    "player_black": "Bob",
    "crawford": True,
    "games": [{
        "plies": [
            {"color": 1, "action_id": 2,
             "moves": [{"from": 17, "pips": 3}, {"from": 19, "pips": 1}]},
            {"color": 0, "action_id": 20,
             "moves": [{"from": 24, "pips": 6}, {"from": 24, "pips": 6},
                       {"from": 13, "pips": 6}, {"from": 13, "pips": 6}]},
            {"color": 1, "action_id": 1,
             "moves": [{"from": 1, "pips": 2}, {"from": 3, "pips": 1}]},
        ],
    }],
}


def main() -> int:
    if len(sys.argv) >= 3:
        Path(sys.argv[2]).write_bytes(to_v2(Path(sys.argv[1]).read_bytes()))
        return 0
    if len(sys.argv) == 2:
        print(binary_to_json(Path(sys.argv[1]).read_bytes()))
        return 0

    # JSON -> binary -> JSON -> binary, which must reproduce the first binary.
    print(f"libogxm reads OGXM up to major {_lib.ogxm_reader_major()}")
    binary = json_to_binary(json.dumps(_DEMO))
    print(f"serialized {len(binary)} bytes (magic {binary[:4].decode('ascii')}, "
          f"major {binary[4]})")
    restored = binary_to_json(binary)
    last = json.loads(restored)["games"][0]["plies"][-1]["ogid_after"]
    print(f"replayed position after the third play: {last}")
    ok = json_to_binary(restored) == binary
    print(f"round-trip {'OK' if ok else 'MISMATCH'} "
          f"(binary -> JSON -> binary is {'' if ok else 'NOT '}identical)")
    return 0 if ok else 2


if __name__ == "__main__":
    raise SystemExit(main())
