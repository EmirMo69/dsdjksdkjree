"""Finding and binding ``libogxm``, the codec every function here calls.

The library is looked for in order: the path given to ``load_library()``,
``LIBOGXM_PATH``, the copy a wheel bundles beside this file, and the
``build/libogxm.so`` of the source tree this package sits in. The first that
exists is loaded once; a later ``load_library()`` call is refused rather than
silently swapping codecs under objects already decoded by the first.
"""

from __future__ import annotations

import ctypes
import os
from pathlib import Path

_HERE = Path(__file__).resolve().parent
_NAME = "libogxm.so"

_u8p = ctypes.POINTER(ctypes.c_uint8)
_OUT_BYTES = [ctypes.POINTER(_u8p), ctypes.POINTER(ctypes.c_uint32)]
_size_p = ctypes.POINTER(ctypes.c_size_t)

# name -> (argtypes, restype): the C ABI of src/match/ogxm_bindings.cpp.
_SIGNATURES = {
    "ogxm_json_to_binary": ([ctypes.c_char_p, ctypes.c_uint32] + _OUT_BYTES, ctypes.c_int),
    "ogxm_binary_to_json": ([_u8p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_char_p),
                             ctypes.POINTER(ctypes.c_uint32)], ctypes.c_int),
    "ogxm_bindings_free": ([ctypes.c_void_p], None),
    "ogxm_signing_payload": ([ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32] + _OUT_BYTES,
                             ctypes.c_int),
    "ogxm_match_signing_payload": ([ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32] + _OUT_BYTES,
                                   ctypes.c_int),
    "ogxm_analysis_signing_payload": ([ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32] + _OUT_BYTES,
                                      ctypes.c_int),
    "ogxm_v1_signing_payload": ([_u8p, ctypes.c_uint32, ctypes.c_uint32] + _OUT_BYTES, ctypes.c_int),
    "ogxm_v1_to_v2": ([_u8p, ctypes.c_uint32] + _OUT_BYTES + [ctypes.POINTER(ctypes.c_int)],
                      ctypes.c_int),
    "ogxm_v2_check_json": ([ctypes.c_char_p, ctypes.c_uint32], ctypes.c_int),
    "ogxm_v2_is_field_name": ([ctypes.c_char_p], ctypes.c_int),
    "ogxm_v2_rule_name": ([ctypes.c_int], ctypes.c_char_p),
    "ogxm_reader_major": ([], ctypes.c_int),
    "ogxm_version": ([], ctypes.c_char_p),
    "ogxm_stream_next": ([ctypes.c_char_p, ctypes.c_size_t, _size_p], ctypes.c_int),
    "ogxm_stream_resync": ([ctypes.c_char_p, ctypes.c_size_t, ctypes.c_size_t, _size_p], ctypes.c_int),
    "ogxm_v2_verify": ([ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_int)], ctypes.c_int),
    "ogxm_match_digest": ([ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p], ctypes.c_int),
}

_lib: ctypes.CDLL | None = None
_path: str | None = None


def _candidates() -> list[str]:
    return [p for p in (
        os.environ.get("LIBOGXM_PATH", ""),
        str(_HERE / _NAME),
        str(_HERE.parents[1] / "build" / _NAME),
    ) if p]


def load_library(path: str | None = None) -> ctypes.CDLL:
    """The bound codec, loading it from ``path`` or the search order on first use."""
    global _lib, _path
    if _lib is not None:
        if path and os.path.realpath(path) != os.path.realpath(_path):
            raise RuntimeError(f"libogxm is already loaded from {_path}")
        return _lib
    found = path if path else next((p for p in _candidates() if os.path.isfile(p)), None)
    if not found or not os.path.isfile(found):
        raise RuntimeError(f"{_NAME} not found; set LIBOGXM_PATH or build it with `make libogxm`")
    lib = ctypes.CDLL(found)
    for name, (argtypes, restype) in _SIGNATURES.items():
        fn = getattr(lib, name)
        fn.argtypes = argtypes
        fn.restype = restype
    _lib, _path = lib, found
    return lib


def take_bytes(out: ctypes.POINTER(ctypes.c_uint8), length: int) -> bytes:
    """Copy a codec-allocated buffer and free it."""
    try:
        return bytes(out[:length])
    finally:
        load_library().ogxm_bindings_free(out)


def rule_name(rule: int) -> str:
    """The spec's name for a v2 rule number (``"csum"``, ``"turn"``, ...)."""
    return load_library().ogxm_v2_rule_name(rule).decode()
