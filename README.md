# ROMnézia Designer QnD

ROMnézia Designer QnD is a historically inspired ROMpler by Gergely Szalay, released under Gehenna Audio. Play familiar MIDI tones or layer up to eight sounds and shape them with the onboard effects.

## Windows downloads

The Windows 11 x64 installer, user manual, corresponding source ZIP and SHA-256 checksums are available from [GitHub Releases](https://github.com/TrueDeva/ROMnezia_Designer_QnD/releases). Setup installs the standalone instrument and VST3 and can prepare a sound library from your own supported original sound files.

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

Start with the [native build guide](docs/build-native.md) and [Setup build guide](docs/build-setup.md). The [corresponding source notes](docs/corresponding-source.md) and [source manifest](SOURCE-MANIFEST.json) identify the exact 1.0.1 installer and explain how this Git layout relates to its source ZIP.

## License

QnD is licensed under the [GNU Affero General Public License v3.0 only](LICENSE). See [third-party notices](docs/THIRD-PARTY.md) and the component license files for the terms of bundled dependencies.
