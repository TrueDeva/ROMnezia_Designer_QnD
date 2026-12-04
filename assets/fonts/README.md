# Bundled typography

All four families are embedded in the local standalone and VST3 using JUCE
binary resources. No system installation or runtime download is required.

| Family | Files / purpose |
| --- | --- |
| Source Sans 3 | Original Regular and Semibold OTFs; interface and About text |
| Cinzel | Original variable TTF; Gehenna and section headings at weight 600 |
| Fraunces | Original variable TTF; ROMnézia title, weight 600 / optical size 32 / softness 40 / wonk 1 |
| Silkscreen | Original Regular and Bold TTFs; QnD badge and layer numbers |

All fonts retain SIL OFL 1.1, including their copyright notices in the adjacent
OFL files and the application's About menu. Their terms are independent of
ADEL's intended non-commercial research terms. Do not relicense these fonts.

**About > Fonts & licenses** presents four sample cards with credits and direct
buttons to the complete licenses. Variable designs are configured at runtime;
font files remain unmodified. Source Sans 3 continues to handle working controls
and patch names for legibility.

`manifest.json` records immutable upstream URLs, commit pins, file hashes and
ROMnézia character coverage. Bytes are unmodified; variable font filenames
were shortened without changing font data or internal names. There is no
configure-time download. Local curation is reproducible through the private
`local/bundle-fonts.py` helper, but refreshing upstream requires reviewing a new
manifest and the resulting licenses.

RM2000.fon and RMG2000.fon are not bundled. See
`docs/font-research/RPG-MAKER-FONT-ROUTE.md` for the original-font permission
route and the separately licensed ttyp0 alternative.
