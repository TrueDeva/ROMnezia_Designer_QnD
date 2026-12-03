# Rebuild Windows Setup 1.0.1

Run the commands from the extracted source archive. Build the Windows native
targets first with `Build-Native.py` and use the same path for `--native-build`
below. Setup takes the standalone, VST3 bundle, module information and native
preparation helper from that directory.

Use the following build tools and vendor archives.

- [NSIS 3.13](https://nsis.sourceforge.io/Download) for `makensis.exe`.
- [Windows x64 .NET SDK 10.0.303](https://dotnet.microsoft.com/en-us/download/dotnet/10.0),
  with the NuGet runtime packs pinned to 10.0.11 by the Setup builder.
- A Python 3.12 interpreter to run the build scripts.
- [CPython 3.12.10 Windows x64 embeddable ZIP](https://www.python.org/downloads/release/python-31210/),
  `python-3.12.10-embed-amd64.zip`.
- [NumPy 1.26.4 Windows x64 CPython 3.12 wheel](https://pypi.org/project/numpy/1.26.4/#files),
  `numpy-1.26.4-cp312-cp312-win_amd64.whl`.

The original Setup builder checks the target drive for 500.9 GB of available
space. The current build consumes a small fraction of that amount.

Restore the compiler’s .NET packages from NuGet if the cache is empty.

```powershell
dotnet restore .\setup-source\installer\windows\wizard\ROMneziaQnD.Setup.csproj `
  --runtime win-x64 --source https://api.nuget.org/v3/index.json `
  -p:RuntimeFrameworkVersion=10.0.11 -p:SelfContained=true `
  "-p:QndSetupVersionRecord=$PWD\s\config\version.json"
```

Run the Setup build. Choose a new output directory and substitute your tool and
archive paths.

```powershell
python -B .\Build-Setup.py --native-build .\native-output --output .\setup-output `
  --compiler 'C:\Program Files (x86)\NSIS\makensis.exe' `
  --python-archive .\dependencies\python-3.12.10-embed-amd64.zip `
  --numpy-wheel .\dependencies\numpy-1.26.4-cp312-cp312-win_amd64.whl
```

The launcher is written to `setup-output/setup/package/ROMnezia-QnD-Setup.exe`.
The original packaging script checks the finished launcher with `--check-package`.
Use `--prepare-only` to stage and hash-check the runtime, native files and support
inputs without creating a launcher. The runtime lock records every expected file
from both vendor archives and the Setup-specific Python search path.

The original Setup build verified three old installer packages. Only their product
IDs, versions and SHA-256 values were embedded in the launcher. The rebuild reads
those same reviewed identities from `LegacyPackages.json` and checks them against
the shipped manifest. To exercise legacy recovery, provide the matching original
installer to Setup when it requests one.

The source archive includes the installer artwork and the first-party preparation
scripts used by this build. You can edit the sources and rebuild a modified Setup.
If changing a packaged support file, update its corresponding copy in
`setup-build-inputs/` and its SHA-256 in `setup-build-lock.json`. The installer build
uses the source files in `setup-source/` for the wizard and worker, plus the
matching staged package inputs for the library tools and notices.

The release installer hash identifies the exact reviewed download. A local rebuild
can have a different hash because native link metadata, compiler output and
container metadata depend on the build environment.
