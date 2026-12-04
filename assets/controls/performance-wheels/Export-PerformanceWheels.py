"""Render and pack the approved Blender thumb-valley wheel poses for JUCE."""
from pathlib import Path
import sys

POSES = 41
COLUMNS = 8
TILE = (84, 216)
# Fixed crops from the orthographic study. Both share the same well dimensions.
CROPS = {"pitch": (4, 8, 172, 440), "mod": (244, 8, 412, 440)}


def render(study, output):
    import bpy

    # The original script defines the model, materials and studio before it renders the comparison.
    model = study.read_text(encoding="utf-8").split('front = studio_scene(', 1)[0]
    context = {"__file__": str(study)}
    exec(compile(model, str(study), "exec"), context)
    scene = context["studio_scene"]("QnD wheel poses")
    context["soft_lighting"](scene)
    context["camera"](scene, (0, 0, 250), (0, 0, 0), 112)
    for x in (-30, 30):
        context["housing"](scene, x)
    fixed = set(scene.objects)
    context["out"] = output
    for index in range(POSES):
        angle = .712 * (2 * index / (POSES - 1) - 1)
        for x, depth, span in ((-30, 9.5, .306), (30, 7.1, .280)):
            context["skin_scene"](scene, x, angle, depth, span)
            context["add_index"](scene, x, angle, depth, span)
        context["render"](scene, f"pose-{index:02}.png", 416, 448, True)
        for obj in set(scene.objects) - fixed:
            mesh = obj.data
            bpy.data.objects.remove(obj, do_unlink=True)
            bpy.data.meshes.remove(mesh)


def pack(output, assets):
    from PIL import Image

    rows = (POSES + COLUMNS - 1) // COLUMNS
    for wheel, box in CROPS.items():
        atlas = Image.new("RGBA", (COLUMNS * TILE[0], rows * TILE[1]))
        for index in range(POSES):
            with Image.open(output / f"pose-{index:02}.png") as image:
                assert image.mode == "RGBA" and image.size == (416, 448)
                tile = image.crop(box).resize(TILE, Image.Resampling.LANCZOS)
            atlas.paste(tile, ((index % COLUMNS) * TILE[0], (index // COLUMNS) * TILE[1]))
        atlas.save(assets / f"performance_wheel_{wheel}.png", optimize=True)


def main():
    import argparse
    import subprocess

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("blender", type=Path)
    parser.add_argument("study", type=Path, help="Approved Render-ValleyWheels.py")
    parser.add_argument("output", type=Path, help="Isolated render output directory")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    command = [str(args.blender), "--background", "--factory-startup", "--python-exit-code", "1",
               "--python", str(Path(__file__).resolve()), "--", str(args.study.resolve()), str(output)]
    with (output / "render.log").open("wb") as log:
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=240)
    pack(output, Path(__file__).resolve().parent)


if __name__ == "__main__":
    if "--" in sys.argv:
        render(*map(Path, sys.argv[sys.argv.index("--") + 1:]))
    else:
        main()
