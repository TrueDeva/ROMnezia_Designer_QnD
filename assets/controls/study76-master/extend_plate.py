"""Extend the approved Study 76 plate by six complete Sony guide groups."""
import hashlib
import json
import re
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parent


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    width, height = 618, 2021
    extra_rows = 36
    approved = Image.open(ROOT / "study76_static.png").convert("RGBA")
    unmarked = Image.open(ROOT / "study76_enclosure.png").convert("RGBA")
    assert approved.size == unmarked.size == (width, height)
    provenance = json.loads((ROOT / "manifest.json").read_text())
    lane = provenance["geometry"]["enclosure_rows_top_origin"]["L outer output"]
    centre = lambda row: (row[1] + row[3]) * height / 2
    bottom = centre(lane[0])
    pitch = (bottom - centre(lane[-1])) / 48
    extension = round(extra_rows * pitch)
    cut = round(bottom + pitch / 2)
    plate = Image.new("RGBA", (width, height + extension))
    plate.paste(approved.crop((0, 0, width, cut)), (0, 0))
    plate.paste(approved.crop((0, cut, width, height)), (0, cut + extension))

    header = (ROOT / "Study76Glyphs.h").read_text()
    points = [tuple(map(float, m)) for m in re.findall(r"\{([-\d.]+)f, ([-\d.]+)f\}",
              header.split("inline constexpr std::array<Contour")[0])]
    contours = [tuple(map(int, m)) for m in re.findall(r"\{(\d+), (\d+)\}",
                header.split("inline constexpr std::array<Contour")[1].split("inline constexpr Role")[0])]
    marks = {(int(db), side): (int(first), int(count), float(anchor))
             for db, side, first, count, anchor in re.findall(
                 r"\{(-?\d+), (true|false), \{(\d+), (\d+)\}, ([-\d.]+)f\}", header)}
    masks = (63, 6, 91, 79, 102, 109, 125, 7, 127, 111)

    def polygons(first, count):
        return [points[i:i + n] for i, n in contours[first:first + count]]

    # Retain the existing -60 well stop. The inserted guide rows use the
    # adjacent black glass in the centre, so the gain track does not extend.
    well_left, well_right, well_end = round(.451 * width), round(.549 * width), round(.667 * height)
    for step in range(1, extra_rows + 1):
        phase = (step - 1) % 6 + 1
        donor = bottom - (6 - phase) * pitch
        y = bottom + step * pitch
        y0, y1 = round(y - pitch / 2), round(y + pitch / 2)
        s0, s1 = round(donor - pitch / 2), round(donor + pitch / 2)
        row = approved.crop((0, s0, width, s1))
        if phase == 6:
            for x0, x1 in [(0, round(.16 * width)), (round(.84 * width), width)]:
                row.paste(unmarked.crop((x0, s0, x1, s1)), (x0, 0))
        glass = row.crop((round(.436 * width), 0, well_left, row.height))
        row.paste(glass.resize((well_right - well_left, row.height)), (well_left, 0))
        plate.paste(row.resize((width, y1 - y0), Image.Resampling.BICUBIC), (0, y0))
        if phase != 6:
            continue
        for side in ("false", "true"):
            first, count, anchor = marks[-48, side]
            exemplar = polygons(first, count)[-7:]
            other_first, other_count, _ = marks[-60, side]
            other = polygons(other_first, other_count)
            advance = (other[-6][0][0] - other[0][0][0]) * width
            digits = str(60 + step * 2)
            scale = 2
            ink = Image.new("L", (width * scale, (y1 - y0) * scale))
            draw = ImageDraw.Draw(ink)
            for index, digit in enumerate(digits):
                slot = index - (len(digits) - 1 if side == "false" else 1)
                for segment, poly in enumerate(exemplar):
                    if masks[int(digit)] & (1 << segment):
                        draw.polygon([((x * width + slot * advance) * scale,
                                       (v * height + y - anchor * height - y0) * scale)
                                      for x, v in poly], fill=235)
            ink = ink.resize((width, y1 - y0), Image.Resampling.LANCZOS)
            target = plate.crop((0, y0, width, y1))
            target.paste((190, 240, 236), (0, 0), ink.filter(ImageFilter.GaussianBlur(1)).point(lambda a: a // 3))
            target.paste((206, 244, 239), (0, 0), ink)
            plate.paste(target, (0, y0))

    # Restore the original rounded well end in place and remove its relocated
    # duplicate from the footer strip.
    plate.paste(approved.crop((well_left, cut, well_right, well_end)), (well_left, cut))
    glass = approved.crop((round(.436 * width), cut, well_left, well_end))
    plate.paste(glass.resize((well_right - well_left, well_end - cut)), (well_left, cut + extension))
    plate.save(ROOT / "study76_scale132.png", optimize=True)
    receipt = {
        "floor_dbfs": -132, "rows": 85, "added_rows": extra_rows,
        "source_pitch_pixels": pitch, "extension_pixels": extension,
        "size": list(plate.size), "approved_plate_sha256": digest(ROOT / "study76_static.png"),
        "unmarked_plate_sha256": digest(ROOT / "study76_enclosure.png"),
        "glyph_source_sha256": digest(ROOT / "Study76Glyphs.h"),
        "sha256": digest(ROOT / "study76_scale132.png"),
    }
    (ROOT / "scale132.json").write_text(json.dumps(receipt, indent=2) + "\n")


if __name__ == "__main__":
    main()
