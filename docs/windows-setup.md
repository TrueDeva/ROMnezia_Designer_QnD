# Build and verify QnD Setup on Windows

Use the pinned QnD source tree with `runtime/legacy`, `runtime/native`,
`runtime/mu10-inputs-v0.3.13` and `third_party/juce`. The Windows build
rehearsal used CMake 4.3.2, Visual Studio 2022 Build Tools with MSVC
19.36.32535, Windows SDK 10.0.26100.0 and CPython 3.12.4. Setup uses
.NET SDK 10.0.303 with the 10.0.11 desktop and core runtimes, plus WiX SDK and
UI extension 6.0.2.

Set `$source` to the pinned tree and `$work` to an empty build and staging
folder. Set `$vcInstance` to the Visual Studio Build Tools directory,
`$buildPython` to the build interpreter, and `$mapRoot` to the common
directory containing the source and build trees. The version comes from
`config/version.json`.

## Compile the Windows artifacts

When the source manifest lists the owner-table native inputs, add
`-DQND_VSC_OWNER_VOICE_TABLES=ON` to the configure command. Use the Setup
helper from that same build to prepare or upgrade Virtual Bank. It can add
the verified tables to a compatible cache without refitting the samples.

Use a fresh build directory for each source profile. Add each flag that
matches the exclusions in the source manifest.

| Source profile | Configure flag |
| --- | --- |
| Console FX source omitted | `-DQND_ENABLE_MOODX_PSX=OFF` |
| Historical glyph artwork omitted | `-DQND_ENABLE_HISTORICAL_GLYPH_ARTWORK=OFF` |
| Supplied coin and creator portrait omitted | `-DQND_ENABLE_SUPPLIED_COIN_ARTWORK=OFF` |

Keep `QND_LOCAL_RPG_NUMERIC_FONT` empty when the historical glyph artwork
is omitted. The text-only About profile retains the offline notices.

```powershell
$native = Join-Path $work 'native'
cmake -S $source -B $native -G 'Visual Studio 17 2022' -A x64 -T 'v143,version=14.36.32532' `
  '-DCMAKE_SYSTEM_VERSION=10.0.26100.0' "-DCMAKE_GENERATOR_INSTANCE=$vcInstance" `
  "-DPython3_EXECUTABLE=$buildPython" "-DQND_RESEARCH_ROOT=$source/runtime/legacy" `
  "-DQND_NATIVE_ROOT=$source/runtime/native" "-DQND_JUCE_ROOT=$source/third_party/juce" `
  "-DQND_MU10_EXPERIMENTAL_ROOT=$source/runtime/mu10-inputs-v0.3.13/engine/backends/mu10/experimental" `
  '-DQND_BUILD_STANDALONE=ON' '-DQND_BUILD_TESTS=OFF' '-DQND_MIT_EFFECTS_BUILD_TESTS=OFF' '-DQND_BUILD_SETUP_TOOLS=ON' `
  '-DQND_ENABLE_MU10_OBOE_BACKEND=ON' '-DQND_ENABLE_MU10_EVIDENCE_BACKEND=OFF' `
  '-DQND_EMBED_OWNER_MEDIA_DEFAULTS=OFF' '-DQND_OWNER_ASSETS:PATH=' '-DQND_OWNER_MEDIA:PATH=' `
  '-DQND_OWNER_SC55:PATH=' '-DQND_OWNER_VSC_MODULE:FILEPATH=' `
  '-DFETCHCONTENT_FULLY_DISCONNECTED=ON' '-DCMAKE_FIND_USE_PACKAGE_REGISTRY=FALSE' '-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=FALSE' `
  '-DQND_LOCAL_RPG_NUMERIC_FONT:FILEPATH=' "-DQND_MSVC_PATH_MAP_ROOT=$mapRoot"

cmake --build $native --config Release --target ROMneziaDesignerQnD_VST3 ROMneziaDesignerQnD_Standalone QndSc55CacheProjection
```

Stage these files from `$native/ROMneziaDesignerQnD_artefacts/Release`
under `$work/payload`, preserving their relative names.

- `Standalone/ROMneziaDesignerQnD.exe`
- `VST3/ROMneziaDesignerQnD.vst3/Contents/x86_64-win/ROMneziaDesignerQnD.vst3`
- `VST3/ROMneziaDesignerQnD.vst3/Contents/Resources/moduleinfo.json`

## Build the installer and Setup wizard

Set `$nugetSource` to the local NuGet feed holding those pinned .NET
and WiX packages. Both commands restore from that feed and skip the
online advisory query for this offline build.

```powershell
$version = (Get-Content -Raw "$source/config/version.json" | ConvertFrom-Json).product_version
$wizard = "$source/installer/windows/wizard/ROMneziaQnD.Setup.csproj"
$installer = "$source/installer/windows/ROMneziaQnD.Installer.wixproj"
$package = Join-Path $work 'package'

dotnet publish $wizard -c Release -r win-x64 --self-contained true -p:RuntimeFrameworkVersion=10.0.11 `
  "-p:RestoreSources=$nugetSource" '-p:NuGetAudit=false' `
  "-p:BaseIntermediateOutputPath=$work/wizard-obj/" "-p:BaseOutputPath=$work/wizard-bin/" -o $package

$tools = Join-Path $package 'support/tools'
New-Item -ItemType Directory -Path $tools -Force | Out-Null
$projector = Join-Path $tools 'QndSc55CacheProjection.exe'
Copy-Item "$native/QndSc55CacheProjection_artefacts/Release/QndSc55CacheProjection.exe" $projector

dotnet build $installer -c Release "-p:ProductVersion=$version" "-p:StagedPayload=$work/payload" `
  "-p:RestoreSources=$nugetSource" '-p:NuGetAudit=false' `
  "-p:SetupProjector=$projector" `
  "-p:BaseIntermediateOutputPath=$work/msi-obj/" "-p:BaseOutputPath=$work/msi/" "-p:OutputPath=$work/msi/"
```

Place `ROMnezia-QnD-$version-win64-local.msi` beside the published Setup
executable. The MSI records the SHA-256 of the helper passed to the
WiX build. Stage the final helper bytes before building the MSI. Windows
Setup checks the pair before it scans the library and again before
starting Windows Installer. Use each archived MSI with its original
wizard. The machine-wide MSI installs the standalone under Program Files
with a **ROMnezia QnD** Start menu shortcut. The VST3 goes into the Windows
x64 Common Files VST3 folder. If you installed an early per-user preview, remove it in
Windows Settings before installing the machine-wide package.

Stage the accepted Windows CPython 3.12.10 embeddable archive and NumPy
1.26.4 CPython 3.12 x64 wheel. The runtime script validates both archive
hashes and records the installed file digests. The build interpreter and
the portable Setup interpreter are separate.

```powershell
& $buildPython -B "$source/installer/windows/Stage-SetupRuntime.py" $pythonArchive $numpyWheel $package
```

Stage the three unmodified .NET 10.0.11 runtime-pack notices in
`$package/notices`. Use the package folders recorded by the wizard's restore
and verify both the restored and staged bytes.

```powershell
$packageFolders = (Get-Content -Raw "$work/wizard-obj/project.assets.json" | ConvertFrom-Json).packageFolders
$runtimeNotices = @(
  @{
    Source = 'microsoft.netcore.app.runtime.win-x64/10.0.11/LICENSE.TXT'
    Name = 'dotnet-license.txt'
    Sha256 = 'd7a68596ab69b06f51ca278a6545148e4269a9381c26d597c13df5d88e08cf5b'
  }
  @{
    Source = 'microsoft.netcore.app.runtime.win-x64/10.0.11/THIRD-PARTY-NOTICES.TXT'
    Name = 'dotnet-third-party.txt'
    Sha256 = '6d15e10a101c6bfff2ab4429ed061bf76c456fc4b23ad6b03e0d0f8377148a21'
  }
  @{
    Source = 'microsoft.windowsdesktop.app.runtime.win-x64/10.0.11/LICENSE'
    Name = 'windowsdesktop-license.txt'
    Sha256 = 'a89886665765362eb77e0f8e26602c924520041d1711b2eedc136434fe4d01ab'
  }
)
$notices = Join-Path $package 'notices'
New-Item -ItemType Directory -Path $notices -Force | Out-Null
foreach ($notice in $runtimeNotices) {
  $original = $packageFolders.PSObject.Properties.Name |
    ForEach-Object { Join-Path $_ $notice.Source } |
    Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
    Select-Object -First 1
  if (-not $original -or (Get-FileHash -LiteralPath $original -Algorithm SHA256).Hash -ne $notice.Sha256) {
    throw "Missing or mismatched .NET runtime notice $($notice.Name)"
  }
  $staged = Join-Path $notices $notice.Name
  Copy-Item -LiteralPath $original -Destination $staged -ErrorAction Stop
  if ((Get-FileHash -LiteralPath $staged -Algorithm SHA256).Hash -ne $notice.Sha256) {
    throw "Staged .NET runtime notice differs $($notice.Name)"
  }
}
```

Retain `support/docs/licenses/Setup-Projector-Notices.md`, the notices
it links to, the WiXUI notice and the .NET runtime notices alongside the package.
Review the exact distributable files, source, permissions and format matrix
before issuing release downloads. The owner-supplied sound inputs and
prepared libraries live outside the downloadable package.

## Verify the result

Compare the built VST3 descriptor and both installed binaries to the recorded
candidate identities. Check the Start menu shortcut and that both programs
open the same selected library. Exercise **Install programs only** and both full-library
preparation modes in isolated profiles before the installed rehearsal.
At default fit 0.999, verify 5,025 patch addresses with all six families
selected and both full-v2 banks enabled. The prior library recipe
admits 649 addresses. Both should make all 16 Factory and ten
Roadside Bureau programs available. The
[player guide](player-guide.md) covers media selection and recovery.

Use the matching Setup wizard for upgrades. If your current library needs
Virtual Bank driver tables, select Virtual Bank during library preparation.
Setup adds the verified missing files to the current library and checks it
before starting Windows Installer. The new library becomes active after a
successful install. If Setup requires a restart, the verified earlier
library stays selected.

The installed verification uses a disposable Windows 11 machine or VM.
Test the Visual C++ runtime check, VST3 discovery and first playback in the
selected DAW, upgrade and uninstall. Test UAC with a standard user and
verify that the same user's DAW loads the prepared Assets selection.
Confirm that uninstall preserves the selected library and user programs.
Record the Windows and DAW versions, the MSI SHA-256 and ProductCode, and
the hashes of the installed VST3 module and its `moduleinfo.json`.
