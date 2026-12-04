"""Emit the exact six Factory Virtual Bank coordinates and PCM geometry."""

from hashlib import sha256
import json
from pathlib import Path
import sys


def prepare(source, target):
    raw = source.read_bytes()
    catalog = json.loads(raw)
    waves = catalog["vscWaves"]
    patches = catalog["patches"]
    if catalog["schema"] != 1 or len(waves) != 17 or len(patches) != 6:
        raise ValueError("Unsupported Virtual Bank Factory map.")
    indices = {wave["id"]: index for index, wave in enumerate(waves)}
    if len(indices) != len(waves):
        raise ValueError("Duplicate Virtual Bank waveform.")

    rows = [
        "#pragma once",
        "// Virtual Bank geometry metadata only. No owner media payload.",
        "#include <array>",
        "#include <span>",
        "#include <string_view>",
        "namespace qnd::virtual_bank::detail {",
        "struct Wave {",
        "    unsigned profile, offset, frames, loopStart, loopEnd;",
        "};",
        "struct Zone {",
        "    unsigned asset, partial, zone, sample, keyLow, keyHigh, velocityLow, velocityHigh;",
        "    unsigned attackEnd, loopMode, rootKey, pitchWord, fineVolumeWord, gainByte;",
        "};",
        "struct Patch {",
        "    unsigned profile, bank, program, tone;",
        "    std::span<const Zone> zones;",
        "};",
        f'inline constexpr auto metadataSha256 = "{sha256(raw).hexdigest()}";',
        f"inline constexpr std::array<Wave, {len(waves)}> waves {{{{",
    ]
    for wave in waves:
        values = (wave["profile"], wave["offset"], wave["frames"],
                  wave["loop"]["start"], wave["loop"]["end"])
        rows.append("    { " + ", ".join(f"{value}U" for value in values) + " },")
    rows.append("}};")
    zone_fields = ("partial", "zone", "sample", "keyLow", "keyHigh", "velocityLow", "velocityHigh",
                   "attackEnd", "loopMode", "rootKey", "pitchWord", "fineVolumeWord", "gainByte")
    for index, patch in enumerate(patches):
        zones = patch["zones"]
        rows.append(f"inline constexpr std::array<Zone, {len(zones)}> zones{index} {{{{")
        for zone in zones:
            values = (indices[zone["asset"]], *(zone[key] for key in zone_fields))
            rows.append("    { " + ", ".join(f"{value}U" for value in values) + " },")
        rows.append("}};")
    rows.append(f"inline constexpr std::array<Patch, {len(patches)}> patches {{{{")
    for index, patch in enumerate(patches):
        rows.append(f'    {{ {patch["profile"]}U, {patch["bankMsb"]}U, '
                    f'{patch["programZeroBased"]}U, {patch["tone"]}U, zones{index} }},')
    rows.append("}};")
    rows.append(f"inline constexpr std::array<std::string_view, {len(patches)}> ids {{{{")
    for patch in patches:
        rows.append(f'    {json.dumps(patch["id"])},')
    rows.extend(["}};", "}", ""])
    target.parent.mkdir(parents=True, exist_ok=True)
    encoded = "\n".join(rows).encode("utf-8")
    if not target.exists() or target.read_bytes() != encoded:
        target.write_bytes(encoded)


if __name__ == "__main__":
    prepare(*map(Path, sys.argv[1:]))

