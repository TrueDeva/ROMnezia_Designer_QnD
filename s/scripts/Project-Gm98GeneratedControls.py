"""Project exact GM98 control metadata for an installer-generated sample bank."""

import argparse
import hashlib
import json
from pathlib import Path
import struct


GM16_SHA256 = "3229b09b9d7d9f3f4793b0d9b34fe6abc75cfa4a2503c0c90f43ff651ba7f2c0"


def chunks(data):
    position = 0
    while position < len(data):
        kind, size = struct.unpack_from("<4sI", data, position)
        start = position + 8
        end = start + size
        if end > len(data):
            raise ValueError("Truncated DLS chunk")
        yield kind, data[start:end]
        position = end + (size & 1)


def child(data, kind, form=None):
    result, = (payload for tag, payload in chunks(data)
               if tag == kind and (form is None or payload[:4] == form))
    return result if form is None else result[4:]


def chunk(tag, payload):
    return tag + struct.pack("<I", len(payload)) + payload + bytes(len(payload) & 1)


def containers(data, form):
    for tag, payload in chunks(data):
        if tag == b"LIST" and payload[:4] == form:
            yield payload[4:]


def contains_pcm(data):
    for tag, payload in chunks(data):
        if tag == b"data" or (tag in (b"LIST", b"RIFF") and contains_pcm(payload[4:])):
            return True
    return False


def geometry(wsmp):
    size, root, tuning, _, _, loops = struct.unpack_from("<IHhiII", wsmp)
    loop = None
    if loops:
        _, _, start, length = struct.unpack_from("<IIII", wsmp, size)
        if length > 1:
            loop = {"start": start, "end": start + length}
    return dict(rootKey=root, tuneCents=tuning, loop=loop)


def project(source):
    if hashlib.sha256(source).hexdigest() != GM16_SHA256:
        raise ValueError("Expected the exact pinned GM16.DLS input")
    original = child(source, b"RIFF", b"DLS ")
    waves = child(original, b"LIST", b"wvpl")
    instruments = child(original, b"LIST", b"lins")
    if contains_pcm(instruments):
        raise ValueError("Unexpected PCM in DLS instrument metadata")

    assets, wave_controls = [], bytearray()
    for index, wave in enumerate(containers(waves, b"wave")):
        fmt = child(wave, b"fmt ")
        wsmp = child(wave, b"wsmp")
        _, _, rate = struct.unpack_from("<HHI", fmt)
        frames = len(child(wave, b"data")) // 2
        assets.append(dict(id=f"gm98-wave-{index:03}", sampleRate=rate, frames=frames,
                           **geometry(wsmp)))
        wave_controls += chunk(b"LIST", b"wave" + chunk(b"fmt ", fmt)
                               + chunk(b"wsmp", wsmp) + chunk(b"data", b""))

    patches = []
    for instrument in containers(instruments, b"ins "):
        region_count, bank, program = struct.unpack_from("<III", child(instrument, b"insh"))
        patch_id = (f"microsoft.gm98.drums.pc{program+1:03}" if bank & 0x80000000
                    else f"microsoft.gm98.msb{(bank >> 8) & 127:03}.pc{program+1:03}")
        zones = []
        for tag, region in chunks(child(instrument, b"LIST", b"lrgn")):
            if tag != b"LIST" or region[:4] not in (b"rgn ", b"rgn2"):
                continue
            body = region[4:]
            low, high, min_vel, max_vel = struct.unpack_from("<HHHH", child(body, b"rgnh"))
            asset = assets[struct.unpack_from("<I", child(body, b"wlnk"), 8)[0]]
            zones.append(dict(asset=asset["id"], keyLow=low, keyHigh=high,
                              velocityLow=max(1, min_vel), velocityHigh=max_vel,
                              **geometry(child(body, b"wsmp"))))
        if len(zones) != region_count:
            raise ValueError(f"GM98 region count mismatch for {patch_id}")
        patches.append(dict(id=patch_id, zones=zones))
    if len(assets) != 495 or len(patches) != 235 or len({patch["id"] for patch in patches}) != 235:
        raise ValueError("GM98 source topology differs from the pinned bank")
    controls = chunk(b"RIFF", b"DLS " + chunk(b"LIST", b"wvpl" + wave_controls)
                     + chunk(b"LIST", b"lins" + instruments))
    return controls, {"schema": 1, "patches": patches}, assets


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    controls, patches, assets = project(args.source.read_bytes())
    args.destination.mkdir()
    (args.destination / "gm98-controls.dls").write_bytes(controls)
    (args.destination / "patch-metadata.json").write_text(
        json.dumps(patches, indent=2) + "\n", encoding="utf-8", newline="\n")
    (args.destination / "source-layout.json").write_text(
        json.dumps({"sourceSha256": GM16_SHA256, "assets": assets}, indent=2) + "\n",
        encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
