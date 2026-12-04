"""Render the smoked-red Master Effects panel and replace its tile in a console atlas."""

import sys
from pathlib import Path

TILE = (579, 588, 1124, 742)
PIGMENT = (105, 38, 46)  # #69262E in sRGB, before the scene lights.


def to_srgb(value):
    return 12.92 * value if value <= .0031308 else 1.055 * value ** (1 / 2.4) - .055


def to_linear(value):
    return value / 12.92 if value <= .04045 else ((value + .055) / 1.055) ** 2.4


def render(output):
    import bpy

    scene = bpy.data.scenes["Satin powder-coated steel"]
    bpy.context.window.scene = scene
    deck, = [obj for obj in scene.objects if obj.name.startswith("Finished Master Effects deck")]
    material = deck.active_material.copy()
    deck.material_slots[0].link = "OBJECT"
    deck.material_slots[0].material = material
    node, = [node for node in material.node_tree.nodes if node.label == "Dark material pigment"]
    sockets = (node.inputs[1], node.inputs[2])
    before = [tuple(map(to_srgb, socket.default_value[:3])) for socket in sockets]
    midpoint = [(low + high) / 2 for low, high in zip(*before)]
    # Shift both pigment endpoints by the same amount to preserve the grain contrast.
    for socket, rgb in zip(sockets, before):
        shifted = [max(0., min(1., channel + target / 255 - centre))
                   for channel, target, centre in zip(rgb, PIGMENT, midpoint)]
        socket.default_value = (*map(to_linear, shifted), 1.)

    for obj in scene.objects:
        if obj.type in {"MESH", "CURVE"}:
            obj.hide_render = not any(name in obj.name for name in (
                " | molded phenolic", " | charcoal backing", "Finished Master Effects deck", "Charcoal backing below"
            ))
    scene.cycles.device = "CPU"
    try:
        preferences = bpy.context.preferences.addons["cycles"].preferences
        preferences.compute_device_type = "OPTIX"
        preferences.refresh_devices()
        for device in preferences.devices:
            device.use = device.type == "OPTIX"
        if any(device.use for device in preferences.devices):
            scene.cycles.device = "GPU"
    except (TypeError, RuntimeError):
        pass
    scene.cycles.samples = 144
    scene.cycles.adaptive_threshold = .012
    scene.camera.location = (0., 0., 6.8)
    scene.camera.data.ortho_scale = 13.4
    scene.render.resolution_x, scene.render.resolution_y = 1340, 940
    scene.render.resolution_percentage = 100
    scene.render.use_border = False
    scene.render.film_transparent = True
    scene.render.image_settings.color_mode = "RGBA"
    scene.render.filepath = str(output / "panels-render.png")
    bpy.ops.render.render(write_still=True)


def pack(original, output):
    from PIL import Image

    with Image.open(original) as file:
        atlas = file.convert("RGBA")
    with Image.open(output / "panels-render.png") as file:
        assert file.size == atlas.size == (1340, 940)
        tile = file.convert("RGBA").crop(TILE)
    previous = atlas.crop(TILE)
    # Reuse the authored edge mask so sampling at the bevel doesn't change coverage.
    tile.putalpha(previous.getchannel("A"))
    assert tile.tobytes() != previous.tobytes()
    atlas.paste(tile, TILE[:2])
    atlas.save(output / "console_panels.png", optimize=True)


def main():
    import argparse
    import subprocess

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("blender", type=Path)
    parser.add_argument("scene", type=Path, help="Approved qnd-chassis-studies.blend")
    parser.add_argument("atlas", type=Path, help="Current console_panels.png")
    parser.add_argument("output", type=Path, help="Isolated render output directory")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    command = [str(args.blender), "--background", str(args.scene), "--python-exit-code", "1",
               "--python", str(Path(__file__).resolve()), "--", str(output)]
    with (output / "render.log").open("wb") as log:
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=120)
    pack(args.atlas, output)


if __name__ == "__main__":
    if "--" in sys.argv:
        render(Path(sys.argv[sys.argv.index("--") + 1]))
    else:
        main()
