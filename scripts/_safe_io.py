"""Bounded reads and same-directory atomic output for the asset scripts."""
import os
import tempfile
from contextlib import contextmanager


def read_bounded(stream, limit):
    data = stream.read(limit + 1)
    if len(data) > limit:
        raise ValueError(f"input exceeds {limit} bytes")
    return data


def read_response(response, limit):
    declared = response.headers.get("Content-Length")
    length = int(declared) if declared is not None else None
    if length is not None and not 0 <= length <= limit:
        raise ValueError(f"invalid response length: {length} (limit {limit})")
    data = read_bounded(response, limit)
    if length is not None and len(data) != length:
        raise ValueError(f"incomplete response: expected {length} bytes, got {len(data)}")
    return data


@contextmanager
def atomic_output(path, mode, **kwargs):
    # Close before replacing: Windows will not rename an open temporary file.
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(
            mode=mode, dir=path.parent, prefix=f".{path.name}.", suffix=".tmp",
            delete=False, **kwargs,
        ) as stream:
            temporary = stream.name
            yield stream
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            try:
                os.unlink(temporary)
            except FileNotFoundError:
                pass
