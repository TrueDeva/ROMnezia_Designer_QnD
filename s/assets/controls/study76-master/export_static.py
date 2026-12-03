# SPDX-License-Identifier: AGPL-3.0-only
"""Render the approved Study 76 assembled static display and optical overlays.

blender --background --disable-autoexec --python-exit-code 1 --python export_static.py --
    --scene <approved .blend> --plate-manifest <asset manifest> --output <new QnD output directory>
"""

import argparse
import json
import sys
import time
from pathlib import Path

import bpy

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from export import (APPROVED_SHA256, CONTROLS, HEIGHT, SHELL_COLLECTIONS, WELL, WIDTH,
                    assert_budget, crop_pixels, local_rect, project_bounds, render, set_visible,
                    sha256, update_controls)


STATIC_COLLECTIONS = (
    "13 Sony row-centred bilateral guides", "14 Sony stereo emblem above the fader well",
    "15 Sony traced VOLUME lozenge / placement", "16 Bilateral output scale markings",
    "16 Traced Sony display legends", "20 Fader gain / traced Sony superscript dB",
)
GAIN_COLLECTIONS = (
    "15 Sony traced VOLUME lozenge / placement", "20 Fader gain / traced Sony superscript dB",
)
RAIL_PREFIXES = ("L outer output row ", "R outer output row ", "L inner GR row ", "R inner GR row ")
CAPTION_PREFIXES = ("Fluorescent writing ", "Display hairline", "Split legend ",
                    "LIM left hint ", "LIM right hint ")
RMS_CAPTIONS = ("L RMS / caption", "R RMS / caption")


def collect_names(collections):
    return {obj.name for collection in collections for obj in bpy.data.collections[collection].objects}


def halo_names(scene, subjects):
    return {obj.name for obj in scene.objects if obj.get("source") in subjects}


def relative_crop(crop, plate):
    left, bottom, right, top = crop
    x0, y0, x1, y1 = plate
    width, height = x1 - x0, y1 - y0
    return [round(v, 9) for v in ((left - x0) / width, (y1 - top) / height,
                                 (right - x0) / width, (y1 - bottom) / height)]


def glyph_crop(scene, subjects, plate, padding):
    shapes = [bpy.data.objects[name] for name in sorted(subjects) if bpy.data.objects[name].type != "EMPTY"]
    cropped = crop_pixels(project_bounds(scene, shapes), padding)
    return (max(plate[0], cropped[0]), max(plate[1], cropped[1]),
            min(plate[2], cropped[2]), min(plate[3], cropped[3]))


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
    crop = plate["images"]["study76_enclosure.png"]["frame_crop_bottom_origin"]
    output.mkdir(parents=True, exist_ok=False)
    start = time.monotonic()
    assert_budget(output, start)

    bpy.ops.wm.open_mainfile(filepath=str(args.scene.resolve()), use_scripts=False)
    scene = bpy.context.scene
    controls = bpy.data.objects[CONTROLS]
    initial = {obj.name: obj.hide_render for obj in scene.objects}
    scene.render.resolution_x, scene.render.resolution_y = WIDTH, HEIGHT
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = True
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGBA"
    scene.render.image_settings.color_depth = "8"
    scene.render.threads_mode = "FIXED"
    scene.render.threads = 8
    scene.cycles.samples, scene.cycles.time_limit = 96, 40

    markers = collect_names(STATIC_COLLECTIONS)
    markers.update(obj.name for obj in scene.objects if obj.name.startswith(CAPTION_PREFIXES))
    markers.update(RMS_CAPTIONS)
    # Use only the approved replacement dBFS group, not the hidden ancestor label.
    markers.discard("Fluorescent writing dBFS")
    if not {"VOLUME phosphor / capsule", "VOLUME phosphor / O counter island",
            "Fluorescent writing MASTER", "L meter scale / MIN", "R meter scale / MIN",
            "Split legend OUT", "Split legend OUT.001", "Split legend GR", "Split legend GR.001",
            "Gain unit / traced Sony d", "Gain unit / traced Sony B"}.issubset(markers):
        raise RuntimeError("Approved assembled legend is incomplete")

    hardware = collect_names(SHELL_COLLECTIONS) | {WELL}
    rails = {obj.name for obj in scene.objects if obj.name.startswith(RAIL_PREFIXES)}
    if len(rails) != 392:
        raise RuntimeError("Expected the four approved sets of 49 dormant stroke pairs")

    update_controls(controls, **{"Left output dBFS": -60., "Right output dBFS": -60.,
                                "Left peak dBFS": -60., "Right peak dBFS": -60.,
                                "Stereo linked GR dB": 0., "Fader drag active": False,
                                "Limiter enabled": True})
    if any(bpy.data.objects[name].color[3] > .0001 for name in rails):
        raise RuntimeError("The static export must not bake in live levels")

    still = hardware | rails | markers | halo_names(scene, markers)
    set_visible(scene, initial, still)
    objects = bpy.data.objects
    action_regions = {
        "lim_caption": local_rect(scene, crop, [objects["Fluorescent writing LIM"]]),
        "lim_left": local_rect(scene, crop, [objects[f"LIM left hint {part}"] for part in ("upper", "lower")]),
        "lim_right": local_rect(scene, crop, [objects[f"LIM right hint {part}"] for part in ("upper", "lower")]),
    }
    name = "study76_static.png"
    images = {name: render(scene, output / name, crop)}
    assert_budget(output, start)

    def overlay(name, subjects, keep, margin=18):
        region = glyph_crop(scene, subjects | halo_names(scene, subjects), crop, margin)
        set_visible(scene, initial, keep)
        images[name] = render(scene, output / name, region)
        images[name]["plate_rect_top_origin"] = relative_crop(region, crop)
        assert_budget(output, start)

    gain = collect_names(GAIN_COLLECTIONS)
    update_controls(controls, **{"Fader drag active": True})
    overlay("study76_volume_drag.png", gain, still)
    update_controls(controls, **{"Fader drag active": False})

    # Export exact parenthesized signs as small scene crops. Their glyph/font files
    # stay in the owner-local scene, and the editor displays each crop conditionally.
    for side in ("L", "R"):
        subject = {f"{side} RMS / negative cue"}
        channel = "left" if side == "L" else "right"
        prop = "Left RMS dBFS" if side == "L" else "Right RMS dBFS"
        update_controls(controls, **{prop: -24.6})
        overlay(f"study76_rms_{channel}_negative.png", subject, still | subject | halo_names(scene, subject), 10)

    manifest = {
        "schema": 1, "study": 76, "approved_scene_sha256": APPROVED_SHA256,
        "original_plate_sha256": plate["images"]["study76_enclosure.png"]["sha256"],
        "exporter_sha256": sha256(script), "blender": bpy.app.version_string,
        "images": images, "static_objects": sorted(markers),
        "lim_art_rects_top_origin": action_regions,
        "coverage": "Source camera and crop preserved. The static plate includes the approved legends, stereo motif, rest gain badge, guides, dividers and dormant strokes. Cropped matching optical overlays cover drag glow and conditional RMS sign cues. Live rails, saddle and numeric values remain separate.",
    }
    (output / "static-art.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    assert_budget(output, start)


if __name__ == "__main__":
    main()
