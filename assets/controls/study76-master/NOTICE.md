# Gehenna Study 76 master artwork

Gergely Szalay / Gehenna 2035, 2026. The authored artwork and export source
follow AGPL-3.0-only. See the application’s LICENSE.

The runtime artwork derives from the approved Study 76 scene, identified by
the SHA-256 in `manifest.json`. The enclosure plate contains the authored
housing, recessed well, optical stack and dormant phosphor pairs. The assembled
static display preserves the approved guides, scale numerals, legends, stereo
mark and VOLUME badge with their source lighting and proportions. Separate
crops carry the gain drag illumination and mirrored RMS minus cues. The two
transparent saddle images use the same camera and crop. Their mint index
provides the control’s registration point. JUCE draws live signals and values
over the plate. `Study76Glyphs.h` contains the approved
numeric outlines, spacing and slot positions projected from the scene’s
authored meshes. It preserves the original vertices of every numeral segment,
decimal, mesh sign, scale entry and the illuminated LIM Off segments.

The approved owner-local scene remains separate. The assembled legend and cue
crops are renders of the approved scene. No typeface files, reference images,
vendor CAD or authoring scene are bundled. Sony and Noritake supplied design
references. The previous Soundcraft-reference saddle work supplied the starting
form.

Recreate the assets with Blender 5.2 in background mode. Supply the approved
scene and a new directory under the registered QnD output root.

```text
blender --background --disable-autoexec --python-exit-code 1 --python export.py -- --scene <approved-scene> --output <new-owning-output-directory>
```

The exporter reads that scene without running embedded scripts. It records the
artwork hashes, image projections and render settings in `manifest.json`.
Project the numeral geometry from that same camera and crop:

```text
blender --background --disable-autoexec --python-exit-code 1 --python export_glyphs.py -- --scene <approved-scene> --plate-manifest <asset-manifest> --output <new-owning-output-directory>
```

`glyphs.json` pins the generation inputs and projected header. Render the
assembled static plate and crops with `export_static.py` using the same
arguments. `static-art.json` records the resulting layer hashes and alignment.
Run `python static_header.py --assets . --output Study76StaticArt.h` to refresh
the registered overlay and input rectangles. Blender is needed only to prepare
the artwork.

The AMP extension uses the lossless Study 76 exports. Run
`python extend_plate.py` to regenerate the −132 dBFS plate, then run
`python extend_amp_plate.py` with Pillow to assemble `study76_amp.png` and
`study76_amp_volume_drag.png`. The AMP plate keeps every paired scale row,
extends the center well to the last row, shifts the VOLUME badge 11 pixels
left, and adds a 122-pixel footer row. The AMP caption reuses illumination
from the authored MASTER, LIM, and PK lettering. All original dynamic
digit projections remain in `Study76Glyphs.h`. The AMP digits share the LIM
projection translated down by 122 source pixels. `amp-plate.json` records
input and output hashes and the placement of both overlays.
