#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Drop embedded render and capture metadata without touching image data."""

import argparse
from pathlib import Path
import struct
import zlib


PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
TEXT_CHUNKS = {b"tEXt", b"zTXt", b"iTXt"}
RENDER_KEYS = {b"file", b"date", b"time", b"frame", b"camera", b"scene", b"rendertime", b"memory"}


def without_render_metadata(image: bytes) -> bytes:
    if not image.startswith(PNG_SIGNATURE):
        raise ValueError("Invalid PNG signature")
    data = memoryview(image)
    offset = len(PNG_SIGNATURE)
    retained = [PNG_SIGNATURE]
    while offset + 12 <= len(data):
        length, kind = struct.unpack_from(">I4s", data, offset)
        end = offset + 12 + length
        if end > len(data):
            raise ValueError("Truncated PNG chunk")
        stored_crc, = struct.unpack_from(">I", data, end - 4)
        if zlib.crc32(data[offset + 4:end - 4]) != stored_crc:
            raise ValueError("Invalid PNG chunk CRC")
        # EXIF may include the computer, owner, camera or capture location.
        # Keep colour profiles, pixels and attribution in unrelated text chunks.
        render_text = False
        if kind in TEXT_CHUNKS:
            payload = bytes(data[offset + 8:end - 4])
            keyword, separator, _ = payload.partition(b"\x00")
            if not separator:
                raise ValueError("Invalid PNG text chunk")
            render_text = keyword.strip().lower() in RENDER_KEYS
        if kind != b"eXIf" and not render_text:
            retained.append(data[offset:end])
        if kind == b"IEND":
            if length or end != len(data):
                raise ValueError("Unexpected data after PNG image")
            return b"".join(retained)
        offset = end
    raise ValueError("Missing PNG end chunk")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("source", nargs="+", type=Path)
    options = parser.parse_args()
    options.output_dir.mkdir(parents=True, exist_ok=True)
    for source in options.source:
        target = options.output_dir / source.name
        try:
            cleaned = without_render_metadata(source.read_bytes())
        except ValueError as error:
            parser.error(f"{source.name}: {error}")
        if not target.is_file() or target.read_bytes() != cleaned:
            target.write_bytes(cleaned)


if __name__ == "__main__":
    main()
