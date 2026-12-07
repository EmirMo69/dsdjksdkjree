"""OGXM, the backgammon match format: the codec, streams and signature checks.

A thin ctypes layer over ``libogxm`` (bundled in the wheel), so every rule of
``OGXM_FORMAT_SPEC.md`` runs in the one codec and Python holds no copy of it.

    import ogxm
    doc = ogxm.binary_to_json(open("match.ogxm", "rb").read())
    with open("month.ogxms", "rb") as f:
        for member in ogxm.iter_stream(f):
            ...
"""

from ._lib import load_library
from .codec import (
    ConversionRefused, OgxmError, binary_to_json, is_field_name, is_ogxm_binary,
    json_to_binary, library_version, reader_major, v1_to_v2, v2_problem,
)
from .signature import verify_analysis, verify_match
from .stream import (
    StreamCorrupt, StreamError, StreamTruncated, StreamWriter, iter_stream, match_digest, verify,
)

__all__ = [
    "ConversionRefused", "OgxmError", "StreamCorrupt", "StreamError", "StreamTruncated",
    "StreamWriter", "binary_to_json", "is_field_name", "is_ogxm_binary", "iter_stream",
    "json_to_binary", "library_version", "load_library", "match_digest", "reader_major",
    "v1_to_v2", "v2_problem", "verify", "verify_analysis", "verify_match",
]
