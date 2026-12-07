"""OGXM bytes to and from the JSON projection, and the v2 rules over a document.

Every rule runs in ``libogxm``: this module marshals bytes and names errors, and
holds no second copy of the format. The JSON projection (``OGXM_JSON_SPEC.md``)
is a view for programs, not an interchange format; the binary is the file.
"""

from __future__ import annotations

import ctypes
import json

from ._lib import load_library, rule_name, take_bytes

MAGIC = b"OGXM"

# ``ogxm::IOResult`` (src/match/ogxm_io.hpp): a bare code names nothing anybody
# can act on, and -7 (a malformed field) and -15 (a limit) want different fixes.
_IO_RESULT_NAMES = {
    -1: "file not found",
    -2: "read error",
    -3: "invalid magic",
    -4: "version mismatch",
    -6: "checksum mismatch",
    -7: "corrupt data",
    -9: "write error",
    -10: "file too large",
    -11: "invalid chunk",
    -12: "missing chunk",
    -14: "size mismatch",
    -15: "security limit exceeded",
    -16: "not representable in OGXM v1",
}


class OgxmError(RuntimeError):
    """The codec refused a conversion; ``code`` is its ``IOResult``."""

    def __init__(self, fn: str, code: int):
        super().__init__(f"{fn} failed: {_IO_RESULT_NAMES.get(code, 'unknown error')} (code {code})")
        self.code = code


class ConversionRefused(OgxmError):
    """A file the v1 ingest path will not write as v2; ``rule`` names why.

    ``rule`` is the v2 rule the file broke (``"resign"``, ``"turn"``, ...), or
    ``"v1 reader"`` when the frozen v1 reader refused the bytes themselves.
    """

    def __init__(self, code: int, rule: str):
        RuntimeError.__init__(self, f"ogxm_v1_to_v2 refused: {rule} "
                                    f"({_IO_RESULT_NAMES.get(code, 'unknown error')}, code {code})")
        self.code = code
        self.rule = rule


def is_ogxm_binary(data: bytes) -> bool:
    """Whether ``data`` starts with the OGXM magic."""
    return data[:4] == MAGIC


def json_to_binary(doc: dict | str) -> bytes:
    """An OGXM JSON document (a dict or its text) as OGXM bytes."""
    lib = load_library()
    raw = (json.dumps(doc) if isinstance(doc, dict) else doc).encode("utf-8")
    out = ctypes.POINTER(ctypes.c_uint8)()
    out_len = ctypes.c_uint32(0)
    rc = lib.ogxm_json_to_binary(raw, len(raw), ctypes.byref(out), ctypes.byref(out_len))
    if rc != 0:
        raise OgxmError("ogxm_json_to_binary", rc)
    return take_bytes(out, out_len.value)


def binary_to_json(data: bytes) -> dict:
    """OGXM bytes as their JSON projection, every ply's ``ogid_before``/``ogid_after`` replayed."""
    lib = load_library()
    buf = (ctypes.c_uint8 * len(data)).from_buffer_copy(data)
    out = ctypes.c_char_p()
    out_len = ctypes.c_uint32(0)
    rc = lib.ogxm_binary_to_json(buf, len(data), ctypes.byref(out), ctypes.byref(out_len))
    if rc != 0:
        raise OgxmError("ogxm_binary_to_json", rc)
    try:
        return json.loads(out.value[:out_len.value])
    finally:
        lib.ogxm_bindings_free(out)


def v1_to_v2(data: bytes) -> bytes:
    """OGXM bytes of either major version as v2 bytes; v2 bytes convert to themselves."""
    lib = load_library()
    buf = (ctypes.c_uint8 * len(data)).from_buffer_copy(data)
    out = ctypes.POINTER(ctypes.c_uint8)()
    out_len = ctypes.c_uint32(0)
    rule = ctypes.c_int(0)
    rc = lib.ogxm_v1_to_v2(buf, len(data), ctypes.byref(out), ctypes.byref(out_len), ctypes.byref(rule))
    if rc != 0:
        raise ConversionRefused(rc, rule_name(rule.value) if rule.value else "v1 reader")
    return take_bytes(out, out_len.value)


def v2_problem(doc: dict) -> str | None:
    """The v2 rule a JSON document breaks, or None when the v2 writer would write it."""
    raw = json.dumps(doc).encode("utf-8")
    rule = load_library().ogxm_v2_check_json(raw, len(raw))
    if rule == 0:
        return None
    return "invalid argument" if rule < 0 else rule_name(rule)


def is_field_name(name: str) -> bool:
    """Whether ``name`` is a v2 field name, which an ANNO key may not be (spec 8.4.2)."""
    return bool(load_library().ogxm_v2_is_field_name(name.encode("utf-8")))


def reader_major() -> int:
    """The newest OGXM major version the loaded codec reads."""
    return load_library().ogxm_reader_major()


def library_version() -> str:
    """The loaded codec's release, ``major.minor.patch``: the mirror's ``ogxm-v`` tag."""
    return load_library().ogxm_version().decode("ascii")
