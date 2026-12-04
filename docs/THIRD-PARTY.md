# Additional local audio libraries

The instrument remains AGPL-3.0-only using ROMnézia's open-source JUCE path.
The following existing libraries are linked from pinned read-only local sources.
Owner ROMs remain external and are not included.

- EmuSC/libEmuSC, copyright Håkon Skjelten and contributors; LGPL-2.1-or-later.
  Original notices are retained in the generated build sources. See
  `EMUSC-COPYING` and `EMUSC-COPYING.LESSER`.
  QnD modifications are reproduced by `scripts/Prepare-Emusc.py` and
  `scripts/Prepare-EmuscControls.py` and `src/EmuscRealtime.h`; they do not modify the original checkout.
- Munt/mt32emu, copyright the Munt authors; LGPL-2.1-or-later.
  See `MUNT-COPYING.txt` and `MUNT-COPYING.LESSER.txt`.
  The compiled SHA-1 implementation has its own
  [notice](licenses/Munt-SHA1-Notice.txt) from the pinned `mt32emu/src/sha1`
  source. It is included in the offline About pages and setup materials.
  QnD adaptations are generated locally by `scripts/Prepare-Munt.py` and `scripts/Prepare-MuntGenerated.py`. They add voice parameter snapshots, queued live-release retiming, per-voice timing-jitter isolation, and a float PCM input for the prepared LA Tones bank. The adapted sources retain the copyright and LGPL notices.
- Tabula Sonora contributors developed the reference specification and engine.
  QnD adapts Studio Bank parameter equations from the specification's `scvx_engine.py`.
  The BSD-3-Clause notice retains the upstream copyright of Kevin López Brante
  (2026). The equations and the external SCCore lookup input have separate origins.
  Review the native VSC tables and compiled SCVA response evidence as
  separate components before release. [Upstream specification](https://github.com/TabulaSonora/spec) ·
  [Included license notice](licenses/TabulaSonora-spec-BSD-3-Clause.txt).

Source identities are in `dependency-lock.json`. This is local development,
not a redistribution package.

[Third-party library notices](licenses/Third-Party-Library-Notices.txt) retains
the pinned Airwindows license and the notices supplied with JUCE's bundled
graphics and codec libraries. The notice gives the Independent JPEG Group
credit in the offline About pages and setup materials. It also carries the
Unicode License v3 for HarfBuzz's Unicode 17.0 character and emoji tables,
with the release data attribution.

Experimental Oboe adapts arithmetic from MAME's SWP00 software model,
copyright Olivier Galibert, BSD-3-Clause. The same offline notice retains
its terms. The source and prepared Oboe data have separate origins.
[SWP00 provenance](mu10-onboarding/oboe-integration-handoff.md#mame-swp00-attribution)

The Windows MSI uses WiXUI 6.0.2 dialogs and artwork. The
[WiXUI notice](licenses/WiXUI-MS-RL-Notice.txt) contains the original MS-RL
text and the pinned source references. It accompanies both Windows setup
entry points. WiX's build-tool terms are tracked separately.

Bundled typography: Source Sans 3 (Adobe), Cinzel, Fraunces and Silkscreen
(their respective project authors), each under SIL OFL 1.1. Exact copyright
notices are preserved in `assets/fonts/*-OFL.txt` and embedded in About.
Immutable upstream source identities and hashes are in
`assets/fonts/manifest.json`. Original font bytes are unmodified.

The archive seal and preset chevrons have a separate RPG Maker glyph
provenance. They are used in the local candidate even when the optional
owner-local numeric font is disabled. Their distribution decision remains
open. The [font and artwork record](font-research/RPG-MAKER-FONT-ROUTE.md)
tracks the original sources and permission routes.
