# SPDX-License-Identifier: AGPL-3.0-only
"""Render the authored Study 76 hardware layers with Blender 5.2 in background mode.

blender --background --disable-autoexec --python-exit-code 1 --python export.py --
    --scene <approved .blend> --output <new registered QnD output directory>
"""

import argparse
import hashlib
import json
import math
import shutil
import struct
import sys
import time
from pathlib import Path

import bpy
from bpy_extras.object_utils import world_to_camera_view
from mathutils import Vector


APPROVED_SHA256 = "1a91c81d827958b03ddbf302cc2057ff53fdca6f4f4894c8258746222b6ca10e"
CONTROLS = "MASTER DISPLAY CONTROLS - select Custom Properties"
CAP_PIVOT = "RED SADDLE / master gain drives vertical position"
WIDTH, HEIGHT = 800, 2200
SAMPLES, SECONDS_PER_RENDER = 96, 40
OUTPUT_BYTES, RUN_SECONDS = 32 * 1024**2, 300
MINIMUM_FREE = 3 * 1024**3
SHELL_COLLECTIONS = (
    "01 Housing", "03 Internal hex grid", "04 Filament wires", "05 Tube face glass",
    "06 External colour filter", "07 Smoked window", "10 Suspension / black carrier and aluminium supports",
)
WELL = "Front-panel insert / recessed fader well"


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def assert_budget(directory, start):
    actual = sum(item.stat().st_size for item in directory.iterdir() if item.is_file())
    if actual > OUTPUT_BYTES or time.monotonic() - start > RUN_SECONDS:
        raise RuntimeError("Study 76 export budget exceeded")
    if shutil.disk_usage(directory).free < MINIMUM_FREE:
        raise RuntimeError("Insufficient space for Study 76 export")


def dimensions(path):
    with path.open("rb") as stream:
        signature, box_length, chunk, width, height = struct.unpack(">8sI4sII", stream.read(24))
    if signature != b"\x89PNG\r\n\x1a\n" or box_length != 13 or chunk != b"IHDR":
        raise RuntimeError(f"Expected PNG image: {path.name}")
    return [width, height]


def update_controls(controller, **settings):
    for name, value in settings.items():
        if name not in controller:
            raise RuntimeError(f"Missing Study 76 control: {name}")
        controller[name] = value
    controller.update_tag()
    bpy.context.view_layer.update()


def project_bounds(scene, objects):
    projected = [
        world_to_camera_view(scene, scene.camera, obj.matrix_world @ Vector(corner))
        for obj in objects for corner in obj.bound_box
    ]
    return (min(p.x for p in projected), min(p.y for p in projected),
            max(p.x for p in projected), max(p.y for p in projected))


def crop_pixels(bounds, padding):
    x0, y0, x1, y1 = bounds
    return (max(0, math.floor(x0 * WIDTH) - padding), max(0, math.floor(y0 * HEIGHT) - padding),
            min(WIDTH, math.ceil(x1 * WIDTH) + padding), min(HEIGHT, math.ceil(y1 * HEIGHT) + padding))


def set_visible(scene, initial, names):
    for obj in scene.objects:
        excluded = obj.type not in ("CAMERA", "LIGHT", "EMPTY") and obj.name not in names
        # Some study readouts drive render visibility from their editable values.
        # Detach those drivers in this in-memory session before forcing exclusion.
        if excluded and obj.animation_data and obj.animation_data.drivers.find("hide_render"):
            obj.driver_remove("hide_render")
        obj.hide_render = initial[obj.name] or excluded
    bpy.context.view_layer.update()
    if any(not obj.hide_render and obj.type not in ("CAMERA", "LIGHT", "EMPTY")
           and obj.name not in names for obj in scene.objects):
        raise RuntimeError("An object outside the authored layer is still visible")


def render(scene, output, crop):
    x0, y0, x1, y1 = crop
    scene.render.use_border = True
    scene.render.use_crop_to_border = True
    scene.render.border_min_x, scene.render.border_max_x = x0 / WIDTH, x1 / WIDTH
    scene.render.border_min_y, scene.render.border_max_y = y0 / HEIGHT, y1 / HEIGHT
    scene.render.filepath = str(output)
    bpy.ops.render.render(write_still=True)
    size = dimensions(output)
    if any(abs(actual - expected) > 1 for actual, expected in zip(size, (x1 - x0, y1 - y0))):
        raise RuntimeError(f"Unexpected crop for {output.name}: {size}")
    print(f"Exported {output.name} {size[0]} × {size[1]}", flush=True)
    return {"sha256": sha256(output), "pixels": size, "frame_crop_bottom_origin": list(crop)}


def local_rect(scene, crop, objects):
    x0, y0, x1, y1 = project_bounds(scene, objects)
    left, bottom, right, top = crop
    width, height = right - left, top - bottom
    return [round(v, 8) for v in ((x0 * WIDTH - left) / width, (top - y1 * HEIGHT) / height,
                                  (x1 * WIDTH - left) / width, (top - y0 * HEIGHT) / height)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scene", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    script = Path(__file__).resolve()
    output = args.output.resolve()
    owner = script.parents[5] / "90_Outputs/02_Designer_QnD"
    if output == owner or not output.is_relative_to(owner):
        raise RuntimeError("Choose a new directory in the registered QnD output root")
    if sha256(args.scene) != APPROVED_SHA256:
        raise RuntimeError("The owner-approved Study 76 scene identity differs")
    output.mkdir(parents=True, exist_ok=False)
    start = time.monotonic()
    assert_budget(output, start)
    bpy.ops.wm.open_mainfile(filepath=str(args.scene.resolve()), use_scripts=False)
    scene = bpy.context.scene
    controls = bpy.data.objects[CONTROLS]
    initial = {obj.name: obj.hide_render for obj in scene.objects}
    if tuple(scene["Active area mm"][:2]) != (8, 22) or scene.render.engine != "CYCLES":
        raise RuntimeError("Unexpected display geometry or render engine")
    if scene.render.resolution_x / scene.render.resolution_y != WIDTH / HEIGHT:
        raise RuntimeError("Export must preserve the approved camera aspect")

    scene.render.resolution_x, scene.render.resolution_y = WIDTH, HEIGHT
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = True
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGBA"
    scene.render.image_settings.color_depth = "8"
    scene.render.threads_mode = "FIXED"
    scene.render.threads = 8
    scene.cycles.samples, scene.cycles.time_limit = SAMPLES, SECONDS_PER_RENDER

    # Explicit allowlist. Packed fonts, traced legends/scale numerals, guide squares,
    # moving stem and all halo geometry remain outside the static render.
    shell = {obj.name for collection in SHELL_COLLECTIONS for obj in bpy.data.collections[collection].objects}
    shell.add(WELL)
    strokes = {obj.name for obj in scene.objects if obj.name.startswith(
        ("L outer output row ", "R outer output row ", "L inner GR row ", "R inner GR row "))}
    if len(strokes) != 49 * 2 * 4:
        raise RuntimeError(f"Expected four sets of 49 stroke pairs, got {len(strokes)} strokes")
    update_controls(controls, **{"Left output dBFS": -60., "Right output dBFS": -60.,
                                "Left peak dBFS": -60., "Right peak dBFS": -60.,
                                "Stereo linked GR dB": 0., "Fader drag active": False})
    if any(bpy.data.objects[name].color[3] > .0001 for name in strokes):
        raise RuntimeError("Dormant plate would bake in an active meter display")

    set_visible(scene, initial, shell | strokes)
    plate_crop = crop_pixels(project_bounds(scene, [bpy.data.objects["Enclosure"]]), padding=3)
    images = {}
    filename = "study76_enclosure.png"
    images[filename] = render(scene, output / filename, plate_crop)
    assert_budget(output, start)

    # Record the source row centers and housings for JUCE, expressed left/top/right/bottom
    # in the actual enclosure crop. Both strokes of a pair share one level.
    rows = {}
    for side in ("L", "R"):
        for lane in ("outer output", "inner GR"):
            rows[f"{side} {lane}"] = [local_rect(scene, plate_crop, [
                bpy.data.objects[f"{side} {lane} row {row:02d} stroke {stroke}"] for stroke in (0, 1)
            ]) for row in range(49)]

    # The same approved camera at the middle of the well keeps perspective and
    # approved lighting. Isolate the moving cap and internal emitter over alpha.
    pivot = bpy.data.objects[CAP_PIVOT]
    cap = [obj for obj in pivot.children_recursive if not initial[obj.name] and obj.name.startswith("Compact saddle / ")]
    stripe = next(obj for obj in cap if "registration index" in obj.name)
    emitter = bpy.data.objects["Saddle / feathered dark-red internal emitter"]
    if len(cap) != 8 or initial[emitter.name]:
        raise RuntimeError("The approved eight-piece saddle and internal emitter are required")
    update_controls(controls, **{"Master gain dB": -30.})
    set_visible(scene, initial, {obj.name for obj in cap} | {emitter.name})
    cap_crop = crop_pixels(project_bounds(scene, cap), padding=7)
    for dragging, filename in [(False, "study76_saddle_rest.png"), (True, "study76_saddle_drag.png")]:
        update_controls(controls, **{"Fader drag active": dragging})
        images[filename] = render(scene, output / filename, cap_crop)
        assert_budget(output, start)

    manifest = {
        "schema": 1,
        "source": {"study": 76, "approved": "2026-11-18", "sha256": APPROVED_SHA256},
        "export": {"builder_sha256": sha256(script), "blender": bpy.app.version_string,
                   "frame_pixels": [WIDTH, HEIGHT], "cycles_samples": SAMPLES,
                   "seconds_per_render": SECONDS_PER_RENDER, "byte_budget": OUTPUT_BYTES,
                   "time_budget_seconds": RUN_SECONDS},
        "images": images,
        "geometry": {"enclosure_rows_top_origin": rows,
                     "saddle_index_rect_top_origin": local_rect(scene, cap_crop, [stripe]),
                     "saddle_projected_rect_top_origin": local_rect(scene, cap_crop, cap)},
        "coverage": "Authored plate includes dormant phosphor strokes. Its artwork has no legends, glyphs, indicators or live states. The isolated saddle rests on transparent pixels.",
    }
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    assert_budget(output, start)


if __name__ == "__main__":
    main()
