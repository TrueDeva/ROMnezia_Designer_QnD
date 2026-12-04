# SPDX-License-Identifier: AGPL-3.0-only
"""Assemble the approved AMP extension using the lossless Study 76 exports."""

import hashlib
import json
from pathlib import Path

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parent
BADGE_SHIFT = -11
AMP_ROWS = 122
AMP_SPLICE = 2694


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read_receipt(name):
    return json.loads((ROOT / name).read_text(encoding="utf-8"))


def load_plate(name, expected):
    path = ROOT / name
    if digest(path) != expected:
        raise RuntimeError(f"Unexpected Study 76 input: {name}")
    return Image.open(path).convert("RGBA")


def offset_box(box, dx=0, dy=0):
    x0, y0, x1, y1 = box
    return x0 + dx, y0 + dy, x1 + dx, y1 + dy


def illumination(image, glass):
    return ImageChops.subtract(image.convert("RGB"), glass.convert("RGB"))


def taper(size, pixels):
    width, height = size
    mask = Image.new("L", size)
    mask.putdata([min(255, round(255 * min(x, y, width - 1 - x, height - 1 - y) / pixels))
                  for y in range(height) for x in range(width)])
    return mask


def adjoin(light, mask):
    return ImageChops.multiply(light, Image.merge("RGB", (mask, mask, mask)))


def paint(image, light, point):
    x, y = point
    under = image.crop((x, y, x + light.width, y + light.height))
    result = ImageChops.add(under.convert("RGB"), light)
    result.putalpha(under.getchannel("A"))
    image.paste(result, point)


def shift_badge(image, bare_badge, box):
    light = illumination(image.crop(box), bare_badge)
    mask = taper(bare_badge.size, 5)
    image.paste(bare_badge, box[:2], mask)
    paint(image, adjoin(light, mask), (box[0] + BADGE_SHIFT, box[1]))


def extend_well(plate, earlier, row_end, cap_end, row_extension):
    left, right = (round(x * earlier.width) for x in (.451, .549))
    pre_cap_texture = earlier.crop((left, row_end - 32, right, row_end))
    shaft = pre_cap_texture.resize((right - left, row_extension), Image.Resampling.BICUBIC)
    cap = earlier.crop((left, row_end, right, cap_end))
    plate.paste(shaft, (left, row_end))
    plate.paste(cap, (left, row_end + row_extension))


def render_caption(plate, earlier, glass, row_extension):
    # Lift the authored illumination. Resize the MASTER A to the size of the
    # small footer writing. The existing LIM M and PK P are already that size.
    letters = (
        ((266, 112, 291, 142), (81, 2748), (18, 22), 0),
        ((105, 2625, 124, 2648), (99, 2747), None, -row_extension),
        ((84, 2263, 99, 2285), (117, 2748), None, -row_extension),
    )
    for donor, point, size, glass_offset in letters:
        bare_letter = glass.crop(offset_box(donor, dy=glass_offset))
        light = illumination(earlier.crop(donor), bare_letter)
        if size:
            light = light.resize(size, Image.Resampling.LANCZOS)
        paint(plate, adjoin(light, taper(light.size, 2)), point)


def main():
    scale = read_receipt("scale132.json")
    static = read_receipt("static-art.json")
    source_geometry = read_receipt("manifest.json")["geometry"]
    earlier = load_plate("study76_scale132.png", scale["sha256"])
    glass = load_plate("study76_enclosure.png", scale["unmarked_plate_sha256"])
    drag_record = static["images"]["study76_volume_drag.png"]
    drag = load_plate("study76_volume_drag.png", drag_record["sha256"])
    source_height = glass.height
    row_extension = scale["extension_pixels"]
    width, earlier_height = earlier.size
    if (width, earlier_height, source_height, row_extension) != (618, 2787, 2021, 766):
        raise RuntimeError("Registration coordinates require the approved 618×2787 extended rail.")

    plate = Image.new("RGBA", (width, earlier_height + AMP_ROWS))
    plate.paste(earlier.crop((0, 0, width, AMP_SPLICE)), (0, 0))
    plate.paste(earlier.crop((0, AMP_SPLICE - AMP_ROWS, width, earlier_height)), (0, AMP_SPLICE))

    bottom = source_geometry["enclosure_rows_top_origin"]["L outer output"][0]
    row_end = round((bottom[1] + bottom[3]) * source_height / 2 + scale["source_pitch_pixels"] / 2)
    extend_well(plate, earlier, row_end, round(.667 * source_height), row_extension)

    badge_box = (245, 2201, 373, 2243)
    under_badge = glass.crop(offset_box(badge_box, dy=-row_extension))
    # The earlier plate and the drag crop register to the same bare enclosure.
    shift_badge(plate, under_badge, badge_box)

    plate_origin = static["images"]["study76_static.png"]["frame_crop_bottom_origin"]
    drag_origin = drag_record["frame_crop_bottom_origin"]
    drag_x = drag_origin[0] - plate_origin[0]
    drag_y = plate_origin[3] - drag_origin[3]
    bare_drag = glass.crop((drag_x, drag_y, drag_x + drag.width, drag_y + drag.height))
    drag_badge_box = offset_box(badge_box, dx=-drag_x, dy=-drag_y - row_extension)
    shift_badge(drag, bare_drag.crop(drag_badge_box), drag_badge_box)

    # Replace the duplicated caption with lettering independent of the live
    # numeric cells. The nearby original chevrons and divider remain exact.
    old_caption = (73, 2616, 145, 2658)
    bare_caption = glass.crop(offset_box(old_caption, dy=-row_extension))
    plate.paste(bare_caption, (old_caption[0], old_caption[1] + AMP_ROWS), taper(bare_caption.size, 4))
    render_caption(plate, earlier, glass, row_extension)

    # Every pixel of every scale mark, including the extended marks and the
    # paired bars outside the centre well, must equal the previous plate.
    for left, right in ((0, 276), (342, width)):
        before = earlier.crop((left, 0, right, row_end + row_extension))
        after = plate.crop((left, 0, right, row_end + row_extension))
        if before.tobytes() != after.tobytes():
            raise RuntimeError("AMP generation changed the approved guides or stroke geometry.")

    image_name = "study76_amp.png"
    drag_name = "study76_amp_volume_drag.png"
    plate.save(ROOT / image_name, optimize=True)
    drag.save(ROOT / drag_name, optimize=True)
    receipt = {
        "schema": 1,
        "source_plate_sha256": scale["sha256"],
        "bare_glass_sha256": scale["unmarked_plate_sha256"],
        "source_drag_sha256": drag_record["sha256"],
        "recipe_sha256": digest(Path(__file__)),
        "source_row_pitch_px": scale["source_pitch_pixels"],
        "source_y_span_px": source_height,
        "existing_row_extension_px": row_extension,
        "amp_footer_extension_px": AMP_ROWS,
        "footer_splice_y_px": AMP_SPLICE,
        "duplicated_source_y_px": AMP_SPLICE - AMP_ROWS,
        "volume_badge_x_shift_px": BADGE_SHIFT,
        "amp_caption_rect_px": [81, 2747, 132, 2770],
        "amp_control_y_shift_px": AMP_ROWS,
        "drag_overlay_plate_rect_top_origin": drag_record["plate_rect_top_origin"],
        "assets": {name: {"size": list(image.size), "sha256": digest(ROOT / name)}
                   for name, image in ((image_name, plate), (drag_name, drag))},
    }
    (ROOT / "amp-plate.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
