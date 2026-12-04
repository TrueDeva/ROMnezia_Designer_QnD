"""Generate the bounded Canvas runtime bindings without changing the research inputs."""

from hashlib import sha256
import json
from pathlib import Path
import sys


MODES = {"forward": "forwardLoop", "ping-pong": "pingPongLoop", "one-shot": "oneShot"}


def write_if_changed(path, text):
    data = text.encode("utf-8")
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)


def prepare(directory, metadata_path):
    metadata_bytes = metadata_path.read_bytes()
    metadata = json.loads(metadata_bytes)
    waves = metadata["canvasWaves"]
    patches = metadata["patches"]
    if metadata["schema"] != 1 or len(waves) != 72 or len(patches) != 6:
        raise ValueError("Unsupported Studio Bank and 88 Series metadata.")
    indices = {wave["id"]: index for index, wave in enumerate(waves)}
    if len(indices) != len(waves):
        raise ValueError("Duplicate wave in the factory map.")

    rows = [
        "#pragma once",
        "// Factory coordinate and geometry metadata. No audio or control table payload.",
        '#include "CanvasGenerated.h"',
        "#include <array>",
        "namespace gehenna::adel::backends::canvas_detail {",
        "struct Wave {",
        "    std::string_view id;",
        "    unsigned frames, rootKey, initialPoint, loopStart, divisor;",
        "    Sc88SamplePlaybackMode mode;",
        "};",
        "struct KeyRange { unsigned partial, first, last, wave; };",
        "struct Patch {",
        "    GsToneMap map;",
        "    std::uint8_t bank, program, partialCount;",
        "    std::span<const KeyRange> ranges;",
        "};",
        f'inline constexpr auto mapSha256 = "{sha256(metadata_bytes).hexdigest()}";',
        f"inline constexpr std::array<Wave, {len(waves)}> waves {{{{",
    ]
    for wave in waves:
        loop_start = wave["loop"]["firstPoint"] if wave["loop"] else 0
        mode = MODES[wave["playbackMode"]]
        rows.append(f'    {{ {json.dumps(wave["id"])}, {wave["frames"]}U, {wave["rootKey"]}U, '
                    f'{wave["initialPoint"]}U, {loop_start}U, {wave["predictorDivisor"]}U, '
                    f'Sc88SamplePlaybackMode::{mode} }},')
    rows.append("}};")
    for index, patch in enumerate(patches):
        ranges = [(slot, region) for slot, partial in enumerate(patch["partials"])
                  for region in partial["keyRanges"]]
        rows.append(f"inline constexpr std::array<KeyRange, {len(ranges)}> keys{index} {{{{")
        for slot, region in ranges:
            rows.append(f'    {{ {slot}U, {region["keyFirst"]}U, {region["keyLast"]}U, '
                        f'{indices[region["asset"]]}U }},')
        rows.append("}};")
    rows.append(f"inline constexpr std::array<Patch, {len(patches)}> patches {{{{")
    for index, patch in enumerate(patches):
        rows.append(f'    {{ GsToneMap({patch["map"]}), {patch["bankMsb"]}U, '
                    f'{patch["programZeroBased"]}U, {len(patch["partials"])}U, keys{index} }},')
    rows.append("}};")
    rows.append(f"inline constexpr std::array<std::string_view, {len(patches)}> ids {{{{")
    for patch in patches:
        rows.append(f'    {json.dumps(patch["id"])},')
    rows.extend(["}};", "}", ""])
    write_if_changed(directory / "CanvasGeneratedMetadata.h", "\n".join(rows))

    source = (directory / "sc88_backend.cpp").read_text(encoding="utf-8")
    anchor = "} // namespace gehenna::adel::backends\n"
    if not source.endswith(anchor) or source.count(anchor) != 1:
        raise ValueError("Cannot attach Canvas generation to the prepared backend.")
    includes = ('#include "CanvasControlCodec.h"\n#include "CanvasGeneratedMetadata.h"\n'
                '#include "CanvasFullProjection.h"\n'
                '#include <bit>\n#include <ostream>\n#include <stdexcept>\n')
    write_if_changed(directory / "sc88_backend_canvas.cpp", includes + source[:-len(anchor)] +
                     '#include "CanvasGenerated.inc"\n\n' + anchor)


if __name__ == "__main__":
    prepare(*map(Path, sys.argv[1:]))

