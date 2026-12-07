"""Checking the Ed25519 signatures an OGXM file carries (spec 8).

An analysis block's ``SIGN`` vouches for one block's evaluations bound to the
match's moves; an ``MSIG`` vouches for the match itself. The bytes each covers
come from ``libogxm`` (the signing payload functions), so this module only runs
the Ed25519 check. That check needs the optional ``cryptography`` package
(``pip install ogxm[verify]``); the payload functions need nothing.

A verifier trusts a key, not a file: pass the publisher's keys for the purpose
being checked (HedgeHog lists them at ``/api/v1/analysis/signing-keys``, each
with its purpose). Without ``keys`` any well-formed signature over the right
bytes passes, which proves integrity and nothing about who signed.
"""

from __future__ import annotations

import base64
import ctypes
import json
from collections.abc import Iterable

from ._lib import load_library, take_bytes
from .codec import binary_to_json


def _call_payload(fn: str, arg, idx: int) -> bytes:
    out = ctypes.POINTER(ctypes.c_uint8)()
    out_len = ctypes.c_uint32(0)
    rc = getattr(load_library(), fn)(arg, len(arg), idx, ctypes.byref(out), ctypes.byref(out_len))
    if rc != 0:
        raise RuntimeError(f"{fn} failed (code {rc})")
    return take_bytes(out, out_len.value)


def analysis_payload(doc: dict, index: int, *, v2: bool = True) -> bytes:
    """The bytes analysis block ``index`` of an OGXM JSON document signs (spec 8.1.1)."""
    fn = "ogxm_analysis_signing_payload" if v2 else "ogxm_signing_payload"
    return _call_payload(fn, json.dumps(doc).encode("utf-8"), index)


def match_payload(doc: dict, index: int) -> bytes:
    """The bytes ``match_signatures[index]`` signs (spec 8.6)."""
    return _call_payload("ogxm_match_signing_payload", json.dumps(doc).encode("utf-8"), index)


def v1_payload(data: bytes, index: int) -> bytes:
    """The payload of a v1 file's analysis block, from its own bytes.

    The only input a v1 signature verifies against: the JSON projection is not
    an identity on v1.
    """
    buf = (ctypes.c_uint8 * len(data)).from_buffer_copy(data)
    return _call_payload("ogxm_v1_signing_payload", buf, index)


def analysis_blocks(doc: dict) -> list[dict]:
    """A JSON document's analysis info objects, in file order."""
    infos = doc.get("analyses_info")
    if isinstance(infos, list):
        return infos
    info = doc.get("analysis_info")
    return [info] if isinstance(info, dict) else []


def check(sig: object, payload, keys: Iterable[bytes] | None) -> bool:
    """Whether signature object ``sig`` is valid over ``payload()`` and by a key in ``keys``.

    ``payload`` is called only once the signature is well formed. Never raises.
    """
    from cryptography.exceptions import InvalidSignature
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

    if not isinstance(sig, dict) or not sig.get("signature"):
        return False
    trusted = None if keys is None else set(keys)
    try:
        if sig.get("public_key"):
            candidates = [base64.b64decode(sig["public_key"])]
            if trusted is not None and candidates[0] not in trusted:
                return False
        else:
            candidates = list(trusted or ())
        raw_sig = base64.b64decode(sig["signature"])
        data = payload()
    except Exception:
        return False
    for key in candidates:
        try:
            Ed25519PublicKey.from_public_bytes(key).verify(raw_sig, data)
            return True
        except (InvalidSignature, ValueError):
            continue
    return False


def verify_analysis(data: bytes, index: int = 0, keys: Iterable[bytes] | None = None) -> bool:
    """Whether analysis block ``index`` of an OGXM file carries a valid, trusted signature."""
    try:
        doc = binary_to_json(data)
    except RuntimeError:
        return False
    blocks = analysis_blocks(doc)
    if index >= len(blocks):
        return False
    if int.from_bytes(data[4:6], "little") == 1:
        return check(blocks[index].get("signature"), lambda: v1_payload(data, index), keys)
    return check(blocks[index].get("signature"), lambda: analysis_payload(doc, index), keys)


def verify_match(data: bytes, index: int = 0, keys: Iterable[bytes] | None = None) -> bool:
    """Whether ``match_signatures[index]`` of an OGXM v2 file is valid and trusted."""
    try:
        doc = binary_to_json(data)
    except RuntimeError:
        return False
    sigs = doc.get("match_signatures")
    if not isinstance(sigs, list) or index >= len(sigs):
        return False
    return check(sigs[index], lambda: match_payload(doc, index), keys)
