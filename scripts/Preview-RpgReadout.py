"""Prepare exact numeric glyphs for owner-local RM2000 readouts.

python scripts/Preview-RpgReadout.py --font-file <RM2000.fon> --output <ignored-output.json>
Add --header <build/generated/QndRpgNumericData.h> for a local native preview.
The font itself and extracted data remain in ignored owner-local build outputs.
"""
import argparse
import hashlib
import json
from pathlib import Path
import runpy
import struct


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--font-file", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--header", type=Path)
    args = parser.parse_args()
    helpers = runpy.run_path(str(Path(__file__).with_name("Extract-RpgBracketGlyphs.py")))
    data = args.font_file.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    if sha != "4b47bdb96322a5fece83f83992fe866ec97426f94ccf38b4890bf6a076f37f77":
        raise ValueError("Study expects the owner's exact RM2000.fon")
    font, identity = helpers["font_resource"](data)
    glyphs = []
    for char in "-0123456789.":
        item = helpers["glyph"](font, ord(char))
        glyphs.append({"character": char, "width": item["cell_width"],
                       "rows": [int(row.replace(".", "0").replace("#", "1"), 2)
                                for row in item["rows"]]})
    result = {"source": args.font_file.name, "sha256": sha, "resource_id": identity,
              "height": struct.unpack_from("<H", font, 88)[0],
              "baseline": struct.unpack_from("<H", font, 74)[0],
              "glyphs": glyphs, "scope": "Owner-local numeric readout",
              "font_bundled": False, "redistribution_grant_claimed": False}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    if args.header:
        lines = ["// Owner-local extracted data. Do not publish this generated file.",
                 "#pragma once", "#include <array>", "#include <cstdint>",
                 "namespace qnd::local_rpg {",
                 f'inline constexpr const char* sourceHash="{sha}";',
                 f"inline constexpr int height={result['height']}, baseline={result['baseline']};",
                 "struct Glyph { char character; int width, advance; std::array<std::uint16_t,13> rows; };",
                 "inline constexpr std::array<Glyph,12> glyphs {{"]
        for item in glyphs:
            advance = 5 if item["character"] == "-" else 3 if item["character"] == "." else 6
            masks = ",".join(str(row) for row in item["rows"])
            lines.append(f"  {{'{item['character']}',{item['width']},{advance},{{{masks}}}}},")
        lines.extend(["}};", "} // namespace qnd::local_rpg", ""])
        args.header.parent.mkdir(parents=True, exist_ok=True)
        args.header.write_text("\n".join(lines), encoding="utf-8")
    print(f"Prepared 12 exact numeric glyphs, {result['height']}px strike, baseline {result['baseline']}; owner-local only")


if __name__ == "__main__":
    main()
