# ROMnézia Designer QnD

ROMnézia is a patch-layering instrument by Gergely Szalay for Gehenna 2035. Build a program from up to eight sounds, edit each layer’s envelopes and effects, and shape the mix with four shared Master effects.

The 1.0 release target is Windows 11 x64 VST3 with Windows Setup.

- [Player guide](docs/player-guide.md) for installation, sound libraries, presets, MIDI Learn and recovery.
- [Windows build and Setup](docs/windows-setup.md) for the x64 VST3 and native library helper.
- [Apple Silicon development guide](docs/macos-setup.md) for the arm64 standalone rehearsal.

Setup verifies your external sound files and prepares a local library. The player guide covers choosing a render mode, changing libraries and repairing a missing or damaged cache. Programs store exact patch addresses so they can reopen with the same sounds.

## Source and credits

[The version record](config/version.json) identifies the product version and state schema. The build guides specify the tools and pinned source directories needed to compile and stage the instrument. Keep the source manifest with its matching package.

OpenAI Codex contributed research, development and verification. The application uses the [AGPL-3.0-only license](LICENSE). The [offline notice index](docs/licenses/Setup-Projector-Notices.md) and About list third-party credits and license text. About → Research identifies the original systems and records the non-affiliation statement.

Support is community-based and best effort. Include the instrument version, host and version, sound or program, and the shortest steps to reproduce a problem.
