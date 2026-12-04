# ROMnézia Designer QnD 1.0.1 native Windows build

The root CMake project generates the Windows x64 standalone, VST3, and sound-library preparation helper. They include QnD, its pinned backend sources, JUCE, EmuSC and Munt, and the scripts that produce the adapted backends. You can edit those sources and rebuild with the same command.

## Tools

- Windows 11 x64.
- Python 3.12 and CMake 3.25 or newer. Put both on PATH.
- Visual Studio 2022 Build Tools with **Desktop development with C++**, the **MSVC v143 14.36.32532** x64/x86 compiler, and Windows SDK **10.0.26100.0**. Install these components before starting the build.

## Build

Open PowerShell at the repository root and use an empty output folder. Keep the output and the source on the same drive, within a shared parent directory. A short extraction path helps the Windows toolchain process deeply nested inputs.

```powershell
python .\tools\build-native.py --output .\native-build
```

Add `--vs-instance` with the Visual Studio installation path if more than one installation is available. Add `--configure-only` to validate the input paths and configure the build in a separate empty output folder.

The build stages the standalone and VST3 under `native-build/payload/`. The preparation helper is at `native-build/b/QndSc55CacheProjection_artefacts/Release/QndSc55CacheProjection.exe`. The Setup build uses `native-build/native-qualification.json` to match those payloads by SHA-256.

The native build uses the checked-in source inputs without network downloads or original sound media. Preparing a sound library for playback still requires users' own supported original files. The script checks the embedded manual and the VST3 version and records the output hashes. Install and playback verification are separate.

The MSVC release options remap the common source and output root to `/qnd`. Build logs, temporary files, and compiler intermediates stay in the output directory.
