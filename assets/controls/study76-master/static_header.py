# SPDX-License-Identifier: AGPL-3.0-only
"""Generate the overlay and gesture rectangles from the signed-off Study 76 export."""

import argparse
import hashlib
import json
from pathlib import Path


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def rectangle(name, values):
    if not 0.0 <= values[0] < values[2] <= 1.0 or not 0.0 <= values[1] < values[3] <= 1.0:
        raise RuntimeError(f"Invalid registered rectangle: {name}")
    numbers = ", ".join(f"{value:.9f}f" for value in values)
    return f"inline constexpr Rect {name} {{{numbers}}};"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--assets", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    assets = args.assets
    static = json.loads((assets / "static-art.json").read_text(encoding="utf-8"))
    plate = json.loads((assets / "manifest.json").read_text(encoding="utf-8"))
    if static["approved_scene_sha256"] != plate["source"]["sha256"]:
        raise RuntimeError("Static and dynamic geometry refer to different source scenes")
    for file, metadata in static["images"].items():
        if digest(assets / file) != metadata["sha256"]:
            raise RuntimeError(f"Static artwork identity differs: {file}")

    lines = ["// SPDX-License-Identifier: AGPL-3.0-only",
             "// Study 76 crop and marker registration. Regenerate with static_header.py.",
             "#pragma once", "", "namespace qnd::study76::art {",
             "struct Rect { float x1, y1, x2, y2; };", ""]
    for name, file in (("volumeDrag", "study76_volume_drag.png"),
                       ("rmsLeftNegative", "study76_rms_left_negative.png"),
                       ("rmsRightNegative", "study76_rms_right_negative.png")):
        lines.append(rectangle(name, static["images"][file]["plate_rect_top_origin"]))
    for name, region in (("limiterLower", "lim_left"), ("limiterRaise", "lim_right"), ("limiterReset", "lim_caption")):
        lines.append(rectangle(name, static["lim_art_rects_top_origin"][region]))

    lines += ["", "// The two strokes and their gap in each bottom row, projected together."]
    rows = plate["geometry"]["enclosure_rows_top_origin"]
    for name, lane in (("outputLeftBottom", "L outer output"), ("outputRightBottom", "R outer output"),
                       ("reductionLeftBottom", "L inner GR"), ("reductionRightBottom", "R inner GR")):
        lines.append(rectangle(name, rows[lane][0]))
    output_rows = rows["L outer output"]
    pitch = (output_rows[0][1] - output_rows[-1][1]) / 48
    lines += [f"inline constexpr float sourceRowPitch = {pitch:.9f}f;", "}", ""]
    args.output.write_text("\n".join(lines), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
