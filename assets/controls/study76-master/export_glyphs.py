# SPDX-License-Identifier: AGPL-3.0-only
"""Project the approved authored numeric polygons into the enclosure crop.

blender --background --disable-autoexec --python-exit-code 1 --python export_glyphs.py --
    --scene <approved .blend> --plate-manifest <asset manifest> --output <new QnD output directory>
"""

import argparse
import json
import re
import sys
from pathlib import Path

import bpy
from bpy_extras.object_utils import world_to_camera_view

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from export import APPROVED_SHA256, CONTROLS, WIDTH, HEIGHT, local_rect, sha256, update_controls


ROLES = {
    "peak": "PK", "rmsLeft": "L RMS", "rmsRight": "R RMS", "gain": "GAIN",
    "grLeft": "L GR", "grRight": "R GR", "lim": "LIM",
}
SCALE_DB = (0, 3, 6, 12, 18, 24, 36, 48, 60)


def average(values):
    return sum(values) / len(values)


class Geometry:
    def __init__(self, scene, crop):
        self.scene = scene
        self.crop = crop
        self.points = []
        self.contours = []

    def project(self, point):
        uv = world_to_camera_view(self.scene, self.scene.camera, point)
        left, bottom, right, top = self.crop
        return ((uv.x * WIDTH - left) / (right - left), (top - uv.y * HEIGHT) / (top - bottom))

    def shape(self, source):
        first = len(self.contours)
        for obj in source:
            if obj.type != "MESH" or len(obj.data.polygons) != 1:
                raise RuntimeError(f"Expected one authored outline: {obj.name}")
            mesh = obj.data
            start = len(self.points)
            for index in mesh.polygons[0].vertices:
                self.points.append(self.project(obj.matrix_world @ mesh.vertices[index].co))
            if len(self.points) - start < 3:
                raise RuntimeError(f"Degenerate outline: {obj.name}")
            self.contours.append((start, len(self.points) - start))
        return first, len(self.contours) - first

    def shape_centre(self, shape):
        vertices = []
        for start, count in self.contours[shape[0]:shape[0] + shape[1]]:
            vertices.extend(self.points[start:start + count])
        return tuple((min(positions) + max(positions)) * 0.5 for positions in zip(*vertices))


def as_shape(shape):
    return "{" + ", ".join(map(str, shape)) + "}"


def f32(value):
    return f"{value:.9f}f"


def emit_array(name, element, fields):
    rows = [f"inline constexpr std::array<{element}, {len(fields)}> {name} {{{{"]
    rows.extend("    " + field + "," for field in fields)
    rows.append("}};\n")
    return "\n".join(rows)


def export_role(geometry, objects, prefix):
    slots = [
        [geometry.shape([objects[f"{prefix} digit {digit} segment {segment}"]]) for segment in "abcdefg"]
        for digit in range(3)
    ]
    decimal = geometry.shape([objects[f"{prefix} decimal"]])
    minus_name = f"{prefix} minus segment g"
    plus_name = f"{prefix} positive vertical"
    minus = geometry.shape([objects[minus_name]]) if minus_name in objects else (0, 0)
    plus = geometry.shape([objects[minus_name], objects[plus_name]]) if plus_name in objects else (0, 0)
    centers = [geometry.shape_centre(slot[6]) for slot in slots]
    dot_x, _ = geometry.shape_centre(decimal)
    if not centers[0][0] < centers[1][0] < dot_x < centers[2][0]:
        raise RuntimeError(f"Unexpected tens, ones, dot and tenths order: {prefix}")
    return slots, decimal, minus, plus, average([y for _, y in centers])


def emit_role(name, data):
    slots, decimal, minus, plus, anchor_y = data
    digits = ",\n".join("        {{" + ", ".join(map(as_shape, slot)) + "}}" for slot in slots)
    extras = ", ".join((as_shape(decimal), as_shape(minus), as_shape(plus), f32(anchor_y)))
    return f"inline constexpr Role {name} {{\n    {{{{\n{digits}\n    }}}},\n    {extras}\n}};\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scene", type=Path, required=True)
    parser.add_argument("--plate-manifest", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    script = Path(__file__).resolve()
    output = args.output.resolve()
    owner = script.parents[5] / "90_Outputs/02_Designer_QnD"
    if output == owner or not output.is_relative_to(owner):
        raise RuntimeError("Choose a new directory in the registered QnD output root")
    plate = json.loads(args.plate_manifest.read_text(encoding="utf-8"))
    if sha256(args.scene) != APPROVED_SHA256 or plate["source"]["sha256"] != APPROVED_SHA256:
        raise RuntimeError("The owner-approved Study 76 scene identity differs")
    if plate["export"]["frame_pixels"] != [WIDTH, HEIGHT]:
        raise RuntimeError("Unexpected enclosure frame size")
    enclosure = plate["images"]["study76_enclosure.png"]

    bpy.ops.wm.open_mainfile(filepath=str(args.scene.resolve()), use_scripts=False)
    scene = bpy.context.scene
    scene.render.resolution_x, scene.render.resolution_y = WIDTH, HEIGHT
    scene.render.resolution_percentage = 100
    objects = bpy.data.objects
    crop = enclosure["frame_crop_bottom_origin"]
    geometry = Geometry(scene, crop)

    role_export = {name: export_role(geometry, objects, prefix) for name, prefix in ROLES.items()}
    scale = []
    for right in (False, True):
        side = "R" if right else "L"
        for db in SCALE_DB:
            prefix = f"{side} meter scale / {db} / "
            shapes = sorted((obj for obj in scene.objects if obj.name.startswith(prefix)), key=lambda obj: obj.name)
            if not shapes:
                raise RuntimeError(f"Missing scale numeral: {prefix}")
            shape = geometry.shape(shapes)
            _, centre_y = geometry.shape_centre(shape)
            scale.append(f"{{{-db}, {'true' if right else 'false'}, {as_shape(shape)}, {f32(centre_y)}}}")

    # The mirrored positioning is authored in the scene, but these captions use a packed
    # typeface. Export only their precise placement for the product's own text face.
    cues = {"rmsLeftCue": local_rect(scene, crop, [objects["L RMS / negative cue"]]),
            "rmsRightCue": local_rect(scene, crop, [objects["R RMS / negative cue"]])}

    update_controls(objects[CONTROLS], **{"Limiter enabled": False})
    depsgraph = bpy.context.evaluated_depsgraph_get()
    active_off = [obj for obj in scene.objects if re.match(r"LIM OFF /\d/[OF]/", obj.name)
                  and obj.evaluated_get(depsgraph).color[3] > 0.5]
    if len(active_off) != 16:
        raise RuntimeError(f"Unexpected approved LIM OFF segment count: {len(active_off)}")
    off = geometry.shape(sorted(active_off, key=lambda obj: obj.name))

    intro = """// SPDX-License-Identifier: AGPL-3.0-only
// Authored Study 76 polygon projections. Regenerate with export_glyphs.py.
#pragma once

#include <array>
#include <cstdint>

namespace qnd::study76::glyphs {
struct Point { float x, y; };
struct Contour { std::uint32_t first; std::uint16_t count; };
struct Shape { std::uint16_t first, count; };
struct Role {
    std::array<std::array<Shape, 7>, 3> digits;
    Shape decimal, minus, plus;
    float anchorY;
};
struct ScaleMark { int db; bool right; Shape shape; float anchorY; };

"""
    output.mkdir(parents=True, exist_ok=False)
    header = output / "Study76Glyphs.h"
    vertex_array = emit_array("points", "Point",
                              ["{" + f32(x) + ", " + f32(y) + "}" for x, y in geometry.points])
    contour_array = emit_array("contours", "Contour", list(map(as_shape, geometry.contours)))
    cue_tokens = [f"inline constexpr std::array<float, 4> {name} {{{', '.join(map(f32, rect))}}};"
                  for name, rect in cues.items()]
    lines = [intro, vertex_array, contour_array]
    lines.extend(emit_role(name, values) for name, values in role_export.items())
    lines.extend((emit_array("scaleMarks", "ScaleMark", scale), *cue_tokens,
                  f"inline constexpr Shape off {as_shape(off)};", "}\n"))
    header.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    manifest = {
        "schema": 1, "study": 76, "approved_scene_sha256": APPROVED_SHA256,
        "exporter_sha256": sha256(script), "plate_sha256": enclosure["sha256"],
        "header_sha256": sha256(header), "blender": bpy.app.version_string,
        "coordinates": "Enclosure-normalized x and y with top-left origin. Exact source mesh outlines projected without resampling or simplification.",
        "roles": list(ROLES), "shape_count": len(geometry.contours), "vertices": len(geometry.points),
        "off_segments": len(active_off), "static_scale_marks": len(scale),
        "scope": "Packed font data and outlines are excluded. Mirrored RMS punctuation exports only its placement rectangles.",
    }
    (output / "glyphs.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Exported {len(geometry.contours)} contours with {len(geometry.points)} authored vertices", flush=True)


if __name__ == "__main__":
    main()
