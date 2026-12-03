# ROMnézia Designer QnD 1.0.1 Windows source

This archive accompanies the 4 December 2026 Windows 1.0.1 installer, which has SHA-256
`8ecf85fe46eac7d4877338615f795c51288885c49ae401af3e0a47074430f3aa`.

## Build and modify

1. Follow [the native build instructions](WINDOWS-NATIVE-BUILD.md) to compile the standalone, VST3 and preparation helper.
2. Follow [the Setup build instructions](BUILD-SETUP.md) to assemble and compile Setup.exe.
3. Start with [the Windows setup guide](s/docs/windows-setup.md) for running the instrument and preparing a sound library. Library preparation requires your own supported original sound files.
4. Use [the manual source](manual-source/README.md) to edit and regenerate the user manual.

The archive includes QnD source, the pinned backend and framework source, scripts that generate the adapted backends, the application and Setup assets used for compilation, and the precise Setup support scripts and notices. [SOURCE-MANIFEST.json](SOURCE-MANIFEST.json) records the release installer digest, the originating manifests and each projected source file. It identifies private render metadata removed from images and unused private build defaults changed for distribution.

QnD's application license is [GNU AGPL-3.0-only](LICENSE). See [Third-party notices](s/docs/THIRD-PARTY.md), [Setup preparation helper notices](setup-build-inputs/support/docs/licenses/Setup-Projector-Notices.md) and the component license files for the terms applicable to each dependency. The archive's separate licenses continue to apply to their respective components.
