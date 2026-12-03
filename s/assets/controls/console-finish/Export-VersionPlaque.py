"""Export the approved plaque and its original block glyphs as one 4x RGBA atlas.

Run in Blender with the approved rpg-block-plaque.blend open.
The first 146x21 logical pixels are the seat, followed by a one-pixel gutter. The next two rows each hold
eight 12x16 tiles. Each tile has a one-pixel left gutter.
"""
import sys
from pathlib import Path

import bpy
from mathutils import Vector

characters = "QnDvV0123456789."
glyphs = {
    "Q": (".###.", "##.##", "#...#", "#...#", "#.#.#", ".###.", "...##"),
    "n": ("....", "....", "....", "#.#.", "##.#", "#..#", "#..#"),
    "D": ("###..", "#..#.", "#...#", "#...#", "#...#", "#..#.", "###.."),
    "v": (".....", ".....", ".....", "#...#", "#...#", ".#.#.", "..#.."),
    "V": ("#...#", "#...#", "#...#", "#...#", "#...#", ".#.#.", "..#.."),
    "0": (".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."),
    "1": ("..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."),
    "2": (".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"),
    "3": ("####.", "....#", "....#", ".###.", "....#", "....#", "####."),
    "4": ("...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."),
    "5": ("#####", "#....", "#....", "####.", "....#", "#...#", ".###."),
    "6": (".###.", "#....", "#....", "####.", "#...#", "#...#", ".###."),
    "7": ("#####", "....#", "...#.", "..#..", "..#..", ".#...", ".#..."),
    "8": (".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."),
    "9": (".###.", "#...#", "#...#", ".####", "....#", "....#", ".###."),
    ".": (".", ".", ".", ".", ".", ".", "#"),
}

def point(x, y, height=0):
    return Vector((.01 * x, -.01 * y, height))

source = bpy.data.scenes["Raised enamel · Normal"]
source_centre = Vector((.01 * (267. - 670.), .01 * (470. - 65.5), 0))
source_seat = next(obj for obj in source.objects if obj.name.startswith("Recessed graphite plaque"))
source_glyph = next(obj for obj in source.objects if obj.type == "MESH" and obj.name.startswith("01 · Q"))
sources = [obj for obj in source.objects if obj.type == "LIGHT" and (
    obj.name.startswith("Plaque |") or not obj.light_linking.receiver_collection)]
assert len([obj for obj in sources if obj.name.startswith("Plaque |")]) == 2

def light_finish(collection, centre):
    for existing in sources:
        light = bpy.data.objects.new(existing.name, existing.data)
        light.matrix_world = existing.matrix_world
        light.location += centre - source_centre
        collection.objects.link(light)
        light.light_linking.receiver_collection = collection

def glyph_object(character, index, collection):
    vertices, faces, materials = [], [], []
    pitch = 1.78
    for row, pixels in enumerate(glyphs[character]):
        for col, on in enumerate(pixels):
            if on != "#":
                continue
            x = (index % 8) * 12 + 1 + (col + .5) * pitch
            y = 22 + (index // 8) * 16 + 8 + (row - 3) * pitch
            height = .007 + .001 * ((row * 2 + col * 3 + index) % 4)
            half = (pitch - .023) / 2
            levels = ((half, .0142), (half, .0142 + height - .0015),
                      (half - .115, .0142 + height))
            base = len(vertices)
            for size, z in levels:
                vertices.extend(point(x + dx * size, y + dy * size, z)
                                for dx, dy in ((-1, -1), (1, -1), (1, 1), (-1, 1)))
            faces.append(tuple(range(base, base + 4)))
            materials.append(1)
            for level in range(2):
                start = base + level * 4
                for corner in range(4):
                    a, b = start + corner, start + (corner + 1) % 4
                    faces.append((a, a + 4, b + 4, b))
                    materials.append(1)
            faces.append(tuple(base + i for i in (11, 10, 9, 8)))
            materials.append(0)
    mesh = bpy.data.meshes.new(f"Pixel block {character}")
    mesh.from_pydata(vertices, [], faces)
    mesh.update()
    for material in source_glyph.data.materials:
        mesh.materials.append(material)
    for polygon, slot in zip(mesh.polygons, materials, strict=True):
        polygon.material_index = slot
    collection.objects.link(bpy.data.objects.new(mesh.name, mesh))

scene = bpy.data.scenes.new("Version plaque sprite atlas")
bpy.context.window.scene = scene
scene.world = source.world
scene.render.engine = "CYCLES"
scene.cycles.samples = 80
scene.cycles.use_denoising = True
scene.cycles.adaptive_threshold = .012
scene.render.film_transparent = True
scene.render.resolution_x = 4 * 146
scene.render.resolution_y = 4 * (22 + 2 * 16)
scene.render.resolution_percentage = 100
scene.render.image_settings.file_format = "PNG"
scene.render.image_settings.color_mode = "RGBA"
scene.view_settings.view_transform = source.view_settings.view_transform
scene.view_settings.look = source.view_settings.look

prefs = bpy.context.preferences.addons["cycles"].preferences
try:
    prefs.compute_device_type = "OPTIX"
    prefs.refresh_devices()
    for device in prefs.devices:
        device.use = device.type == "OPTIX"
    if any(device.use for device in prefs.devices):
        scene.cycles.device = "GPU"
except (RuntimeError, TypeError):
    pass

seat = bpy.data.collections.new("Plaque seat")
scene.collection.children.link(seat)
obj = bpy.data.objects.new(source_seat.name, source_seat.data)
obj.location = point(73, 10.5) - source_centre
seat.objects.link(obj)
light_finish(seat, point(73, 10.5))

for index, character in enumerate(characters):
    tile = bpy.data.collections.new("Tile " + character)
    scene.collection.children.link(tile)
    glyph_object(character, index, tile)
    light_finish(tile, point((index % 8) * 12 + 6, 22 + (index // 8) * 16 + 8))

camera_data = bpy.data.cameras.new("Atlas at four pixels per unit")
camera_data.type = "ORTHO"
camera_data.ortho_scale = 1.46
camera = bpy.data.objects.new(camera_data.name, camera_data)
camera.location = point(73, 27, 6.8)
scene.collection.objects.link(camera)
scene.camera = camera

output, = sys.argv[sys.argv.index("--") + 1:]
scene.render.filepath = str(Path(output).resolve())
bpy.ops.render.render(write_still=True)
