# Private macOS standalone setup

This handoff covers one Apple Silicon M2. It uses the pinned QnD sources, the existing JUCE standalone target, and the same owner-media roster as Windows. The setup adapter is a command-line entry point for local qualification.

## Build the arm64 payload

Use a private source projection containing `runtime/legacy`, `runtime/native`, `runtime/mu10-inputs-v0.3.13` and `third_party/juce`. Use the M2's AppleClang and macOS SDK, CMake 3.25 or newer, Ninja, and native arm64 CPython 3.12.10 with NumPy 1.26.4. The full Virtual Bank fitter pins those exact runtime versions. Record the SDK, macOS version, runtime identities and build arguments in the private qualification receipt. The numerical recipe records the actual Python, NumPy and helper identities. A newly prepared arm64 cache can differ from a Windows cache with the same displayed settings.

Set `QND_SOURCE`, `QND_BUILD`, and `QND_PYTHON` to the private source, a new build directory, and the arm64 interpreter.

When the source manifest lists the owner-table native inputs, add
`-DQND_VSC_OWNER_VOICE_TABLES=ON` to the configure command. Use the Setup
helper from that same build to prepare or upgrade Virtual Bank.

```sh
cmake -S "$QND_SOURCE" -B "$QND_BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DPython3_EXECUTABLE="$QND_PYTHON" \
  -DQND_RESEARCH_ROOT="$QND_SOURCE/runtime/legacy" \
  -DQND_NATIVE_ROOT="$QND_SOURCE/runtime/native" \
  -DQND_JUCE_ROOT="$QND_SOURCE/third_party/juce" \
  -DQND_MU10_EXPERIMENTAL_ROOT="$QND_SOURCE/runtime/mu10-inputs-v0.3.13/engine/backends/mu10/experimental" \
  -DQND_BUILD_TESTS=OFF -DQND_MIT_EFFECTS_BUILD_TESTS=OFF -DQND_BUILD_SETUP_TOOLS=ON \
  -DQND_EMBED_OWNER_MEDIA_DEFAULTS=OFF -DQND_OWNER_SC55:PATH= \
  -DQND_ENABLE_MU10_OBOE_BACKEND=ON -DQND_ENABLE_MU10_EVIDENCE_BACKEND=OFF

cmake --build "$QND_BUILD" --target ROMneziaDesignerQnD_Standalone QndSc55CacheProjection
```

For a private exact-numeral comparison, supply the approved owner-local font with `-DQND_LOCAL_RPG_NUMERIC_FONT`. Keep it separate from the staged source and package. Inspect the app's Info.plist, each executable's arm64 architecture, load dependencies, and declared minimum OS on the M2 before staging.

## Stage and exercise setup

For the Console-free rehearsal, add `-DQND_ENABLE_MOODX_PSX=OFF` to the
configure command. The same choice applies to the standalone and helper.

If the source manifest omits the historical glyph artwork, also set
`-DQND_ENABLE_HISTORICAL_GLYPH_ARTWORK=OFF` during configuration and
leave `QND_LOCAL_RPG_NUMERIC_FONT` empty. Use a fresh build directory.

Choose a new `QND_SETUP` directory under the private output root. Stage the binaries and allowlisted setup support with the source's staging script.

```sh
"$QND_PYTHON" -B "$QND_SOURCE/installer/macos/Stage-QnD.py" \
  --app "$QND_BUILD/ROMneziaDesignerQnD_artefacts/Release/Standalone/ROMneziaDesignerQnD.app" \
  --projector "$QND_BUILD/QndSc55CacheProjection_artefacts/Release/QndSc55CacheProjection" \
  --output "$QND_SETUP"
```

Keep the helper notices in `support/docs/licenses` with the staged app.
Open `Setup-Projector-Notices.md` there to read them offline.

Place owner inputs beside the staged app and use the same folder for `inspect` and `install`. Setup recognizes exact files by hash. `--save-note` chooses a writable destination for a missing-files note if the input folder is read-only.
Keep the app, `staging-receipt.json` and `support` from the same stage.
Setup checks the app and helper against that receipt before preparation
and again before replacing the installed app.

```sh
QND_RUNNER="$QND_SETUP/support/installer/macos/Setup-QnD.py"
QND_PROJECTOR="$QND_SETUP/support/tools/QndSc55CacheProjection"
"$QND_PYTHON" -B "$QND_RUNNER" inspect "$QND_SETUP" --projector "$QND_PROJECTOR"

"$QND_PYTHON" -B "$QND_RUNNER" install "$QND_SETUP" \
  --app "$QND_SETUP/ROMneziaDesignerQnD.app" --projector "$QND_PROJECTOR" \
  --include-sc55 --include-mu10 --include-mt32 --include-canvas --include-virtual
```

Use `--library-parent` to choose a persistent cache location. Use `--programs-only` in place of the extra bank flags to install the app while retaining the existing library selection. For a filesystem-only rehearsal add `--rehearsal-root` to redirect both the application and profile. A live standalone test should run in a dedicated M2 user account, where the app reads `~/Library/Gehenna2035/ROMneziaDesignerQnD/generated-media-root.txt`.
If Programs Only reports missing Virtual Bank driver tables, prepare the
selected banks again with the owner files and include `--include-virtual`.
Setup keeps the current app and selection until that upgrade can proceed.

If you press Ctrl+C during library registration, Setup restores the
previous application until the new selection is written. After that write
it keeps the new application and selection together. The previous app
copy remains available after an upgrade.

Confirm cold playback and saved-program reopen on the installed app. Exercise missing or wrong media, successful replacement, and a same-identity upgrade. The setup report records the previous app's backup location after an upgrade. Move the app from Applications to Trash to exercise app-only removal. Verify that the selected library and user programs survive.

On first launch, the standalone can import a valid earlier settings snapshot into `~/Library/Application Support/ROMneziaDesignerQnD.settings`. A previously used 0.4 build writes `ROMnezia QnD v0.4.settings`. When the stable file already exists, it takes precedence. In the dedicated M2 account, verify the first import, settings recall after another launch, and the original file's availability for rollback. The library marker and user program files have separate locations.

The staged source and setup receipt support a private test. The M2 build, `ditto` staging, installed playback, and distribution packaging still need native qualification.

## Qualify the full banks on M2

The staged support includes the full Canvas and Virtual Bank preparers. macOS Setup currently advertises the v1 banks. The native helper can stream both v2 projections for qualification before the v2 Setup capabilities are enabled.

Set `QND_OWNER` to a directory with the exact local owner inputs from the roster and `QND_QUAL` to a new private evidence directory. Use the staged helper from this build. The audit commands validate the roster, geometry, and decoded waveform hashes through pipes and write JSON receipts.

```sh
QND_PREP="$QND_SETUP/support/scripts"
QND_CANVAS_PLAN="$QND_QUAL/canvas-fit-plan.json"
QND_PROJECTOR_SHA="$(shasum -a 256 "$QND_PROJECTOR" | awk '{print $1}')"

"$QND_PYTHON" -B "$QND_PREP/Plan-CanvasSetupLibrary.py" \
  --fit 0.999 --export residual --export approximation --output "$QND_CANVAS_PLAN"
QND_PLAN_SHA="$(shasum -a 256 "$QND_CANVAS_PLAN" | awk '{print $1}')"

"$QND_PYTHON" -B "$QND_PREP/Prepare-CanvasFullGeneratedLibrary.py" \
  "$QND_PROJECTOR" "$QND_OWNER" "$QND_CANVAS_PLAN" --audit-only \
  --projection-sha256 "$QND_PROJECTOR_SHA" --plan-sha256 "$QND_PLAN_SHA" \
  --metadata-sha256 ac24dc380da239e27ddfad59e7fb4ec5055fef30731757e581b93c8620c926c0 \
  --controls-sha256 b2efbeafa7cf5f31d6acc5401f9d65e693751a5c8b74368f9cd03aa6f832272b \
  > "$QND_QUAL/canvas-audit.json"

"$QND_PYTHON" -B "$QND_PREP/Prepare-VirtualBankFullGeneratedLibrary.py" \
  "$QND_PROJECTOR" "$QND_OWNER" --audit-only \
  --projection-sha256 "$QND_PROJECTOR_SHA" \
  --map-sha256 28f00f47d8ff1ad22bc81911a12165a9fd24f09d58e15632acfadf0b055a06c9 \
  --controls-sha256 3a30d1b871b7487e8e5acacb486834bdcb70210e32c75dc33e6d9d57a90f4441 \
  > "$QND_QUAL/virtual-audit.json"
```

The expected counts are 2,543 Canvas patches with 3,587 waveforms and 1,845 Virtual Bank patches with 1,001 waveforms. Check that Virtual Bank reports `patchMetadataSha256` as `a9e95ded1ac12e35d751bf5fc734b84745bf84af0e3fbb4f0f8c7b6c06cb30a7`. These are the qualified Windows comparison identities. Investigate any mismatch before authorizing an arm64 pin.

Then use the same preparers with fresh destination folders in place of `--audit-only` and run both `--mode residual` and `--mode approximation` at 0.999. Retain the local recipe, fit, and ledger receipts. Once native evidence supports arm64 capability and pin updates, run Setup with `--rehearsal-root` and both full bank selections. Verify that the resulting library loads, both families play, and corrupt controls preserve the previous selection. The dedicated-account installed playback and upgrade sequence above still applies.
