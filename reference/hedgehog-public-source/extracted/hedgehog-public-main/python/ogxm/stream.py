"""OGXM streams (``.ogxms``): many OGXM v2 files back to back.

The format is ``docs/documentation/OGXM_FORMAT_SPEC.md`` 2.6. Every rule runs in
``libogxm`` (``src/match/ogxm2_stream.cpp``): this module only buffers bytes
from a file object and asks the codec to frame, verify and resync, so Python
holds no second copy of the framing.

``iter_stream`` reads any binary file object, a
``zstandard.ZstdDecompressor().stream_reader(...)`` included, and yields each
member's bytes. A truncated tail (S4) raises ``StreamTruncated`` after every
complete member has been yielded, so a cancelled download still reads. A
corrupt member raises ``StreamCorrupt`` under ``strict``; otherwise the reader
resumes at the next member that verifies with a checksum (S5) and reports the
skipped range to ``on_skip``.
"""

from __future__ import annotations

import ctypes
from collections.abc import Callable, Iterator
from typing import BinaryIO

from ._lib import load_library, rule_name

HEADER = 16
CHUNK = 1 << 16

_OK, _NEED_MORE = 0, 1


class StreamError(Exception):
    """A stream that did not read cleanly, at byte ``offset``."""

    def __init__(self, message: str, offset: int):
        super().__init__(f"{message} at offset {offset}")
        self.offset = offset


class StreamCorrupt(StreamError):
    """A member that is not framed or fails validation; ``rule`` names why."""

    def __init__(self, offset: int, rule: str):
        super().__init__(f"invalid member ({rule})", offset)
        self.rule = rule


class StreamTruncated(StreamError):
    """The stream ends inside a member: ``length`` trailing bytes are incomplete."""

    def __init__(self, offset: int, length: int):
        super().__init__(f"truncated: {length} trailing bytes", offset)
        self.length = length


def _frame(data: bytes) -> tuple[int, int]:
    size = ctypes.c_size_t(0)
    rc = load_library().ogxm_stream_next(data, len(data), ctypes.byref(size))
    return rc, size.value


def _resync(data: bytes, start: int) -> tuple[int, int]:
    at = ctypes.c_size_t(0)
    rc = load_library().ogxm_stream_resync(data, len(data), start, ctypes.byref(at))
    return rc, at.value


def verify(data: bytes) -> tuple[str | None, bool]:
    """(the v2 rule ``data`` breaks or None, whether a known CSUM verified)."""
    checksummed = ctypes.c_int(0)
    rule = load_library().ogxm_v2_verify(data, len(data), ctypes.byref(checksummed))
    return (rule_name(rule) if rule else None), bool(checksummed.value)


def match_digest(data: bytes) -> bytes:
    """The 32 bytes a v2 file joins its match by (S2).

    The ``match_digest`` of its own ``MTCH`` and ``GAME`` (spec 6.1), or, for an
    Analysis-shape file, the digest its analysis is bound to.
    """
    out = ctypes.create_string_buffer(32)
    rule = load_library().ogxm_match_digest(data, len(data), out)
    if rule:
        raise ValueError(f"not a valid OGXM v2 file ({rule_name(rule)})")
    return out.raw


def _le32(data: bytes | bytearray, at: int) -> int:
    return int.from_bytes(data[at:at + 4], "little")


class _Buffer:
    """The unread bytes of a file object, refilled on demand."""

    def __init__(self, fileobj: BinaryIO):
        self.fileobj = fileobj
        self.buf = bytearray()
        self.pos = 0
        self.base = 0  # stream offset of buf[0]
        self.eof = False

    @property
    def avail(self) -> int:
        return len(self.buf) - self.pos

    @property
    def offset(self) -> int:
        return self.base + self.pos

    def view(self) -> bytes:
        return bytes(memoryview(self.buf)[self.pos:])

    def fill(self, want: int) -> bool:
        while self.avail < want and not self.eof:
            if self.pos and self.pos >= len(self.buf) // 2:
                del self.buf[:self.pos]
                self.base += self.pos
                self.pos = 0
            data = self.fileobj.read(max(want - self.avail, CHUNK))
            if data:
                self.buf += data
            else:
                self.eof = True
        return self.avail >= want

    def need(self, at: int) -> int:
        """Bytes past ``pos`` the candidate at ``at`` needs before it can be framed."""
        have = self.avail - at
        return at + (HEADER if have < HEADER else _le32(self.buf, self.pos + at + 12))

    def peek(self, n: int) -> bytes:
        return bytes(memoryview(self.buf)[self.pos:self.pos + n])

    def take(self, n: int) -> bytes:
        out = self.peek(n)
        self.pos += n
        return out


def _skip_to_candidate(b: _Buffer) -> tuple[int, int]:
    """S5: advance to the next verified member; returns the skipped (offset, length)."""
    start, dropped, frm = b.offset, 0, 1  # the failed member's own magic is not a candidate
    while True:
        rc, at = _resync(b.view(), frm)
        if rc == _OK:
            b.pos += at
            return start, dropped + at
        if rc == _NEED_MORE:
            if not b.fill(b.need(at)):
                frm = at + 1
            continue
        # No candidate before `at`: release those bytes.
        b.pos += at
        dropped += at
        frm = 0
        if b.eof:
            dropped += b.avail
            b.pos = len(b.buf)
            return start, dropped
        b.fill(b.avail + CHUNK)


def iter_stream(
    fileobj: BinaryIO,
    *,
    strict: bool = True,
    on_skip: Callable[[int, int], None] | None = None,
) -> Iterator[bytes]:
    """Each valid member of the stream read from ``fileobj``, in order.

    Raises ``StreamTruncated`` after the last complete member when the stream
    ends inside one, and ``StreamCorrupt`` at a corrupt member under ``strict``.
    Without ``strict`` it calls ``on_skip(offset, length)`` for every range it
    skips and carries on.
    """
    b = _Buffer(fileobj)
    while True:
        b.fill(HEADER)
        if b.avail == 0:
            return
        rc, size = _frame(b.view())
        rule = "framing"
        if rc == _NEED_MORE:
            if b.fill(b.need(0)):
                continue
            # A verified member further on means this file_size is corrupt, not cut short.
            if strict or _resync(b.view(), 1)[0] != _OK:
                raise StreamTruncated(b.offset, b.avail)
            rule = "file size"
        elif rc == _OK:
            rule, _ = verify(b.peek(size))
            if rule is None:
                yield b.take(size)
                continue
        if strict:
            raise StreamCorrupt(b.offset, rule)
        offset, length = _skip_to_candidate(b)
        if on_skip:
            on_skip(offset, length)


class StreamWriter:
    """Appends members to a stream, refusing any a reader could not trust (S1, S3)."""

    def __init__(self, fileobj: BinaryIO):
        self.fileobj = fileobj

    def write(self, member: bytes) -> None:
        rc, size = _frame(member)
        if rc != _OK or size != len(member):
            raise ValueError("not a single OGXM v2 file")
        rule, checksummed = verify(member)
        if rule:
            raise ValueError(f"not a valid OGXM v2 file ({rule})")
        if not checksummed:
            raise ValueError("a stream member must carry CSUM (spec 2.6, S3)")
        self.fileobj.write(member)
