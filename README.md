# ROMnézia Designer QnD

> The MIDI cheese just grew mold.
>
> Should work as unintended.

ROMnézia Designer QnD is a historically inspired ROMpler by Gergely Szalay, released under Gehenna Audio. Play familiar MIDI tones or layer up to eight sounds and shape them with the onboard effects.

**OpenAI Codex** collaborated on research, development and verification.

**Windows 11 x64 · Standalone and VST3**

- **Downloads.** Windows Setup, the matching source ZIP and SHA-256 checksums. [GitHub Releases](https://github.com/TrueDeva/ROMnezia_Designer_QnD/releases)
- **User manual.** Setup, Audio-Warhol, the interface and library management. [Read the 1.0.1 manual](docs/manual/ROMnezia-QnD-1.0-User-Manual.pdf)

## Get started

1. Open Setup and choose **Install ROMnézia QnD and prepare sounds**. You supply the original sound files. Choose **View required files** for supported versions and hashes, then scan beside Setup or choose your originals folder.
2. Choose **Approximation** for a familiar sound or **Audio-Warhol** to leave out parts of the sound during fitting. Hold the noise button for one second to create your starting noise. Audition the previews before choosing where to save the library.
3. In Audio-Warhol, **Standard** is the comparison reference. Playing **Light**, **Medium**, or **Collapse** selects the strength Setup will generate. Continue with **Choose library location**, then review your settings.
4. Launch standalone or load the VST3 in your DAW. Open **Presets** to explore the Designer programs and Roadside Bureau, or drag tones from the **Tone Library** into your own layers.

## Keep your sound library

Setup fits high-resolution noise to the original sounds, then downsamples the result for playback. A fresh preparation can sound different. Keep the **full prepared library, its receipts, and the matching Setup.exe**. Use that same library when reopening a DAW project to recall the sounds you originally heard.

To create another library, rerun Setup and choose **Prepare sound library**. To switch between prepared libraries, open **Settings → Change library**. Once verification finishes, quit and reopen standalone. In a DAW, save the project, then close and reopen it.

## Source and build

| Path | Contents |
| --- | --- |
| [src/](src/) | Instrument and VST3 application code. The CMake project is at the repository root. |
| [dsp/](dsp/), [runtime/](runtime/), [third_party/](third_party/) | DSP, playback backends and pinned dependencies. |
| [setup/](setup/) | Windows installer source, pinned inputs and notices for rebuilding the release package. |
| [installer/](installer/), [scripts/](scripts/) | Development-side media and library preparation. Release packaging uses the pinned inputs under setup/. |
| [manual/](manual/) | Editable user manual and its illustrations. |
| [tools/](tools/) | Entry points for the native and Windows Setup builds. |
| [docs/](docs/) | User, build and licensing documentation. |

- Build the standalone, VST3 and preparation helper. [Native build guide](docs/build-native.md)
- Rebuild Windows Setup. [Setup build guide](docs/build-setup.md)
- Check which source corresponds to the 1.0.1 installer. [Corresponding source notes](docs/corresponding-source.md) · [Source manifest](SOURCE-MANIFEST.json)

## Support and license

Support is community-based. For a bug report, include the QnD version, your Windows and DAW versions, the tone or preset, and the shortest steps to reproduce it. Setup lists supported original files and hashes. Original ROMs, sound files and synth modules are supplied by the user. [GitHub Issues](https://github.com/TrueDeva/ROMnezia_Designer_QnD/issues)

QnD is licensed under GNU AGPL-3.0-only. Separate terms apply to bundled dependencies. The notices are also available in Setup and under **About → Licenses & Notices**. [Application license](LICENSE) · [Third-party notices](docs/THIRD-PARTY.md)
