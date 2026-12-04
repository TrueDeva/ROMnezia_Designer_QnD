# QnD library preparation helper

The command-line helper in `support/tools` builds and checks the prepared
sound library. It links JUCE, libEmuSC, Munt and QnD runtime code. You can read
these notices from the setup folder before opening the instrument.

Setup places the listed files beside this index. In the source tree,
`LICENSE` is at the root. The JUCE, libEmuSC and Munt files named below
are in `docs/`, with the Munt SHA-1 notice beside this index.

| Component | Included text |
| --- | --- |
| QnD application code | GNU AGPL v3 in `LICENSE` |
| General MIDI runtime and GM Room | [Library notices](Third-Party-Library-Notices.txt) |
| JUCE | `JUCE-LICENSE.md` |
| libEmuSC | LGPL in `EMUSC-COPYING.LESSER` and GPL in `EMUSC-COPYING` |
| Munt | LGPL in `MUNT-COPYING.LESSER.txt`, GPL in `MUNT-COPYING.txt` and the [SHA-1 notice](Munt-SHA1-Notice.txt) |
| Other compiled library code | [Library notices](Third-Party-Library-Notices.txt), [Tabula Sonora specification notice](TabulaSonora-spec-BSD-3-Clause.txt) and [authored effects notice](QnD-Authored-Effects-MIT.txt) |

The [MooD-X PSX source note](MooD-X-PSX.txt) records provenance for the optional
Console reverb. The model is compiled when `QND_ENABLE_MOODX_PSX` is enabled.
